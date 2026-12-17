#include "AppLauncher.h"

#include <windows.h>

#include <filesystem>
#include <memory>
#include <string>
#include <utility>

#include "../Common/Log.h"
#include "../Common/ModulePath.h"
#include "../Common/StringConvert.h"

namespace MacishType::Windows {

namespace {

struct Launch {
    std::wstring exeName;
    // Follows the executable on the command line, its own leading space
    // included.
    std::wstring arguments;
};

void Start(const Launch &launch) {
    const std::string exeName = Narrow(launch.exeName);
    std::filesystem::path directory = ModuleDirectory();
    if (directory.empty()) {
        MACISHTYPE_FAULT() << "cannot find " << exeName
                           << ": the host's own path is unknown";
        return;
    }
    std::wstring exe = (directory / launch.exeName).wstring();
    // CreateProcess may rewrite the command-line buffer.
    std::wstring commandLine = L"\"" + exe + L"\"" + launch.arguments;
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process = {};
    // Suspended so the grant lands before its window can show. Its own
    // folder as the working directory, rather than whatever the app that
    // started the host had.
    if (!CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr,
                        FALSE, CREATE_SUSPENDED, nullptr,
                        directory.c_str(), &startup, &process)) {
        MACISHTYPE_FAULT() << "cannot start " << exeName << ", error "
                           << GetLastError();
        return;
    }
    if (!AllowSetForegroundWindow(process.dwProcessId)) {
        MACISHTYPE_INFO() << exeName << " may open behind: the host cannot "
                                        "hand on the foreground, error "
                          << GetLastError();
    }
    if (ResumeThread(process.hThread) == static_cast<DWORD>(-1)) {
        MACISHTYPE_ERROR() << "cannot resume " << exeName << ", error "
                           << GetLastError();
        TerminateProcess(process.hProcess, 1);
    } else {
        MACISHTYPE_INFO() << "started " << exeName
                          << Narrow(launch.arguments);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

void StartInBackground(Launch launch) {
    auto request = std::make_unique<Launch>(std::move(launch));
    // Off the loop thread, which serves every app's keys: a new process can
    // take a while, longer still while it is scanned. The foreground right
    // belongs to the process, so any thread may hand it on.
    if (TrySubmitThreadpoolCallback(
            [](PTP_CALLBACK_INSTANCE, void *context) {
                std::unique_ptr<Launch> launch(static_cast<Launch *>(context));
                Start(*launch);
            },
            request.get(), nullptr)) {
        request.release();
    } else {
        MACISHTYPE_ERROR() << "cannot start " << Narrow(request->exeName)
                           << ", error " << GetLastError();
    }
}

} // namespace

void OpenSettingsApp(std::wstring_view page) {
    StartInBackground({L"MacishTypeSettings.exe",
                       L" \"--page=" + std::wstring(page) + L"\""});
}

void OpenLookupApp() { StartInBackground({L"MacishTypeLookup.exe", {}}); }

} // namespace MacishType::Windows
