#include "HostTask.h"

#include <objbase.h>
#include <oleauto.h>
#include <taskschd.h>
#include <wrl/client.h>

#include <string_view>

#include "../Common/HostRequest.h"
#include "../Common/StringConvert.h"

namespace MacishType::Windows {

namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t c_TaskName[] = L"MacishType Host";
// Mirror the provider and the channel MacishType.man declares.
constexpr wchar_t c_Provider[] = L"MacishType";
constexpr wchar_t c_Channel[] = L"MacishType/Operational";
constexpr wchar_t c_HostImage[] = L"MacishTypeHost.exe";
// BUILTIN\Users, named by SID because the name follows the system language.
constexpr wchar_t c_UsersSid[] = L"S-1-5-32-545";

class Bstr {
public:
    explicit Bstr(std::wstring_view text)
        : _text(SysAllocStringLen(text.data(),
                                  static_cast<UINT>(text.size()))) {}
    ~Bstr() { SysFreeString(_text); }
    Bstr(const Bstr &) = delete;
    Bstr &operator=(const Bstr &) = delete;

    BSTR Get() const { return _text; }

private:
    BSTR _text;
};

// The thread a custom action runs on may have joined an apartment of
// either kind already; either serves.
class ComApartment {
public:
    ComApartment() : _result(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComApartment() {
        if (SUCCEEDED(_result)) {
            CoUninitialize();
        }
    }
    ComApartment(const ComApartment &) = delete;
    ComApartment &operator=(const ComApartment &) = delete;

    bool Usable() const {
        return SUCCEEDED(_result) || _result == RPC_E_CHANGED_MODE;
    }

private:
    HRESULT _result;
};

std::wstring HresultText(HRESULT result) {
    wchar_t text[16] = L"";
    swprintf_s(text, L"0x%08lX", static_cast<unsigned long>(result));
    return text;
}

std::wstring XmlText(std::wstring_view text) {
    std::wstring escaped;
    for (wchar_t unit : text) {
        switch (unit) {
        case L'&': escaped += L"&amp;"; break;
        case L'<': escaped += L"&lt;"; break;
        case L'>': escaped += L"&gt;"; break;
        case L'"': escaped += L"&quot;"; break;
        case L'\'': escaped += L"&apos;"; break;
        default: escaped += unit; break;
        }
    }
    return escaped;
}

// Every setting departs from a default that would hurt: a task is stopped
// after 72 hours, runs below normal (4 is the one priority that leaves the
// memory priority normal too), stays off on battery power, and skips a
// trigger while an earlier run, the host itself, is still going. A task for
// a group cannot be told whose request to answer, so each run is handed who
// asked instead.
std::wstring TaskXml(const std::wstring &directory) {
    const std::wstring query =
        std::wstring(L"<QueryList><Query Id=\"0\" Path=\"") + c_Channel +
        L"\"><Select Path=\"" + c_Channel + L"\">*[System[Provider[@Name='" +
        c_Provider + L"']]] and *[EventData[Data[@Name='message']='" +
        Widen(c_HostRequestMessage) + L"']]</Select></Query></QueryList>";
    return std::wstring(
               L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>"
               L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/"
               L"windows/2004/02/mit/task\">"
               L"<Triggers><EventTrigger><Enabled>true</Enabled>"
               L"<Subscription>") +
           XmlText(query) +
           L"</Subscription><ValueQueries>"
           L"<Value name=\"writer\">Event/System/Security/@UserID</Value>"
           L"</ValueQueries></EventTrigger></Triggers>"
           L"<Principals><Principal id=\"Users\"><GroupId>" +
           c_UsersSid +
           L"</GroupId><RunLevel>LeastPrivilege</RunLevel></Principal>"
           L"</Principals>"
           L"<Settings>"
           L"<MultipleInstancesPolicy>Parallel</MultipleInstancesPolicy>"
           L"<DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
           L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>"
           L"<ExecutionTimeLimit>PT0S</ExecutionTimeLimit>"
           L"<Priority>4</Priority>"
           L"</Settings>"
           L"<Actions Context=\"Users\"><Exec><Command>" +
           XmlText(directory + c_HostImage) +
           L"</Command><Arguments>--requested-by $(writer)</Arguments>"
           L"</Exec></Actions></Task>";
}

ComPtr<ITaskFolder> RootFolder(const InstallSession &session) {
    ComPtr<ITaskService> service;
    HRESULT result =
        CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(&service));
    if (SUCCEEDED(result)) {
        VARIANT none;
        VariantInit(&none);
        result = service->Connect(none, none, none, none);
    }
    ComPtr<ITaskFolder> folder;
    if (SUCCEEDED(result)) {
        result = service->GetFolder(Bstr(L"\\").Get(), &folder);
    }
    if (FAILED(result)) {
        session.Log(L"could not reach the task scheduler: " +
                    HresultText(result));
    }
    return folder;
}

// "BUILTIN\Users" in the system's own language; empty when it cannot be
// looked up.
std::wstring UsersAccountName() {
    BYTE sid[SECURITY_MAX_SID_SIZE];
    DWORD sidSize = sizeof(sid);
    if (!CreateWellKnownSid(WinBuiltinUsersSid, nullptr, sid, &sidSize)) {
        return {};
    }
    wchar_t name[256] = L"";
    wchar_t domain[256] = L"";
    DWORD nameLength = ARRAYSIZE(name);
    DWORD domainLength = ARRAYSIZE(domain);
    SID_NAME_USE use = SidTypeUnknown;
    if (!LookupAccountSidW(nullptr, sid, name, &nameLength, domain,
                           &domainLength, &use)) {
        return {};
    }
    return std::wstring(domain) + L"\\" + name;
}

// Who the registered task runs as, for the log.
std::wstring PrincipalOf(IRegisteredTask *task) {
    ComPtr<ITaskDefinition> definition;
    ComPtr<IPrincipal> principal;
    if (FAILED(task->get_Definition(&definition)) ||
        FAILED(definition->get_Principal(&principal))) {
        return L"unknown";
    }
    BSTR group = nullptr;
    BSTR user = nullptr;
    principal->get_GroupId(&group);
    principal->get_UserId(&user);
    std::wstring text = L"group '";
    text += group != nullptr ? group : L"";
    text += L"', user '";
    text += user != nullptr ? user : L"";
    text += L"'";
    SysFreeString(group);
    SysFreeString(user);
    return text;
}

} // namespace

