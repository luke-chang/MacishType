#include "FlyoutScroller.h"

#include <wrl/client.h>

#include <algorithm>

namespace MacishType::Windows {

namespace M = FlyoutScrollMetrics;
using Microsoft::WRL::ComPtr;

void FlyoutScroller::SetExtent(float content, float viewport) {
    _content = content;
    _viewport = std::max(0.0f, viewport);
    float most = MaxOffset();
    _offset = std::min(_offset, most);
    _from = std::min(_from, most);
    _target = std::min(_target, most);
}

void FlyoutScroller::Reset() {
    _pointer.reset();
    _overBar = false;
    DropPress();
    _touched = false;
    _idle = FlyoutClock::now();
    _offset = 0.0f;
    _target = 0.0f;
}

void FlyoutScroller::Settled() {
    if (!_touched) {
        _idle = FlyoutClock::now();
    }
}

float FlyoutScroller::MaxOffset() const {
    return std::max(0.0f, _content - _viewport);
}

void FlyoutScroller::Glide() {
    if (_offset != _target) {
        float progress = ElapsedMs(_start) / M::c_ScrollMs;
        _offset = progress < 1.0f
                      ? _from + (_target - _from) * EaseOut(progress)
                      : _target;
    }
}

// A glide under way is brought up to now first: a touchpad sets a new target
// every few milliseconds, and starting over from the last tick each time
// would leave the list standing still.
void FlyoutScroller::GlideTo(float target) {
    Glide();
    _target = target;
    _from = _offset;
    _start = FlyoutClock::now();
}

void FlyoutScroller::ScrollIntoView(float top, float height, bool animate) {
    float bottom = top + height;
    float peek = height / 2;
    float wanted = _target;
    if (top < _target) {
        wanted = top - peek;
    } else if (bottom > _target + _viewport) {
        wanted = bottom + peek - _viewport;
    }
    wanted = std::clamp(wanted, 0.0f, MaxOffset());
    if (wanted == _target) {
        return;
    }
    GlideTo(wanted);
    if (!animate) {
        _offset = wanted;
    }
}

void FlyoutScroller::Activity() {
    _idle = FlyoutClock::now();
    _touched = true;
}

float FlyoutScroller::Hold() const {
    return _touched ? M::c_RailIdleHoldMs : _openHold;
}

float FlyoutScroller::Alpha() const {
    if (_overBar) {
        return 1.0f;
    }
    float hold = Hold();
    float idle = ElapsedMs(_idle);
    if (idle <= hold) {
        return 1.0f;
    }
    return std::max(0.0f, 1.0f - (idle - hold) / M::c_RailFadeMs);
}

// 0 while the pointer has not rested on the bar long enough, then grows to 1
// as the bar widens.
float FlyoutScroller::Expand() const {
    if (!_overBar) {
        return 0.0f;
    }
    float since = ElapsedMs(_hoverStart) - M::c_RailExpandMs;
    return std::clamp(since / M::c_RailGrowMs, 0.0f, 1.0f);
}

FlyoutScroller::Track FlyoutScroller::TrackAt(float grow) const {
    Track track;
    track.top = _bounds.top + M::c_ScrollArrow * 2 * grow * _scale;
    track.height =
        (_bounds.bottom - _bounds.top) - M::c_ScrollArrow * 4 * grow * _scale;
    track.thumb = std::max(M::c_ScrollThumbMin * _scale,
                           track.height * (_viewport / _content));
    return track;
}

float FlyoutScroller::ThumbTop(const Track &track) const {
    return track.top +
           (track.height - track.thumb) * (_offset / MaxOffset());
}

bool FlyoutScroller::OverBar(POINT point) const {
    if (!Scrollable()) {
        return false;
    }
    auto x = static_cast<float>(point.x);
    auto y = static_cast<float>(point.y);
    return y >= _bounds.top && y < _bounds.bottom &&
           x >= _bounds.right - M::c_ScrollBarExpanded * 1.5f * _scale &&
           x < _bounds.right;
}

void FlyoutScroller::Move(POINT point) {
    _pointer = point;
    // The timer has to run out the fade that follows.
    Activity();
    if (_dragGrab) {
        Track track = ExpandedTrack();
        float travel = std::max(1.0f, track.height - track.thumb);
        float wanted =
            (static_cast<float>(point.y) - *_dragGrab - track.top) / travel;
        _offset = std::clamp(wanted * MaxOffset(), 0.0f, MaxOffset());
        _target = _offset;
    }
    TrackPointer();
}

std::optional<POINT> FlyoutScroller::TrackPointer() {
    if (_pointer && !_held) {
        bool overBar = OverBar(*_pointer);
        if (overBar && !_overBar) {
            _hoverStart = FlyoutClock::now();
        }
        _overBar = overBar;
    }
    return _overBar || _held ? std::nullopt : _pointer;
}

bool FlyoutScroller::Leave() {
    bool wasOver = _overBar;
    _overBar = false;
    _pointer.reset();
    return wasOver;
}

// The press is tested against the thumb on screen, which is still the parked
// one until the bar widens. The drag then runs between the arrows, and the
// grab is measured from the expanded thumb, so nothing jumps as it starts.
bool FlyoutScroller::Press(POINT point) {
    if (!OverBar(point)) {
        return false;
    }
    _held = true;
    Track shown = TrackAt(Expand());
    float top = ThumbTop(shown);
    auto y = static_cast<float>(point.y);
    if (y >= top && y < top + shown.thumb) {
        _dragGrab = y - ThumbTop(ExpandedTrack());
    }
    return true;
}

bool FlyoutScroller::Release(POINT point) {
    bool wasHeld = _held;
    DropPress();
    if (wasHeld) {
        Move(point);
    }
    return wasHeld;
}

bool FlyoutScroller::Wheel(int delta) {
    if (!Scrollable()) {
        return false;
    }
    // Scrolling counts as activity too, so the rail is up while it moves.
    Activity();
    float wanted =
        _target - static_cast<float>(delta) / WHEEL_DELTA * M::c_WheelStep;
    GlideTo(std::clamp(wanted, 0.0f, MaxOffset()));
    return true;
}

FlyoutScroller::Look FlyoutScroller::CurrentLook() const {
    return Scrollable() ? Look{_offset, Alpha(), Expand()} : Look{};
}

bool FlyoutScroller::Tick(bool *repaint) {
    Glide();
    *repaint = Stale();
    // Keep ticking while the rail still has something to do: count down to
    // its fade, run the fade, or wait out the expand delay and the widening.
    return _offset != _target ||
           (Scrollable() && (ElapsedMs(_idle) < Hold() + M::c_RailFadeMs ||
                             (_overBar && Expand() < 1.0f)));
}

// Collapsed is a bare thumb against the panel; expanded adds a filled track
// with an arrow at each end, and the thumb then travels only between them.
// Everything in between is the same drawing with the widths, the arrow inset
// and the track's opacity scaled by the expansion.
void FlyoutScroller::Draw(ID2D1DeviceContext *d2d, const FlyoutTheme &theme) {
    _drawn = CurrentLook();
    float alpha = _drawn.alpha;
    if (alpha <= 0.0f) {
        return;
    }
    float grow = _drawn.expand;
    Wash thumbWash =
        grow > 0.0f ? theme.scrollThumbExpanded : theme.scrollThumb;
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

} // namespace MacishType::Windows
