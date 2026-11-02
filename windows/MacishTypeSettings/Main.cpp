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
constexpr float c_PaneWidth = 300;
constexpr float c_ViewportTop = 72;
// The height of the caption buttons DWM draws.
constexpr float c_TitleBarHeight = 29;
// NavigationView keeps its pane docked from this window width up.
constexpr float c_NarrowWidth = 800;
// The TitleBar control's pane button, its glyph centered on the title as
// there, and how far it pushes the title.
constexpr D2D1_RECT_F c_ToggleRect{2, 1, 42, 29};
constexpr float c_ToggleTitleShift = 32;
constexpr float c_OverlayRadius = 8;
constexpr float c_PaneOpenMilliseconds = 350;
constexpr float c_PaneCloseMilliseconds = 120;

Surface g_surface;
bool g_layoutDirty = true;
bool g_renderQueued = false;
bool g_animating = false;
double g_lastTick = 0;
FILETIME g_creation{};
float g_scrollGrab = 0;
// The widget whose tooltip is pending or shown.
int g_tooltipTarget = 0;
// The overlaid pane's slide; no slide runs while the duration is 0.
double g_paneStart = 0;
float g_paneFrom = 0;
float g_paneTo = 0;
float g_paneDuration = 0;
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

bool InPane(const Widget *widget) {
    while (widget->parent) {
        widget = widget->parent;
    }
    return widget == TheApp().pane.get();
}

