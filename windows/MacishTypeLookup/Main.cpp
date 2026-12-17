#include <windows.h>

#include <shellapi.h>

#include <string>
#include <string_view>

#include "../Common/CrtReports.h"
#include "../Common/EtwLogSink.h"
#include "../Common/Log.h"
#include "../Common/VersionStamp.h"
#include "../MacishTypeUI/Core/Application.h"
#include "../MacishTypeUI/Look/Theme.h"
#include "../MacishTypeUI/Platform/ResourceStrings.h"
#include "LookupWindow.h"
#include "Resource.h"

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_InstanceMutex[] = L"Local\\MacishTypeLookup";

// Debug builds only, for automated checks: --multi skips the single-instance
// check, so a check does not land in a window someone is using, and
// --uilang=LOCALE picks the string tables' language, so before any string is
// loaded. Returns whether --multi was given.
bool ParseOptions() {
    bool multi = false;
#ifdef _DEBUG
    constexpr std::wstring_view c_Language = L"--uilang=";
    int count = 0;
    LPWSTR *arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; i < count; i++) {
        std::wstring_view argument = arguments[i];
        if (argument == L"--multi") {
            multi = true;
        } else if (argument.starts_with(c_Language)) {
            UseStringsOf(std::wstring(argument.substr(c_Language.size())));
        }
    }
    LocalFree(arguments);
#endif
    return multi;
}

int Run(int showCommand) {
    Application application;
    if (!application.Start()) {
        MessageBoxW(nullptr, L"device setup failed",
                    LoadResourceString(IDS_TITLE).c_str(), MB_ICONERROR);
        return 1;
    }
    Look::Refresh();
    LookupWindow window;
    if (!window.Open()) {
        MessageBoxW(nullptr, L"window setup failed",
                    LoadResourceString(IDS_TITLE).c_str(), MB_ICONERROR);
        return 1;
    }
    window.Present(showCommand);
    return application.Run();
}

} // namespace

} // namespace MacishType::Windows

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int showCommand) {
    using namespace MacishType::Windows;
    InstallEtwLogSink();
    RouteCrtReportsToLog();
    MACISHTYPE_INFO() << "MacishTypeLookup " << VersionFull() << " starting";
    bool multi = ParseOptions();
    HANDLE mutex =
        multi ? nullptr : CreateMutexW(nullptr, FALSE, c_InstanceMutex);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND running = FindRunningWindow(LookupWindow::c_ClassName)) {
            SendMessageW(running, LookupWindow::c_Present, 0, 0);
        }
        return 0;
    }
    int result = Run(showCommand);
    if (mutex) {
        CloseHandle(mutex);
    }
    return result;
}
