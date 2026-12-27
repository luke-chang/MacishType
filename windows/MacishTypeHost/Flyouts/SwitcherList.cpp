#include "SwitcherList.h"

#include <algorithm>

#include "../../Common/HostLocale.h"
#include "FlyoutDrawing.h"
#include "SwitcherMetrics.h"

namespace MacishType::Windows {

namespace M = SwitcherMetrics;
using Microsoft::WRL::ComPtr;

namespace {

// Which of the two subtle fills a row wants, or none.
Wash SubtleFill(const FlyoutTheme &theme, bool selected, bool hovered,
                bool pressed) {
    if (pressed) {
        return selected ? theme.subtleSecondary : theme.subtleTertiary;
    }
    if (hovered) {
        return selected ? theme.subtleTertiary : theme.subtleSecondary;
    }
    return selected ? theme.subtleSecondary : Wash{0x000000, 0.0f};
}

} // namespace

void SwitcherList::SetEntries(std::vector<SwitcherEntry> entries,
                              int selected) {
    _entries = std::move(entries);
    _badges.assign(_entries.size(), {});
    _selected = Count() > 0 ? std::clamp(selected, 0, Count() - 1) : 0;
    if (!Enabled(_selected)) {
        _selected = Step(_selected, 1, Count());
    }
    _scroller.SetExtent(M::c_RowHeight * static_cast<float>(Count()),
                        Height());
}

int SwitcherList::Step(int from, int step, int stops) const {
    int stop = from;
    for (int tries = 0; tries < stops; ++tries) {
        stop = ((stop + step) % stops + stops) % stops;
        if (stop >= Count() || Enabled(stop)) {
            return stop;
        }
    }
    return from;
}

bool SwitcherList::PrepareFormats(IDWriteFactory *dwrite, float scale) {
    _scale = scale;
    if (!MakeTextFormat(dwrite, L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL,
                        M::c_TitleSize * scale, c_HostLocale, _titleFormat) ||
        !MakeTextFormat(dwrite, L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL,
                        M::c_SubtitleSize * scale, c_HostLocale,
                        _subtitleFormat)) {
        return false;
    }
    TrimToOneLine(dwrite, _titleFormat.Get());
    TrimToOneLine(dwrite, _subtitleFormat.Get());
    _badges.clear();
    _badges.reserve(_entries.size());
    for (const SwitcherEntry &entry : _entries) {
        Badge badge;
        if (!MakeBadge(dwrite, entry.badge, &badge)) {
            badge.format.Reset();
        }
        _badges.push_back(std::move(badge));
    }
    return true;
}

// The badge is the one the tray draws: an ideograph keeps its em at the icon
// size in JhengHei Light, a Latin badge is Segoe UI Semilight fitted to 0.78
// of it with a margin either side, and both are centered on their ink rather
// than their em.
bool SwitcherList::MakeBadge(IDWriteFactory *dwrite, const std::wstring &glyph,
                             Badge *badge) const {
    if (glyph.empty()) {
        return false;
    }
    bool cjk = glyph.front() >= 0x2E80;
    float box = M::c_IconSize * _scale;
    auto make = [&](float size) {
        return MakeTextFormat(
            dwrite, cjk ? L"Microsoft JhengHei UI" : L"Segoe UI",
            cjk ? DWRITE_FONT_WEIGHT_LIGHT : DWRITE_FONT_WEIGHT_SEMI_LIGHT,
            size, c_HostLocale, badge->format);
    };
    if (!make(box) || !InkBox(dwrite, badge->format.Get(), glyph, &badge->ink)) {
        return false;
    }
    if (cjk) {
        return true;
    }
    float fit = box * 0.78f / (badge->ink.bottom - badge->ink.top);
    float room = box - 2 * std::max(box / 16.0f, 1.0f);
    if ((badge->ink.right - badge->ink.left) * fit > room) {
        fit = room / (badge->ink.right - badge->ink.left);
    }
    return make(box * fit) &&
           InkBox(dwrite, badge->format.Get(), glyph, &badge->ink);
}

void SwitcherList::ResetTransient() {
    _focus = -1;
    _hoverRow = -1;
    _pressedRow = -1;
    DropCrossfade();
    // A fresh show starts at the top and brings the selection in from there.
    _scroller.Reset();
    ScrollRowIntoView(_selected, false);
}

void SwitcherList::Settled() { _scroller.Settled(); }

void SwitcherList::SetSelected(int index) {
    if (Count() == 0) {
        return;
    }
    int selected = std::clamp(index, 0, Count() - 1);
    if (selected != _selected) {
        // Picked outright rather than stepped to: no crossfade.
        DropCrossfade();
    }
    _selected = selected;
}

void SwitcherList::SelectNext(bool animate) {
    if (Count() == 0) {
        return;
    }
    int next = Step(_selected, 1, Count());
    if (animate && next != _selected) {
        // A bar caught still coming in goes out from full strength; one
        // still going out on the row coming back keeps going under the new.
        auto now = FlyoutClock::now();
        _fading.push_back({_selected, now});
        _selectionStart = now;
    }
    _selected = next;
    ScrollRowIntoView(_selected, animate);
    _scroller.Activity();
}

float SwitcherList::Height() const {
    return std::min(M::c_RowHeight * static_cast<float>(Count()),
                    M::c_ListHeightMax);
}

void SwitcherList::ScrollRowIntoView(int row, bool animate) {
    _scroller.ScrollIntoView(static_cast<float>(row) * M::c_RowHeight,
                             M::c_RowHeight, animate);
}

void SwitcherList::DropCrossfade() {
    _selectionStart = {};
    _fading.clear();
}

// Down from no ring lands on the entry after the selected one, so the ring
// starts where the selection is; the extra stops sit past the last row and
// the ring wraps around them, passing over disabled rows.
void SwitcherList::MoveFocus(int step, int extraStops) {
    int stops = Count() + extraStops;
    if (stops <= 0) {
        return;
    }
    _focus = Step(_focus < 0 ? _selected : _focus, step, stops);
    if (_focus < Count()) {
        ScrollRowIntoView(_focus, true);
    }
    _scroller.Activity();
}

// The accent bar's height through its collapse-and-spring transition.
float SwitcherList::IndicatorHeight(bool pressed) const {
    float target = pressed ? M::c_IndicatorPressed : M::c_IndicatorHeight;
    float elapsed = ElapsedMs(_indicatorStart);
    if (elapsed >= M::c_IndicatorMs) {
        return target;
    }
    if (elapsed < M::c_IndicatorCollapseMs) {
        float from = pressed ? M::c_IndicatorHeight : M::c_IndicatorPressed;
        return from * (1.0f - elapsed / M::c_IndicatorCollapseMs);
    }
    float progress = (elapsed - M::c_IndicatorCollapseMs) /
                     (M::c_IndicatorMs - M::c_IndicatorCollapseMs);
    float peak = target * M::c_IndicatorOvershoot;
    return peak + (target - peak) * progress;
}

// Which row the point is over, or -1 when it is outside the list, in the gap
// between two rows, or on a disabled row.
int SwitcherList::RowAt(POINT point) const {
    auto x = static_cast<float>(point.x);
    auto y = static_cast<float>(point.y);
    if (y < _bounds.top || y >= _bounds.bottom || x < _bounds.left ||
        x >= _bounds.right) {
        return -1;
    }
    float offset = (y - _bounds.top) / _scale + _scroller.Offset();
    int index = static_cast<int>(offset / M::c_RowHeight);
    if (index < 0 || index >= Count()) {
        return -1;
    }
    float within = offset - static_cast<float>(index) * M::c_RowHeight -
                   M::c_HighlightTop;
    if (within < 0.0f || within > M::c_HighlightHeight || !Enabled(index)) {
        return -1;
    }
    return index;
}

// The bar sits over the row and takes the hover with it: the stock panel
// drops the row highlight as soon as the pointer is on the scrollbar.
int SwitcherList::HoverRow() {
    std::optional<POINT> pointer = _scroller.TrackPointer();
    return pointer ? RowAt(*pointer) : -1;
}

void SwitcherList::Draw(ID2D1DeviceContext *d2d, const FlyoutTheme &theme,
                        const D2D1_COLOR_F &accent) {
    d2d->PushAxisAlignedClip(_bounds, D2D1_ANTIALIAS_MODE_ALIASED);
    float pitch = M::c_RowHeight * _scale;
    float rowTop = _bounds.top - _scroller.Offset() * _scale;
    for (int i = 0; i < Count(); ++i) {
        if (rowTop < _bounds.bottom && rowTop + pitch > _bounds.top) {
            DrawRow(d2d, theme, accent, i, rowTop);
        }
        rowTop += pitch;
    }
    d2d->PopAxisAlignedClip();
    DrawRing(d2d, theme);
    _scroller.Draw(d2d, ScrollColors(theme));
}

void SwitcherList::DrawRow(ID2D1DeviceContext *d2d, const FlyoutTheme &theme,
                           const D2D1_COLOR_F &accent, int index,
                           float rowTop) {
    const SwitcherEntry &entry = _entries[static_cast<size_t>(index)];
    float top = rowTop + M::c_HighlightTop * _scale;
    bool selected = index == _selected;
    bool hovered = index == _hoverRow;
    bool pressed = index == _pressedRow;
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(d2d->CreateSolidColorBrush(WashColor(theme.textPrimary),
                                          &brush))) {
        return;
    }
    float left = _bounds.left;
    float width = _bounds.right - _bounds.left;
    float height = M::c_RowHeight * _scale;
    float highlight = M::c_HighlightHeight * _scale;

