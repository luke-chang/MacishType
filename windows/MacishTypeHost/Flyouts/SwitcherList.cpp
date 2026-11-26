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
    _overBar = false;
    _draggingThumb = false;
    DropCrossfade();
    _railTouched = false;
    _railIdle = FlyoutClock::now();
    // A fresh show starts at the top and brings the selection in from there.
    _scrolling = false;
    _scroll = 0.0f;
    _scrollTarget = 0.0f;
    ScrollRowIntoView(_selected, false);
}

void SwitcherList::Settled() {
    if (!_railTouched) {
        _railIdle = FlyoutClock::now();
    }
}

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
    Activity();
}

float SwitcherList::Height() const {
    return std::min(M::c_RowHeight * static_cast<float>(Count()),
                    M::c_ListHeightMax);
}

float SwitcherList::MaxScroll() const {
    return std::max(0.0f,
                    M::c_RowHeight * static_cast<float>(Count()) - Height());
}

// A row past either edge comes into view with half of its neighbor showing
// beyond it, so the edge reads as "more this way" rather than as the end of
// the list; a row already fully in view stays where it is. The list ends
// clamp the peek away, which is what says "this is the end".
void SwitcherList::ScrollRowIntoView(int row, bool animate) {
    float top = static_cast<float>(row) * M::c_RowHeight;
    float bottom = top + M::c_RowHeight;
    float wanted = _scrollTarget;
    if (top < _scrollTarget) {
        wanted = top - M::c_RowHeight / 2;
    } else if (bottom > _scrollTarget + Height()) {
        wanted = bottom + M::c_RowHeight / 2 - Height();
    }
    wanted = std::clamp(wanted, 0.0f, MaxScroll());
    if (wanted == _scrollTarget) {
        return;
    }
    _scrollTarget = wanted;
    if (!animate) {
        _scroll = wanted;
        _scrolling = false;
        return;
    }
    _scrollFrom = _scroll;
    _scrollStart = FlyoutClock::now();
    _scrolling = true;
}

void SwitcherList::DropCrossfade() {
    _selectionStart = {};
    _fading.clear();
}

void SwitcherList::Activity() {
    _railIdle = FlyoutClock::now();
    _railTouched = true;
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
    Activity();
}

float SwitcherList::RailAlpha() const {
    if (_overBar) {
        return 1.0f;
    }
    float hold = RailHold();
    float idle = ElapsedMs(_railIdle);
    if (idle <= hold) {
        return 1.0f;
    }
    return std::max(0.0f, 1.0f - (idle - hold) / M::c_RailFadeMs);
}

