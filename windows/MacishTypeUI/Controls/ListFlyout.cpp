#include "ListFlyout.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>

#include "../Look/Metrics.h"
#include "../Look/Motion.h"
#include "../Platform/D2DDevices.h"
#include "../Platform/DWriteHelpers.h"
#include "../Platform/UICompositor.h"

namespace MacishType::Windows {

namespace {

constexpr UINT_PTR c_ScrollTimer = 1;

} // namespace

ListFlyout::ListFlyout(const wchar_t *className)
    : FlyoutBase(className, Look::c_FlyoutRadius, Look::c_MenuShadow) {
    // The scrollbar's stay counts from the list having come in.
    _scroller.SetOpenHold(static_cast<float>(Look::c_ComboBoxReveal.count()) +
                          FlyoutScrollMetrics::c_RailOpenHoldMs);
}

void ListFlyout::Close() {
    if (!IsOpen()) {
        return;
    }
    _onChoose = nullptr;
    // Letting go of the capture, it may still set the timer.
    FlyoutBase::Close();
    StopTicking();
}

bool ListFlyout::OnKey(UINT key, bool) {
    int current = CurrentRow();
    switch (key) {
    case VK_ESCAPE:
    case VK_TAB:
        Close();
        return key == VK_ESCAPE;
    case VK_UP:
    case VK_DOWN: {
        int step = key == VK_DOWN ? 1 : -1;
        int next = NextEnabled(
            current >= 0 ? current
                         : (step > 0 ? -1 : static_cast<int>(_items.size())),
            step);
        if (next >= 0) {
            MoveTo(next);
        }
        return true;
    }
    case VK_RETURN:
    case VK_SPACE:
        Choose(current);
        return true;
    }
    return true;
}

void ListFlyout::OnWheel(int delta) {
    _scroller.Wheel(delta);
    FollowScroller();
}

bool ListFlyout::Begin(Window &owner, int anchorId,
                       std::vector<PopupItem> items, int selected,
                       bool keyboard, std::function<void(int)> onChoose) {
    owner.ClosePopup();
    owner.CancelTooltip();
    if (!Prepare(owner)) {
        return false;
    }
    SetAnchor(anchorId);
    _items = std::move(items);
    _selected = selected;
    _onChoose = std::move(onChoose);
    SetHover(!keyboard           ? -1
             : Enabled(selected) ? selected
                                 : NextEnabled(-1, 1),
             keyboard);
    return true;
}

void ListFlyout::ShowAt(float panelLeft, float panelTop, D2D1_SIZE_F panel,
                        int firstRow) {
    RowMetrics rows = Rows();
    RECT work = WorkArea();
    panel.width = std::min(
        panel.width, static_cast<float>(work.right - work.left) / Scale());
    panel.height = std::min(
        panel.height, static_cast<float>(work.bottom - work.top) / Scale());
    _scroller.SetExtent(rows.pitch * static_cast<float>(_items.size()),
                        panel.height - 2 * rows.padding);
    _scroller.Reset(rows.pitch * static_cast<float>(firstRow));
    PlaceOnWorkArea(panelLeft, panelTop, panel);
    _reveal.StopAnimation(L"TopInset");
    _reveal.StopAnimation(L"BottomInset");
    _reveal.TopInset(0);
    _reveal.BottomInset(0);
    StopReveal();
    Reveal();
    Open();
    FollowScroller();
}

void ListFlyout::OnCreated() {
    _reveal = UICompositor().CreateInsetClip();
    Root().Clip(_reveal);
    // The timer went with the window before.
    _ticking = false;
}

void ListFlyout::DrawContent(Canvas &canvas) {
    float scale = Scale();
    D2D1_RECT_F panel = Panel();
    _scroller.SetBounds(D2D1::RectF(panel.left * scale, panel.top * scale,
                                    panel.right * scale, panel.bottom * scale),
                        scale);
    bool scrolls = _scroller.Scrollable();
    if (scrolls) {
        canvas.PushRoundedClip(panel, Radius());
    }
    for (int i = 0; i < static_cast<int>(_items.size()); i++) {
        D2D1_RECT_F slot = SlotRect(i);
        if (slot.bottom > panel.top && slot.top < panel.bottom) {
            DrawRow(canvas, i);
        }
    }
    if (scrolls) {
        // The scroller draws in device pixels.
        canvas.PushTransform(D2D1::Matrix3x2F::Scale(1 / scale, 1 / scale));
        _scroller.Draw(canvas.Context(), Look::ScrollColors());
        canvas.PopTransform();
        canvas.PopRoundedClip();
    }
}

LRESULT ListFlyout::OnMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_TIMER && wParam == c_ScrollTimer) {
        Tick();
        return 0;
    }
    POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    switch (message) {
    case WM_MOUSEMOVE:
        _scroller.Move(point);
        break;
    case WM_MOUSELEAVE:
        _scroller.Leave();
        break;
    case WM_LBUTTONDOWN:
        if (_scroller.Press(point)) {
            SetCapture(Hwnd());
        }
        break;
    case WM_LBUTTONUP:
        if (_scroller.Release(point)) {
            ReleaseCapture();
        }
        break;
    case WM_CAPTURECHANGED:
        _scroller.DropPress();
        break;
    default:
        return FlyoutBase::OnMessage(message, wParam, lParam);
    }
    LRESULT result = FlyoutBase::OnMessage(message, wParam, lParam);
    FollowScroller();
    return result;
}

