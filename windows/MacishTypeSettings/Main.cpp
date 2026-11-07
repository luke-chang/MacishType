#include "App.h"

#include <shellapi.h>

#include <algorithm>
#include <cstdio>

#include "MacishType/TableFile.h"

#include "../Common/CrtReports.h"
#include "../Common/EtwLogSink.h"
#include "../Common/Log.h"
#include "../Common/PipeProtocol.h"
#include "../Common/StringConvert.h"
#include "../Common/VersionStamp.h"
#include "../MacishTypeUI/Controls/FluentWindow.h"
#include "../MacishTypeUI/Controls/NavItem.h"
#include "../MacishTypeUI/Controls/NavigationPane.h"
#include "../MacishTypeUI/Controls/NavigationView.h"
#include "../MacishTypeUI/Controls/TextBox.h"
#include "../MacishTypeUI/Core/Application.h"
#include "../MacishTypeUI/Platform/ResourceBitmap.h"
#include "Harness.h"
#include "HostConnection.h"
#include "SettingsMonitor.h"
#include "Resource.h"

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_WindowClass[] = L"MacishTypeSettings";
constexpr wchar_t c_InstanceMutex[] = L"Local\\MacishTypeSettings";
// In epx.
constexpr SIZE c_WindowSize{1100, 760};
constexpr UINT_PTR c_DemoTimer = 2;
constexpr ULONG_PTR c_CopyDataShowPage = 1;
// The settings tree changed; and a page to build again.
constexpr UINT c_SettingsChanged = WM_APP + 0x10;
constexpr UINT c_Refresh = WM_APP + 0x11;
// The host answered, or no host did; and the host that answered exited.
constexpr UINT c_HostAnswered = WM_APP + 0x12;
constexpr UINT c_HostGone = WM_APP + 0x13;
// While no host answers, how often to look for one.
constexpr UINT_PTR c_HostRetryTimer = 3;
constexpr UINT c_HostRetryMs = 2000;

FILETIME g_creation{};

double MillisecondsSinceCreation() {
    FILETIME now;
    GetSystemTimePreciseAsFileTime(&now);
    ULARGE_INTEGER start{.LowPart = g_creation.dwLowDateTime,
                         .HighPart = g_creation.dwHighDateTime};
    ULARGE_INTEGER end{.LowPart = now.dwLowDateTime,
                       .HighPart = now.dwHighDateTime};
    return static_cast<double>(end.QuadPart - start.QuadPart) / 10000.0;
}

void ParseOptions() {
    constexpr std::wstring_view c_Page = L"--page=";
    int count = 0;
    LPWSTR *arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; i < count; i++) {
        std::wstring_view argument = arguments[i];
        if (argument.starts_with(c_Page)) {
            TheApp().options.page = argument.substr(c_Page.size());
        }
    }
    LocalFree(arguments);
}

const std::wstring &AppTitle() {
    static const std::wstring title = LoadResourceString(IDS_TITLE);
    return title;
}

// The look, in the app mode --theme names if it names one.
void RefreshLook() {
    const std::wstring &forced = TheHarness().theme;
    Look::Refresh(forced.empty() ? std::nullopt
                                 : std::optional<bool>(forced == L"dark"));
}

// Closes what floats over the page and commits typed text, which would go
// with the page's text box.
void LeavePage(Window &window) {
    window.ClosePopup();
    window.CancelTooltip();
    if (auto *box = dynamic_cast<TextBox *>(window.FocusedWidget())) {
        box->Commit();
    }
}

// The pane and the page built again from the model, the page keeping its
// scroll and, where it still has one, the focused control.
void Rebuild() {
    Window &window = *TheApp().window;
    LeavePage(window);
    const Widget *focused = window.FocusedWidget();
    bool onPage = focused != nullptr && IsWithin(focused, TheApp().Page());
    std::wstring name = onPage ? focused->name : std::wstring();
    CONTROLTYPEID type = onPage ? focused->ControlType() : 0;
    bool keyboard = window.FocusVisible();
    RebuildPane();
    RefreshPage();
    if (!name.empty()) {
        if (Widget *again = FindFirst<Widget>(
                TheApp().Page(), [&](Widget *widget) {
                    return widget->name == name &&
                           widget->ControlType() == type;
                })) {
            window.SetFocusWidget(again, keyboard);
        }
    }
}

// The page `requested` from outside, as the app spells it; one it cannot
// show, such as an engine it could not read, gives way to the general page.
std::wstring PageIdOf(const std::wstring &requested) {
    if (const Engine *engine = FindEngine(Engines(), requested)) {
        return engine->id;
    }
    return SameIgnoringCase(requested, L"about") ? L"about" : L"general";
}

// Shows the engines read again; a page whose engine is gone gives way to
// the general page.
void ShowRereadEngines() {
    App &app = TheApp();
    std::wstring page = PageIdOf(app.pageId);
    bool gone = page == L"general" && page != app.pageId;
    // A case-only rename keeps the page, under the new spelling.
    app.pageId = std::move(page);
    if (gone) {
        RebuildPane();
        ShowPage(app.pageId);
        return;
    }
    Rebuild();
}

