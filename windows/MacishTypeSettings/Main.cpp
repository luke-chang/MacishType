#include "Widgets.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>

#include "../Common/CrtReports.h"
#include "../Common/EtwLogSink.h"
#include "../Common/Log.h"
#include "../Common/VersionStamp.h"
#include "../MacishTypeUI/Platform/ResourceBitmap.h"
#include "../MacishTypeUI/Platform/SystemTheme.h"
#include "../MacishTypeUI/Platform/ThreadGraphics.h"
#include "Harness.h"
#include "NavigationView.h"
#include "Resource.h"

#pragma comment(lib, "dwmapi")
#pragma comment(lib, "uxtheme")

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_WindowClass[] = L"MacishTypeSettings";
constexpr wchar_t c_InstanceMutex[] = L"Local\\MacishTypeSettings";
constexpr wchar_t c_Title[] = L"MacishType 設定";
// In epx.
constexpr SIZE c_WindowSize{1100, 760};
constexpr UINT c_RenderMessage = WM_APP + 1;
constexpr UINT_PTR c_AnimationTimer = 1;
constexpr UINT_PTR c_DemoTimer = 2;
constexpr UINT_PTR c_TooltipTimer = 3;
// How long the pointer rests before WinUI shows a tooltip, as measured.
constexpr UINT c_TooltipDelay = 800;
constexpr ULONG_PTR c_CopyDataShowPage = 1;
// How far the title bar's pane button pushes the title.
constexpr float c_ToggleTitleShift = 32;

Surface g_surface;
bool g_layoutDirty = true;
bool g_renderQueued = false;
bool g_animating = false;
double g_lastTick = 0;
FILETIME g_creation{};
// The widget whose tooltip is pending or shown.
int g_tooltipTarget = 0;
// Whether the pane opened from the keyboard; the focus goes back to the pane
// button as it was then.
bool g_paneKeyboard = false;
// High contrast leaves the caption buttons to the window: these are the
// ones hovered and held, by hit-test code.
LRESULT g_captionHot = 0;
LRESULT g_captionHeld = 0;
constexpr float c_CaptionButtonWidth = 46;

// Where the pane button lost its hover to the pane it opened; moves that
// stay there, as the one Windows sends after a release, leave it off.
std::optional<LPARAM> g_unhoveredAt;

void CancelTooltip() {
    if (TheApp().window) {
        KillTimer(TheApp().window, c_TooltipTimer);
    }
    g_tooltipTarget = 0;
    HideTooltip();
}

double MillisecondsSinceCreation() {
    FILETIME now;
    GetSystemTimePreciseAsFileTime(&now);
    ULARGE_INTEGER start{.LowPart = g_creation.dwLowDateTime,
                         .HighPart = g_creation.dwHighDateTime};
    ULARGE_INTEGER end{.LowPart = now.dwLowDateTime,
                       .HighPart = now.dwHighDateTime};
    return static_cast<double>(end.QuadPart - start.QuadPart) / 10000.0;
}

bool InPane(const Widget *widget) { return IsWithin(widget, TheApp().Pane()); }

NavigationView &Navigation() { return *TheApp().root; }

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

