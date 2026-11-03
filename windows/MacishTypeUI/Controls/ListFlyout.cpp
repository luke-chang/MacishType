#include "ListFlyout.h"

#include <algorithm>

#include "../Look/Metrics.h"
#include "../Platform/D2DDevices.h"
#include "../Platform/DWriteHelpers.h"
#include "../Platform/UICompositor.h"

namespace MacishType::Windows {

ListFlyout::ListFlyout(const wchar_t *className)
    : Popup(className, Look::c_MenuShadowMargin, Look::c_FlyoutRadius) {}

void ListFlyout::Close() {
    if (!IsOpen()) {
        return;
    }
    _onChoose = nullptr;
    Popup::Close();
}

bool ListFlyout::OnKey(UINT key) {
    switch (key) {
    case VK_ESCAPE:
    case VK_TAB:
        Close();
        return key == VK_ESCAPE;
    case VK_UP:
    case VK_DOWN: {
        int from = _hovered >= 0 ? _hovered : _selected;
        int step = key == VK_DOWN ? 1 : -1;
        int next = NextEnabled(
            from >= 0 ? from
                      : (step > 0 ? -1 : static_cast<int>(_items.size())),
            step);
        if (next >= 0) {
            _hovered = next;
            _keyboard = true;
            Render();
        }
        return true;
    }
    case VK_RETURN:
    case VK_SPACE:
        Choose(_hovered >= 0 ? _hovered : _selected);
        return true;
    }
    return true;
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
    _keyboard = keyboard;
    _hovered = !keyboard           ? -1
               : Enabled(selected) ? selected
                                   : NextEnabled(-1, 1);
    _pressed = -1;
    return true;
}

void ListFlyout::ShowAt(float panelLeft, float panelTop, D2D1_SIZE_F panel) {
    PlaceOnWorkArea(panelLeft, panelTop, panel);
    _reveal.StopAnimation(L"TopInset");
    _reveal.StopAnimation(L"BottomInset");
    _reveal.TopInset(0);
    _reveal.BottomInset(0);
    StopReveal();
    Reveal();
    Open();
}

void ListFlyout::OnCreated() {
    _reveal = UICompositor().CreateInsetClip();
    Root().Clip(_reveal);
}

void ListFlyout::Draw(Canvas &canvas) {
    Look::DrawFlyoutFrame(canvas, Panel(), Look::c_FlyoutRadius, Extent(),
                          Look::c_MenuShadow);
    for (int i = 0; i < static_cast<int>(_items.size()); i++) {
        DrawRow(canvas, i);
    }
}

LRESULT ListFlyout::OnMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_LBUTTONDOWN:
        _pressed = ItemAt(lParam);
        if (_pressed >= 0) {
            SetCapture(Hwnd());
            _hovered = _pressed;
            _keyboard = false;
            Render();
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (_pressed >= 0) {
            _pressed = -1;
            Render();
        }
        return 0;
    case WM_MOUSEMOVE: {
        int index = ItemAt(lParam);
        // While a row is held, no other row reacts.
        if (_pressed >= 0 && index != _pressed) {
            index = -1;
        }
        if (index != _hovered || _keyboard) {
            _hovered = index;
            _keyboard = false;
            Render();
        }
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, Hwnd(), 0};
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        _hovered = -1;
        Render();
        return 0;
    case WM_LBUTTONUP: {
        int pressed = _pressed;
        _pressed = -1;
        if (GetCapture() == Hwnd()) {
            ReleaseCapture();
        }
        int index = ItemAt(lParam);
        if (index >= 0 && index == pressed) {
            Choose(index);
        } else {
            _hovered = index;
            Render();
        }
        return 0;
    }
    }
    return Popup::OnMessage(message, wParam, lParam);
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
    float top =
        panel.top + rows.padding + rows.pitch * static_cast<float>(index);
    return D2D1::RectF(panel.left, top, panel.right, top + rows.pitch);
}

D2D1_RECT_F ListFlyout::RowRect(int index) const {
    RowMetrics rows = Rows();
    D2D1_RECT_F slot = SlotRect(index);
    return D2D1::RectF(slot.left + rows.side, slot.top + rows.inset,
                       slot.right - rows.side, slot.bottom - rows.inset);
}

int ListFlyout::ItemAt(LPARAM lParam) const {
    D2D1_POINT_2F point = ToEpx(lParam);
    for (int i = 0; i < static_cast<int>(_items.size()); i++) {
        D2D1_RECT_F row = RowRect(i);
        D2D1_RECT_F slot = SlotRect(i);
        // The fill's width across the slot's height.
        if (Contains(D2D1::RectF(row.left, slot.top, row.right, slot.bottom),
                     point)) {
            return Enabled(i) ? i : -1;
        }
    }
    return -1;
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