// Gives the engines what a host's reply says, nothing when no host
// answered.
ShownChange ApplyHostReply(const std::optional<std::string> &reply) {
    std::optional<HostStates> states =
        reply ? ParseHostStates(*reply) : std::nullopt;
    return ApplyHostStates(states.value_or(HostStates()));
}

class SettingsWindow : public FluentWindow {
public:
    SettingsMonitor monitor;
    HostConnection host;

protected:
    bool OnMessage(UINT message, WPARAM wParam, LPARAM lParam,
                   LRESULT &result) override {
        if (message == c_SettingsChanged) {
            monitor.Rearm();
            if (ReloadSettings()) {
                Rebuild();
            }
            result = 0;
            return true;
        }
        if (message == EngineStatesMessage() || message == c_HostGone) {
            host.Query();
            result = 0;
            return true;
        }
        if (message == c_HostAnswered) {
            HostConnection::Reply reply = host.TakeReply();
            if (!reply.json) {
                SetTimer(Hwnd(), c_HostRetryTimer, c_HostRetryMs, nullptr);
            }
            // Engines added or removed by hand show whatever the host
            // said; the page commits what it holds before its engine is
            // read again.
            bool reread = EngineFoldersChanged();
            if (reread) {
                LeavePage(*TheApp().window);
                RereadEngines(reply.reached);
            }
            // A host that did not answer this time keeps what it said.
            ShownChange change;
            if (reply.json || !reply.reached) {
                change = ApplyHostReply(reply.json);
            }
            if (reread) {
                ShowRereadEngines();
            } else if (std::ranges::find(change.pages, TheApp().pageId) !=
                       change.pages.end()) {
                Rebuild();
            } else if (change.pane) {
                RebuildPane();
            }
            result = 0;
            return true;
        }
        if (message == WM_TIMER && wParam == c_HostRetryTimer) {
            KillTimer(Hwnd(), c_HostRetryTimer);
            host.Query();
            result = 0;
            return true;
        }
        if (message == c_Refresh) {
            ReloadSettings();
            Rebuild();
            result = 0;
            return true;
        }
        if (message == WM_TIMER && wParam == c_DemoTimer) {
            KillTimer(Hwnd(), c_DemoTimer);
            RunDemo();
            result = 0;
            return true;
        }
        if (message == WM_COPYDATA) {
            const auto *data = reinterpret_cast<const COPYDATASTRUCT *>(lParam);
            if (data->dwData != c_CopyDataShowPage) {
                result = FALSE;
                return true;
            }
            ShowPage(PageIdOf(
                std::wstring(static_cast<const wchar_t *>(data->lpData),
                             data->cbData / sizeof(wchar_t))));
            if (IsIconic(Hwnd())) {
                ShowWindow(Hwnd(), SW_RESTORE);
            }
            SetForegroundWindow(Hwnd());
            result = TRUE;
            return true;
        }
        return false;
    }
    DWM_SYSTEMBACKDROP_TYPE Backdrop() const override {
        return TheHarness().noMica ? DWMSBT_NONE : DWMSBT_MAINWINDOW;
    }
    void OnThemeChanged() override { RefreshLook(); }
    void OnFramePainted() override {
        NoteFramePainted(MillisecondsSinceCreation());
    }
    void OnDestroyed() override { PostQuitMessage(0); }
};

bool ForwardToRunningInstance() {
    for (int attempt = 0; attempt < 50; attempt++) {
        HWND existing = FindWindowW(c_WindowClass, nullptr);
        if (existing == nullptr) {
            Sleep(100);
            continue;
        }
        DWORD processId = 0;
        GetWindowThreadProcessId(existing, &processId);
        AllowSetForegroundWindow(processId);
        const std::wstring &page = TheApp().options.page;
        COPYDATASTRUCT data{c_CopyDataShowPage,
                            static_cast<DWORD>(page.size() * sizeof(wchar_t)),
                            const_cast<wchar_t *>(page.data())};
        SendMessageW(existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data));
        return true;
    }
    return false;
}

// Both sizes are set: without them the taskbar falls back to the
// executable's resource through LoadIcon, which only ever yields the small
// icon and centers it in the larger button instead of scaling.
HICON LoadAppIcon(HINSTANCE instance, int widthMetric, int heightMetric) {
    return static_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON,
        GetSystemMetrics(widthMetric), GetSystemMetrics(heightMetric), 0));
}

} // namespace

App &TheApp() {
    static App app;
    return app;
}

NavigationView *App::Navigation() const {
    return window != nullptr ? static_cast<NavigationView *>(window->Root())
                             : nullptr;
}

NavigationPane *App::Pane() const {
    return Navigation() != nullptr
               ? static_cast<NavigationPane *>(Navigation()->Pane())
               : nullptr;
}

Widget *App::Page() const {
    return Navigation() != nullptr ? Navigation()->Scroller().Content()
                                   : nullptr;
}

void ScrollToEnd() {
    ScrollViewer &scroller = TheApp().Navigation()->Scroller();
    scroller.SetScroll(scroller.MaxScroll(), false);
}

