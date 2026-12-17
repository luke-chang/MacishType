#include "NavigationView.h"

#include <algorithm>

#include "../Look/Metrics.h"
#include "../Look/Motion.h"
#include "../Look/NavigationLook.h"
#include "../UIStrings.h"
#include "NavItem.h"
#include "PaneToggle.h"

namespace MacishType::Windows {

namespace {

constexpr float c_ViewportTop = 72;
// Where a header stands in for the title.
constexpr float c_HeaderTop = 20;
// NavigationView keeps its pane docked from this window width up.
constexpr float c_NarrowWidth = 800;
// The TitleBar control's pane button, and how far it pushes the title.
constexpr D2D1_RECT_F c_ToggleRect{2, 1, 42, 29};
constexpr float c_ToggleTitleShift = 32;

} // namespace

NavigationView::NavigationView(std::unique_ptr<NavigationPane> pane,
                               float paneWidth)
    : _paneWidth(paneWidth) {
    // Qualified, as PaneToggle() is the member that hands the button out.
    std::wstring toggleName = LoadResourceString(IDS_UI_TOGGLE_NAVIGATION);
    Add(std::make_unique<Windows::PaneToggle>(
        L'\xE700', toggleName, [this] { TogglePane(); }, toggleName));
    Add(std::move(pane));
    Add(std::make_unique<ScrollViewer>());
}

void NavigationView::Arrange(float width, float height) {
    bool narrow = width < c_NarrowWidth;
    if (narrow != _narrow) {
        _narrow = narrow;
        _paneOpen = false;
        _paneDuration = 0;
        _paneShift = narrow ? -_paneWidth : 0;
        // The pane folds into its button, which takes its focus, as on
        // ClosePane.
        Window *window = OwnerWindow();
        Widget *focused = window != nullptr ? window->FocusedWidget() : nullptr;
        if (narrow && focused != nullptr && IsWithin(focused, Pane())) {
            window->SetFocusWidget(PaneToggle(), window->FocusVisible());
        }
        RaiseStructureChanged(window);
    }
    bounds = D2D1::RectF(0, 0, width, height);
    PaneToggle()->bounds = c_ToggleRect;
    Pane()->Layout(0, Look::c_TitleBarHeight, _paneWidth);
    D2D1_RECT_F column = ContentColumn();
    float top = Look::c_TitleBarHeight + c_ViewportTop;
    if (Widget *header = Header()) {
        top = Look::c_TitleBarHeight + c_HeaderTop;
        top += header->Layout(column.left, top, column.right - column.left);
    }
    Scroller().Arrange(D2D1::RectF(_narrow ? 0 : _paneWidth, top, width,
                                   height),
                       column.left, column.right - column.left);
}

void NavigationView::Draw(Canvas &canvas) {
    if (!_narrow) {
        DrawChild(canvas, Pane());
        Look::DrawPaneEdge(canvas, _paneWidth, bounds.bottom);
    }
    if (Widget *header = Header()) {
        header->Draw(canvas);
    } else {
        D2D1_RECT_F column = ContentColumn();
        // WinUI's title sits 2 lower than its 20 margin and the font metrics
        // give.
        float titleTop = Look::c_TitleBarHeight + 22;
        canvas.Text(_title, Look::Font(_titleLanguage).title.Get(),
                    D2D1::RectF(column.left, titleTop, column.right,
                                titleTop + 40),
                    Look::Colors().textPrimary);
    }
    // Drawn unclipped, as the overlay paints over the page with its rounded
    // corners; the page's square clip is for its child windows, its focus
    // ring and UI Automation.
    Scroller().Draw(canvas);
    // SplitView's overlay: the pane slides over the page.
    if (OverlayRight() > 0) {
        D2D1_POINT_2F shift = ChildOffset(Pane());
        canvas.PushOffset(shift.x, shift.y);
        Look::DrawOverlayPane(canvas, _paneWidth, bounds.bottom);
        canvas.PopOffset();
        DrawChild(canvas, Pane());
    }
    // The window's title bar, over an overlaid pane that reaches the top and
    // under the pane button, the title moved past the button while it shows.
    if (Window *window = OwnerWindow()) {
        float shift = _narrow ? c_ToggleTitleShift : 0;
        window->DrawTitleBar(canvas, 14 + shift, _paneWidth + shift);
    }
    if (_narrow) {
        DrawChild(canvas, PaneToggle());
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

std::optional<D2D1_RECT_F>
NavigationView::ChildClip(const Widget *child) const {
    float right = OverlayRight();
    if ((child != &Scroller() && child != Header()) || right <= 0) {
        return std::nullopt;
    }
    return D2D1::RectF(right, -1e6f, 1e6f, 1e6f);
}

Widget *NavigationView::HitChildren(D2D1_POINT_2F point) {
    if (OverToggle(point)) {
        return PaneToggle();
    }
    if (_paneOpen) {
        // SplitView's light dismiss layer takes the pointer off the page.
        return OverOverlay(point) ? HitChild(Pane(), point) : nullptr;
    }
    if (!_narrow && point.x < _paneWidth) {
        return HitChild(Pane(), point);
    }
    if (Widget *header = Header()) {
        if (Widget *hit = HitChild(header, point)) {
            return hit;
        }
    }
    return HitChild(&Scroller(), point);
}

bool NavigationView::Animate(float) {
    if (_paneDuration <= 0) {
        return false;
    }
    float elapsed = std::chrono::duration<float, std::milli>(
                        std::chrono::steady_clock::now() - _paneStart)
                        .count();
    float t = std::min(1.0f, elapsed / _paneDuration);
    _paneShift = _paneFrom + (_paneTo - _paneFrom) * Look::PaneSlide(t);
    if (t >= 1) {
        _paneShift = _paneTo;
        _paneDuration = 0;
    }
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

void NavigationView::SetPane(std::unique_ptr<NavigationPane> pane) {
    Window *window = OwnerWindow();
    const auto *focused = window != nullptr
                              ? dynamic_cast<NavItem *>(window->FocusedWidget())
                              : nullptr;
    std::optional<std::wstring> focusedPage;
    if (focused != nullptr) {
        focusedPage = focused->pageId;
    }
    const bool keyboard = window != nullptr && window->FocusVisible();
    pane->parent = this;
    children[1] = std::move(pane);
    Replaced();
    if (focusedPage) {
        NavItem *item = Pane()->ItemOf(*focusedPage);
        window->SetFocusWidget(
            item != nullptr ? item : Pane()->ItemOf(Pane()->Selected()),
            keyboard);
    }
}

void NavigationView::SetHeader(std::unique_ptr<Widget> header) {
    header->parent = this;
    children.insert(children.begin() + 2, std::move(header));
}

void NavigationView::SetPage(std::unique_ptr<Widget> page, std::wstring title,
                             std::wstring titleLanguage, bool keepScroll) {
    _title = std::move(title);
    _titleLanguage = std::move(titleLanguage);
    Scroller().SetContent(std::move(page), keepScroll);
    Replaced();
}

void NavigationView::Replaced() {
    if (Window *window = OwnerWindow()) {
        window->Relayout();
        RaiseStructureChanged(window);
    }
}

void NavigationView::SlidePane(bool open) {
    _paneOpen = open;
    _paneFrom = _paneShift;
    _paneTo = open ? 0 : -_paneWidth;
    _paneStart = std::chrono::steady_clock::now();
    _paneDuration =
        open ? Look::c_PaneOpenMilliseconds : Look::c_PaneCloseMilliseconds;
    StartAnimation();
    RaiseStructureChanged(OwnerWindow());
}

float NavigationView::OverlayRight() const {
    return _narrow && _paneShift > -_paneWidth
               ? _paneWidth + _paneShift
               : 0;
}

bool NavigationView::OverOverlay(D2D1_POINT_2F point) const {
    return _paneOpen && point.y >= Look::c_TitleBarHeight &&
           point.x < _paneWidth + _paneShift;
}

bool NavigationView::OverToggle(D2D1_POINT_2F point) const {
    return _narrow && HitTest(PaneToggle(), point) != nullptr;
}

D2D1_RECT_F NavigationView::ContentColumn() const {
    float left = (_narrow ? 0 : _paneWidth) + 24;
    float right = bounds.right - 24;
    float width = std::min(1000.0f, right - left);
    left += (right - left - width) / 2;
    return D2D1::RectF(left, 0, left + width, 0);
}

} // namespace MacishType::Windows
