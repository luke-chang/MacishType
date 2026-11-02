#include "NavigationView.h"

#include <algorithm>

#include "../MacishTypeUI/Platform/Easing.h"

namespace MacishType::Windows {

namespace {

constexpr float c_ViewportTop = 72;
// NavigationView keeps its pane docked from this window width up.
constexpr float c_NarrowWidth = 800;
// The TitleBar control's pane button.
constexpr D2D1_RECT_F c_ToggleRect{2, 1, 42, 29};
constexpr float c_OverlayRadius = 8;
constexpr float c_PaneOpenMilliseconds = 350;
constexpr float c_PaneCloseMilliseconds = 120;

} // namespace

NavigationView::NavigationView(std::unique_ptr<Widget> paneToggle,
                               std::unique_ptr<Widget> pane) {
    Add(std::move(paneToggle));
    Add(std::move(pane));
    Add(std::make_unique<ScrollViewer>());
}

void NavigationView::Arrange(float width, float height) {
    bool narrow = width < c_NarrowWidth;
    if (narrow != _narrow) {
        _narrow = narrow;
        _paneOpen = false;
        _paneDuration = 0;
        _paneShift = narrow ? -c_PaneWidth : 0;
        // The focus leaves what the new layout hides.
        Window *window = OwnerWindow();
        Widget *focused = window != nullptr ? window->FocusedWidget() : nullptr;
        if (narrow && focused != nullptr && IsWithin(focused, Pane())) {
            window->SetFocusWidget(PaneToggle(), window->FocusVisible());
        } else if (!narrow && focused == PaneToggle()) {
            window->SetFocusWidget(nullptr, false);
        }
        RaiseStructureChanged(window);
    }
    bounds = D2D1::RectF(0, 0, width, height);
    PaneToggle()->bounds = c_ToggleRect;
    Pane()->Layout(0, c_TitleBarHeight, c_PaneWidth);
    D2D1_RECT_F column = ContentColumn();
    Scroller().Arrange(D2D1::RectF(_narrow ? 0 : c_PaneWidth,
                                   c_TitleBarHeight + c_ViewportTop, width,
                                   height),
                       column.left, column.right - column.left);
}

void NavigationView::Draw(Canvas &canvas) {
    if (!_narrow) {
        Pane()->Draw(canvas);
        if (HighContrast()) {
            DrawContrastPaneBorder(canvas);
        }
        DrawFocusWithin(canvas, Pane());
    }
    D2D1_RECT_F column = ContentColumn();
    // WinUI's title sits 2 lower than its 20 margin and the font metrics give.
    float titleTop = c_TitleBarHeight + 22;
    canvas.Text(_title, Font().title.Get(),
                D2D1::RectF(column.left, titleTop, column.right, titleTop + 40),
                Colors().textPrimary);
    Scroller().Draw(canvas);
    if (_narrow && _paneShift > -c_PaneWidth) {
        DrawOverlay(canvas);
    }
    if (drawTitleBar) {
        drawTitleBar(canvas);
    }
    if (_narrow) {
        PaneToggle()->Draw(canvas);
        DrawFocusWithin(canvas, PaneToggle());
    }
}

bool NavigationView::ShowsChild(const Widget *child) const {
    if (child == PaneToggle()) {
        return _narrow;
    }
    if (child == Pane()) {
        return !_narrow || _paneOpen;
    }
    return true;
}

D2D1_POINT_2F NavigationView::ChildOffset(const Widget *child) const {
    return child == Pane() ? D2D1::Point2F(_paneShift, 0) : D2D1::Point2F();
}

Widget *NavigationView::HitChildren(D2D1_POINT_2F point) {
    if (OverToggle(point)) {
        return PaneToggle();
    }
    if (_paneOpen) {
        // SplitView's light dismiss layer takes the pointer off the page.
        return OverOverlay(point)
                   ? HitTest(Pane(),
                             D2D1::Point2F(point.x - _paneShift, point.y))
                   : nullptr;
    }
    if (!_narrow && point.x < c_PaneWidth) {
        return HitTest(Pane(), point);
    }
    return HitTest(&Scroller(), point);
}

bool NavigationView::Animate(float) {
    if (_paneDuration <= 0) {
        return false;
    }
    float elapsed = std::chrono::duration<float, std::milli>(
                        std::chrono::steady_clock::now() - _paneStart)
                        .count();
    float t = std::min(1.0f, elapsed / _paneDuration);
    _paneShift = _paneFrom +
                 (_paneTo - _paneFrom) * CubicBezier(0.1f, 0.9f, 0.2f, 1.0f, t);
    if (t >= 1) {
        _paneShift = _paneTo;
        _paneDuration = 0;
    }
    // The text boxes keep out from under the pane.
    Scroller().Scrolled();
    return _paneDuration > 0;
}

bool NavigationView::OnWheel(int delta) {
    return _paneOpen || Scroller().OnWheel(delta);
}

bool NavigationView::OnDescendantKey(UINT key) {
    return !_paneOpen && Scroller().OnPageKey(key);
}

bool NavigationView::PressDismissesOverlay(D2D1_POINT_2F point,
                                           bool primary) const {
    return _paneOpen && !OverOverlay(point) && (primary || !OverToggle(point));
}

void NavigationView::OpenPane(bool keyboard) {
    Window *window = OwnerWindow();
    if (!_narrow || window == nullptr) {
        return;
    }
    window->ClosePopup();
    window->CancelTooltip();
    SlidePane(true);
    _paneKeyboard = keyboard;
    window->SetFocusWidget(
        FindFirst<Widget>(Pane(),
                          [](Widget *widget) { return widget->IsSelected(); }),
        keyboard);
}

bool NavigationView::ClosePane() {
    if (!_paneOpen) {
        return false;
    }
    SlidePane(false);
    if (Window *window = OwnerWindow()) {
        window->Unhover(Pane());
        Widget *focused = window->FocusedWidget();
        if (focused != nullptr && IsWithin(focused, Pane())) {
            window->SetFocusWidget(PaneToggle(), _paneKeyboard);
        }
    }
    Invalidate();
    return true;
}

void NavigationView::TogglePane() {
    if (_paneOpen) {
        ClosePane();
    } else if (Window *window = OwnerWindow()) {
        OpenPane(window->FocusVisible());
    }
}

void NavigationView::SetPane(std::unique_ptr<Widget> pane) {
    pane->parent = this;
    children[1] = std::move(pane);
}

void NavigationView::SetPage(std::unique_ptr<Widget> page, std::wstring title,
                             bool keepScroll) {
    _title = std::move(title);
    Scroller().SetContent(std::move(page), keepScroll);
}

void NavigationView::SlidePane(bool open) {
    _paneOpen = open;
    _paneFrom = _paneShift;
    _paneTo = open ? 0 : -c_PaneWidth;
    _paneStart = std::chrono::steady_clock::now();
    _paneDuration = open ? c_PaneOpenMilliseconds : c_PaneCloseMilliseconds;
    StartAnimation();
    RaiseStructureChanged(OwnerWindow());
}

float NavigationView::OverlayRight() const {
    return _narrow && _paneShift > -c_PaneWidth ? c_PaneWidth + _paneShift : 0;
}

bool NavigationView::OverOverlay(D2D1_POINT_2F point) const {
    return _paneOpen && point.y >= c_TitleBarHeight &&
           point.x < c_PaneWidth + _paneShift;
}

bool NavigationView::OverToggle(D2D1_POINT_2F point) const {
    return _narrow && HitTest(PaneToggle(), point) != nullptr;
}

D2D1_RECT_F NavigationView::ContentColumn() const {
    float left = (_narrow ? 0 : c_PaneWidth) + 24;
    float right = bounds.right - 24;
    float width = std::min(1000.0f, right - left);
    left += (right - left - width) / 2;
    return D2D1::RectF(left, 0, left + width, 0);
}

// SplitView's overlay: the pane slides over the page, clipped to the window.
// As on Settings it takes the window's whole height under the title bar's
// content and casts no shadow.
void NavigationView::DrawOverlay(Canvas &canvas) {
    float bottom = bounds.bottom;
    canvas.PushClip(D2D1::RectF(0, 0, bounds.right, bottom));
    canvas.PushOffset(_paneShift, 0);
    if (HighContrast()) {
        canvas.Fill(D2D1::RectF(0, 0, c_PaneWidth, bottom),
                    Colors().system.window);
        DrawContrastPaneBorder(canvas);
    } else {
        // SolidBackgroundFillColorBase, its right corners rounded; the left
        // ones sit off the window, the top just under the frame's edge.
        canvas.FillRounded(
            D2D1::RectF(-c_OverlayRadius, 1, c_PaneWidth, bottom),
            c_OverlayRadius,
            TheTheme().dark ? D2D1::ColorF(0x202020) : D2D1::ColorF(0xF3F3F3));
    }
    Pane()->Draw(canvas);
    DrawFocusWithin(canvas, Pane());
    canvas.PopOffset();
    canvas.PopClip();
}

// SplitView's high contrast pane border: the button text color down the
// pane's right edge, from just under the frame's top edge as on Settings.
void NavigationView::DrawContrastPaneBorder(Canvas &canvas) {
    canvas.Fill(D2D1::RectF(c_PaneWidth - 1, 4, c_PaneWidth, bounds.bottom),
                Colors().system.buttonText);
}

} // namespace MacishType::Windows
