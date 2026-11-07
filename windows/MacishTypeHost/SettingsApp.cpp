#include "SettingsApp.h"

#include <windows.h>

#include <filesystem>
#include <memory>
#include <string>

#include "../Common/Log.h"
#include "../Common/ModulePath.h"
#include "../Common/StringConvert.h"

namespace MacishType::Windows {

namespace {

void Start(const std::wstring &page) {
    std::filesystem::path directory = ModuleDirectory();
    if (directory.empty()) {
        MACISHTYPE_FAULT() << "cannot find the settings app: the host's own "
                              "path is unknown";
        return;
    }
    std::wstring exe = (directory / L"MacishTypeSettings.exe").wstring();
    // CreateProcess may rewrite the command-line buffer.
    std::wstring commandLine = L"\"" + exe + L"\" \"--page=" + page + L"\"";
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process = {};
    // Suspended so the grant lands before its window can show. Its own
    // folder as the working directory, rather than whatever the app that
    // started the host had.
    if (!CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr,
                        FALSE, CREATE_SUSPENDED, nullptr,
                        directory.c_str(), &startup, &process)) {
        MACISHTYPE_FAULT() << "cannot start the settings app, error "
                           << GetLastError();
        return;
    }
    if (!AllowSetForegroundWindow(process.dwProcessId)) {
        MACISHTYPE_INFO() << "the settings app may open behind: the host "
                             "cannot hand on the foreground, error "
                          << GetLastError();
    }
    if (ResumeThread(process.hThread) == static_cast<DWORD>(-1)) {
        MACISHTYPE_ERROR() << "cannot resume the settings app, error "
                           << GetLastError();
        TerminateProcess(process.hProcess, 1);
    } else {
        MACISHTYPE_INFO() << "settings app started on " << Narrow(page);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

} // namespace

void OpenSettingsApp(std::wstring_view page) {
    auto request = std::make_unique<std::wstring>(page);
    // Off the loop thread, which serves every app's keys: a new process can
    // take a while, longer still while it is scanned. The foreground right
    // belongs to the process, so any thread may hand it on.
    if (TrySubmitThreadpoolCallback(
            [](PTP_CALLBACK_INSTANCE, void *context) {
                std::unique_ptr<std::wstring> page(
                    static_cast<std::wstring *>(context));
                Start(*page);
            },
            request.get(), nullptr)) {
        request.release();
    } else {
        MACISHTYPE_ERROR() << "cannot start the settings app, error "
                           << GetLastError();
    }
}

} // namespace MacishType::Windows
