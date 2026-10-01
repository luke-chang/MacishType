#include "ContextMenuPanel.h"

#include <windowsx.h>

#include <algorithm>
#include <string>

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

ContextMenuPanel::~ContextMenuPanel() {
    if (Window() != nullptr) {
        KillTimer(Window(), c_AnimationTimer);
    }
}

ResolvedFlyoutTheme ContextMenuPanel::ThemeFor(ThemeMode mode) const {
    return ResolveMenuTheme(mode);
}

// Everything hanging off the old handle goes with it: the shield posts its
// dismiss there, the formats bake the DPI the window comes up with, and mouse
// tracking is per window.
bool ContextMenuPanel::OnWindowCreated() {
    _tracking = false;
    _shield = std::make_unique<FlyoutShield>(Window(), c_DismissMessage);
    return CreateFormats();
}

bool ContextMenuPanel::CreateFormats() {
    float scale = Scale();
    if (!MakeTextFormat(DWrite(), L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL,
                        M::c_TitleSize * scale, _titleFormat) ||
        !MakeTextFormat(DWrite(), L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL,
                        M::c_AcceleratorSize * scale, _acceleratorFormat) ||
        !MakeTextFormat(DWrite(), L"Segoe Fluent Icons",
                        DWRITE_FONT_WEIGHT_NORMAL, M::c_CheckSize * scale,
                        _checkFormat) ||
        !InkBox(DWrite(), _checkFormat.Get(), std::wstring(1, c_CheckGlyph),
                &_checkInk)) {
        return false;
    }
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
    // The rows may have changed under a press in progress.
    if (GetCapture() == Window()) {
        ReleaseCapture();
    }
    _hoverRow = -1;
    _pressedRow = -1;
    _focusRow = -1;
    bool entering = !_shown;
    if (entering) {
        _slideOffset = _slideDistance;
    }
    // Drawn before it is shown, so the first frame on screen is the panel.
    Render();
    _shield->Show();
    Raise(true);
    _shown = true;
    if (entering) {
        StartSlide();
    }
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
    KillTimer(Window(), c_AnimationTimer);
    if (GetCapture() == Window()) {
        ReleaseCapture();
    }
    ShowWindow(Window(), SW_HIDE);
    _shield->Hide();
    _hoverRow = -1;
    _pressedRow = -1;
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
            Render();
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

// The window is larger than the panel by its shadow margin, and below it by
// the corner inset: a press there is a press outside the menu.
bool ContextMenuPanel::InPanel(POINT point) const {
    D2D1_RECT_F panel = PanelRect();
    auto x = static_cast<float>(point.x);
    auto y = static_cast<float>(point.y);
    return x >= panel.left && x < panel.right && y >= panel.top &&
           y < panel.bottom;
}

int ContextMenuPanel::HitTest(POINT point) const {
    if (!InPanel(point)) {
        return -1;
    }
    float scale = Scale();
    auto y = static_cast<float>(point.y);
    float top = PanelRect().top + M::c_PanelPadding * scale;
    for (int i = 0; i < ItemCount(); ++i) {
        float bottom = top + ItemHeight(i) * scale;
        if (y >= top && y < bottom) {
            return Selectable(i) ? i : -1;
        }
        top = bottom;
    }
    return -1;
}

// As wide as the longest row: the label's column offset on the left, and on
// the right either a matching gap or the shortcut column.
POINT ContextMenuPanel::Layout(const RECT &work) {
    float scale = Scale();
    size_t count = _snapshot.items.size();
    _labelTops.assign(count, -M::c_TitleSize / 2 * scale);
    _acceleratorTops.assign(count, -M::c_AcceleratorSize / 2 * scale);
    float widest = 0.0f;
    float listHeight = 0.0f;
    for (size_t i = 0; i < count; ++i) {
        const ContextMenuItem &item = _snapshot.items[i];
        listHeight += ItemHeight(static_cast<int>(i));
        if (item.kind == ContextMenuItemKind::Separator) {
            continue;
        }
        D2D1_RECT_F ink = {};
        if (InkBox(DWrite(), _titleFormat.Get(), item.label, &ink)) {
            _labelTops[i] = -(ink.bottom - ink.top) / 2 - ink.top;
        }
        float row =
            M::c_TextLeft +
            MeasureTextWidth(DWrite(), _titleFormat.Get(), item.label) / scale;
        if (item.accelerator.empty()) {
            row += M::c_TextRightPad;
        } else {
            if (InkBox(DWrite(), _acceleratorFormat.Get(), item.accelerator,
                       &ink)) {
                _acceleratorTops[i] = -(ink.bottom - ink.top) / 2 - ink.top;
            }
            row += M::c_AcceleratorGap +
                   MeasureTextWidth(DWrite(), _acceleratorFormat.Get(),
                                    item.accelerator) /
                       scale +
                   M::c_AcceleratorRight;
        }
        widest = std::max(widest, row);
    }
    _panelWidth = std::max(M::c_MinPanelWidth, widest);
    _panelHeight = 2 * M::c_PanelPadding + listHeight;
    Frame frame = FrameAround(_panelWidth, _panelHeight);
    _panelOrigin = frame.panelOrigin;
    SIZE size = WindowSize();
    _slideDistance = static_cast<float>(size.cy) - _panelOrigin.y;
    // Centered on the anchor, held the inset clear of either side of the
    // work area; the shadow margin goes back on to place the window.
    LONG panelWidth = size.cx - 2 * frame.margin;
    LONG left = std::max(work.left + frame.inset,
                         std::min(_snapshot.anchor.x - panelWidth / 2,
                                  work.right - frame.inset - panelWidth));
    return {left - frame.margin, work.bottom - size.cy};
}

D2D1_RECT_F ContextMenuPanel::PanelRect() const {
    float top = _panelOrigin.y + _slideOffset;
    return D2D1::RectF(_panelOrigin.x, top,
                       _panelOrigin.x + _panelWidth * Scale(),
                       top + _panelHeight * Scale());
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
    D2D1_RECT_F panel = PanelRect();
    float top = panel.top + M::c_PanelPadding * scale;
    float focusTop = 0.0f;
    for (int i = 0; i < ItemCount(); ++i) {
        DrawRow(d2d, brush.Get(), i, top);
        if (i == _focusRow) {
            focusTop = top;
        }
        top += ItemHeight(i) * scale;
    }
    // Unlike the row wash, the ring frames the row's whole box and runs out
    // to the panel's inner edges.
    if (Selectable(_focusRow)) {
        DrawFocusRing(d2d, Theme(),
                      D2D1::RectF(panel.left, focusTop, panel.right,
                                  focusTop + M::c_RowHeight * scale),
                      scale);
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
    // Only high contrast fills a row with a color that brings its own text,
    // and a disabled row takes the theme's own disabled color rather than a
    // faded one: high contrast allows nothing translucent.
    bool onFill = fill.alpha > 0.0f && theme.highContrast;
    auto textColor = [&](Wash wash) {
        return WashColor(item.enabled ? (onFill ? theme.textOnFill : wash)
                                      : theme.textDisabled);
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
    auto row = static_cast<size_t>(index);
    brush->SetColor(textColor(theme.textPrimary));
    float labelTop = center + _labelTops[row];
    d2d->DrawTextW(item.label.c_str(), static_cast<UINT32>(item.label.size()),
                   _titleFormat.Get(),
                   D2D1::RectF(panel.left + M::c_TextLeft * scale, labelTop,
                               panel.right, labelTop + M::c_RowHeight * scale),
                   brush);

    if (!item.accelerator.empty()) {
        brush->SetColor(textColor(theme.textSecondary));
        float acceleratorTop = center + _acceleratorTops[row];
        d2d->DrawTextW(
            item.accelerator.c_str(),
            static_cast<UINT32>(item.accelerator.size()),
            _acceleratorFormat.Get(),
            D2D1::RectF(panel.left + M::c_TextLeft * scale, acceleratorTop,
                        panel.right - M::c_AcceleratorRight * scale,
                        acceleratorTop + M::c_RowHeight * scale),
            brush);
    }
}

void ContextMenuPanel::OnScaleChanged() { CreateFormats(); }

void ContextMenuPanel::OnDisplayChanged() {
    Reposition(_snapshot.anchor);
    _shield->Show();
    Raise(false);
}

void ContextMenuPanel::StartSlide() {
    _sliding = true;
    _slideStart = FlyoutClock::now();
    SetTimer(Window(), c_AnimationTimer, 8, nullptr);
}

void ContextMenuPanel::Tick() {
    if (!_sliding) {
        KillTimer(Window(), c_AnimationTimer);
        return;
    }
    float progress = std::min(1.0f, ElapsedMs(_slideStart) / M::c_SlideMs);
    _slideOffset = _slideDistance * (1.0f - EaseOut(progress));
    Render();
    if (progress >= 1.0f) {
        _sliding = false;
        KillTimer(Window(), c_AnimationTimer);
    }
}

void ContextMenuPanel::OnMouseMove(POINT point) {
    if (!_tracking) {
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, Window(), 0};
        TrackMouseEvent(&track);
        _tracking = true;
    }
    if (!_shown) {
        return;
    }
    int row = HitTest(point);
    if (row != _hoverRow) {
        _hoverRow = row;
        Render();
    }
}

void ContextMenuPanel::OnMouseLeave() {
    _tracking = false;
    if (_hoverRow >= 0) {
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

LRESULT ContextMenuPanel::HandleMessage(UINT message, WPARAM wparam,
                                        LPARAM lparam) {
    POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
    switch (message) {
    case WM_TIMER:
        if (wparam == c_AnimationTimer) {
            Tick();
        }
        return 0;
    case WM_MOUSEMOVE:
        OnMouseMove(point);
        return 0;
    case WM_MOUSELEAVE:
        OnMouseLeave();
        return 0;
    case WM_LBUTTONDOWN:
        OnButtonDown(point);
        return 0;
    case WM_LBUTTONUP:
        OnButtonUp(point);
        return 0;
    // Like the shield, any button outside the panel takes the menu down.
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        if (_shown && !InPanel(point)) {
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
