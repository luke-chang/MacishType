#include "App.h"

#include <shellapi.h>

#include <cstdio>

#include "../Common/CrtReports.h"
#include "../Common/EtwLogSink.h"
#include "../Common/Log.h"
#include "../Common/VersionStamp.h"
#include "../MacishTypeUI/Controls/NavItem.h"
#include "../MacishTypeUI/Controls/NavigationPane.h"
#include "../MacishTypeUI/Controls/NavigationView.h"
#include "../MacishTypeUI/Controls/PaneToggle.h"
#include "../MacishTypeUI/Controls/ToolTip.h"
#include "../MacishTypeUI/Core/Application.h"
#include "../MacishTypeUI/Look/Metrics.h"
#include "../MacishTypeUI/Look/NavigationLook.h"
#include "../MacishTypeUI/Platform/ResourceBitmap.h"
#include "Harness.h"
#include "Resource.h"

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_WindowClass[] = L"MacishTypeSettings";
constexpr wchar_t c_InstanceMutex[] = L"Local\\MacishTypeSettings";
// In epx.
constexpr SIZE c_WindowSize{1100, 760};
constexpr UINT_PTR c_DemoTimer = 2;
constexpr ULONG_PTR c_CopyDataShowPage = 1;
// How far the title bar's pane button pushes the title.
constexpr float c_ToggleTitleShift = 32;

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

const std::wstring &Title() {
    static const std::wstring title = LoadResourceString(IDS_TITLE);
    return title;
}

// The look, in the app mode --theme names if it names one.
void RefreshLook() {
    const std::wstring &forced = TheHarness().theme;
    Look::Refresh(forced.empty() ? std::nullopt
                                 : std::optional<bool>(forced == L"dark"));
}

class SettingsWindow : public Window {
public:
    SettingsWindow() {
        titleBarHeight = Look::c_TitleBarHeight;
        captionButtonWidth = Look::c_CaptionButtonWidth;
    }

    // Drawn by the NavigationView over an overlaid pane that reaches the
    // top.
    void DrawTitleBar(Canvas &canvas) const {
        bool narrow = TheApp().Navigation()->Narrow();
        Look::TitleBarVisual visual;
        visual.title = Title();
        visual.titleLeft = narrow ? 14 + c_ToggleTitleShift : 14;
        visual.titleRight = visual.titleLeft - 14 + Look::c_PaneWidth;
        visual.active = Active();
        visual.zoomed = IsZoomed(Hwnd()) != FALSE;
        visual.width = ClientWidth();
        visual.captionHot = CaptionHot();
        visual.captionHeld = CaptionHeld();
        Look::DrawTitleBar(canvas, visual);
    }

protected:
    bool OnMessage(UINT message, WPARAM wParam, LPARAM lParam,
                   LRESULT &result) override {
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
            ShowPage(std::wstring(static_cast<const wchar_t *>(data->lpData),
                                  data->cbData / sizeof(wchar_t)));
            if (IsIconic(Hwnd())) {
                ShowWindow(Hwnd(), SW_RESTORE);
            }
            SetForegroundWindow(Hwnd());
            result = TRUE;
            return true;
        }
        return false;
    }
    void DrawBackground(Canvas &canvas) override {
        Look::DrawWindowBackground(
            canvas, D2D1::RectF(0, 0, ClientWidth(), ClientHeight()),
            !TheHarness().noMica);
    }
    bool DarkFrame() const override { return Look::Dark(); }
    DWM_SYSTEMBACKDROP_TYPE Backdrop() const override {
        return TheHarness().noMica ? DWMSBT_NONE : DWMSBT_MAINWINDOW;
    }
    bool DrawsCaptionButtons() const override {
        return Look::DrawsCaptionButtons();
    }
    void OnThemeChanged() override { RefreshLook(); }
    void OnFramePainted() override {
        NoteFramePainted(MillisecondsSinceCreation());
    }
    void OnDestroyed() override { PostQuitMessage(0); }
    void ShowTooltip(Widget *target) override {
        ToolTip::Shared().Show(target);
    }
    void HideTooltip() override { ToolTip::Shared().Hide(); }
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
    window.ClosePopup();
    window.CancelTooltip();
    // NavigationView's minimal pane closes on a selection.
    app.Navigation()->ClosePane();
    Widget *focused = window.FocusedWidget();
    bool focusInPage = focused != nullptr && IsWithin(focused, app.Page());
    app.Pane()->Select(pageId);
    app.pageId = pageId;
    PageContent page = BuildPage(pageId);
    app.Navigation()->SetPage(std::move(page.root), std::move(page.title),
                              std::move(page.titleLanguage), false);
    if (focusInPage) {
        SetFocus(window.Hwnd());
    }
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
        window.SetFocusWidget(FindFirst<NavItem>(app.Pane(),
                                                 [&](NavItem *item) {
                                                     return item->pageId ==
                                                            focusedPage;
                                                 }),
                              keyboard);
    }
    window.Relayout();
    RaiseStructureChanged(&window);
}

void RefreshPage() {
    App &app = TheApp();
    Window &window = *app.window;
    PageContent page = BuildPage(app.pageId);
    app.Navigation()->SetPage(std::move(page.root), std::move(page.title),
                              std::move(page.titleLanguage), true);
    if (window.FocusedWidget() == nullptr && GetFocus() != window.Hwnd()) {
        SetFocus(window.Hwnd());
    }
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
        MessageBoxW(nullptr, L"device setup failed", Title().c_str(),
                    MB_ICONERROR);
        return 1;
    }
    RefreshLook();

    SettingsWindow window;
    app.window = &window;
    if (!window.Create(c_WindowClass, Title().c_str(),
                       LoadAppIcon(instance, SM_CXICON, SM_CYICON),
                       LoadAppIcon(instance, SM_CXSMICON, SM_CYSMICON))) {
        MessageBoxW(nullptr, L"window setup failed", Title().c_str(),
                    MB_ICONERROR);
        return 1;
    }
    window.SetSize(TheHarness().size.value_or(c_WindowSize));

    app.pageId = app.options.page;
    std::wstring toggleName = LoadResourceString(IDS_TOGGLE_NAVIGATION);
    auto toggle = std::make_unique<PaneToggle>(
        L'\xE700', toggleName, [] { TheApp().Navigation()->TogglePane(); },
        toggleName);
    auto root =
        std::make_unique<NavigationView>(std::move(toggle), BuildPane());
    root->drawTitleBar = [&window](Canvas &canvas) {
        window.DrawTitleBar(canvas);
    };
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
