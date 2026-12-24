#include "Window.h"

#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "../Platform/SystemTheme.h"
#include "Popup.h"
#include "Uia.h"

#pragma comment(lib, "dwmapi")
#pragma comment(lib, "uxtheme")

namespace MacishType::Windows {

namespace {

constexpr UINT c_RenderMessage = WM_APP + 1;
constexpr UINT_PTR c_AnimationTimer = 0x7F00;
constexpr UINT_PTR c_TooltipTimer = 0x7F01;
// How long the pointer rests before WinUI shows a tooltip, as measured.
constexpr UINT c_TooltipDelay = 800;

// The windows alive on the UI thread.
std::vector<Window *> g_windows;

// Leaves each tab group a single stop: the widget of it focused, or else
// the one preferred, or else the first.
void KeepOneStopPerGroup(std::vector<Widget *> &order, const Widget *focused) {
    std::unordered_map<const Widget *, Widget *> stops;
    for (Widget *widget : order) {
        if (const Widget *group = widget->TabGroup()) {
            Widget *&stop = stops[group];
            if (stop == nullptr || widget == focused ||
                (stop != focused && widget->PreferredTabStop())) {
                stop = widget;
            }
        }
    }
    std::erase_if(order, [&](Widget *widget) {
        const Widget *group = widget->TabGroup();
        return group != nullptr && stops[group] != widget;
    });
}

// Whether the widget can take the focus.
bool Available(const Widget *widget) {
    return widget->IsEnabled() && IsShown(widget);
}

bool IsCaptionButton(WPARAM code) {
    return code == HTMINBUTTON || code == HTMAXBUTTON || code == HTCLOSE;
}

} // namespace

Window::Window() { g_windows.push_back(this); }

Window::~Window() {
    if (_hwnd != nullptr) {
        DestroyWindow(_hwnd);
    }
    if (_automationRoot != nullptr) {
        DetachRootProvider(_automationRoot);
        _automationRoot->Release();
    }
    std::erase(g_windows, this);
}

bool Window::Create(const wchar_t *className, const wchar_t *title,
                    int iconId) {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    auto iconOf = [&](int widthMetric, int heightMetric) {
        return static_cast<HICON>(
            LoadImageW(instance, MAKEINTRESOURCEW(iconId), IMAGE_ICON,
                       GetSystemMetrics(widthMetric),
                       GetSystemMetrics(heightMetric), 0));
    };
    WNDCLASSEXW windowClass{sizeof(windowClass)};
    windowClass.lpfnWndProc = Proc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    // Both sizes are set: without them the taskbar falls back to the
    // executable's resource through LoadIcon, which only ever yields the
    // small icon and centers it in the larger button instead of scaling.
    windowClass.hIcon = iconOf(SM_CXICON, SM_CYICON);
    windowClass.hIconSm = iconOf(SM_CXSMICON, SM_CYSMICON);
    windowClass.lpszClassName = className;
    RegisterClassExW(&windowClass);
    _title = title != nullptr ? title : L"";
    CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, className, title,
                    WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT,
                    CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, nullptr,
                    nullptr, instance, this);
    if (_hwnd == nullptr) {
        return false;
    }
    ApplyFrame();
    return _surface.Create(_hwnd, false);
}