void ListFlyout::FollowScroller() {
    if (!IsOpen() || !_scroller.Scrollable()) {
        return;
    }
    if (_scroller.Stale()) {
        Render();
    }
    // Set again, a running timer would start its wait over.
    if (!_ticking) {
        _ticking = SetTimer(Hwnd(), c_ScrollTimer, 8, nullptr) != 0;
    }
}

void ListFlyout::Tick() {
    bool stale = false;
    bool busy = _scroller.Tick(&stale);
    // The rows go by under a pointer at rest, and the one it comes to be on
    // is hovered, unless the keyboard has the hover.
    if (stale && !KeyboardHover()) {
        if (std::optional<POINT> pointer = _scroller.TrackPointer()) {
            FlyoutBase::OnMessage(WM_MOUSEMOVE, 0,
                                  MAKELPARAM(pointer->x, pointer->y));
        }
    }
    if (_scroller.Stale()) {
        Render();
    }
    if (!busy) {
        StopTicking();
    }
}

void ListFlyout::StopTicking() {
    KillTimer(Hwnd(), c_ScrollTimer);
    _ticking = false;
}

void ListFlyout::MoveTo(int index) {
    SetHover(index, true);
    float pitch = Rows().pitch;
    _scroller.ScrollIntoView(pitch * static_cast<float>(index), pitch, true);
    _scroller.Activity();
    Render();
    FollowScroller();
}

std::pair<int, int> ListFlyout::RowsInView() const {
    RowMetrics rows = Rows();
    D2D1_RECT_F panel = Panel();
    float view = panel.bottom - panel.top - 2 * rows.padding;
    // A hair of room for the rounding of a list at rest on a row.
    float first = _scroller.Target() / rows.pitch;
    float last = (_scroller.Target() + view) / rows.pitch;
    return {static_cast<int>(std::ceil(first - 0.01f)),
            static_cast<int>(std::floor(last + 0.01f)) - 1};
}

bool ListFlyout::Enabled(int index) const {
    return index >= 0 && index < static_cast<int>(_items.size()) &&
           _items[static_cast<size_t>(index)].enabled;
}

bool ListFlyout::HasGlyphs() const {
    return std::any_of(_items.begin(), _items.end(),
                       [](const PopupItem &item) { return item.glyph; });
}

float ListFlyout::WidestText(std::wstring PopupItem::*field,
                             IDWriteTextFormat *format) const {
    float widest = 0;
    for (const auto &item : _items) {
        widest = std::max(widest, MeasureTextWidth(UIDevices().dwrite.Get(),
                                                   format, item.*field));
    }
    return widest;
}

D2D1_RECT_F ListFlyout::SlotRect(int index) const {
    RowMetrics rows = Rows();
    D2D1_RECT_F panel = Panel();
    // Whole pixels, or a list at rest between two would blur.
    float offset = std::round(_scroller.Offset() * Scale()) / Scale();
    float top = panel.top + rows.padding +
                rows.pitch * static_cast<float>(index) - offset;
    return D2D1::RectF(panel.left, top, panel.right, top + rows.pitch);
}

D2D1_RECT_F ListFlyout::RowRect(int index) const {
    RowMetrics rows = Rows();
    D2D1_RECT_F slot = SlotRect(index);
    return D2D1::RectF(slot.left + rows.side, slot.top + rows.inset,
                       slot.right - rows.side, slot.bottom - rows.inset);
}

int ListFlyout::PartAt(D2D1_POINT_2F point) const {
    // What is scrolled out of the panel is not there to point at, and the
    // scrollbar takes the pointer from the rows under it.
    if (!Contains(Panel(), point) || _scroller.HasPointer()) {
        return -1;
    }
    int index = static_cast<int>(
        std::floor((point.y - SlotRect(0).top) / Rows().pitch));
    D2D1_RECT_F row = RowRect(index);
    bool across = point.x >= row.left && point.x < row.right;
    return across && Enabled(index) ? index : -1;
}

void ListFlyout::Choose(int index) {
    if (index >= 0 && !Enabled(index)) {
        return;
    }
    auto onChoose = std::move(_onChoose);
    Close();
    if (onChoose && index >= 0) {
        onChoose(index);
    }
}

int ListFlyout::NextEnabled(int from, int step) const {
    int count = static_cast<int>(_items.size());
    for (int i = 1; i <= count; i++) {
        int index = ((from + step * i) % count + count) % count;
        if (Enabled(index)) {
            return index;
        }
    }
    return -1;
}

} // namespace MacishType::Windows
