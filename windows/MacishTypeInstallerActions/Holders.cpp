#include "Holders.h"

#include <sddl.h>
#include <tlhelp32.h>

#include <cwchar>
#include <optional>
#include <unordered_map>

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_WebView[] = L"msedgewebview2.exe";
constexpr int c_WebViewDepth = 8;

struct Facts {
    std::wstring image;
    std::wstring owner;
};

std::wstring FileName(const std::wstring &path) {
    const size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring ImageOf(HANDLE process) {
    wchar_t image[MAX_PATH * 2] = L"";
    DWORD length = ARRAYSIZE(image);
    return QueryFullProcessImageNameW(process, 0, image, &length)
               ? std::wstring(image, length)
               : std::wstring();
}

Facts FactsOf(DWORD pid) {
    Facts facts;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) {
        return facts;
    }
    facts.image = ImageOf(process);
    facts.owner = OwnerSid(process);
    CloseHandle(process);
    return facts;
}

struct Entry {
    DWORD parent;
    std::wstring name;
};

// Every process's parent and file name, by process identifier.
std::unordered_map<DWORD, Entry> ProcessTree() {
    std::unordered_map<DWORD, Entry> tree;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return tree;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more;
         more = Process32NextW(snapshot, &entry)) {
        tree[entry.th32ProcessID] = {entry.th32ParentProcessID,
                                     entry.szExeFile};
    }
    CloseHandle(snapshot);
    return tree;
}

std::optional<FILETIME> StartOf(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) {
        return std::nullopt;
    }
    FILETIME created{}, exited{}, kernel{}, user{};
    const bool known =
        GetProcessTimes(process, &created, &exited, &kernel, &user);
    CloseHandle(process);
    return known ? std::optional<FILETIME>(created) : std::nullopt;
}

// The application a WebView2 process serves: up through its WebView2
// parents to the first process of another kind. A parent must have started
// first, or its identifier went to a later process. make.ps1's install holds
// its own copy of this walk.
std::wstring WebViewHost(DWORD pid,
                         const std::unordered_map<DWORD, Entry> &tree) {
    DWORD child = pid;
    for (int depth = 0; depth < c_WebViewDepth; ++depth) {
        const auto found = tree.find(child);
        if (found == tree.end()) {
            return {};
        }
        const DWORD parent = found->second.parent;
        const auto parentFound = tree.find(parent);
        const std::optional<FILETIME> parentStart = StartOf(parent);
        const std::optional<FILETIME> childStart = StartOf(child);
        if (parentFound == tree.end() || !parentStart || !childStart ||
            CompareFileTime(&*parentStart, &*childStart) > 0) {
            return {};
        }
        if (_wcsicmp(parentFound->second.name.c_str(), c_WebView) != 0) {
            HANDLE process =
                OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, parent);
            if (process == nullptr) {
                return {};
            }
            std::wstring image = ImageOf(process);
            CloseHandle(process);
            return image;
        }
        child = parent;
    }
    return {};
}

// Closes `token`.
std::wstring SidOf(HANDLE token) {
    if (token == nullptr) {
        return {};
    }
    alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD needed = 0;
    std::wstring sid;
    if (GetTokenInformation(token, TokenUser, buffer, sizeof(buffer),
                            &needed)) {
        LPWSTR text = nullptr;
        if (ConvertSidToStringSidW(
                reinterpret_cast<TOKEN_USER *>(buffer)->User.Sid, &text)) {
            sid = text;
            LocalFree(text);
        }
    }
    CloseHandle(token);
    return sid;
}

} // namespace

std::wstring OwnerSid(HANDLE process) {
    HANDLE token = nullptr;
    return OpenProcessToken(process, TOKEN_QUERY, &token) ? SidOf(token)
                                                          : std::wstring();
}

HANDLE OpenCallerToken(DWORD access) {
    HANDLE token = nullptr;
    if (OpenThreadToken(GetCurrentThread(), access, TRUE, &token) ||
        OpenProcessToken(GetCurrentProcess(), access, &token)) {
        return token;
    }
    return nullptr;
}

std::wstring CallerSid() {
    return SidOf(OpenCallerToken(TOKEN_QUERY));
}

bool IsOurs(DWORD session, const std::wstring &owner) {
    HANDLE token = OpenCallerToken(TOKEN_QUERY);
    if (token == nullptr) {
        return false;
    }
    DWORD ours = 0;
    DWORD size = 0;
    const bool known = GetTokenInformation(token, TokenSessionId, &ours,
                                           sizeof(ours), &size);
    const std::wstring sid = SidOf(token);
    return known && session == ours && !owner.empty() && owner == sid;
}

Holders HoldersOf(const std::vector<std::wstring> &paths) {
    Holders holders;
    DWORD session = 0;
    wchar_t key[CCH_RM_SESSION_KEY + 1] = L"";
    if (RmStartSession(&session, 0, key) != ERROR_SUCCESS) {
        return holders;
    }
    std::vector<LPCWSTR> names;
    for (const std::wstring &path : paths) {
        names.push_back(path.c_str());
    }
    UINT needed = 0;
    UINT count = 0;
    DWORD reasons = RmRebootReasonNone;
    std::vector<RM_PROCESS_INFO> found;
    DWORD result = RmRegisterResources(session, static_cast<UINT>(names.size()),
                                       names.data(), 0, nullptr, 0, nullptr);
    if (result == ERROR_SUCCESS) {
        result = RmGetList(session, &needed, &count, nullptr, &reasons);
        // The list can grow between the two calls; the second then asks for
        // more again.
        while (result == ERROR_MORE_DATA) {
            found.resize(needed);
            count = needed;
            result =
                RmGetList(session, &needed, &count, found.data(), &reasons);
        }
    }
    RmEndSession(session);
    if (result != ERROR_SUCCESS) {
        return holders;
    }
    holders.complete = reasons == RmRebootReasonNone;
    std::optional<std::unordered_map<DWORD, Entry>> tree;
    for (UINT index = 0; index < count && index < found.size(); ++index) {
        const RM_PROCESS_INFO &info = found[index];
        Facts facts = FactsOf(info.Process.dwProcessId);
        std::wstring webViewHost;
        if (_wcsicmp(FileName(facts.image).c_str(), c_WebView) == 0) {
            if (!tree) {
                tree = ProcessTree();
            }
            webViewHost = WebViewHost(info.Process.dwProcessId, *tree);
        }
        holders.processes.push_back(
            {info.Process, info.TSSessionId, info.strAppName,
             std::move(facts.image), std::move(facts.owner),
             std::move(webViewHost)});
    }
    return holders;
}

bool InWindowsDirectory(const std::wstring &image) {
    wchar_t windows[MAX_PATH] = L"";
    const UINT length = GetSystemWindowsDirectoryW(windows, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return false;
    }
    std::wstring prefix(windows, length);
    if (prefix.back() != L'\\') {
        prefix += L'\\';
    }
    return image.size() > prefix.size() &&
           _wcsnicmp(image.c_str(), prefix.c_str(), prefix.size()) == 0;
}

bool IsInstaller(const Holder &holder) {
    return InWindowsDirectory(holder.image) &&
           _wcsicmp(FileName(holder.image).c_str(), L"msiexec.exe") == 0;
}

} // namespace MacishType::Windows