void Window::SetSize(SIZE size) {
    SetWindowPos(_hwnd, nullptr, 0, 0,
                 MulDiv(size.cx, static_cast<int>(_dpi), 96),
                 MulDiv(size.cy, static_cast<int>(_dpi), 96),
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void Window::Show(int command) {
    ShowWindow(_hwnd, command);
    RenderNow();
}

float Window::ClientWidth() const {
    RECT client;
    GetClientRect(_hwnd, &client);
    return static_cast<float>(client.right) / Scale();
}

float Window::ClientHeight() const {
    RECT client;
    GetClientRect(_hwnd, &client);
    return static_cast<float>(client.bottom - ContentTop()) / Scale();
}

int Window::ContentTop() const {
    return IsZoomed(_hwnd) ? ResizeBorder() : 0;
}

void Window::SetRoot(std::unique_ptr<Widget> root) {
    if (_root != nullptr) {
        _root->_window = nullptr;
    }
    _root = std::move(root);
    if (_root != nullptr) {
        _root->_window = this;
    }
    Relayout();
}

void Window::SetFocusWidget(Widget *widget, bool keyboard) {
    if (widget != nullptr && !Available(widget)) {
        return;
    }
    Widget *previous = _focused;
    _focused = widget;
    _focusVisible = keyboard && widget != nullptr;
    // An inactive window keeps it for its activation to hand on.
    if (GetActiveWindow() == _hwnd) {
        if (widget != nullptr && widget->FocusWindow() != nullptr) {
            ::SetFocus(widget->FocusWindow());
        } else if (GetFocus() != _hwnd) {
            ::SetFocus(_hwnd);
        }
    }
    if (previous != nullptr && previous != widget) {
        previous->OnFocusLost();
    }
    if (widget != nullptr && keyboard) {
        ScrollIntoView(widget);
    }
    if (widget != previous) {
        RaiseFocusChanged(widget);
    }
    Invalidate();
}

void Window::ChildFocused(Widget *widget) {
    Widget *previous = _focused;
    if (previous != widget) {
        _focused = widget;
        if (previous != nullptr) {
            previous->OnFocusLost();
        }
        RaiseFocusChanged(widget);
    }
    ScrollIntoView(widget);
}

void Window::MoveFocus(int direction) {
    if (_root == nullptr) {
        return;
    }
    if (_focused != nullptr && _focused->TabGroup() != nullptr) {
        _focused->OnTabbedAway();
    }
    if (Widget *next = NextStop(direction)) {
        SetFocusWidget(next, true);
    }
}

Widget *Window::NextStop(int direction) const {
    Widget *scope = _root->FocusScope();
    std::vector<Widget *> order;
    CollectFocusable(scope, order);
    KeepOneStopPerGroup(order, _focused);
    if (order.empty()) {
        return nullptr;
    }
    // The stops before the focus in the tree's order, which `order` keeps.
    size_t before = 0;
    bool reached = false;
    ForEachWidget(scope, [&](Widget *widget) {
        reached = reached || widget == _focused;
        if (!reached && before < order.size() && order[before] == widget) {
            before++;
        }
    });
    bool held = before < order.size() && order[before] == _focused;
    int count = static_cast<int>(order.size());
    int index = static_cast<int>(before) - (!held && direction > 0 ? 1 : 0);
    return order[static_cast<size_t>((index + direction + count) % count)];
}

bool Window::KeepFocusAvailable() {
    if (_focused == nullptr) {
        if (GetActiveWindow() == _hwnd && GetFocus() == nullptr) {
            ::SetFocus(_hwnd);
        }
        return false;
    }
    if (Available(_focused)) {
        return false;
    }
    SetFocusWidget(NextStop(1), _focusVisible);
    return true;
}

bool Window::MoveInArrowGroup(UINT key) {
    if (key != VK_UP && key != VK_DOWN) {
        return false;
    }
    const Widget *group = _focused->ArrowGroup();
    if (group == nullptr) {
        return false;
    }
    std::vector<Widget *> order;
    CollectFocusable(_root->FocusScope(), order);
    std::erase_if(order, [&](const Widget *widget) {
        return widget->ArrowGroup() != group;
    });
    auto at = std::ranges::find(order, _focused);
    if (at == order.end()) {
        return false;
    }
    if (key == VK_UP && at != order.begin()) {
        SetFocusWidget(*(at - 1), true);
    } else if (key == VK_DOWN && at + 1 != order.end()) {
        SetFocusWidget(*(at + 1), true);
    }
    return true;
}

void Window::ScrollIntoView(Widget *widget) {
    // A widget of a page just built has no place yet; the page keeps its
    // scroll.
    if (widget == nullptr || _layoutDirty) {
        return;
    }
    for (Widget *ancestor = widget->parent; ancestor != nullptr;
         ancestor = ancestor->parent) {
        ancestor->BringIntoView(widget);
    }
}

void Window::Unhover(const Widget *scope) {
    if (_hovered != nullptr && IsWithin(_hovered, scope)) {
        _hovered = nullptr;
    }
}

Widget *Window::WidgetAt(D2D1_POINT_2F point) const {
    return _root != nullptr ? HitTest(_root.get(), point) : nullptr;
}

D2D1_POINT_2F Window::ToLocal(const Widget *widget, D2D1_POINT_2F point) const {
    D2D1_POINT_2F origin = OriginOf(widget);
    return D2D1::Point2F(point.x - origin.x, point.y - origin.y);
}

D2D1_RECT_F Window::ToWindow(const Widget *widget, D2D1_RECT_F rect) const {
    D2D1_POINT_2F origin = OriginOf(widget);
    return D2D1::RectF(rect.left + origin.x, rect.top + origin.y,
                       rect.right + origin.x, rect.bottom + origin.y);
}

RECT Window::ToScreenPixels(const Widget *widget, D2D1_RECT_F rect) const {
    D2D1_RECT_F local = ToWindow(widget, rect);
    float scale = Scale();
    POINT topLeft{std::lround(local.left * scale),
                  std::lround(local.top * scale)};
    POINT bottomRight{std::lround(local.right * scale),
                      std::lround(local.bottom * scale)};
    ClientToScreen(_hwnd, &topLeft);
    ClientToScreen(_hwnd, &bottomRight);
    int top = ContentTop();
    return {topLeft.x, topLeft.y + top, bottomRight.x, bottomRight.y + top};
}

D2D1_POINT_2F Window::ToEpx(POINT point) const {
    float scale = Scale();
    return D2D1::Point2F(static_cast<float>(point.x) / scale,
                         static_cast<float>(point.y - ContentTop()) / scale);
}

D2D1_POINT_2F Window::ToEpx(LPARAM lParam) const {
    return ToEpx(POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
}

void Window::Invalidate() {
    if (!_renderQueued && _hwnd != nullptr) {
        _renderQueued = true;
        PostMessageW(_hwnd, c_RenderMessage, 0, 0);
    }
}

void Window::Relayout() {
    _layoutDirty = true;
    Invalidate();
}

void Window::StartAnimation() {
    if (_animating || _hwnd == nullptr) {
        return;
    }
    _animating = true;
    _lastTick = std::chrono::steady_clock::now();
    SetTimer(_hwnd, c_AnimationTimer, 8, nullptr);
}

void Window::ClosePopup() {
    if (_popup != nullptr) {
        _popup->Close();
    }
}

void Window::CancelTooltip() {
    if (_hwnd != nullptr) {
        KillTimer(_hwnd, c_TooltipTimer);
    }
    _tooltipTarget = 0;
    HideTooltip();
}

bool Window::PreTranslateAll(const MSG &message) {
    // A copy, since what a window does with the message may end another.
    std::vector<Window *> windows = g_windows;
    for (Window *window : windows) {
        if (std::find(g_windows.begin(), g_windows.end(), window) !=
                g_windows.end() &&
            window->PreTranslate(message)) {
            return true;
        }
    }
    return false;
}

bool Window::PreTranslate(const MSG &message) {
    if ((message.message == WM_KEYDOWN || message.message == WM_SYSKEYDOWN) &&
        HandleKey(message)) {
        return true;
    }
    return WheelPopupFor(message) || DismissPopupFor(message) ||
           DismissOverlayFor(message);
}

IRawElementProviderSimple *Window::AutomationRoot() {
    if (_automationRoot == nullptr) {
        _automationRoot = CreateRootProvider(this);
    }
    return _automationRoot;
}

void Window::Forget(const Widget *widget) {
    for (Window *window : g_windows) {
        if (window->_hovered == widget) {
            window->_hovered = nullptr;
        }
        if (window->_pressed == widget) {
            window->_pressed = nullptr;
        }
        if (window->_focused == widget) {
            window->_focused = nullptr;
            // Its own window may have taken the keyboard focus along; the
            // next frame, past the teardown, gives it back to the window.
            window->Invalidate();
        }
        if (window->_unhovered == widget) {
            window->_unhovered = nullptr;
        }
    }
}

LRESULT CALLBACK Window::Proc(HWND hwnd, UINT message, WPARAM wParam,
                              LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto *create = reinterpret_cast<CREATESTRUCTW *>(lParam);
        auto *created = static_cast<Window *>(create->lpCreateParams);
        created->_hwnd = hwnd;
        created->_dpi = GetDpiForWindow(hwnd);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(created));
    }
    auto *window =
        reinterpret_cast<Window *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (window == nullptr) {
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    if (message == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        window->_hwnd = nullptr;
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    return window->Handle(message, wParam, lParam);
}

LRESULT Window::Handle(UINT message, WPARAM wParam, LPARAM lParam) {
    LRESULT result = 0;
    if (!DrawsCaptionButtons() &&
        DwmDefWindowProc(_hwnd, message, wParam, lParam, &result)) {
        return result;
    }
    if (OnMessage(message, wParam, lParam, result)) {
        return result;
    }
    switch (message) {
    case WM_NCCALCSIZE:
        if (wParam) {
            auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(lParam);
            LONG top = params->rgrc[0].top;
            DefWindowProcW(_hwnd, message, wParam, lParam);
            // All the way up, maximized too, though the window then hangs its
            // frame off the monitor's edge: DWM finds its caption buttons
            // only in a client area that starts at the window's top.
            params->rgrc[0].top = top;
            return 0;
        }
        break;
    case WM_NCHITTEST:
        return HitTestFrame(lParam);
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        BeginPaint(_hwnd, &paint);
        EndPaint(_hwnd, &paint);
        RenderNow();
        return 0;
    }
    case c_RenderMessage:
        if (_renderQueued) {
            RenderNow();
        }
        return 0;
    case WM_SIZE:
        ClosePopup();
        // RenderNow's IsIconic misses the minimize's own WM_SIZE, which would
        // lay the tree out at 0x0.
        if (wParam == SIZE_MINIMIZED) {
            return 0;
        }
        _layoutDirty = true;
        RenderNow();
        return 0;
    case WM_GETMINMAXINFO: {
        auto *info = reinterpret_cast<MINMAXINFO *>(lParam);
        info->ptMinTrackSize = {
            static_cast<LONG>(static_cast<float>(minimumSize.cx) * Scale()),
            static_cast<LONG>(static_cast<float>(minimumSize.cy) * Scale())};
        return 0;
    }
    case WM_DPICHANGED: {
        _dpi = HIWORD(wParam);
        OnDpiChanged();
        if (_root != nullptr) {
            ForEachWidget(_root.get(),
                          [](Widget *widget) { widget->OnDpiChanged(); });
        }
        const auto *suggested = reinterpret_cast<const RECT *>(lParam);
        SetWindowPos(_hwnd, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        Relayout();
        return 0;
    }
    case WM_ACTIVATE: {
        // It starts true.
        const bool wasActive = _active;
        _active = LOWORD(wParam) != WA_INACTIVE;
        if (!_active) {
            ClosePopup();
            CancelTooltip();
        } else if (!wasActive) {
            OnReturn();
        }
        Invalidate();
        break;
    }
    case WM_SETFOCUS:
        // As a dialog does: however the frame came by the focus, such as on
        // activation or a restore, a focused widget's own window takes it
        // while it shows; a hidden one would scroll the page back to it.
        KeepFocusAvailable();
        if (_focused != nullptr && IsWindowVisible(_focused->FocusWindow())) {
            ::SetFocus(_focused->FocusWindow());
            return 0;
        }
        break;
    case WM_SYSCOMMAND:
        // Alt or F10 alone would enter menu mode, which has no menu bar to
        // show and holds the mouse until the next click, and Alt with a
        // letter would look for one and beep; Alt+Space still opens the
        // system menu.
        if ((wParam & 0xFFF0) == SC_KEYMENU && lParam != L' ') {
            return 0;
        }
        break;
    case WM_MOVE:
        ClosePopup();
        // A pending layout places them as it draws.
        if (!IsIconic(_hwnd) && !_layoutDirty) {
            PlaceChildWindows();
        }
        break;
    case WM_MOUSEMOVE:
        OnPointerMove(lParam);
        return 0;
    case WM_NCMOUSEMOVE:
    case WM_NCMOUSELEAVE:
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONUP:
        if (OnCaptionMessage(message, wParam)) {
            return 0;
        }
        break;
    case WM_MOUSELEAVE:
        CancelTooltip();
        if (_pressed == nullptr) {
            _hovered = nullptr;
        }
        Invalidate();
        return 0;
    case WM_SETCURSOR:
        // Arrives ahead of the WM_MOUSEMOVE, so the hit is taken afresh.
        if (LOWORD(lParam) == HTCLIENT) {
            POINT pointer;
            GetCursorPos(&pointer);
            ScreenToClient(_hwnd, &pointer);
            D2D1_POINT_2F point = ToEpx(pointer);
            Widget *hit = WidgetAt(point);
            if (LPCWSTR cursor = hit != nullptr
                                     ? hit->Cursor(ToLocal(hit, point))
                                     : nullptr) {
                SetCursor(LoadCursorW(nullptr, cursor));
                return TRUE;
            }
        }
        break;
    case WM_LBUTTONDOWN:
        OnButtonDown(lParam);
        return 0;
    case WM_LBUTTONUP:
        OnButtonUp(lParam);
        return 0;
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        if (_root != nullptr &&
            _root->PressDismissesOverlay(ToEpx(lParam), false)) {
            _root->DismissOverlay();
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        if (_pressed != nullptr && reinterpret_cast<HWND>(lParam) != _hwnd) {
            Widget *pressed = _pressed;
            _pressed = nullptr;
            pressed->OnRelease(false);
        }
        Invalidate();
        return 0;
    case WM_MOUSEWHEEL:
        OnWheel(wParam, lParam);
        return 0;
    case WM_TIMER:
        if (wParam == c_AnimationTimer) {
            Tick();
            return 0;
        }
        if (wParam == c_TooltipTimer) {
            KillTimer(_hwnd, c_TooltipTimer);
            Widget *target = FindWidget(_tooltipTarget);
            if (target != nullptr && target == _hovered && !PopupOpen() &&
                _pressed == nullptr) {
                ShowTooltip(target);
            }
            return 0;
        }
        break;
    case WM_COMMAND:
        if (Widget *owner = ChildOwner(reinterpret_cast<HWND>(lParam))) {
            owner->OnChildCommand(HIWORD(wParam));
            return 0;
        }
        break;
    case WM_GETOBJECT:
        if (static_cast<long>(lParam) == static_cast<long>(UiaRootObjectId)) {
            return UiaReturnRawElementProvider(_hwnd, wParam, lParam,
                                               AutomationRoot());
        }
        break;
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
        OnSettingChange(message, wParam, lParam);
        break;
    case WM_DESTROY:
        ClosePopup();
        CancelTooltip();
        _root.reset();
        UiaReturnRawElementProvider(_hwnd, 0, 0, nullptr);
        OnDestroyed();
        return 0;
    }
    return DefWindowProcW(_hwnd, message, wParam, lParam);
}

void Window::ApplyFrame() {
    BOOL dark = DarkFrame();
    DwmSetWindowAttribute(_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark,
                          sizeof(dark));
    DWM_SYSTEMBACKDROP_TYPE backdrop = Backdrop();
    DwmSetWindowAttribute(_hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop,
                          sizeof(backdrop));
    MARGINS margins{-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(_hwnd, &margins);
    WTA_OPTIONS caption{WTNCA_NODRAWICON, WTNCA_NODRAWICON};
    SetWindowThemeAttribute(_hwnd, WTA_NONCLIENT, &caption, sizeof(caption));
}

void Window::RenderNow() {
    _renderQueued = false;
    // Minimized, the client is empty: the layout and the frame wait for the
    // restore.
    if (IsIconic(_hwnd)) {
        return;
    }
    if (_layoutDirty) {
        _layoutDirty = false;
        if (_root != nullptr) {
            _root->Arrange(ClientWidth(), ClientHeight());
        }
    }
    KeepFocusAvailable();
    PlaceChildWindows();
    _surface.Render(_dpi, [this](Canvas &canvas) {
        canvas.PushOffset(0, static_cast<float>(ContentTop()) / Scale());
        DrawBackground(canvas);
        if (_root != nullptr) {
            _root->Draw(canvas);
            DrawFocus(canvas);
        }
        canvas.PopOffset();
    });
}

void Window::DrawFocus(Canvas &canvas) const {
    if (!_focusVisible || _focused == nullptr ||
        _focused->FocusWindow() != nullptr ||
        (_popup != nullptr && _popup->Anchor() == _focused)) {
        return;
    }
    std::optional<D2D1_RECT_F> clip = ClipOf(_focused);
    if (clip) {
        canvas.PushClip(*clip);
    }
    DrawFocusRing(canvas, ToWindow(_focused, _focused->FocusBounds()),
                  _focused->FocusRadius());
    if (clip) {
        canvas.PopClip();
    }
}

void Window::PlaceChildWindows() {
    if (_root != nullptr) {
        ForEachWidget(_root.get(), [](Widget *widget) { widget->OnPlaced(); });
    }
}

void Window::Tick() {
    auto now = std::chrono::steady_clock::now();
    float elapsed = std::min(
        50.0f,
        std::chrono::duration<float, std::milli>(now - _lastTick).count());
    _lastTick = now;
    bool running = false;
    if (_root != nullptr) {
        ForEachWidget(_root.get(), [&](Widget *widget) {
            running = widget->Animate(elapsed) || running;
        });
    }
    RenderNow();
    if (!running) {
        KillTimer(_hwnd, c_AnimationTimer);
        _animating = false;
    }
}

LRESULT Window::HitTestFrame(LPARAM lParam) {
    LRESULT hit = DefWindowProcW(_hwnd, WM_NCHITTEST, 0, lParam);
    if (hit != HTCLIENT) {
        return hit;
    }
    POINT pixel{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    ScreenToClient(_hwnd, &pixel);
    if (!IsZoomed(_hwnd) && pixel.y < ResizeBorder()) {
        return HTTOP;
    }
    D2D1_POINT_2F point = ToEpx(pixel);
    // Reported as caption buttons, so the maximize one still offers the
    // snap layouts.
    if (LRESULT button = CaptionButtonAt(point)) {
        return button;
    }
    if (point.y < titleBarHeight) {
        return WidgetAt(point) != nullptr ? HTCLIENT : HTCAPTION;
    }
    return HTCLIENT;
}

LRESULT Window::CaptionButtonAt(D2D1_POINT_2F point) const {
    if (!DrawsCaptionButtons() || point.y < 0 || point.y >= titleBarHeight) {
        return 0;
    }
    float fromRight = ClientWidth() - point.x;
    if (fromRight < 0 || fromRight >= 3 * captionButtonWidth) {
        return 0;
    }
    const LRESULT codes[] = {HTCLOSE, HTMAXBUTTON, HTMINBUTTON};
    return codes[static_cast<int>(fromRight / captionButtonWidth)];
}

void Window::SetCaptionHot(LRESULT code) {
    if (code != _captionHot) {
        _captionHot = code;
        Invalidate();
    }
}

// The caption buttons the window draws itself; true when it took the
// message.
bool Window::OnCaptionMessage(UINT message, WPARAM wParam) {
    switch (message) {
    case WM_NCMOUSEMOVE:
        if (DrawsCaptionButtons()) {
            SetCaptionHot(IsCaptionButton(wParam) ? static_cast<LRESULT>(wParam)
                                                  : 0);
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE | TME_NONCLIENT,
                                  _hwnd, 0};
            TrackMouseEvent(&track);
        }
        return false;
    case WM_NCMOUSELEAVE:
        _captionHeld = 0;
        SetCaptionHot(0);
        return false;
    case WM_NCLBUTTONDOWN:
        // The window's own tracking would draw classic buttons; the drawn
        // ones act on release instead.
        if (DrawsCaptionButtons() && IsCaptionButton(wParam)) {
            _captionHeld = static_cast<LRESULT>(wParam);
            Invalidate();
            return true;
        }
        return false;
    case WM_NCLBUTTONUP: {
        if (_captionHeld == 0) {
            return false;
        }
        LRESULT held = _captionHeld;
        _captionHeld = 0;
        Invalidate();
        if (static_cast<LRESULT>(wParam) == held) {
            if (held == HTMINBUTTON) {
                ShowWindow(_hwnd, SW_MINIMIZE);
            } else if (held == HTMAXBUTTON) {
                ShowWindow(_hwnd, IsZoomed(_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            } else {
                PostMessageW(_hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
            }
        }
        return true;
    }
    }
    return false;
}

void Window::OnPointerMove(LPARAM lParam) {
    D2D1_POINT_2F point = ToEpx(lParam);
    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, _hwnd, 0};
    TrackMouseEvent(&track);
    SetCaptionHot(0);
    if (_pressed != nullptr && _pressed->Draggable()) {
        _pressed->OnDrag(ToLocal(_pressed, point));
    }
    Widget *hit = WidgetAt(point);
    if (_unhoveredAt && *_unhoveredAt == lParam && hit == _unhovered) {
        hit = nullptr;
    } else {
        _unhovered = nullptr;
        _unhoveredAt.reset();
    }
    if (hit != nullptr) {
        hit->OnHover(ToLocal(hit, point));
    }
    if (hit != _hovered) {
        CancelTooltip();
        if (hit != nullptr && !hit->TooltipText().empty() && !PopupOpen() &&
            _pressed == nullptr) {
            _tooltipTarget = hit->id;
            SetTimer(_hwnd, c_TooltipTimer, c_TooltipDelay, nullptr);
        }
        _hovered = hit;
        Invalidate();
    }
}

void Window::OnButtonDown(LPARAM lParam) {
    CancelTooltip();
    D2D1_POINT_2F point = ToEpx(lParam);
    if (_root != nullptr && _root->PressDismissesOverlay(point, true)) {
        _root->DismissOverlay();
        return;
    }
    SetCapture(_hwnd);
    Widget *hit = WidgetAt(point);
    _pressed = hit;
    _hovered = hit;
    if (hit != nullptr) {
        if (hit->Focusable()) {
            SetFocusWidget(hit, false);
        }
        hit->OnPress(ToLocal(hit, point));
    } else {
        SetFocusWidget(nullptr, false);
    }
    Invalidate();
}

void Window::OnButtonUp(LPARAM lParam) {
    D2D1_POINT_2F point = ToEpx(lParam);
    Widget *pressed = _pressed;
    _pressed = nullptr;
    ReleaseCapture();
    // The release may rebuild the tree, the pressed widget with it.
    int pressedId = pressed != nullptr ? pressed->id : 0;
    if (pressed != nullptr) {
        pressed->OnRelease(WidgetAt(point) == pressed);
    }
    _hovered = WidgetAt(point);
    pressed = FindWidget(pressedId);
    if (pressed != nullptr && _hovered == pressed &&
        !pressed->KeepsHoverAfterRelease()) {
        _hovered = nullptr;
        _unhovered = pressed;
        _unhoveredAt = lParam;
    }
    Invalidate();
}

void Window::OnWheel(WPARAM wParam, LPARAM lParam) {
    int delta = GET_WHEEL_DELTA_WPARAM(wParam);
    POINT pointer{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    ScreenToClient(_hwnd, &pointer);
    Widget *hit = WidgetAt(ToEpx(pointer));
    for (Widget *widget = hit != nullptr ? hit : _root.get(); widget != nullptr;
         widget = widget->parent) {
        if (widget->OnWheel(delta)) {
            break;
        }
    }
}

void Window::OnSettingChange(UINT message, WPARAM wParam, LPARAM lParam) {
    NoteThemeNotification(message, wParam);
    // A high contrast theme changes the system colors as it comes or goes.
    if (message != WM_SYSCOLORCHANGE && wParam != SPI_SETHIGHCONTRAST &&
        (lParam == 0 || std::wstring_view(reinterpret_cast<const wchar_t *>(
                            lParam)) != L"ImmersiveColorSet")) {
        return;
    }
    OnThemeChanged();
    ApplyFrame();
    if (_root != nullptr) {
        ForEachWidget(_root.get(),
                      [](Widget *widget) { widget->OnThemeChanged(); });
    }
    Invalidate();
}

bool Window::HandleKey(const MSG &message) {
    Widget *child = nullptr;
    if (message.hwnd != _hwnd) {
        child = ChildOwner(message.hwnd);
        if (child == nullptr) {
            return false;
        }
    }
    UINT key = static_cast<UINT>(message.wParam);
    // With Alt held only the arrow keys are the widgets', for a combo box's
    // list; the keypad's, not extended, type Alt codes. The rest, such as
    // Alt+F4 and Alt+Space, is the system's, and closes a popup first.
    WORD flags = HIWORD(message.lParam);
    bool alt = message.message == WM_SYSKEYDOWN && (flags & KF_ALTDOWN) != 0;
    // What the widgets see, AltGr and Ctrl+Alt too.
    bool altHeld = GetKeyState(VK_MENU) < 0;
    bool arrow = (key == VK_UP || key == VK_DOWN) && (flags & KF_EXTENDED) != 0;
    if (alt && !arrow) {
        ClosePopup();
        return false;
    }
    // A held Enter or Space acts once, or its repeats would confirm what the
    // first press opened; an edit takes them as typing.
    bool repeat = (flags & KF_REPEAT) != 0;
    if (repeat && (key == VK_RETURN || key == VK_SPACE) &&
        (_popup != nullptr || child == nullptr)) {
        return true;
    }
    CancelTooltip();
    if (_popup != nullptr && _popup->OnKey(key, altHeld)) {
        return true;
    }
    if (key == VK_ESCAPE && _root != nullptr && _root->DismissOverlay()) {
        return true;
    }
    if (key == VK_TAB) {
        MoveFocus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
        return true;
    }
    if (child != nullptr) {
        return child->OnChildKey(key);
    }
    // A key that finds the focus gone only moves it on.
    if (KeepFocusAvailable()) {
        return true;
    }
    if (_focused != nullptr) {
        if (_focused->OnKey(key, altHeld) || MoveInArrowGroup(key)) {
            _focusVisible = true;
            Invalidate();
            return true;
        }
        if (key == VK_RETURN || key == VK_SPACE) {
            _focusVisible = true;
            _focused->Activate();
            Invalidate();
            return true;
        }
    }
    for (Widget *widget = _focused != nullptr ? _focused->parent : _root.get();
         widget != nullptr; widget = widget->parent) {
        if (widget->OnDescendantKey(key)) {
            return true;
        }
    }
    return false;
}

// With the wheel set to go to the focus, turning it over the popup sends it
// here, or to a child window.
bool Window::WheelPopupFor(const MSG &message) {
    if (message.message != WM_MOUSEWHEEL || _popup == nullptr ||
        message.hwnd == _popup->Hwnd() ||
        WindowFromPoint(message.pt) != _popup->Hwnd()) {
        return false;
    }
    _popup->OnWheel(GET_WHEEL_DELTA_WPARAM(message.wParam));
    return true;
}

// Popups dismiss on any click outside them; a click on the control that
// opened the popup only closes it.
bool Window::DismissPopupFor(const MSG &message) {
    if (_popup == nullptr || message.hwnd == _popup->Hwnd()) {
        return false;
    }
    if (message.message != WM_LBUTTONDOWN &&
        message.message != WM_RBUTTONDOWN &&
        message.message != WM_NCLBUTTONDOWN &&
        message.message != WM_NCRBUTTONDOWN) {
        return false;
    }
    Widget *anchor = _popup->Anchor();
    ClosePopup();
    if (message.hwnd == _hwnd && message.message == WM_LBUTTONDOWN) {
        return WidgetAt(ToEpx(message.lParam)) == anchor;
    }
    return false;
}

// An overlay closes on a press anywhere off it: the child windows swallow
// the press, the frame keeps it for dragging.
bool Window::DismissOverlayFor(const MSG &message) {
    if (_root == nullptr) {
        return false;
    }
    switch (message.message) {
    case WM_NCLBUTTONDOWN:
    case WM_NCRBUTTONDOWN:
        if (message.hwnd == _hwnd) {
            _root->DismissOverlay();
        }
        return false;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        return ChildOwner(message.hwnd) != nullptr && _root->DismissOverlay();
    }
    return false;
}

Widget *Window::ChildOwner(HWND child) const {
    if (child == nullptr || _root == nullptr) {
        return nullptr;
    }
    Widget *owner = nullptr;
    ForEachWidget(_root.get(), [&](Widget *widget) {
        if (owner == nullptr && widget->FocusWindow() == child) {
            owner = widget;
        }
    });
    return owner;
}

int Window::ResizeBorder() const {
    UINT dpi = GetDpiForWindow(_hwnd);
    return GetSystemMetricsForDpi(SM_CYFRAME, dpi) +
           GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

} // namespace MacishType::Windows