bool RegisterTask(const InstallSession &session,
                  const std::wstring &directory) {
    ComApartment apartment;
    if (!apartment.Usable()) {
        session.Log(L"could not start COM for the task scheduler");
        return false;
    }
    ComPtr<ITaskFolder> folder = RootFolder(session);
    if (!folder) {
        return false;
    }
    const Bstr name(c_TaskName);
    const Bstr xml(TaskXml(directory));
    VARIANT none;
    VariantInit(&none);
    ComPtr<IRegisteredTask> task;
    // The definition names the group itself; the account name is the
    // documented way to register for a group, kept for a scheduler that
    // wants it spelled out.
    HRESULT result = folder->RegisterTask(name.Get(), xml.Get(),
                                          TASK_CREATE_OR_UPDATE, none, none,
                                          TASK_LOGON_GROUP, none, &task);
    if (FAILED(result)) {
        session.Log(L"the task was refused as defined: " +
                    HresultText(result));
        const std::wstring users = UsersAccountName();
        if (!users.empty()) {
            const Bstr account(users);
            VARIANT group;
            VariantInit(&group);
            group.vt = VT_BSTR;
            group.bstrVal = account.Get();
            result = folder->RegisterTask(name.Get(), xml.Get(),
                                          TASK_CREATE_OR_UPDATE, group, none,
                                          TASK_LOGON_GROUP, none, &task);
        }
    }
    if (FAILED(result)) {
        session.Log(L"could not register the task: " + HresultText(result));
        return false;
    }
    session.Log(std::wstring(L"registered the task '") + c_TaskName +
                L"' for " + PrincipalOf(task.Get()));
    return true;
}

bool UnregisterTask(const InstallSession &session) {
    ComApartment apartment;
    if (!apartment.Usable()) {
        session.Log(L"could not start COM for the task scheduler");
        return false;
    }
    ComPtr<ITaskFolder> folder = RootFolder(session);
    if (!folder) {
        return false;
    }
    const HRESULT result = folder->DeleteTask(Bstr(c_TaskName).Get(), 0);
    if (result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) {
        return true;
    }
    if (FAILED(result)) {
        session.Log(L"could not remove the task: " + HresultText(result));
        return false;
    }
    session.Log(std::wstring(L"removed the task '") + c_TaskName + L"'");
    return true;
}

} // namespace MacishType::Windows