// How far right of its laid-out place a widget is drawn.
float ShiftOf(const Widget *widget) {
    return !widget->inPage && InPane(widget) ? TheApp().paneShift : 0;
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

int ResizeBorder(HWND window) {
    UINT dpi = GetDpiForWindow(window);
    return GetSystemMetricsForDpi(SM_CYFRAME, dpi) +
           GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

float MaxScroll() {
    App &app = TheApp();
    D2D1_RECT_F viewport = app.Viewport();
    return std::max(0.0f,
                    app.pageHeight + 28 - (viewport.bottom - viewport.top));
}

// The scrollbar's track length, its thumb's height, and where the thumb
// starts.
struct Thumb {
    float track;
    float height;
    float top;
};

Thumb ThumbGeometry() {
    App &app = TheApp();
    D2D1_RECT_F viewport = app.Viewport();
    float maximum = MaxScroll();
    float track = viewport.bottom - viewport.top - 8;
    float height = std::max(24.0f, track * track / (track + maximum));
    return {track, height,
            viewport.top + 4 +
                (maximum > 0 ? (track - height) * app.scroll / maximum : 0)};
}

void NotifyScrolled() {
    App &app = TheApp();
    if (app.page) {
        ForEachWidget(app.page.get(),
                      [](Widget *widget) { widget->OnScrolled(); });
    }
}

void Scrolled() {
    NotifyScrolled();
    Invalidate();
}

void SetScroll(float value, bool animate) {
    App &app = TheApp();
    value = std::clamp(value, 0.0f, MaxScroll());
    app.scrollTarget = value;
    if (animate) {
        StartAnimation();
    } else {
        app.scroll = value;
        Scrolled();
    }
}

bool StepPane() {
    App &app = TheApp();
    if (g_paneDuration <= 0) {
        return false;
    }
    float t = std::min(
        1.0f, static_cast<float>(MillisecondsSinceCreation() - g_paneStart) /
                  g_paneDuration);
    app.paneShift = g_paneFrom + (g_paneTo - g_paneFrom) *
                                     CubicBezier(0.1f, 0.9f, 0.2f, 1.0f, t);
    if (t >= 1) {
        app.paneShift = g_paneTo;
        g_paneDuration = 0;
    }
    // The text boxes keep out from under the pane.
    Scrolled();
    return g_paneDuration > 0;
}

void SlidePane(bool open) {
    App &app = TheApp();
    app.paneOpen = open;
    g_paneFrom = app.paneShift;
    g_paneTo = open ? 0 : -c_PaneWidth;
    g_paneStart = MillisecondsSinceCreation();
    g_paneDuration = open ? c_PaneOpenMilliseconds : c_PaneCloseMilliseconds;
    StartAnimation();
    RaiseStructureChanged();
}

// Like SplitView, takes the focus into the pane, onto the selected item.
void OpenPane(bool keyboard) {
    App &app = TheApp();
    if (!app.narrow) {
        return;
    }
    ClosePopup();
    CancelTooltip();
    SlidePane(true);
    g_paneKeyboard = keyboard;
    SetFocusWidget(
        FindFirst<NavItem>(app.pane.get(),
                           [](NavItem *item) { return item->IsSelected(); }),
        keyboard);
}

// Hands the focus back to the pane button when it was in the pane.
void ClosePane() {
    App &app = TheApp();
    if (!app.paneOpen) {
        return;
    }
    SlidePane(false);
    if (app.hovered && InPane(app.hovered)) {
        app.hovered = nullptr;
    }
    if (app.focused && InPane(app.focused)) {
        SetFocusWidget(app.paneToggle.get(), g_paneKeyboard);
    }
    Invalidate();
}

void UpdateNarrow() {
    App &app = TheApp();
    bool narrow = app.ClientWidth() < c_NarrowWidth;
    if (narrow == app.narrow) {
        return;
    }
    app.narrow = narrow;
    app.paneOpen = false;
    g_paneDuration = 0;
    app.paneShift = narrow ? -c_PaneWidth : 0;
    if (narrow && app.focused && InPane(app.focused)) {
        SetFocusWidget(app.paneToggle.get(), app.focusVisible);
    } else if (!narrow && app.focused == app.paneToggle.get()) {
        SetFocusWidget(nullptr, false);
    }
    RaiseStructureChanged();
}

void DoLayout() {
    App &app = TheApp();
    UpdateNarrow();
    if (app.paneToggle) {
        app.paneToggle->bounds = c_ToggleRect;
    }
    if (app.pane) {
        app.pane->Layout(0, c_TitleBarHeight, c_PaneWidth);
    }
    D2D1_RECT_F column = app.ContentColumn();
    if (app.page) {
        app.pageHeight =
            app.page->Layout(column.left, 0, column.right - column.left);
    }
    float maximum = MaxScroll();
    app.scroll = std::clamp(app.scroll, 0.0f, maximum);
    app.scrollTarget = std::clamp(app.scrollTarget, 0.0f, maximum);
    NotifyScrolled();
}

void DrawFocus(Canvas &canvas, Widget *widget) {
    DrawFocusRing(canvas, widget->FocusBounds(), widget->FocusRadius());
}

void DrawScrollbar(Canvas &canvas) {
    App &app = TheApp();
    if (MaxScroll() <= 0) {
        return;
    }
    D2D1_RECT_F viewport = app.Viewport();
    Thumb thumb = ThumbGeometry();
    bool wide = app.scrollbarHovered || app.scrollbarDragging;
    float width = wide ? 6.0f : 2.0f;
    float right = viewport.right - 4;
    D2D1_RECT_F track = D2D1::RectF(right - 10, viewport.top + 2, right + 2,
                                    viewport.bottom - 2);
    D2D1_COLOR_F ink = app.colors.scrollThumb;
    if (HighContrast()) {
        const SystemColors &s = app.colors.system;
        if (wide) {
            ContrastFrame(canvas, track, 4,
                          {s.window, s.buttonText, s.buttonText});
        }
        ink = wide ? s.highlight : s.buttonText;
    } else if (wide) {
        canvas.FillRounded(track, 4, app.colors.subtleHover);
    }
    canvas.FillRounded(
        D2D1::RectF(right - width, thumb.top, right, thumb.top + thumb.height),
        width / 2, ink);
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

// SplitView's high contrast pane border: the button text color down the
// pane's right edge, from just under the frame's top edge as on Settings.
void DrawContrastPaneBorder(Canvas &canvas) {
    App &app = TheApp();
    canvas.Fill(
        D2D1::RectF(c_PaneWidth - 1, 4, c_PaneWidth, app.ClientHeight()),
        app.colors.system.buttonText);
}

// SplitView's overlay: the pane slides over the page, clipped to the window.
// As on Settings it takes the window's whole height under the title bar's
// content and casts no shadow.
void DrawOverlay(Canvas &canvas) {
    App &app = TheApp();
    float bottom = app.ClientHeight();
    canvas.PushClip(D2D1::RectF(0, 0, app.ClientWidth(), bottom));
    canvas.PushOffset(app.paneShift, 0);
    if (HighContrast()) {
        canvas.Fill(D2D1::RectF(0, 0, c_PaneWidth, bottom),
                    app.colors.system.window);
        DrawContrastPaneBorder(canvas);
    } else {
        // SolidBackgroundFillColorBase, its right corners rounded; the left
        // ones sit off the window, the top just under the frame's edge.
        canvas.FillRounded(
            D2D1::RectF(-c_OverlayRadius, 1, c_PaneWidth, bottom),
            c_OverlayRadius,
            app.dark ? D2D1::ColorF(0x202020) : D2D1::ColorF(0xF3F3F3));
    }
    app.pane->Draw(canvas);
    if (app.focusVisible && app.focused && InPane(app.focused)) {
        DrawFocus(canvas, app.focused);
    }
    canvas.PopOffset();
    canvas.PopClip();
}

// Last, so the title bar's content lies over an overlaid pane that reaches
// the top.
void DrawTitleBar(Canvas &canvas) {
    App &app = TheApp();
    bool contrast = HighContrast();
    float titleLeft = app.narrow ? 14 + c_ToggleTitleShift : 14;
    // High contrast's palette makes the two one color: the title does not dim
    // there, as on Settings.
    D2D1_COLOR_F titleColor =
        app.active ? app.colors.textPrimary : app.colors.textSecondary;
    // Centers the ideographs on the caption button glyphs.
    canvas.Text(
        c_Title, app.fonts.caption.Get(),
        D2D1::RectF(titleLeft, 6.5f, titleLeft - 14 + c_PaneWidth, 22.5f),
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
    if (app.narrow && app.paneToggle) {
        app.paneToggle->Draw(canvas);
        if (app.focusVisible && app.focused == app.paneToggle.get()) {
            DrawFocus(canvas, app.focused);
        }
    }
}

void DrawFrame(Canvas &canvas) {
    App &app = TheApp();
    bool contrast = HighContrast();
    if (contrast) {
        canvas.Fill(D2D1::RectF(0, 0, app.ClientWidth(), app.ClientHeight()),
                    app.colors.system.window);
    } else if (TheHarness().noMica) {
        canvas.Fill(D2D1::RectF(0, 0, app.ClientWidth(), app.ClientHeight()),
                    app.dark ? D2D1::ColorF(0x202020) : D2D1::ColorF(0xF3F3F3));
    }
    if (app.pane && !app.narrow) {
        app.pane->Draw(canvas);
        if (contrast) {
            DrawContrastPaneBorder(canvas);
        }
        if (app.focusVisible && app.focused && InPane(app.focused)) {
            DrawFocus(canvas, app.focused);
        }
    }
    D2D1_RECT_F column = app.ContentColumn();
    // WinUI's title sits 2 lower than its 20 margin and the font metrics give.
    float titleTop = c_TitleBarHeight + 22;
    canvas.Text(app.pageTitle, app.fonts.title.Get(),
                D2D1::RectF(column.left, titleTop, column.right, titleTop + 40),
                app.colors.textPrimary);
    D2D1_RECT_F viewport = app.Viewport();
    canvas.PushClip(viewport);
    canvas.PushOffset(0, viewport.top - app.scroll);
    if (app.page) {
        app.page->Draw(canvas);
        // While a popup is open the focus is in it; the popup draws the ring.
        if (app.focusVisible && app.focused && app.focused->inPage &&
            !app.focused->FocusWindow() && PopupAnchor() != app.focused) {
            DrawFocus(canvas, app.focused);
        }
    }
    canvas.PopOffset();
    canvas.PopClip();
    DrawScrollbar(canvas);
    if (app.narrow && app.pane && app.paneShift > -c_PaneWidth) {
        DrawOverlay(canvas);
    }
    DrawTitleBar(canvas);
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

D2D1_POINT_2F ToSpace(const Widget *widget, D2D1_POINT_2F point) {
    App &app = TheApp();
    if (!widget->inPage) {
        return D2D1::Point2F(point.x - ShiftOf(widget), point.y);
    }
    return D2D1::Point2F(point.x, point.y - app.Viewport().top + app.scroll);
}

bool OverToggle(D2D1_POINT_2F point) {
    App &app = TheApp();
    return app.narrow && app.paneToggle && HitTest(app.paneToggle.get(), point);
}

// Over the pane while it overlays the page, open or opening, below the
// title bar.
bool OverOverlay(D2D1_POINT_2F point) {
    App &app = TheApp();
    return app.paneOpen && point.y >= c_TitleBarHeight &&
           point.x < c_PaneWidth + app.paneShift;
}

bool InScrollbar(D2D1_POINT_2F point) {
    App &app = TheApp();
    D2D1_RECT_F viewport = app.Viewport();
    return !app.paneOpen && MaxScroll() > 0 && point.x >= viewport.right - 16 &&
           point.y >= viewport.top;
}

void ScrollToThumb(float y) {
    Thumb thumb = ThumbGeometry();
    float ratio = (y - g_scrollGrab - TheApp().Viewport().top - 4) /
                  std::max(1.0f, thumb.track - thumb.height);
    SetScroll(ratio * MaxScroll(), false);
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
        app.pane ? static_cast<Pane *>(app.pane.get())->footer : nullptr;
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
    if (app.paneOpen) {
        CollectFocusable(app.pane.get(), order);
    } else {
        for (Widget *root : RootWidgets()) {
            CollectFocusable(root, order);
        }
    }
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
    if (key == VK_ESCAPE && app.paneOpen) {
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
    if (app.paneOpen) {
        return false;
    }
    D2D1_RECT_F viewport = app.Viewport();
    float page = viewport.bottom - viewport.top - 48;
    switch (key) {
    case VK_PRIOR:
        SetScroll(app.scrollTarget - page, true);
        return true;
    case VK_NEXT:
        SetScroll(app.scrollTarget + page, true);
        return true;
    case VK_HOME:
        SetScroll(0, true);
        return true;
    case VK_END:
        SetScroll(MaxScroll(), true);
        return true;
    }
    return false;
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
    return app.page ? FindAll<TextBox>(app.page.get())
                    : std::vector<TextBox *>{};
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
        if (app.scrollbarDragging) {
            ScrollToThumb(point.y);
            return 0;
        }
        if (app.pressed && app.pressed->Draggable()) {
            app.pressed->OnDrag(ToSpace(app.pressed, point));
        }
        Widget *hit = WidgetAt(point);
        if (g_unhoveredAt && *g_unhoveredAt == lParam &&
            hit == app.paneToggle.get()) {
            hit = nullptr;
        } else {
            g_unhoveredAt.reset();
        }
        if (hit) {
            hit->OnHover(ToSpace(hit, point));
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
        if (hit != app.hovered || inScrollbar != app.scrollbarHovered) {
            app.hovered = hit;
            app.scrollbarHovered = inScrollbar;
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
        app.scrollbarHovered = false;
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
                bool button = box->OnDeleteButton(ToSpace(box, point));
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
        if (app.paneOpen && !OverOverlay(point)) {
            ClosePane();
            return 0;
        }
        SetCapture(window);
        if (InScrollbar(point)) {
            Thumb thumb = ThumbGeometry();
            if (point.y >= thumb.top && point.y < thumb.top + thumb.height) {
                g_scrollGrab = point.y - thumb.top;
                app.scrollbarDragging = true;
            } else {
                SetScroll(app.scrollTarget +
                              (point.y < thumb.top ? -1.0f : 1.0f) *
                                  thumb.track,
                          true);
            }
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
            hit->OnPress(ToSpace(hit, point));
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
        bool wasDraggingScrollbar = app.scrollbarDragging;
        app.scrollbarDragging = false;
        ReleaseCapture();
        if (pressed && !wasDraggingScrollbar) {
            pressed->OnRelease(WidgetAt(point) == pressed);
        }
        app.hovered = WidgetAt(point);
        // WinUI's pane button loses its hover as the pane opens, until the
        // pointer moves again.
        if (app.paneOpen && pressed == app.paneToggle.get() &&
            app.hovered == pressed) {
            app.hovered = nullptr;
            g_unhoveredAt = lParam;
        }
        Invalidate();
        return 0;
    }
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        if (app.paneOpen && !OverOverlay(ToEpx(lParam)) &&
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
        app.scrollbarDragging = false;
        Invalidate();
        return 0;
    case WM_MOUSEWHEEL: {
        if (app.paneOpen) {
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
        if (delta % WHEEL_DELTA == 0) {
            SetScroll(app.scrollTarget -
                          static_cast<float>(delta / WHEEL_DELTA) * 100,
                      true);
        } else {
            SetScroll(app.scroll -
                          static_cast<float>(delta) * 100 / WHEEL_DELTA,
                      false);
        }
        return 0;
    }
    case WM_TIMER:
        if (wParam == c_AnimationTimer) {
            double now = MillisecondsSinceCreation();
            float elapsed =
                std::min(50.0f, static_cast<float>(now - g_lastTick));
            g_lastTick = now;
            bool running = AnimationsStep(elapsed);
            running = StepPane() || running;
            if (app.scroll != app.scrollTarget) {
                float alpha = 1.0f - std::exp(-elapsed / 45.0f);
                app.scroll += (app.scrollTarget - app.scroll) * alpha;
                if (std::fabs(app.scrollTarget - app.scroll) < 0.5f) {
                    app.scroll = app.scrollTarget;
                }
                Scrolled();
                running = running || app.scroll != app.scrollTarget;
            }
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
        app.page.reset();
        app.pane.reset();
        app.paneToggle.reset();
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
    if (!app.paneOpen) {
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

D2D1_RECT_F App::Viewport() const {
    return D2D1::RectF(narrow ? 0 : c_PaneWidth,
                       c_TitleBarHeight + c_ViewportTop, ClientWidth(),
                       ClientHeight());
}

D2D1_RECT_F App::ContentColumn() const {
    float left = (narrow ? 0 : c_PaneWidth) + 24;
    float right = ClientWidth() - 24;
    float width = std::min(1000.0f, right - left);
    left += (right - left - width) / 2;
    return D2D1::RectF(left, 0, left + width, 0);
}

float App::OverlayRight() const {
    return narrow && paneShift > -c_PaneWidth ? c_PaneWidth + paneShift : 0;
}

D2D1_RECT_F App::ToWindow(const Widget *widget, D2D1_RECT_F rect) const {
    if (!widget->inPage) {
        float shift = ShiftOf(widget);
        return D2D1::RectF(rect.left + shift, rect.top, rect.right + shift,
                           rect.bottom);
    }
    float offset = Viewport().top - scroll;
    return D2D1::RectF(rect.left, rect.top + offset, rect.right,
                       rect.bottom + offset);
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

void ScrollToEnd() { SetScroll(MaxScroll(), false); }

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
    bool focusInPage = app.focused && app.focused->inPage;
    MoveIndicator(app.pageId, pageId);
    app.pageId = pageId;
    app.page = BuildPage(pageId, app.pageTitle);
    app.scroll = 0;
    app.scrollTarget = 0;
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
    app.pane = BuildPane();
    if (!focusedPage.empty()) {
        app.focused = FindFirst<NavItem>(app.pane.get(), [&](NavItem *item) {
            return item->pageId == focusedPage;
        });
    }
    Relayout();
    RaiseStructureChanged();
}

void RefreshPage() {
    App &app = TheApp();
    float scroll = app.scroll;
    app.page = BuildPage(app.pageId, app.pageTitle);
    if (app.focused == nullptr && GetFocus() != app.window) {
        SetFocus(app.window);
    }
    app.scroll = scroll;
    app.scrollTarget = scroll;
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
    App &app = TheApp();
    if (widget == nullptr || !widget->inPage) {
        return;
    }
    D2D1_RECT_F viewport = app.Viewport();
    float height = viewport.bottom - viewport.top;
    float top = widget->bounds.top - 12;
    float bottom = widget->bounds.bottom + 12;
    if (top < app.scrollTarget) {
        SetScroll(top, true);
    } else if (bottom > app.scrollTarget + height) {
        SetScroll(bottom - height, true);
    }
}

Widget *WidgetAt(D2D1_POINT_2F point) {
    App &app = TheApp();
    if (OverToggle(point)) {
        return app.paneToggle.get();
    }
    if (app.paneOpen) {
        // SplitView's light dismiss layer takes the pointer off the page.
        return OverOverlay(point) && app.pane
                   ? HitTest(app.pane.get(),
                             D2D1::Point2F(point.x - app.paneShift, point.y))
                   : nullptr;
    }
    if (!app.narrow && point.x < c_PaneWidth) {
        return app.pane ? HitTest(app.pane.get(), point) : nullptr;
    }
    if (point.y >= app.Viewport().top && app.page) {
        return HitTest(
            app.page.get(),
            D2D1::Point2F(point.x, point.y - app.Viewport().top + app.scroll));
    }
    return nullptr;
}

std::vector<Widget *> RootWidgets() {
    App &app = TheApp();
    std::vector<Widget *> roots;
    if (app.narrow && app.paneToggle) {
        roots.push_back(app.paneToggle.get());
    }
    if (app.pane && (!app.narrow || app.paneOpen)) {
        roots.push_back(app.pane.get());
    }
    if (app.page) {
        roots.push_back(app.page.get());
    }
    return roots;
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
            if (TheApp().paneOpen) {
                ClosePane();
            } else {
                OpenPane(TheApp().focusVisible);
            }
        },
        L"切換導覽");
    toggle->inPage = false;
    app.paneToggle = std::move(toggle);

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
    app.pane = BuildPane();
    app.page = BuildPage(app.pageId, app.pageTitle);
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