// 0 while the pointer has not rested on the bar long enough, then grows to 1
// as the bar widens.
float SwitcherList::RailExpand() const {
    if (!_overBar) {
        return 0.0f;
    }
    float since = ElapsedMs(_railHover) - M::c_RailExpandMs;
    return std::clamp(since / M::c_RailGrowMs, 0.0f, 1.0f);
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

SwitcherList::Track SwitcherList::TrackAt(float grow) const {
    Track track;
    track.top = _bounds.top + M::c_ScrollArrow * 2 * grow * _scale;
    track.height =
        (_bounds.bottom - _bounds.top) - M::c_ScrollArrow * 4 * grow * _scale;
    float content = M::c_RowHeight * static_cast<float>(Count());
    track.thumb = std::max(M::c_ScrollThumbMin * _scale,
                           track.height * (Height() / content));
    return track;
}

float SwitcherList::ThumbTop(const Track &track) const {
    float range = MaxScroll();
    if (range <= 0.0f) {
        return track.top;
    }
    return track.top + (track.height - track.thumb) * (_scroll / range);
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
    float offset = (y - _bounds.top) / _scale + _scroll;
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

bool SwitcherList::OverScrollBar(POINT point) const {
    if (MaxScroll() <= 0.0f) {
        return false;
    }
    auto x = static_cast<float>(point.x);
    auto y = static_cast<float>(point.y);
    return y >= _bounds.top && y < _bounds.bottom &&
           x >= _bounds.right - M::c_ScrollBarExpanded * 1.5f * _scale &&
           x < _bounds.right;
}

void SwitcherList::Draw(ID2D1DeviceContext *d2d, const FlyoutTheme &theme,
                        const D2D1_COLOR_F &accent) {
    d2d->PushAxisAlignedClip(_bounds, D2D1_ANTIALIAS_MODE_ALIASED);
    float pitch = M::c_RowHeight * _scale;
    float rowTop = _bounds.top - _scroll * _scale;
    for (int i = 0; i < Count(); ++i) {
        if (rowTop < _bounds.bottom && rowTop + pitch > _bounds.top) {
            DrawRow(d2d, theme, accent, i, rowTop);
        }
        rowTop += pitch;
    }
    d2d->PopAxisAlignedClip();
    DrawRing(d2d, theme);
    DrawScrollBar(d2d, theme);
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
    d2d->DrawTextW(entry.language.c_str(),
                   static_cast<UINT32>(entry.language.size()),
                   _titleFormat.Get(),
                   D2D1::RectF(left + M::c_TextLeft * _scale,
                               top + M::c_TitleTop * _scale, left + width,
                               rowTop + height),
                   brush.Get());
    brush->SetColor(textColor(theme.textSecondary));
    d2d->DrawTextW(entry.name.c_str(), static_cast<UINT32>(entry.name.size()),
                   _subtitleFormat.Get(),
                   D2D1::RectF(left + M::c_TextLeft * _scale,
                               top + M::c_SubtitleTop * _scale, left + width,
                               rowTop + height),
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
    float top = _bounds.top +
                (static_cast<float>(_focus) * M::c_RowHeight - _scroll) * _scale;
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

// Collapsed is a bare thumb against the panel; expanded adds a filled track
// with an arrow at each end, and the thumb then travels only between them.
// Everything in between is the same drawing with the widths, the arrow inset
// and the track's opacity scaled by the expansion.
void SwitcherList::DrawScrollBar(ID2D1DeviceContext *d2d,
                                 const FlyoutTheme &theme) {
    float alpha = RailAlpha();
    if (MaxScroll() <= 0.0f || alpha <= 0.0f) {
        return;
    }
    float grow = RailExpand();
    Wash thumbWash = grow > 0.0f ? theme.scrollThumbExpanded : theme.scrollThumb;
    thumbWash.alpha *= alpha;
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(d2d->CreateSolidColorBrush(WashColor(thumbWash), &brush))) {
        return;
    }
    float right = _bounds.right;
    float barWidth = M::c_ScrollBarWidth +
                     (M::c_ScrollBarExpanded - M::c_ScrollBarWidth) * grow;
    float inset = M::c_ScrollBarInset +
                  (M::c_ScrollBarExpandedInset - M::c_ScrollBarInset) * grow;
    float barLeft = right - (barWidth + inset) * _scale;
    if (grow > 0.0f) {
        Wash trackWash = theme.scrollTrack;
        trackWash.alpha *= alpha * grow;
        ComPtr<ID2D1SolidColorBrush> track;
        if (SUCCEEDED(d2d->CreateSolidColorBrush(WashColor(trackWash),
                                                 &track))) {
            d2d->FillRectangle(D2D1::RectF(barLeft, _bounds.top,
                                           barLeft + barWidth * _scale,
                                           _bounds.bottom),
                               track.Get());
        }
    }

    Track track = TrackAt(grow);
    float thumbWidth = M::c_ScrollBarWidth +
                       (M::c_ScrollThumbExpanded - M::c_ScrollBarWidth) * grow;
    float thumbTop = ThumbTop(track);
    float thumbLeft = barLeft + (barWidth - thumbWidth) / 2 * _scale;
    D2D1_ROUNDED_RECT bar = {
        D2D1::RectF(thumbLeft, thumbTop, thumbLeft + thumbWidth * _scale,
                    thumbTop + track.thumb),
        thumbWidth / 2 * _scale, thumbWidth / 2 * _scale};
    d2d->FillRoundedRectangle(bar, brush.Get());

    if (grow <= 0.0f) {
        return;
    }
    // Arrows as two strokes rather than a glyph, so nothing depends on an
    // icon font being installed.
    Wash arrowWash = thumbWash;
    arrowWash.alpha *= grow;
    brush->SetColor(WashColor(arrowWash));
    float centerX = barLeft + barWidth / 2 * _scale;
    float wing = 3.0f * _scale;
    for (int end = 0; end < 2; end++) {
        float tipY = end == 0 ? _bounds.top + M::c_ScrollArrow * _scale
                              : _bounds.bottom - M::c_ScrollArrow * _scale;
        float direction = end == 0 ? 1.0f : -1.0f;
        d2d->DrawLine(
            D2D1::Point2F(centerX - wing, tipY + wing * direction / 2),
            D2D1::Point2F(centerX, tipY - wing * direction / 2), brush.Get(),
            1.2f * _scale);
        d2d->DrawLine(
            D2D1::Point2F(centerX, tipY - wing * direction / 2),
            D2D1::Point2F(centerX + wing, tipY + wing * direction / 2),
            brush.Get(), 1.2f * _scale);
    }
}

bool SwitcherList::OnMouseMove(POINT point) {
    if (_draggingThumb) {
        Track track = ExpandedTrack();
        float travel = std::max(1.0f, track.height - track.thumb);
        float wanted =
            (static_cast<float>(point.y) - _dragGrab - track.top) / travel;
        _scroll = std::clamp(wanted * MaxScroll(), 0.0f, MaxScroll());
        _scrollTarget = _scroll;
        _scrolling = false;
        Activity();
        return true;
    }
    bool overBar = OverScrollBar(point);
    // The bar sits over the row and takes the hover with it: the stock panel
    // drops the row highlight as soon as the pointer is on the scrollbar.
    int row = overBar ? -1 : RowAt(point);
    // Any movement over the panel counts as activity, even one that changes
    // nothing else, and the timer has to run out the fade that follows it.
    Activity();
    if (overBar && !_overBar) {
        _railHover = FlyoutClock::now();
    }
    _hoverRow = row;
    _overBar = overBar;
    return true;
}

bool SwitcherList::OnMouseLeave() {
    if (_hoverRow < 0 && !_overBar) {
        return false;
    }
    _hoverRow = -1;
    _overBar = false;
    return true;
}

bool SwitcherList::OnButtonDown(POINT point) {
    if (OverScrollBar(point)) {
        Track track = ExpandedTrack();
        float top = ThumbTop(track);
        auto y = static_cast<float>(point.y);
        if (y >= top && y < top + track.thumb) {
            _draggingThumb = true;
            _dragGrab = y - top;
            return true;
        }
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
    if (_draggingThumb) {
        _draggingThumb = false;
        return std::nullopt;
    }
    if (_pressedRow < 0) {
        return std::nullopt;
    }
    int row = RowAt(point);
    int pressed = _pressedRow;
    _pressedRow = -1;
    if (pressed == _selected) {
        _indicatorStart = FlyoutClock::now();
    }
    if (row == pressed) {
        return pressed;
    }
    return std::nullopt;
}

bool SwitcherList::OnWheel(int delta) {
    if (MaxScroll() <= 0.0f) {
        return false;
    }
    // Scrolling counts as activity too, so the rail is up while it moves.
    Activity();
    float wanted = _scrollTarget -
                   static_cast<float>(delta) / WHEEL_DELTA * M::c_WheelStep;
    _scrollTarget = std::clamp(wanted, 0.0f, MaxScroll());
    if (_scrollTarget != _scroll) {
        _scrollFrom = _scroll;
        _scrollStart = FlyoutClock::now();
        _scrolling = true;
    }
    return true;
}

bool SwitcherList::Tick(bool *moved) {
    bool busy = false;
    bool moving = false;
    if (_scrolling) {
        moving = true;
        float progress =
            std::min(1.0f, ElapsedMs(_scrollStart) / M::c_ScrollMs);
        _scroll = _scrollFrom + (_scrollTarget - _scrollFrom) * EaseOut(progress);
        if (progress >= 1.0f) {
            _scrolling = false;
            _scroll = _scrollTarget;
        } else {
            busy = true;
        }
    }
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
    // Keep ticking while the rail still has something to do: count down to
    // its fade, run the fade, or wait out the expand delay. Only the fade
    // and the widening move pixels; the holds and the delay do not.
    if (MaxScroll() > 0.0f) {
        float hold = RailHold();
        float idle = ElapsedMs(_railIdle);
        float grow = RailExpand();
        if (idle < hold + M::c_RailFadeMs || (_overBar && grow < 1.0f)) {
            busy = true;
        }
        bool fading = !_overBar && idle > hold && idle < hold + M::c_RailFadeMs;
        bool growing = grow > 0.0f && grow < 1.0f;
        if (fading || growing) {
            moving = true;
        }
    }
    // One frame after the last that moved paints the settled state.
    *moved = moving || _wasMoving;
    _wasMoving = moving;
    return busy;
}

} // namespace MacishType::Windows