    Wash fill = SubtleFill(theme, selected, hovered, pressed);
    if (fill.alpha > 0.0f) {
        // A neutral wash over the material. It is shorter than the row pitch,
        // which is where the gap between rows comes from.
        brush->SetColor(WashColor(fill));
        D2D1_ROUNDED_RECT box = {
            D2D1::RectF(left + M::c_HighlightInset * _scale, top,
                        left + width - M::c_HighlightInset * _scale,
                        top + highlight),
            M::c_HighlightRadius * _scale, M::c_HighlightRadius * _scale};
        d2d->FillRoundedRectangle(box, brush.Get());
    }
    auto drawBar = [&](float bar, float alpha) {
        D2D1_COLOR_F color = accent;
        color.a *= alpha;
        brush->SetColor(color);
        float indicatorTop = top + (highlight - bar) / 2;
        D2D1_ROUNDED_RECT indicator = {
            D2D1::RectF(left + M::c_IndicatorLeft * _scale, indicatorTop,
                        left + (M::c_IndicatorLeft + M::c_IndicatorWidth) *
                                   _scale,
                        indicatorTop + bar),
            M::c_IndicatorRadius * _scale, M::c_IndicatorRadius * _scale};
        d2d->FillRoundedRectangle(indicator, brush.Get());
    };
    if (selected) {
        float since = ElapsedMs(_selectionStart);
        float grow = EaseOut(std::clamp(
            (since - M::c_IndicatorGrowDelayMs) / M::c_IndicatorGrowMs, 0.0f,
            1.0f));
        drawBar(IndicatorHeight(pressed) * grow * _scale,
                std::min(1.0f, since / M::c_IndicatorFadeMs));
    }
    for (const Fade &fade : _fading) {
        if (fade.row == index) {
            drawBar(M::c_IndicatorHeight * _scale,
                    1.0f - std::min(1.0f, ElapsedMs(fade.start) /
                                              M::c_IndicatorFadeMs));
        }
    }