ID2D1Bitmap *AppIcon() {
    static ComPtr<ID2D1Bitmap> icon;
    static ComPtr<ID2D1Device> madeOn;
    D2DDevices &devices = UIDevices();
    if (devices.device != madeOn) {
        icon = LoadIconResource(devices.context.Get(), IDI_APPICON, 256);
        madeOn = devices.device;
    }
    return icon.Get();
}

void ShowPage(const std::wstring &pageId) {
    App &app = TheApp();
    Window &window = *app.window;
    LeavePage(window);
    // NavigationView's minimal pane closes on a selection.
    app.Navigation()->ClosePane();
    app.Pane()->Select(pageId);
    app.pageId = pageId;
    PageContent page = BuildPage(pageId);
    app.Navigation()->SetPage(std::move(page.root), std::move(page.title),
                              std::move(page.titleLanguage), false);
    window.Relayout();
    window.StartAnimation();
    RaiseStructureChanged(&window);
}

void RebuildPane() {
    App &app = TheApp();
    Window &window = *app.window;
    std::wstring focusedPage;
    if (auto *item = dynamic_cast<NavItem *>(window.FocusedWidget())) {
        focusedPage = item->pageId;
    }
    bool keyboard = window.FocusVisible();
    app.Navigation()->SetPane(BuildPane());
    if (!focusedPage.empty()) {
        auto showing = [&app](const std::wstring &pageId) {
            return FindFirst<NavItem>(app.Pane(), [&](NavItem *item) {
                return item->pageId == pageId;
            });
        };
        // An item gone with its engine hands the focus to the page's.
        NavItem *item = showing(focusedPage);
        window.SetFocusWidget(item != nullptr ? item : showing(app.pageId),
                              keyboard);
    }
    window.Relayout();
    RaiseStructureChanged(&window);
}

void SettingsWritten(bool written) {
    if (written) {
        ReloadSettings();
    } else {
        PostMessageW(TheApp().window->Hwnd(), c_Refresh, 0, 0);
    }
}

void RefreshPage() {
    App &app = TheApp();
    Window &window = *app.window;
    LeavePage(window);
    PageContent page = BuildPage(app.pageId);
    app.Navigation()->SetPage(std::move(page.root), std::move(page.title),
                              std::move(page.titleLanguage), true);
    window.Relayout();
    RaiseStructureChanged(&window);
}

} // namespace MacishType::Windows

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    using namespace MacishType::Windows;
    FILETIME exited, kernel, user;
    GetProcessTimes(GetCurrentProcess(), &g_creation, &exited, &kernel, &user);
    InstallEtwLogSink();
    RouteCrtReportsToLog();
    MACISHTYPE_INFO() << "MacishTypeSettings " << VersionFull() << " starting";
    App &app = TheApp();
    ParseOptions();
    ReadHarness();

    HANDLE mutex = TheHarness().multi
                       ? nullptr
                       : CreateMutexW(nullptr, FALSE, c_InstanceMutex);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        ForwardToRunningInstance();
        return 0;
    }

    Application application;
    if (!application.Start()) {
        MessageBoxW(nullptr, L"device setup failed", AppTitle().c_str(),
                    MB_ICONERROR);
        return 1;
    }
    RefreshLook();

    SettingsWindow window;
    app.window = &window;
    if (!window.Create(c_WindowClass, AppTitle().c_str(),
                       LoadAppIcon(instance, SM_CXICON, SM_CYICON),
                       LoadAppIcon(instance, SM_CXSMICON, SM_CYSMICON))) {
        MessageBoxW(nullptr, L"window setup failed", AppTitle().c_str(),
                    MB_ICONERROR);
        return 1;
    }
    window.SetSize(TheHarness().size.value_or(c_WindowSize));
    // Watched before the first read, so a change in between still counts.
    if (!window.monitor.Start(window.Hwnd(), c_SettingsChanged)) {
        MACISHTYPE_NOTICE() << "settings changes made elsewhere show after a "
                               "restart";
    }
    LoadEngines();
    if (!TheHarness().hostStates.empty()) {
        ApplyHostReply(MacishType::readFileBytes(TheHarness().hostStates));
    } else if (window.host.Start(window.Hwnd(), c_HostAnswered, c_HostGone)) {
        window.host.Query();
    }

    app.pageId = PageIdOf(app.options.page);
    auto root = std::make_unique<NavigationView>(BuildPane());
    PageContent page = BuildPage(app.pageId);
    root->SetPage(std::move(page.root), std::move(page.title),
                  std::move(page.titleLanguage), false);
    window.SetRoot(std::move(root));
    if (TheHarness().topmost) {
        SetWindowPos(window.Hwnd(), HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        window.Show(SW_SHOWNOACTIVATE);
    } else {
        window.Show(showCommand);
    }
    if (!TheHarness().demo.empty()) {
        SetTimer(window.Hwnd(), c_DemoTimer, 400, nullptr);
    }

    int result = application.Run();
    app.window = nullptr;
    if (mutex) {
        CloseHandle(mutex);
    }
    return result;
}
