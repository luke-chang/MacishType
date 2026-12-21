#include "ContextMenuPanel.h"

#include <windowsx.h>

#include <algorithm>
#include <optional>
#include <string>

#include "../../Common/HostLocale.h"
#include "ContextMenuMetrics.h"
#include "FlyoutDrawing.h"

namespace MacishType::Windows {

namespace M = ContextMenuMetrics;
using Microsoft::WRL::ComPtr;

namespace {

// Segoe Fluent Icons' CheckMark.
constexpr wchar_t c_CheckGlyph = 0xE73E;

} // namespace

ContextMenuPanel::ContextMenuPanel(EventSink sink) : _sink(std::move(sink)) {}

ResolvedFlyoutTheme ContextMenuPanel::ThemeFor(ThemeMode mode) const {
    return ResolveMenuTheme(mode);
}

// Everything hanging off the old handle goes with it: the shield posts its
// dismiss there, and the formats bake the DPI the window comes up with.
bool ContextMenuPanel::OnWindowCreated() {
    _shield = std::make_unique<FlyoutShield>(Window(), c_DismissMessage);
    return CreateFormats();
}

bool ContextMenuPanel::CreateFormats() {
    float scale = Scale();
    if (!MakeTextFormat(DWrite(), L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL,
                        M::c_TitleSize * scale, c_HostLocale, _titleFormat) ||
        !MakeTextFormat(DWrite(), L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL,
                        M::c_AcceleratorSize * scale, c_HostLocale,
                        _acceleratorFormat) ||
        !MakeTextFormat(DWrite(), L"Segoe Fluent Icons",
                        DWRITE_FONT_WEIGHT_NORMAL, M::c_CheckSize * scale,
                        c_HostLocale, _checkFormat) ||
        !InkBox(DWrite(), _checkFormat.Get(), std::wstring(1, c_CheckGlyph),
                &_checkInk)) {
        return false;
    }
    // A label too long for the panel is cut off, never wrapped.
    _titleFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    _acceleratorFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
    return true;
}

void ContextMenuPanel::Show(ContextMenuSnapshot snapshot) {
    _snapshot = std::move(snapshot);
    if (!EnsureWindow()) {
        // No menu, but the owner has to hear that none is up, or the TIP
        // keeps taking keys for it.
        Emit(ContextMenuEvent::Closed, {});
        return;
    }
    RefreshMaterial(_snapshot.themeMode);
    Reposition(_snapshot.anchor);
    _hoverRow = -1;
    _pressedRow = -1;
    _focusRow = -1;
    _scroller.Reset();
    // The rows may have changed under a press in progress.
    ReleaseMouse();
    bool entering = !_shown;
    if (entering) {
        _slideOffset = SlideDistance();
    }
    // Drawn before it is shown, so the first frame on screen is the panel.
    Render();
    _shield->Show();
    Raise(true);
    _shown = true;
    if (entering) {
        _sliding = true;
        _slideStart = FlyoutClock::now();
    }
    // In a menu already up, the scrollbar came back with the new rows and has
    // its fade ahead of it.
    StartTicking();
}

void ContextMenuPanel::Key(FlyoutKey key) {
    if (!_shown) {
        return;
    }
    switch (key) {
    case FlyoutKey::Down:
        MoveFocus(1);
        break;
    case FlyoutKey::Up:
        MoveFocus(-1);
        break;
    case FlyoutKey::Left:
    case FlyoutKey::Right:
    case FlyoutKey::Tab:
        // Nothing to move to sideways without submenus: the ring comes up
        // on the first row and the key is ignored after that.
        if (_focusRow < 0) {
            MoveFocus(1);
        }
        break;
    case FlyoutKey::Enter:
        Choose(_focusRow);
        break;
    case FlyoutKey::Escape:
        Close();
        break;
    case FlyoutKey::ChordNext:
    case FlyoutKey::ChordReleased:
        break;
    }
}

void ContextMenuPanel::Dismiss() { Close(); }

// Nothing to slide out: the stock menu is gone on the next frame. Reported
// at once, so the TIP hands the keyboard back.
void ContextMenuPanel::Close() {
    if (!_shown) {
        return;
    }
    _shown = false;
    _sliding = false;
    ReleaseMouse();
    ShowWindow(Window(), SW_HIDE);
    _shield->Hide();
    _focusRow = -1;
    Emit(ContextMenuEvent::Closed, {});
}

void ContextMenuPanel::Choose(int index) {
    if (!Selectable(index)) {
        return;
    }
    Emit(ContextMenuEvent::Picked,
         _snapshot.items[static_cast<size_t>(index)].id);
    Close();
}

void ContextMenuPanel::Emit(ContextMenuEvent kind, const std::string &id) {
    if (_sink) {
        _sink(kind, id, _snapshot.generation);
    }
}

// The ring wraps around both ends and skips what cannot be chosen; from no
// ring, down lands on the first row and up on the last.
void ContextMenuPanel::MoveFocus(int step) {
    int count = ItemCount();
    if (count == 0) {
        return;
    }
    int index = _focusRow;
    if (index < 0) {
        index = step > 0 ? -1 : count;
    }
    for (int i = 0; i < count; ++i) {
        index = ((index + step) % count + count) % count;
        if (Selectable(index)) {
            _focusRow = index;
            _scroller.ScrollIntoView(_rows[static_cast<size_t>(index)].top,
                                     M::c_RowHeight, true);
            _scroller.Activity();
            Invalidate();
            return;
        }
    }
}

int ContextMenuPanel::ItemCount() const {
    return static_cast<int>(_snapshot.items.size());
}

bool ContextMenuPanel::Selectable(int index) const {
    if (index < 0 || index >= ItemCount()) {
        return false;
    }
    const ContextMenuItem &item = _snapshot.items[static_cast<size_t>(index)];
    return item.enabled && item.kind != ContextMenuItemKind::Separator;
}

float ContextMenuPanel::ItemHeight(int index) const {
    return _snapshot.items[static_cast<size_t>(index)].kind ==
                   ContextMenuItemKind::Separator
               ? M::c_SeparatorHeight
               : M::c_RowHeight;
}

// The window is larger than the panel by its shadow margin, and on the
// taskbar's side by the corner inset: a press there is a press outside the
// menu.
bool ContextMenuPanel::InPanel(POINT point) const {
    D2D1_RECT_F panel = PanelRect();
    auto x = static_cast<float>(point.x);
    auto y = static_cast<float>(point.y);
    return x >= panel.left && x < panel.right && y >= panel.top &&
           y < panel.bottom;
}

D2D1_RECT_F ContextMenuPanel::ListBounds() const {
    D2D1_RECT_F panel = PanelRect();
    float padding = M::c_PanelPadding * Scale();
    return D2D1::RectF(panel.left, panel.top + padding, panel.right,
                       panel.bottom - padding);
}

int ContextMenuPanel::HitTest(POINT point) const {
    D2D1_RECT_F list = ListBounds();
    auto y = static_cast<float>(point.y);
    if (!InPanel(point) || y < list.top || y >= list.bottom) {
        return -1;
    }
    float offset = (y - list.top) / Scale() + _scroller.Offset();
    for (int i = 0; i < ItemCount(); ++i) {
        float top = _rows[static_cast<size_t>(i)].top;
        if (offset >= top && offset < top + ItemHeight(i)) {
            return Selectable(i) ? i : -1;
        }
    }
    return -1;
}

// The scrollbar sits over the rows and takes the hover from the one under it.
int ContextMenuPanel::HoverRow() {
    std::optional<POINT> pointer = _scroller.TrackPointer();
    return pointer ? HitTest(*pointer) : -1;
}

// As wide as the longest row: the label's column offset on the left, and on
// the right either a matching gap or the shortcut column.
POINT ContextMenuPanel::Layout(const FlyoutDock &dock) {
    float scale = Scale();
    RowLayout unplaced = {.labelTop = -M::c_TitleSize / 2 * scale,
                          .acceleratorTop = -M::c_AcceleratorSize / 2 * scale};
    _rows.assign(_snapshot.items.size(), unplaced);
    auto isToggle = [](const ContextMenuItem &item) {
        return item.kind == ContextMenuItemKind::Toggle;
    };
    _textLeft = std::ranges::any_of(_snapshot.items, isToggle)
                    ? M::c_CheckColumnTextLeft
                    : M::c_TextLeft;
    float widest = 0.0f;
    float listHeight = 0.0f;
    for (size_t i = 0; i < _rows.size(); ++i) {
        const ContextMenuItem &item = _snapshot.items[i];
        RowLayout &row = _rows[i];
        row.top = listHeight;
        listHeight += ItemHeight(static_cast<int>(i));
        if (item.kind == ContextMenuItemKind::Separator) {
            continue;
        }
        D2D1_RECT_F ink = {};
        if (InkBox(DWrite(), _titleFormat.Get(), item.label, &ink)) {
            row.labelTop = -(ink.bottom - ink.top) / 2 - ink.top;
        }
        row.labelTail = M::c_TextRightPad;
        if (!item.accelerator.empty()) {
            if (InkBox(DWrite(), _acceleratorFormat.Get(), item.accelerator,
                       &ink)) {
                row.acceleratorTop = -(ink.bottom - ink.top) / 2 - ink.top;
            }
            row.labelTail = M::c_AcceleratorGap +
                            MeasureTextWidth(DWrite(), _acceleratorFormat.Get(),
                                             item.accelerator) /
                                scale +
                            M::c_AcceleratorRight;
        }
        float label =
            MeasureTextWidth(DWrite(), _titleFormat.Get(), item.label) / scale;
        widest = std::max(widest, _textLeft + label + row.labelTail);
    }
    // Centered on the anchor along the taskbar, held the inset clear of
    // either end of the work area, and cut down to fit inside it.
    D2D1_SIZE_F room = MaxPanelSize(dock);
    _cutLabels = widest > room.width;
    float panelWidth =
        std::min(std::max(M::c_MinPanelWidth, widest), room.width);
    float panelHeight =
        std::min(2 * M::c_PanelPadding + listHeight, room.height);
    _scroller.SetExtent(listHeight, panelHeight - 2 * M::c_PanelPadding);
    return PlacePanel(dock, panelWidth, panelHeight, _snapshot.anchor);
}

D2D1_RECT_F ContextMenuPanel::PanelRect() const {
    return SlidRect(_slideOffset);
}

void ContextMenuPanel::DrawFill(const D2D1_ROUNDED_RECT &panel) {
    const FlyoutTheme &theme = Theme();
    PaintFill(panel, panel.rect, theme.panel, theme.tintLevel,
              theme.tintOpacity);
}

void ContextMenuPanel::DrawContent() {
    ID2D1DeviceContext *d2d = Context();
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(d2d->CreateSolidColorBrush(WashColor(Theme().textPrimary),
                                          &brush))) {
        return;
    }
    float scale = Scale();
    D2D1_RECT_F list = ListBounds();
    _scroller.SetBounds(list, scale);
    if (!_sliding) {
        _hoverRow = HoverRow();
    }
    float origin = list.top - _scroller.Offset() * scale;
    // Only a list that scrolls brings rows past its edges, or a divider and
    // the ring's straight sides into the corners: a menu that fits is left
    // unclipped.
    bool clip = _scroller.Scrollable();
    if (clip) {
        PushPanelClip();
        d2d->PushAxisAlignedClip(list, D2D1_ANTIALIAS_MODE_ALIASED);
    }
    for (int i = 0; i < ItemCount(); ++i) {
        float top = origin + _rows[static_cast<size_t>(i)].top * scale;
        if (top < list.bottom && top + ItemHeight(i) * scale > list.top) {
            DrawRow(d2d, brush.Get(), i, top);
        }
    }
    // Unlike the row wash, the ring frames the row's whole box and runs out
    // to the panel's inner edges; on a row the list cuts, it is cut too.
    if (Selectable(_focusRow)) {
        float focusTop =
            origin + _rows[static_cast<size_t>(_focusRow)].top * scale;
        DrawFocusRing(d2d, Theme(),
                      D2D1::RectF(list.left, focusTop, list.right,
                                  focusTop + M::c_RowHeight * scale),
                      scale);
    }
    if (clip) {
        d2d->PopAxisAlignedClip();
    }
    _scroller.Draw(d2d, ScrollColors(Theme()));
    if (clip) {
        PopPanelClip();
    }
}

