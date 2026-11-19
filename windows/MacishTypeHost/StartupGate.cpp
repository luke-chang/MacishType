#include "StartupGate.h"

#include <windows.h>

#include <msctf.h>
#include <objbase.h>
#include <sddl.h>
#include <wrl/client.h>

#include <filesystem>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>

#include "../Common/Log.h"
#include "../Common/PipePeer.h"
#include "../Common/PipeProtocol.h"
#include "../Common/StringConvert.h"
#include "../Common/TipClsid.h"

namespace MacishType::Windows {

namespace {

using Microsoft::WRL::ComPtr;

// Whether the text service registered for the input method would take this
// host, by the rule it applies to a pipe's server: the host executable
// beside its own DLL. A host of another install would only hold the pipe
// against the right one. Unregistered means no text service can use this
// host either; a registration that cannot be read leaves it be.
bool ServesRegisteredTip() {
    wchar_t clsid[40] = L"";
    StringFromGUID2(c_TipClsid, clsid, static_cast<int>(std::size(clsid)));
    std::wstring key =
        L"SOFTWARE\\Classes\\CLSID\\" + std::wstring(clsid) + L"\\InprocServer32";
    wchar_t tip[MAX_PATH];
    DWORD size = sizeof(tip);
    LSTATUS status = RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), nullptr,
                                  RRF_RT_REG_SZ, nullptr, tip, &size);
    if (status != ERROR_SUCCESS) {
        return status != ERROR_FILE_NOT_FOUND;
    }
    std::wstring expected = FileNtPath(
        std::filesystem::path(tip).parent_path() / L"MacishTypeHost.exe");
    return !expected.empty() &&
           SameIgnoringCase(expected, ProcessImageNtPath(GetCurrentProcessId()));
}

// A well-formed SID other than this user's. A value the task could not
// fill in is none, and the host goes on to claim the pipe.
bool IsAnotherUser(const wchar_t *requester) {
    PSID requested = nullptr;
    if (!ConvertStringSidToSidW(requester, &requested)) {
        return false;
    }
    alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD size = 0;
    bool other =
        GetTokenInformation(GetCurrentProcessToken(), TokenUser, buffer,
                            sizeof(buffer), &size) &&
        !EqualSid(requested, reinterpret_cast<TOKEN_USER *>(buffer)->User.Sid);
    LocalFree(requested);
    return other;
}

// The pipe answers for a host already serving this session (a timeout
// means every instance is busy). One still starting up has no pipe yet;
// the first instance settles that race.
bool HostServes() {
    std::wstring name = PipeName();
    if (name.empty()) {
        return false;
    }
    return WaitNamedPipeW(name.c_str(), 1) || GetLastError() == ERROR_SEM_TIMEOUT;
}

// TSF lists only the profiles still registered, each flagged enabled when
// it is in this user's input methods, so an entry the user's list kept for
// a profile since unregistered does not count. When TSF cannot be asked,
// the host stays.
bool QueryInputMethod() {
    ComPtr<ITfInputProcessorProfileMgr> manager;
    ComPtr<IEnumTfInputProcessorProfiles> profiles;
    if (FAILED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
                                CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&manager))) ||
        FAILED(manager->EnumProfiles(0, &profiles))) {
        return true;
    }
    TF_INPUTPROCESSORPROFILE profile;
    ULONG fetched = 0;
    HRESULT next = S_OK;
    while ((next = profiles->Next(1, &profile, &fetched)) == S_OK &&
           fetched == 1) {
        if (profile.dwProfileType == TF_PROFILETYPE_INPUTPROCESSOR &&
            IsEqualCLSID(profile.clsid, c_TipClsid) &&
            (profile.dwFlags & TF_IPP_FLAG_ENABLED) != 0) {
            return true;
        }
    }
    return FAILED(next);
}

// On a thread of its own: the main thread never pumps messages, so it must
// not be left holding whatever TSF sets up on the thread that asks.
bool UserHasInputMethod() {
    bool has = true;
    std::thread([&has] {
        HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        has = QueryInputMethod();
        if (SUCCEEDED(initialized)) {
            CoUninitialize();
        }
    }).join();
    return has;
}

} // namespace

bool ShouldServe(int argc, wchar_t **argv) {
    bool logon = false;
    const wchar_t *requester = nullptr;
    for (int i = 1; i < argc; ++i) {
        std::wstring_view argument = argv[i];
        if (argument == L"--logon") {
            logon = true;
        } else if (argument == L"--requested-by" && i + 1 < argc) {
            requester = argv[++i];
        }
    }
    if (!logon && requester == nullptr) {
        return true;
    }
    if (HostServes()) {
        MACISHTYPE_INFO() << "a host already serves this session; leaving";
        return false;
    }
    if (!ServesRegisteredTip()) {
        MACISHTYPE_INFO() << "not beside the registered text service; leaving";
        return false;
    }
    if (requester != nullptr && IsAnotherUser(requester)) {
        MACISHTYPE_INFO() << "requested by " << Narrow(requester)
                          << ", another user; leaving";
        return false;
    }
    if (logon && !UserHasInputMethod()) {
        MACISHTYPE_INFO() << "started at logon for a user without the "
                             "input method; leaving";
        return false;
    }
    return true;
}

} // namespace MacishType::Windows