    // On a filled row the label has to leave the theme's text color behind,
    // or high contrast ends up with white text on its own highlight.
    bool onFill = fill.alpha > 0.0f && theme.highContrast;
    auto textColor = [&](Wash wash) {
        return RowTextColor(theme, wash, entry.enabled, onFill);
    };
    brush->SetColor(textColor(theme.textPrimary));
    const Badge &badge = _badges[static_cast<size_t>(index)];
    if (badge.format != nullptr) {
        // The icon sits on the title line rather than the middle of the row.
        float icon = M::c_IconSize * _scale;
        float iconTop = top + M::c_IconTop * _scale;
        float originX = left + M::c_IconLeft * _scale +
                        (icon - (badge.ink.right - badge.ink.left)) / 2 -
                        badge.ink.left;
        float originY = iconTop + (icon - (badge.ink.bottom - badge.ink.top)) / 2 -
                        badge.ink.top;
        d2d->DrawTextW(entry.badge.c_str(),
                       static_cast<UINT32>(entry.badge.size()),
                       badge.format.Get(),
                       D2D1::RectF(originX, originY, originX + width,
                                   originY + height),
                       brush.Get());
    }
    float textLeft = left + M::c_TextLeft * _scale;
    float textRight = left + width - M::c_TextRight * _scale;
    d2d->DrawTextW(entry.language.c_str(),
                   static_cast<UINT32>(entry.language.size()),
                   _titleFormat.Get(),
                   D2D1::RectF(textLeft, top + M::c_TitleTop * _scale,
                               textRight, rowTop + height),
                   brush.Get());
    brush->SetColor(textColor(theme.textSecondary));
    d2d->DrawTextW(entry.name.c_str(), static_cast<UINT32>(entry.name.size()),
                   _subtitleFormat.Get(),
                   D2D1::RectF(textLeft, top + M::c_SubtitleTop * _scale,
                               textRight, rowTop + height),
                   brush.Get());
}