void ContextMenuPanel::DrawRow(ID2D1DeviceContext *d2d,
                               ID2D1SolidColorBrush *brush, int index,
                               float top) {
    const FlyoutTheme &theme = Theme();
    const ContextMenuItem &item = _snapshot.items[static_cast<size_t>(index)];
    float scale = Scale();
    D2D1_RECT_F panel = PanelRect();

    if (item.kind == ContextMenuItemKind::Separator) {
        brush->SetColor(WashColor(theme.divider));
        float line = Snap(top + M::c_SeparatorMargin * scale);
        d2d->FillRectangle(
            D2D1::RectF(panel.left, line, panel.right,
                        line + std::max(1.0f, Snap(M::c_DividerHeight * scale))),
            brush);
        return;
    }

    // Pressed is lighter than hover, not a step darker.
    Wash fill = index == _pressedRow ? theme.subtleTertiary
                : index == _hoverRow ? theme.subtleSecondary
                                     : Wash{0x000000, 0.0f};
    if (fill.alpha > 0.0f) {
        float highlightTop = top + M::c_HighlightTop * scale;
        brush->SetColor(WashColor(fill));
        D2D1_ROUNDED_RECT box = {
            D2D1::RectF(panel.left + M::c_HighlightInset * scale, highlightTop,
                        panel.right - M::c_HighlightInset * scale,
                        highlightTop + M::c_HighlightHeight * scale),
            M::c_HighlightRadius * scale, M::c_HighlightRadius * scale};
        d2d->FillRoundedRectangle(box, brush);
    }
    // Only high contrast fills a row with a color that brings its own text.
    bool onFill = fill.alpha > 0.0f && theme.highContrast;
    auto textColor = [&](Wash wash) {
        return RowTextColor(theme, wash, item.enabled, onFill);
    };
    float center = top + M::c_RowHeight / 2 * scale;

    // Marks and shortcut text run at the secondary color; only the label is
    // primary.
    if (item.kind == ContextMenuItemKind::Toggle && item.checked) {
        brush->SetColor(textColor(theme.textSecondary));
        float originX = panel.left + M::c_CheckCenter * scale -
                        (_checkInk.right - _checkInk.left) / 2 -
                        _checkInk.left;
        float originY = center - (_checkInk.bottom - _checkInk.top) / 2 -
                        _checkInk.top;
        d2d->DrawTextW(&c_CheckGlyph, 1, _checkFormat.Get(),
                       D2D1::RectF(originX, originY, panel.right,
                                   originY + M::c_RowHeight * scale),
                       brush);
    }

    // Centered on the label's ink, not hung off the row's top: in the stock
    // menu the ink's center and the row's are the same pixel.
    const RowLayout &row = _rows[static_cast<size_t>(index)];
    brush->SetColor(textColor(theme.textPrimary));
    float labelTop = center + row.labelTop;
    // A label too long for the panel is cut off where its column ends,
    // through the middle of a glyph if need be, with no ellipsis.
    d2d->DrawTextW(item.label.c_str(), static_cast<UINT32>(item.label.size()),
                   _titleFormat.Get(),
                   D2D1::RectF(panel.left + _textLeft * scale, labelTop,
                               panel.right - row.labelTail * scale,
                               labelTop + M::c_RowHeight * scale),
                   brush,
                   _cutLabels ? D2D1_DRAW_TEXT_OPTIONS_CLIP
                              : D2D1_DRAW_TEXT_OPTIONS_NONE);

    if (!item.accelerator.empty()) {
        brush->SetColor(textColor(theme.textSecondary));
        float acceleratorTop = center + row.acceleratorTop;
        d2d->DrawTextW(
            item.accelerator.c_str(),
            static_cast<UINT32>(item.accelerator.size()),
            _acceleratorFormat.Get(),
            D2D1::RectF(panel.left + _textLeft * scale, acceleratorTop,
                        panel.right - M::c_AcceleratorRight * scale,
                        acceleratorTop + M::c_RowHeight * scale),
            brush);
    }
}

