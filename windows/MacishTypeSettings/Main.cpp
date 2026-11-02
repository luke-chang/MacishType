#include "Widgets.h"

#include <shellapi.h>

#include <cstdio>

#include "../Common/CrtReports.h"
#include "../Common/EtwLogSink.h"
#include "../Common/Log.h"
#include "../Common/VersionStamp.h"
#include "../MacishTypeUI/Core/Application.h"
#include "../MacishTypeUI/Platform/ResourceBitmap.h"
#include "Harness.h"
#include "NavigationView.h"
#include "Resource.h"
#include "ToolTip.h"

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_WindowClass[] = L"MacishTypeSettings";
constexpr wchar_t c_InstanceMutex[] = L"Local\\MacishTypeSettings";
constexpr wchar_t c_Title[] = L"MacishType 設定";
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

class SettingsWindow : public Window {
public:
    // Drawn by the NavigationView over an overlaid pane that reaches the
    // top.
    void DrawTitleBar(Canvas &canvas) const {
        bool narrow = TheApp().Navigation()->Narrow();
        float titleLeft = narrow ? 14 + c_ToggleTitleShift : 14;
        // High contrast's palette makes the two one color: the title does
        // not dim there, as on Settings.
        D2D1_COLOR_F titleColor =
            Active() ? Colors().textPrimary : Colors().textSecondary;
        // Centers the ideographs on the caption button glyphs.
        canvas.Text(c_Title, Font().caption.Get(),
                    D2D1::RectF(titleLeft, 6.5f,
                                titleLeft - 14 + NavigationView::c_PaneWidth,
                                22.5f),
                    titleColor);
        if (!HighContrast()) {
            return;
        }
        DrawCaptionButtons(canvas);
        // The frame's top edge, which the window leaves to its client and
        // DWM draws over it only outside high contrast. DWM still blacks out
        // the topmost epx, so the edge sits under it, as on Settings.
        if (!IsZoomed(Hwnd())) {
            const SystemColors &s = Colors().system;
            canvas.Fill(D2D1::RectF(0, 1, ClientWidth(), 2),
                        Active() ? s.activeCaption : s.inactiveCaption);
        }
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
        D2D1_RECT_F client = D2D1::RectF(0, 0, ClientWidth(), ClientHeight());
        if (HighContrast()) {
            canvas.Fill(client, Colors().system.window);
        } else if (TheHarness().noMica) {
            canvas.Fill(client, TheTheme().dark ? D2D1::ColorF(0x202020)
                                                : D2D1::ColorF(0xF3F3F3));
        }
    }
    bool DarkFrame() const override { return TheTheme().dark; }
    DWM_SYSTEMBACKDROP_TYPE Backdrop() const override {
        return TheHarness().noMica ? DWMSBT_NONE : DWMSBT_MAINWINDOW;
    }
    bool DrawsCaptionButtons() const override { return HighContrast(); }
    void OnDpiChanged() override { CreateFonts(Dpi()); }
    void OnThemeChanged() override { LoadTheme(); }
    void OnFramePainted() override {
        NoteFramePainted(MillisecondsSinceCreation());
    }
    void OnDestroyed() override { PostQuitMessage(0); }
    void ShowTooltip(Widget *target) override {
        ToolTip::Shared().Show(target);
    }
    void HideTooltip() override { ToolTip::Shared().Hide(); }

private:
    // The caption buttons as the high contrast theme draws them on the
    // Settings window: lit with the selection colors while hovered or held,
    // and not dimmed while the window is inactive.
    void DrawCaptionButtons(Canvas &canvas) const {
        const SystemColors &s = Colors().system;
        struct Spot {
            LRESULT code;
            wchar_t glyph;
        };
        // The caption glyphs' Contrast variants, drawn heavier.
        const Spot spots[] = {
            {HTMINBUTTON, L'\xEF2D'},
            {HTMAXBUTTON, IsZoomed(Hwnd()) ? L'\xEF2F' : L'\xEF2E'},
            {HTCLOSE, L'\xEF2C'}};
        float left = ClientWidth() - 3 * captionButtonWidth;
        for (const Spot &spot : spots) {
            D2D1_RECT_F button =
                D2D1::RectF(left, 0, left + captionButtonWidth, titleBarHeight);
            bool lit = CaptionHot() == spot.code || CaptionHeld() == spot.code;
            if (lit) {
                canvas.Fill(button, s.highlight);
            }
            canvas.Glyph(spot.glyph, Font().glyph10.Get(), button,
                         lit ? s.highlightText : s.buttonText);
            left += captionButtonWidth;
        }
    }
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

Widget *App::Pane() const {
    return Navigation() != nullptr ? Navigation()->Pane() : nullptr;
}

Widget *App::Page() const {
    return Navigation() != nullptr ? Navigation()->Scroller().Content()
                                   : nullptr;
}

float App::OverlayRight() const {
    return Navigation() != nullptr ? Navigation()->OverlayRight() : 0;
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
    MoveIndicator(app.pageId, pageId);
    app.pageId = pageId;
    std::wstring title;
    std::unique_ptr<Widget> page = BuildPage(pageId, title);
    app.Navigation()->SetPage(std::move(page), std::move(title), false);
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
    std::wstring title;
    std::unique_ptr<Widget> page = BuildPage(app.pageId, title);
    app.Navigation()->SetPage(std::move(page), std::move(title), true);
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
        MessageBoxW(nullptr, L"device setup failed", c_Title, MB_ICONERROR);
        return 1;
    }
    LoadTheme();

    SettingsWindow window;
    app.window = &window;
    if (!window.Create(c_WindowClass, c_Title,
                       LoadAppIcon(instance, SM_CXICON, SM_CYICON),
                       LoadAppIcon(instance, SM_CXSMICON, SM_CYSMICON))) {
        MessageBoxW(nullptr, L"window setup failed", c_Title, MB_ICONERROR);
        return 1;
    }
    CreateFonts(window.Dpi());
    window.SetSize(TheHarness().size.value_or(c_WindowSize));

    app.pageId = app.options.page;
    auto toggle = std::make_unique<PaneToggle>(
        L'\xE700', L"切換導覽", [] { TheApp().Navigation()->TogglePane(); },
        L"切換導覽");
    auto root =
        std::make_unique<NavigationView>(std::move(toggle), BuildPane());
    root->drawTitleBar = [&window](Canvas &canvas) {
        window.DrawTitleBar(canvas);
    };
    std::wstring title;
    std::unique_ptr<Widget> page = BuildPage(app.pageId, title);
    root->SetPage(std::move(page), std::move(title), false);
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