// The stock ring is drawn over the row, not around a shrunken one, and it
// stays put when the mouse moves: hover and focus show at once. A ring on a
// half-scrolled row is cut by the list, the same as the row.
void SwitcherList::DrawRing(ID2D1DeviceContext *d2d, const FlyoutTheme &theme) {
    if (_focus < 0 || _focus >= Count()) {
        return;
    }
    float inset = M::c_FocusInset * _scale;
    float top = _bounds.top + (static_cast<float>(_focus) * M::c_RowHeight -
                               _scroller.Offset()) *
                                  _scale;
    float bottom = top + M::c_RowHeight * _scale - inset;
    top += inset;
    if (bottom <= _bounds.top || top >= _bounds.bottom) {
        return;
    }
    d2d->PushAxisAlignedClip(_bounds, D2D1_ANTIALIAS_MODE_ALIASED);
    DrawFocusRing(d2d, theme,
                  D2D1::RectF(_bounds.left + inset, top, _bounds.right - inset,
                              bottom),
                  _scale);
    d2d->PopAxisAlignedClip();
}

bool SwitcherList::OnMouseMove(POINT point) {
    _scroller.Move(point);
    return HoverRow() != _hoverRow || _scroller.Stale();
}

bool SwitcherList::OnMouseLeave() {
    bool overBar = _scroller.Leave();
    if (_hoverRow < 0 && !overBar) {
        return false;
    }
    _hoverRow = -1;
    return true;
}

bool SwitcherList::OnButtonDown(POINT point) {
    if (_scroller.Press(point)) {
        return true;
    }
    int row = RowAt(point);
    if (row < 0) {
        return false;
    }
    _pressedRow = row;
    // Only the selected row owns the accent bar, so only pressing that row
    // disturbs it.
    if (row == _selected) {
        _indicatorStart = FlyoutClock::now();
    }
    return true;
}

std::optional<int> SwitcherList::OnButtonUp(POINT point) {
    if (_scroller.Release(point) || _pressedRow < 0) {
        return std::nullopt;
    }
    int pressed = _pressedRow;
    DropPress();
    return RowAt(point) == pressed ? std::optional(pressed) : std::nullopt;
}

void SwitcherList::DropPress() {
    if (_pressedRow == _selected) {
        _indicatorStart = FlyoutClock::now();
    }
    _pressedRow = -1;
    _scroller.DropPress();
}

bool SwitcherList::OnWheel(int delta) { return _scroller.Wheel(delta); }

bool SwitcherList::Tick(bool *moved) {
    bool scrolled = false;
    bool busy = _scroller.Tick(&scrolled);
    bool moving = false;
    std::erase_if(_fading, [](const Fade &fade) {
        return ElapsedMs(fade.start) >= M::c_IndicatorFadeMs;
    });
    if (ElapsedMs(_indicatorStart) < M::c_IndicatorMs ||
        ElapsedMs(_selectionStart) <
            M::c_IndicatorGrowDelayMs + M::c_IndicatorGrowMs ||
        !_fading.empty()) {
        busy = true;
        moving = true;
    }
    // One frame after the last that moved paints the settled state.
    *moved = scrolled || moving || _wasMoving;
    _wasMoving = moving;
    return busy;
}

} // namespace MacishType::Windows