void ContextMenuPanel::OnScaleChanged() { CreateFormats(); }

void ContextMenuPanel::OnDisplayChanged() { _shield->Show(); }

bool ContextMenuPanel::Advance(bool *repaint) {
    if (!_shown) {
        return false;
    }
    bool slid = _sliding;
    if (_sliding) {
        float progress = std::min(1.0f, ElapsedMs(_slideStart) / M::c_SlideMs);
        _slideOffset = SlideDistance() * (1.0f - EaseOut(progress));
        if (progress >= 1.0f) {
            _sliding = false;
            _scroller.Settled();
        }
    }
    bool scrolled = false;
    bool busy = _scroller.Tick(&scrolled);
    *repaint = slid || scrolled;
    return busy || _sliding;
}

void ContextMenuPanel::OnMouseMove(POINT point) {
    if (!_shown) {
        return;
    }
    _scroller.Move(point);
    // Every move puts the scrollbar's fade off, which then has to run out.
    if (_scroller.Scrollable()) {
        StartTicking();
    }
    if (HoverRow() != _hoverRow || _scroller.Stale()) {
        Render();
    }
}

void ContextMenuPanel::OnMouseLeave() {
    bool overBar = _scroller.Leave();
    if (_hoverRow >= 0 || overBar) {
        _hoverRow = -1;
        Render();
    }
}