int ResizeBorder(HWND window) {
    UINT dpi = GetDpiForWindow(window);
    return GetSystemMetricsForDpi(SM_CYFRAME, dpi) +
           GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// Like SplitView, takes the focus into the pane, onto the selected item.
void OpenPane(bool keyboard) {
    if (!Navigation().Narrow()) {
        return;
    }
    ClosePopup();
    CancelTooltip();
    Navigation().SlidePane(true);
    g_paneKeyboard = keyboard;
    SetFocusWidget(
        FindFirst<NavItem>(TheApp().Pane(),
                           [](NavItem *item) { return item->IsSelected(); }),
        keyboard);
}

// Hands the focus back to the pane button when it was in the pane.
void ClosePane() {
    App &app = TheApp();
    if (!Navigation().PaneOpen()) {
        return;
    }
    Navigation().SlidePane(false);
    if (app.hovered && InPane(app.hovered)) {
        app.hovered = nullptr;
    }
    if (app.focused && InPane(app.focused)) {
        SetFocusWidget(Navigation().PaneToggle(), g_paneKeyboard);
    }
    Invalidate();
}

void DoLayout() {
    App &app = TheApp();
    if (app.root == nullptr) {
        return;
    }
    if (!Navigation().Arrange(app.ClientWidth(), app.ClientHeight())) {
        return;
    }
    // The focus leaves what the new layout hides.
    Widget *toggle = Navigation().PaneToggle();
    if (Navigation().Narrow() && app.focused && InPane(app.focused)) {
        SetFocusWidget(toggle, app.focusVisible);
    } else if (!Navigation().Narrow() && app.focused == toggle) {
        SetFocusWidget(nullptr, false);
    }
    RaiseStructureChanged();
}

// The caption button under a client point, in epx, as a hit-test code.
LRESULT CaptionButtonAt(D2D1_POINT_2F point) {
    App &app = TheApp();
    if (!HighContrast() || point.y < 0 || point.y >= c_TitleBarHeight) {
        return 0;
    }
    float fromRight = app.ClientWidth() - point.x;
    if (fromRight < 0 || fromRight >= 3 * c_CaptionButtonWidth) {
        return 0;
    }
    LRESULT const codes[] = {HTCLOSE, HTMAXBUTTON, HTMINBUTTON};
    return codes[static_cast<int>(fromRight / c_CaptionButtonWidth)];
}

// The caption buttons as the high contrast theme draws them on the Settings
// window: lit with the selection colors while hovered or held, and not
// dimmed while the window is inactive.
void DrawCaptionButtons(Canvas &canvas) {
    App &app = TheApp();
    const SystemColors &s = app.colors.system;
    struct Spot {
        LRESULT code;
        wchar_t glyph;
    };
    // The caption glyphs' Contrast variants, drawn heavier.
    const Spot spots[] = {
        {HTMINBUTTON, L'\xEF2D'},
        {HTMAXBUTTON, IsZoomed(app.window) ? L'\xEF2F' : L'\xEF2E'},
        {HTCLOSE, L'\xEF2C'}};
    float left = app.ClientWidth() - 3 * c_CaptionButtonWidth;
    for (const Spot &spot : spots) {
        D2D1_RECT_F button =
            D2D1::RectF(left, 0, left + c_CaptionButtonWidth, c_TitleBarHeight);
        bool lit = g_captionHot == spot.code || g_captionHeld == spot.code;
        if (lit) {
            canvas.Fill(button, s.highlight);
        }
        canvas.Glyph(spot.glyph, app.fonts.glyph10.Get(), button,
                     lit ? s.highlightText : s.buttonText);
        left += c_CaptionButtonWidth;
    }
}

void SetCaptionHot(LRESULT code) {
    if (code != g_captionHot) {
        g_captionHot = code;
        Invalidate();
    }
}

// Drawn by the NavigationView over an overlaid pane that reaches the top.
void DrawTitleBar(Canvas &canvas) {
    App &app = TheApp();
    bool contrast = HighContrast();
    bool narrow = Navigation().Narrow();
    float titleLeft = narrow ? 14 + c_ToggleTitleShift : 14;
    // High contrast's palette makes the two one color: the title does not dim
    // there, as on Settings.
    D2D1_COLOR_F titleColor =
        app.active ? app.colors.textPrimary : app.colors.textSecondary;
    // Centers the ideographs on the caption button glyphs.
    canvas.Text(c_Title, app.fonts.caption.Get(),
                D2D1::RectF(titleLeft, 6.5f,
                            titleLeft - 14 + NavigationView::c_PaneWidth,
                            22.5f),
                titleColor);
    if (contrast) {
        DrawCaptionButtons(canvas);
        // The frame's top edge, which the window leaves to its client and
        // DWM draws over it only outside high contrast. DWM still blacks out
        // the topmost epx, so the edge sits under it, as on Settings.
        if (!IsZoomed(app.window)) {
            const SystemColors &s = app.colors.system;
            canvas.Fill(D2D1::RectF(0, 1, app.ClientWidth(), 2),
                        app.active ? s.activeCaption : s.inactiveCaption);
        }
    }
}

void DrawFrame(Canvas &canvas) {
    App &app = TheApp();
    if (HighContrast()) {
        canvas.Fill(D2D1::RectF(0, 0, app.ClientWidth(), app.ClientHeight()),
                    app.colors.system.window);
    } else if (TheHarness().noMica) {
        canvas.Fill(D2D1::RectF(0, 0, app.ClientWidth(), app.ClientHeight()),
                    app.dark ? D2D1::ColorF(0x202020) : D2D1::ColorF(0xF3F3F3));
    }
    if (app.root != nullptr) {
        app.root->Draw(canvas);
    }
}

void RenderNow() {
    g_renderQueued = false;
    if (g_layoutDirty) {
        g_layoutDirty = false;
        DoLayout();
    }
    g_surface.Render(DrawFrame);
    NoteFramePainted(MillisecondsSinceCreation());
}

// A client point in the widget's own space.
D2D1_POINT_2F ToLocal(const Widget *widget, D2D1_POINT_2F point) {
    D2D1_POINT_2F origin = OriginOf(widget);
    return D2D1::Point2F(point.x - origin.x, point.y - origin.y);
}

bool OverToggle(D2D1_POINT_2F point) {
    return TheApp().root != nullptr && Navigation().OverToggle(point);
}

bool InScrollbar(D2D1_POINT_2F point) {
    return !Navigation().PaneOpen() &&
           Navigation().Scroller().InScrollbar(point);
}

// Leaves a group a single Tab stop: the widget of it focused, or else the
// one preferred, or else the first.
template <typename InGroup, typename Preferred>
void KeepOneStop(std::vector<Widget *> &order, const InGroup &inGroup,
                 const Preferred &preferred) {
    Widget *stop = nullptr;
    for (Widget *widget : order) {
        if (inGroup(widget) && (!stop || preferred(widget))) {
            stop = widget;
        }
    }
    if (Widget *focused = TheApp().focused; focused && inGroup(focused)) {
        stop = focused;
    }
    std::erase_if(order, [&](Widget *widget) {
        return inGroup(widget) && widget != stop;
    });
}

// NavigationView's menu items take a single Tab stop, the arrow keys moving
// within them, preferring the selected item. The footer item is a stop of
// its own.
void KeepOneMenuStop(std::vector<Widget *> &order) {
    App &app = TheApp();
    Widget *footer =
        app.Pane() ? static_cast<Pane *>(app.Pane())->footer : nullptr;
    KeepOneStop(
        order,
        [&](Widget *widget) {
            return widget != footer &&
                   dynamic_cast<NavItem *>(widget) != nullptr;
        },
        [](Widget *widget) {
            return static_cast<NavItem *>(widget)->IsSelected();
        });
}

// The engine list takes a single Tab stop too, as a ListView does,
// preferring the row button focused last.
void KeepOneListStop(std::vector<Widget *> &order) {
    static std::wstring lastEngine;
    App &app = TheApp();
    auto rowOf = [](Widget *widget) {
        return widget->parent ? dynamic_cast<OrderRow *>(widget->parent)
                              : nullptr;
    };
    if (app.focused && rowOf(app.focused)) {
        lastEngine = rowOf(app.focused)->engineId;
    }
    KeepOneStop(order, rowOf, [&](Widget *widget) {
        return rowOf(widget)->engineId == lastEngine;
    });
}

// An open overlay keeps the focus within the pane, as SplitView does.
void MoveFocus(int direction) {
    App &app = TheApp();
    std::vector<Widget *> order;
    CollectFocusable(Navigation().PaneOpen() ? app.Pane() : app.root.get(),
                     order);
    KeepOneMenuStop(order);
    KeepOneListStop(order);
    if (order.empty()) {
        return;
    }
    auto at = std::find(order.begin(), order.end(), app.focused);
    int index = at == order.end() ? (direction > 0 ? -1 : 0)
                                  : static_cast<int>(at - order.begin());
    int count = static_cast<int>(order.size());
    SetFocusWidget(
        order[static_cast<size_t>((index + direction + count) % count)], true);
}

bool HandleKey(const MSG &message) {
    App &app = TheApp();
    UINT key = static_cast<UINT>(message.wParam);
    CancelTooltip();
    if (PopupOpen() && PopupKey(key)) {
        return true;
    }
    if (key == VK_ESCAPE && Navigation().PaneOpen()) {
        ClosePane();
        return true;
    }
    if (key == VK_TAB) {
        MoveFocus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
        return true;
    }
    if (TextBox *box = TextBoxOf(message.hwnd)) {
        return box->OnEditKey(key);
    }
    if (message.hwnd != app.window) {
        return false;
    }
    if (Widget *focused = app.focused) {
        if (focused->OnKey(key)) {
            app.focusVisible = true;
            Invalidate();
            return true;
        }
        if (key == VK_RETURN || key == VK_SPACE) {
            app.focusVisible = true;
            focused->Activate();
            Invalidate();
            return true;
        }
    }
    if (Navigation().PaneOpen()) {
        return false;
    }
    return Navigation().Scroller().OnPageKey(key);
}

void ApplyFrame(HWND window) {
    App &app = TheApp();
    BOOL dark = app.dark;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                          sizeof(dark));
    DWM_SYSTEMBACKDROP_TYPE backdrop =
        TheHarness().noMica ? DWMSBT_NONE : DWMSBT_MAINWINDOW;
    DwmSetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop,
                          sizeof(backdrop));
    MARGINS margins{-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(window, &margins);
    WTA_OPTIONS caption{WTNCA_NODRAWICON, WTNCA_NODRAWICON};
    SetWindowThemeAttribute(window, WTA_NONCLIENT, &caption, sizeof(caption));
}

