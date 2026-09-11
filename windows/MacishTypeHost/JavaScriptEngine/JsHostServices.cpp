#include "JsHostServices.h"

#include <windows.h>

#include <string_view>

#include "MacishType/HostSeams.h"

#include "../../Common/ModulePath.h"
#include "../../Common/StringConvert.h"
#include "../../Common/Version.h"
#include "../DataTablePath.h"
#include "../InputEngine.h"

namespace MacishType::Windows {

namespace {

std::filesystem::path RegularFileOrEmpty(std::filesystem::path candidate) {
    std::error_code ignored;
    if (!std::filesystem::is_regular_file(candidate, ignored)) {
        return {};
    }
    return candidate;
}

class WindowsResourceLocator : public MacishType::ResourceLocator {
public:
    std::filesystem::path
    locateRuntimeScript(std::string_view fileName) override {
        return RegularFileOrEmpty(ModuleDirectory() / L"js" /
                                  std::filesystem::path(Widen(fileName)));
    }

    std::filesystem::path locateDataTable(std::string_view fileBase,
                                          std::string_view language) override {
        return DataTablePath(std::string(fileBase), std::string(language));
    }
};

// "major.minor.build" from RtlGetVersion; GetVersionEx reports the real
// build only behind a compatibility manifest.
std::string OsVersion() {
    using RtlGetVersionProc = LONG(WINAPI *)(PRTL_OSVERSIONINFOW);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto rtlGetVersion =
        ntdll != nullptr ? reinterpret_cast<RtlGetVersionProc>(
                               GetProcAddress(ntdll, "RtlGetVersion"))
                         : nullptr;
    RTL_OSVERSIONINFOW info = {};
    info.dwOSVersionInfoSize = sizeof(info);
    if (rtlGetVersion == nullptr || rtlGetVersion(&info) != 0) {
        return {};
    }
    return std::to_string(info.dwMajorVersion) + "." +
           std::to_string(info.dwMinorVersion) + "." +
           std::to_string(info.dwBuildNumber);
}

// The machine's own architecture; GetNativeSystemInfo would report the
// emulated one for an x64 process on Arm64.
std::string MachineArchitecture() {
    USHORT processMachine = 0;
    USHORT nativeMachine = 0;
    if (!IsWow64Process2(GetCurrentProcess(), &processMachine,
                         &nativeMachine)) {
        return {};
    }
    switch (nativeMachine) {
    case IMAGE_FILE_MACHINE_AMD64:
        return "x64";
    case IMAGE_FILE_MACHINE_ARM64:
        return "ARM64";
    case IMAGE_FILE_MACHINE_I386:
        return "x86";
    default:
        return {};
    }
}

class WindowsPlatformInfo : public MacishType::PlatformInfo {
public:
    // No host-framework token: this host is the product itself.
    std::string userAgentPrefix() override {
        std::string platform = "Windows";
        if (std::string version = OsVersion(); !version.empty()) {
            platform += " " + version;
        }
        if (std::string arch = MachineArchitecture(); !arch.empty()) {
            platform += "; " + arch;
        }
        return std::string("MacishType/") + MACISHTYPE_VERSION + " (" +
               platform + ")";
    }

    std::vector<std::string> preferredLanguages() override {
        return PreferredLanguages();
    }
};

// Engines get the navigation the session dispatches keys with.
class WindowsNavigationRule : public MacishType::NavigationRule {
public:
    std::optional<NavigationIntent>
    navigationIntent(const WebKeyEvent &event) override {
        return NavigationIntentFor(event);
    }
};

WindowsResourceLocator g_resources;
WindowsPlatformInfo g_platform;
WindowsNavigationRule g_navigation;

} // namespace

void InstallJsHostServices() {
    MacishType::HostServices services;
    services.resources = &g_resources;
    services.platform = &g_platform;
    services.navigation = &g_navigation;
    MacishType::setHostServices(services);
}

std::vector<std::string> PreferredLanguages() {
    constexpr DWORD flags = MUI_LANGUAGE_NAME | MUI_MERGE_SYSTEM_FALLBACK |
                            MUI_MERGE_USER_FALLBACK;
    ULONG count = 0;
    ULONG size = 0;
    if (!GetThreadPreferredUILanguages(flags, &count, nullptr, &size) ||
        size == 0) {
        return {};
    }
    std::wstring buffer(size, L'\0');
    if (!GetThreadPreferredUILanguages(flags, &count, buffer.data(),
                                       &size)) {
        return {};
    }
    // A double-NUL-terminated list.
    std::vector<std::string> languages;
    std::wstring_view rest(buffer);
    while (!rest.empty() && rest.front() != L'\0') {
        size_t end = rest.find(L'\0');
        languages.push_back(Narrow(rest.substr(0, end)));
        if (end == std::wstring_view::npos) {
            break;
        }
        rest.remove_prefix(end + 1);
    }
    return languages;
}

} // namespace MacishType::Windows