void ContextMenuPanel::OnButtonDown(POINT point) {
    if (!_shown) {
        return;
    }
    if (!InPanel(point)) {
        Close();
        return;
    }
    if (_scroller.Press(point)) {
        SetCapture(Window());
        Invalidate();
        return;
    }
    int row = HitTest(point);
    if (row < 0) {
        return;
    }
    _pressedRow = row;
    SetCapture(Window());
    Render();
}

// Letting go away from the row the press began on cancels it.
void ContextMenuPanel::OnButtonUp(POINT point) {
    if (_scroller.Release(point)) {
        ReleaseCapture();
        Invalidate();
        return;
    }
    if (_pressedRow < 0) {
        return;
    }
    int pressed = _pressedRow;
    _pressedRow = -1;
    ReleaseCapture();
    if (HitTest(point) == pressed) {
        Choose(pressed);
        return;
    }
    Render();
}

void ContextMenuPanel::OnCaptureLost() {
    if (_pressedRow < 0 && !_scroller.Held()) {
        return;
    }
    _pressedRow = -1;
    _scroller.DropPress();
    if (_shown) {
        Invalidate();
    }
}

void ContextMenuPanel::OnWheel(int delta) {
    if (_shown && _scroller.Wheel(delta)) {
        StartTicking();
    }
}

LRESULT ContextMenuPanel::HandleMessage(UINT message, WPARAM wparam,
                                        LPARAM lparam) {
    switch (message) {
    // Like the shield, any button outside the panel takes the menu down.
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        if (_shown &&
            !InPanel({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)})) {
            Close();
        }
        return 0;
    case c_DismissMessage:
        Close();
        return 0;
    default:
        break;
    }
    return FlyoutWindow::HandleMessage(message, wparam, lparam);
}

} // namespace MacishType::Windows