std::vector<TextBox *> TextBoxes() {
    App &app = TheApp();
    return app.Page() ? FindAll<TextBox>(app.Page()) : std::vector<TextBox *>{};
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam,
                            LPARAM lParam) {
    App &app = TheApp();
    LRESULT handled = 0;
    if (!HighContrast() &&
        DwmDefWindowProc(window, message, wParam, lParam, &handled)) {
        return handled;
    }
    switch (message) {
    case WM_NCCALCSIZE:
        if (wParam) {
            auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(lParam);
            LONG top = params->rgrc[0].top;
            DefWindowProcW(window, message, wParam, lParam);
            params->rgrc[0].top = top;
            // A maximized window hangs its frame off the monitor edge.
            if (IsZoomed(window)) {
                params->rgrc[0].top += ResizeBorder(window);
            }
            return 0;
        }
        break;
    case WM_NCHITTEST: {
        LRESULT hit = DefWindowProcW(window, message, wParam, lParam);
        if (hit != HTCLIENT) {
            return hit;
        }
        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(window, &point);
        if (!IsZoomed(window) && point.y < ResizeBorder(window)) {
            return HTTOP;
        }
        // Reported as caption buttons, so the maximize one still offers the
        // snap layouts.
        if (LRESULT button = CaptionButtonAt(ToEpx(point))) {
            return button;
        }
        if (point.y < c_TitleBarHeight * app.Scale()) {
            return OverToggle(ToEpx(point)) ? HTCLIENT : HTCAPTION;
        }
        return HTCLIENT;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        BeginPaint(window, &paint);
        EndPaint(window, &paint);
        RenderNow();
        return 0;
    }
    case c_RenderMessage:
        if (g_renderQueued) {
            RenderNow();
        }
        return 0;
    case WM_SIZE:
        ClosePopup();
        g_layoutDirty = true;
        RenderNow();
        return 0;
    case WM_GETMINMAXINFO: {
        auto *info = reinterpret_cast<MINMAXINFO *>(lParam);
        info->ptMinTrackSize = {static_cast<LONG>(640 * app.Scale()),
                                static_cast<LONG>(420 * app.Scale())};
        return 0;
    }
    case WM_DPICHANGED: {
        app.dpi = HIWORD(wParam);
        CreateFonts();
        for (TextBox *box : TextBoxes()) {
            box->ApplyFont();
        }
        const auto *suggested = reinterpret_cast<RECT const *>(lParam);
        SetWindowPos(window, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        Relayout();
        return 0;
    }
    case WM_ACTIVATE:
        app.active = LOWORD(wParam) != WA_INACTIVE;
        if (!app.active) {
            ClosePopup();
            CancelTooltip();
        } else if (app.focused && app.focused->FocusWindow()) {
            SetFocus(app.focused->FocusWindow());
        }
        Invalidate();
        break;
    case WM_SYSCOMMAND:
        // Alt or F10 alone would enter menu mode, which has no menu bar to
        // show and holds the mouse until the next click; Alt+Space still
        // opens the system menu.
        if ((wParam & 0xFFF0) == SC_KEYMENU && lParam == 0) {
            return 0;
        }
        break;
    case WM_MOVE:
        ClosePopup();
        PlaceSpin();
        break;
    case WM_MOUSEMOVE: {
        D2D1_POINT_2F point = ToEpx(lParam);
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
        TrackMouseEvent(&track);
        SetCaptionHot(0);
        ScrollViewer &scroller = Navigation().Scroller();
        if (scroller.DraggingScrollbar()) {
            scroller.DragScrollbar(point.y);
            return 0;
        }
        if (app.pressed && app.pressed->Draggable()) {
            app.pressed->OnDrag(ToLocal(app.pressed, point));
        }
        Widget *hit = WidgetAt(point);
        if (g_unhoveredAt && *g_unhoveredAt == lParam &&
            hit == Navigation().PaneToggle()) {
            hit = nullptr;
        } else {
            g_unhoveredAt.reset();
        }
        if (hit) {
            hit->OnHover(ToLocal(hit, point));
        }
        bool inScrollbar = InScrollbar(point);
        if (hit != app.hovered) {
            CancelTooltip();
            if (hit && !hit->TooltipText().empty() && !PopupOpen() &&
                !app.pressed) {
                g_tooltipTarget = hit->id;
                SetTimer(window, c_TooltipTimer, c_TooltipDelay, nullptr);
            }
        }
        if (hit != app.hovered || inScrollbar != scroller.ScrollbarHovered()) {
            app.hovered = hit;
            scroller.SetScrollbarHovered(inScrollbar);
            Invalidate();
        }
        return 0;
    }
    case WM_NCMOUSEMOVE: {
        bool button =
            wParam == HTMINBUTTON || wParam == HTMAXBUTTON || wParam == HTCLOSE;
        if (HighContrast()) {
            SetCaptionHot(button ? static_cast<LRESULT>(wParam) : 0);
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE | TME_NONCLIENT,
                                  window, 0};
            TrackMouseEvent(&track);
        }
        break;
    }
    case WM_NCMOUSELEAVE:
        g_captionHeld = 0;
        SetCaptionHot(0);
        break;
    case WM_NCLBUTTONDOWN:
        // The window's own tracking would draw classic buttons; the drawn
        // ones act on release instead.
        if (HighContrast() && (wParam == HTMINBUTTON || wParam == HTMAXBUTTON ||
                               wParam == HTCLOSE)) {
            g_captionHeld = static_cast<LRESULT>(wParam);
            Invalidate();
            return 0;
        }
        break;
    case WM_NCLBUTTONUP:
        if (g_captionHeld) {
            LRESULT held = g_captionHeld;
            g_captionHeld = 0;
            Invalidate();
            if (static_cast<LRESULT>(wParam) == held) {
                if (held == HTMINBUTTON) {
                    ShowWindow(window, SW_MINIMIZE);
                } else if (held == HTMAXBUTTON) {
                    ShowWindow(window,
                               IsZoomed(window) ? SW_RESTORE : SW_MAXIMIZE);
                } else {
                    PostMessageW(window, WM_SYSCOMMAND, SC_CLOSE, 0);
                }
            }
            return 0;
        }
        break;
    case WM_MOUSELEAVE:
        CancelTooltip();
        if (!app.pressed) {
            app.hovered = nullptr;
        }
        if (app.root != nullptr) {
            Navigation().Scroller().SetScrollbarHovered(false);
        }
        Invalidate();
        return 0;
    case WM_SETCURSOR:
        // Arrives ahead of the WM_MOUSEMOVE, so the hit is taken afresh.
        if (LOWORD(lParam) == HTCLIENT) {
            POINT cursor;
            GetCursorPos(&cursor);
            ScreenToClient(window, &cursor);
            D2D1_POINT_2F point = ToEpx(cursor);
            Widget *hit = WidgetAt(point);
            if (auto *box = dynamic_cast<TextBox *>(hit)) {
                bool button = box->OnDeleteButton(ToLocal(box, point));
                SetCursor(LoadCursorW(nullptr, button ? IDC_ARROW : IDC_IBEAM));
                return TRUE;
            }
            if (dynamic_cast<Link *>(hit)) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;
    case WM_LBUTTONDOWN: {
        CancelTooltip();
        D2D1_POINT_2F point = ToEpx(lParam);
        // While the pane is open, a press anywhere off it only closes it; on
        // the pane button too, which then shows no press.
        if (Navigation().PaneOpen() && !Navigation().OverOverlay(point)) {
            ClosePane();
            return 0;
        }
        SetCapture(window);
        if (InScrollbar(point)) {
            Navigation().Scroller().PressScrollbar(point);
            Invalidate();
            return 0;
        }
        Widget *hit = WidgetAt(point);
        app.pressed = hit;
        app.hovered = hit;
        if (hit) {
            if (hit->Focusable()) {
                SetFocusWidget(hit, false);
            }
            hit->OnPress(ToLocal(hit, point));
        } else {
            SetFocusWidget(nullptr, false);
        }
        Invalidate();
        return 0;
    }
    case WM_LBUTTONUP: {
        D2D1_POINT_2F point = ToEpx(lParam);
        Widget *pressed = app.pressed;
        app.pressed = nullptr;
        ScrollViewer &scroller = Navigation().Scroller();
        bool wasDraggingScrollbar = scroller.DraggingScrollbar();
        scroller.EndScrollbarDrag();
        ReleaseCapture();
        if (pressed && !wasDraggingScrollbar) {
            pressed->OnRelease(WidgetAt(point) == pressed);
        }
        app.hovered = WidgetAt(point);
        // WinUI's pane button loses its hover as the pane opens, until the
        // pointer moves again.
        if (Navigation().PaneOpen() && pressed == Navigation().PaneToggle() &&
            app.hovered == pressed) {
            app.hovered = nullptr;
            g_unhoveredAt = lParam;
        }
        Invalidate();
        return 0;
    }
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        if (Navigation().PaneOpen() &&
            !Navigation().OverOverlay(ToEpx(lParam)) &&
            !OverToggle(ToEpx(lParam))) {
            ClosePane();
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        if (app.pressed && reinterpret_cast<HWND>(lParam) != window) {
            Widget *pressed = app.pressed;
            app.pressed = nullptr;
            pressed->OnRelease(false);
        }
        if (app.root != nullptr) {
            Navigation().Scroller().EndScrollbarDrag();
        }
        Invalidate();
        return 0;
    case WM_MOUSEWHEEL: {
        if (Navigation().PaneOpen()) {
            return 0;
        }
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        // A focused number box takes the wheel over its buttons too.
        POINT cursor{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(window, &cursor);
        auto *box = dynamic_cast<TextBox *>(app.focused);
        if (box && box->IsNumber() && GetFocus() == box->FocusWindow() &&
            WidgetAt(ToEpx(cursor)) == box) {
            box->Wheel(delta);
            return 0;
        }
        ClosePopup();
        CancelTooltip();
        Navigation().Scroller().Wheel(delta);
        return 0;
    }
    case WM_TIMER:
        if (wParam == c_AnimationTimer) {
            double now = MillisecondsSinceCreation();
            float elapsed =
                std::min(50.0f, static_cast<float>(now - g_lastTick));
            g_lastTick = now;
            bool running = AnimationsStep(elapsed);
            RenderNow();
            if (!running) {
                KillTimer(window, c_AnimationTimer);
                g_animating = false;
            }
            return 0;
        }
        if (wParam == c_DemoTimer) {
            KillTimer(window, c_DemoTimer);
            RunDemo();
            return 0;
        }
        if (wParam == c_TooltipTimer) {
            KillTimer(window, c_TooltipTimer);
            Widget *target = FindWidget(g_tooltipTarget);
            if (target && target == app.hovered && !PopupOpen() &&
                !app.pressed) {
                ShowTooltip(target);
            }
            return 0;
        }
        break;
    case WM_COMMAND: {
        HWND edit = reinterpret_cast<HWND>(lParam);
        TextBox *box = TextBoxOf(edit);
        if (box == nullptr) {
            break;
        }
        switch (HIWORD(wParam)) {
        case EN_SETFOCUS:
            if (app.focused != box) {
                app.focused = box;
                RaiseFocusChanged(box);
            }
            box->ApplyColors();
            ScrollIntoView(box);
            box->FocusChanged(true);
            Invalidate();
            break;
        case EN_KILLFOCUS:
            box->Commit();
            box->ApplyColors();
            box->FocusChanged(false);
            Invalidate();
            break;
        case EN_CHANGE:
            box->TextChanged();
            break;
        }
        return 0;
    }
    case WM_COPYDATA: {
        const auto *data = reinterpret_cast<COPYDATASTRUCT const *>(lParam);
        if (data->dwData != c_CopyDataShowPage) {
            return FALSE;
        }
        ShowPage(std::wstring(static_cast<const wchar_t *>(data->lpData),
                              data->cbData / sizeof(wchar_t)));
        if (IsIconic(window)) {
            ShowWindow(window, SW_RESTORE);
        }
        SetForegroundWindow(window);
        return TRUE;
    }
    case WM_GETOBJECT:
        return HandleGetObject(window, wParam, lParam);
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
        NoteThemeNotification(message, wParam);
        // A high contrast theme changes the system colors as it comes or goes.
        if (message == WM_SYSCOLORCHANGE || wParam == SPI_SETHIGHCONTRAST ||
            (lParam && std::wstring_view(reinterpret_cast<const wchar_t *>(
                           lParam)) == L"ImmersiveColorSet")) {
            LoadTheme();
            ApplyFrame(window);
            for (TextBox *box : TextBoxes()) {
                box->ApplyColors();
            }
            Invalidate();
        }
        break;
    case WM_DESTROY:
        ClosePopup();
        app.root.reset();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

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

// The overlaid pane closes on a click anywhere off it: the page's text boxes
// swallow the click, the title bar keeps it for dragging.
bool DismissPaneFor(const MSG &message) {
    App &app = TheApp();
    if (app.root == nullptr || !Navigation().PaneOpen()) {
        return false;
    }
    switch (message.message) {
    case WM_NCLBUTTONDOWN:
    case WM_NCRBUTTONDOWN:
        if (message.hwnd == app.window) {
            ClosePane();
        }
        return false;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        if (TextBoxOf(message.hwnd)) {
            ClosePane();
            return true;
        }
        return false;
    }
    return false;
}

// Popups dismiss on any click outside them; a click on the control that
// opened the popup only closes it.
bool DismissPopupFor(const MSG &message) {
    if (!PopupOpen() || message.hwnd == PopupWindow()) {
        return false;
    }
    if (message.message != WM_LBUTTONDOWN &&
        message.message != WM_RBUTTONDOWN &&
        message.message != WM_NCLBUTTONDOWN &&
        message.message != WM_NCRBUTTONDOWN) {
        return false;
    }
    Widget *anchor = PopupAnchor();
    ClosePopup();
    if (message.hwnd == TheApp().window && message.message == WM_LBUTTONDOWN) {
        return WidgetAt(ToEpx(message.lParam)) == anchor;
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

float App::ClientWidth() const {
    RECT client;
    GetClientRect(window, &client);
    return static_cast<float>(client.right) / Scale();
}

float App::ClientHeight() const {
    RECT client;
    GetClientRect(window, &client);
    return static_cast<float>(client.bottom) / Scale();
}

Widget *App::Pane() const { return root ? root->Pane() : nullptr; }

Widget *App::Page() const {
    return root ? root->Scroller().Content() : nullptr;
}

float App::OverlayRight() const { return root ? root->OverlayRight() : 0; }

D2D1_RECT_F App::ToWindow(const Widget *widget, D2D1_RECT_F rect) const {
    D2D1_POINT_2F origin = OriginOf(widget);
    return D2D1::RectF(rect.left + origin.x, rect.top + origin.y,
                       rect.right + origin.x, rect.bottom + origin.y);
}

RECT App::ToScreenPixels(const Widget *widget, D2D1_RECT_F rect) const {
    D2D1_RECT_F local = ToWindow(widget, rect);
    float scale = Scale();
    POINT topLeft{std::lround(local.left * scale),
                  std::lround(local.top * scale)};
    POINT bottomRight{std::lround(local.right * scale),
                      std::lround(local.bottom * scale)};
    ClientToScreen(window, &topLeft);
    ClientToScreen(window, &bottomRight);
    return {topLeft.x, topLeft.y, bottomRight.x, bottomRight.y};
}

void ScrollToEnd() {
    ScrollViewer &scroller = Navigation().Scroller();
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

void Invalidate() {
    App &app = TheApp();
    if (!g_renderQueued && app.window) {
        g_renderQueued = true;
        PostMessageW(app.window, c_RenderMessage, 0, 0);
    }
}

void Relayout() {
    g_layoutDirty = true;
    Invalidate();
}

void StartAnimation() {
    App &app = TheApp();
    if (g_animating || app.window == nullptr) {
        return;
    }
    g_animating = true;
    g_lastTick = MillisecondsSinceCreation();
    SetTimer(app.window, c_AnimationTimer, 8, nullptr);
}

void ShowPage(const std::wstring &pageId) {
    App &app = TheApp();
    ClosePopup();
    CancelTooltip();
    // NavigationView's minimal pane closes on a selection.
    ClosePane();
    bool focusInPage = app.focused && IsWithin(app.focused, app.Page());
    MoveIndicator(app.pageId, pageId);
    app.pageId = pageId;
    std::wstring title;
    std::unique_ptr<Widget> page = BuildPage(pageId, title);
    Navigation().SetPage(std::move(page), std::move(title), false);
    if (focusInPage) {
        app.focused = nullptr;
        SetFocus(app.window);
    }
    Relayout();
    StartAnimation();
    RaiseStructureChanged();
}

void RebuildPane() {
    App &app = TheApp();
    std::wstring focusedPage;
    if (auto *item = dynamic_cast<NavItem *>(app.focused)) {
        focusedPage = item->pageId;
    }
    Navigation().SetPane(BuildPane());
    if (!focusedPage.empty()) {
        app.focused = FindFirst<NavItem>(app.Pane(), [&](NavItem *item) {
            return item->pageId == focusedPage;
        });
    }
    Relayout();
    RaiseStructureChanged();
}

void RefreshPage() {
    App &app = TheApp();
    std::wstring title;
    std::unique_ptr<Widget> page = BuildPage(app.pageId, title);
    Navigation().SetPage(std::move(page), std::move(title), true);
    if (app.focused == nullptr && GetFocus() != app.window) {
        SetFocus(app.window);
    }
    Relayout();
    RaiseStructureChanged();
}

void SetFocusWidget(Widget *widget, bool keyboard) {
    App &app = TheApp();
    Widget *previous = app.focused;
    app.focused = widget;
    app.focusVisible = keyboard && widget != nullptr;
    if (widget && widget->FocusWindow()) {
        SetFocus(widget->FocusWindow());
    } else if (GetFocus() != app.window) {
        SetFocus(app.window);
    }
    if (auto *box = dynamic_cast<TextBox *>(previous)) {
        box->ApplyColors();
    }
    if (widget && keyboard) {
        ScrollIntoView(widget);
    }
    if (widget != previous) {
        RaiseFocusChanged(widget);
    }
    Invalidate();
}

void ScrollIntoView(Widget *widget) {
    if (widget != nullptr && TheApp().root != nullptr) {
        Navigation().Scroller().BringIntoView(widget);
    }
}

void DrawFocusWithin(Canvas &canvas, const Widget *scope) {
    App &app = TheApp();
    Widget *focused = app.focused;
    // While a popup is open the focus is in it; the popup draws the ring.
    if (!app.focusVisible || focused == nullptr || !IsWithin(focused, scope) ||
        focused->FocusWindow() != nullptr || PopupAnchor() == focused) {
        return;
    }
    DrawFocusRing(canvas, focused->FocusBounds(), focused->FocusRadius());
}

Widget *WidgetAt(D2D1_POINT_2F point) {
    App &app = TheApp();
    return app.root != nullptr ? HitTest(app.root.get(), point) : nullptr;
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

    ThreadGraphics graphics;
    LoadLibraryW(L"msftedit.dll");
    if (!UIDevices().Create()) {
        MessageBoxW(nullptr, L"device setup failed", c_Title, MB_ICONERROR);
        return 1;
    }
    LoadTheme();
    auto toggle = std::make_unique<PaneToggle>(
        L'\xE700', L"切換導覽",
        [] {
            if (Navigation().PaneOpen()) {
                ClosePane();
            } else {
                OpenPane(TheApp().focusVisible);
            }
        },
        L"切換導覽");

    WNDCLASSEXW windowClass{sizeof(windowClass)};
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = LoadAppIcon(instance, SM_CXICON, SM_CYICON);
    windowClass.hIconSm = LoadAppIcon(instance, SM_CXSMICON, SM_CYSMICON);
    windowClass.lpszClassName = c_WindowClass;
    RegisterClassExW(&windowClass);

    app.window = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP, c_WindowClass, c_Title,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
        CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, instance, nullptr);
    app.dpi = GetDpiForWindow(app.window);
    CreateFonts();
    ApplyFrame(app.window);
    g_surface.Create(app.window);
    SIZE size = TheHarness().size.value_or(c_WindowSize);
    SetWindowPos(app.window, nullptr, 0, 0,
                 MulDiv(size.cx, static_cast<int>(app.dpi), 96),
                 MulDiv(size.cy, static_cast<int>(app.dpi), 96),
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

    app.pageId = app.options.page;
    app.root = std::make_unique<NavigationView>(std::move(toggle), BuildPane());
    app.root->drawTitleBar = DrawTitleBar;
    std::wstring title;
    std::unique_ptr<Widget> page = BuildPage(app.pageId, title);
    app.root->SetPage(std::move(page), std::move(title), false);
    g_layoutDirty = true;
    if (TheHarness().topmost) {
        SetWindowPos(app.window, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        ShowWindow(app.window, SW_SHOWNOACTIVATE);
    } else {
        ShowWindow(app.window, showCommand);
    }
    RenderNow();
    if (!TheHarness().demo.empty()) {
        SetTimer(app.window, c_DemoTimer, 400, nullptr);
    }

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0)) {
        if ((message.message == WM_KEYDOWN ||
             message.message == WM_SYSKEYDOWN) &&
            HandleKey(message)) {
            continue;
        }
        if (DismissPopupFor(message) || DismissPaneFor(message)) {
            continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (mutex) {
        CloseHandle(mutex);
    }
    return 0;
}
