#include "FlyoutScroller.h"

#include <wrl/client.h>

#include <algorithm>

namespace MacishType::Windows {

namespace M = FlyoutScrollMetrics;
using Microsoft::WRL::ComPtr;

namespace {

// The solid caret of Segoe Fluent Icons, U+EDDB, at 8 units: a shape rather
// than text, so a press can shrink it without a second text format.
void FillArrow(ID2D1DeviceContext *d2d, ID2D1Brush *brush,
               D2D1_POINT_2F center, float scale, bool up) {
    ComPtr<ID2D1Factory> factory;
    d2d->GetFactory(&factory);
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&path)) ||
        FAILED(path->Open(&sink))) {
        return;
    }
    // Pointing down is the same shape turned half around.
    float turned = up ? scale : -scale;
    auto at = [&](float x, float y) {
        return D2D1::Point2F(center.x + x * turned, center.y + y * turned);
    };
    auto corner = [&](D2D1_POINT_2F end, float radius) {
        sink->AddArc(D2D1::ArcSegment(
            end, D2D1::SizeF(radius * scale, radius * scale), 0.0f,
            D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    };
    sink->BeginFigure(at(-1.25f, -2.38f), D2D1_FIGURE_BEGIN_FILLED);
    corner(at(1.25f, -2.38f), 1.5f);
    sink->AddLine(at(3.8f, 1.45f));
    corner(at(2.96f, 3.0f), 1.0f);
    sink->AddLine(at(-2.96f, 3.0f));
    corner(at(-3.8f, 1.45f), 1.0f);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (SUCCEEDED(sink->Close())) {
        d2d->FillGeometry(path.Get(), brush);
    }
}

} // namespace

void FlyoutScroller::SetExtent(float content, float viewport) {
    _content = content;
    _viewport = std::max(0.0f, viewport);
    _offset = std::min(_offset, MaxOffset());
    _target = std::min(_target, MaxOffset());
}

void FlyoutScroller::Reset() {
    _pointer.reset();
    _over = Part::None;
    DropPress();
    _touched = false;
    _idle = FlyoutClock::now();
    JumpTo(0.0f);
}

void FlyoutScroller::Settled() {
    if (!_touched) {
        _idle = FlyoutClock::now();
    }
}

float FlyoutScroller::MaxOffset() const {
    return std::max(0.0f, _content - _viewport);
}

void FlyoutScroller::RunGlides() {
    std::erase_if(_glides, [](const Glide &glide) {
        return ElapsedMs(glide.start) >= glide.ms;
    });
    float ahead = 0.0f;
    for (const Glide &glide : _glides) {
        float progress = std::min(1.0f, ElapsedMs(glide.start) / glide.ms);
        ahead += glide.distance * (1.0f - glide.ease(progress));
    }
    _offset = std::clamp(_target - ahead, 0.0f, MaxOffset());
}

// Each glide runs its own course and they add up, as the stock's do: a
// touchpad moves the target every few milliseconds, and one glide starting
// over each time would trail well behind the fingers.
void FlyoutScroller::GlideTo(float target, float ms, float (*ease)(float)) {
    float from = _target;
    _target = std::clamp(target, 0.0f, MaxOffset());
    if (_target != from) {
        _glides.push_back({_target - from, ms, ease, FlyoutClock::now()});
    }
}

void FlyoutScroller::JumpTo(float offset) {
    _glides.clear();
    _offset = std::clamp(offset, 0.0f, MaxOffset());
    _target = _offset;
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
    if (animate) {
        GlideTo(wanted, M::c_IntoViewMs, EaseOut);
    } else {
        JumpTo(wanted);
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
    if (OverBar()) {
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
    if (!OverBar()) {
        return 0.0f;
    }
    float since = ElapsedMs(_hoverStart) - M::c_RailExpandMs;
    return std::clamp(since / M::c_RailGrowMs, 0.0f, 1.0f);
}

D2D1_RECT_F FlyoutScroller::BarRect(float grow) const {
    float width = M::c_ScrollBarWidth +
                  (M::c_ScrollBarExpanded - M::c_ScrollBarWidth) * grow;
    float inset = M::c_ScrollBarInset +
                  (M::c_ScrollBarExpandedInset - M::c_ScrollBarInset) * grow;
    float edge = M::c_ScrollBarExpandedInset * _scale;
    float right = _bounds.right - inset * _scale;
    return D2D1::RectF(right - width * _scale, _bounds.top + edge, right,
                       _bounds.bottom - edge);
}

FlyoutScroller::Track FlyoutScroller::ThumbTrack() const {
    Track track;
    track.top = _bounds.top + M::c_ScrollEnd * _scale;
    track.height =
        (_bounds.bottom - _bounds.top) - 2 * M::c_ScrollEnd * _scale;
    track.thumbHeight = std::max(M::c_ScrollThumbMin * _scale,
                                 track.height * (_viewport / _content));
    // A drag can outlive the scrolling, when the list gets its room back.
    float down = Scrollable() ? _offset / MaxOffset() : 0.0f;
    track.thumbTop = track.top + (track.height - track.thumbHeight) * down;
    return track;
}

// The parts are where the widened bar has them, widened yet or not, and what
// shows as a row beside it is the row's.
FlyoutScroller::Part FlyoutScroller::PartAt(POINT point) const {
    auto x = static_cast<float>(point.x);
    auto y = static_cast<float>(point.y);
    D2D1_RECT_F bar = BarRect(1.0f);
    if (!Scrollable() || x < bar.left || x >= bar.right || y < bar.top ||
        y >= bar.bottom) {
        return Part::None;
    }
    Track track = ThumbTrack();
    if (y < track.top) {
        return Part::Up;
    }
    if (y >= track.top + track.height) {
        return Part::Down;
    }
    if (y < track.thumbTop) {
        return Part::Above;
    }
    return y < track.thumbTop + track.thumbHeight ? Part::Thumb : Part::Below;
}

float FlyoutScroller::StepOf(Part part) const {
    switch (part) {
    case Part::Up:
        return -M::c_ArrowStep;
    case Part::Down:
        return M::c_ArrowStep;
    case Part::Above:
        return -_viewport;
    case Part::Below:
        return _viewport;
    default:
        return 0.0f;
    }
}

void FlyoutScroller::Move(POINT point) {
    _pointer = point;
    // The timer has to run out the fade that follows.
    Activity();
    if (_held == Part::Thumb) {
        Track track = ThumbTrack();
        float travel = std::max(1.0f, track.height - track.thumbHeight);
        JumpTo((static_cast<float>(point.y) - _dragGrab - track.top) / travel *
               MaxOffset());
    } else if (Held()) {
        _onHeld = PartAt(point) == _held;
    }
    TrackPointer();
}

std::optional<POINT> FlyoutScroller::TrackPointer() {
    if (_pointer && !Held()) {
        Part over = PartAt(*_pointer);
        if (over != Part::None && !OverBar()) {
            _hoverStart = FlyoutClock::now();
        }
        _over = over;
    }
    return OverBar() || Held() ? std::nullopt : _pointer;
}

bool FlyoutScroller::Leave() {
    bool wasOver = OverBar();
    _over = Part::None;
    _pointer.reset();
    return wasOver;
}

bool FlyoutScroller::Press(POINT point) {
    _held = PartAt(point);
    if (!Held()) {
        return false;
    }
    if (_held == Part::Thumb) {
        _dragGrab = static_cast<float>(point.y) - ThumbTrack().thumbTop;
    } else {
        _onHeld = true;
        _nextStep = FlyoutClock::now() + M::c_RepeatDelay;
    }
    JumpTo(_offset + StepOf(_held));
    return true;
}

// A press whose pointer is off its part keeps its place in time: back on it,
// the step that came due meanwhile is taken at once, and only that one.
void FlyoutScroller::Repeat() {
    float step = StepOf(_held);
    auto now = FlyoutClock::now();
    if (step == 0.0f || !_onHeld || now < _nextStep) {
        return;
    }
    JumpTo(_offset + step);
    _nextStep += M::c_RepeatInterval;
    if (_nextStep < now) {
        _nextStep = now + M::c_RepeatInterval;
    }
}

bool FlyoutScroller::Release(POINT point) {
    bool wasHeld = Held();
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
    GlideTo(_target - static_cast<float>(delta) / WHEEL_DELTA *
                          M::c_WheelShare * _viewport,
            M::c_WheelMs, EaseOutEvenly);
    return true;
}

FlyoutScroller::Look FlyoutScroller::CurrentLook() const {
    if (!Scrollable()) {
        return {};
    }
    Look look = {_offset, Alpha(), Expand()};
    if (look.expand > 0.0f) {
        look.up = ArrowLook(Part::Up);
        look.down = ArrowLook(Part::Down);
    }
    return look;
}

FlyoutScroller::Arrow FlyoutScroller::ArrowLook(Part arrow) const {
    if (Held()) {
        return _held == arrow && _onHeld ? Arrow::Pressed : Arrow::Rest;
    }
    return _over == arrow ? Arrow::Hovered : Arrow::Rest;
}

bool FlyoutScroller::Tick(bool *repaint) {
    RunGlides();
    Repeat();
    *repaint = Stale();
    // Keep ticking while the rail still has something to do: repeat a press,
    // count down to its fade, run the fade, or wait out the expand delay and
    // the widening.
    return !_glides.empty() || StepOf(_held) != 0.0f ||
           (Scrollable() && (ElapsedMs(_idle) < Hold() + M::c_RailFadeMs ||
                             (OverBar() && Expand() < 1.0f)));
}

// Collapsed is a bare thumb against the panel; expanded adds a filled track
// with an arrow at each end. Everything in between is the same drawing with
// the widths and the opacity of what it adds scaled by the expansion.
void FlyoutScroller::Draw(ID2D1DeviceContext *d2d, const FlyoutTheme &theme) {
    _drawn = CurrentLook();
    float alpha = _drawn.alpha;
    if (alpha <= 0.0f) {
        return;
    }
    float grow = _drawn.expand;
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(d2d->CreateSolidColorBrush(WashColor(theme.scrollTrack),
                                          &brush))) {
        return;
    }
    D2D1_RECT_F bar = BarRect(grow);
    float centerX = (bar.left + bar.right) / 2;
    if (grow > 0.0f) {
        float radius = (bar.right - bar.left) / 2;
        brush->SetColor(WashColor(theme.scrollTrack, alpha * grow));
        d2d->FillRoundedRectangle({bar, radius, radius}, brush.Get());
        if (theme.scrollTrackBorder.alpha > 0.0f) {
            float width = M::c_ScrollBarBorder * _scale;
            float half = width / 2;
            brush->SetColor(WashColor(theme.scrollTrackBorder, alpha * grow));
            d2d->DrawRoundedRectangle(
                {D2D1::RectF(bar.left + half, bar.top + half,
                             bar.right - half, bar.bottom - half),
                 radius - half, radius - half},
                brush.Get(), width);
        }
    }

    Track track = ThumbTrack();
    float round = (M::c_ScrollBarWidth +
                   (M::c_ScrollThumbExpanded - M::c_ScrollBarWidth) * grow) /
                  2 * _scale;
    brush->SetColor(WashColor(
        grow > 0.0f ? theme.scrollThumbExpanded : theme.scrollThumb, alpha));
    d2d->FillRoundedRectangle(
        {D2D1::RectF(centerX - round, track.thumbTop, centerX + round,
                     track.thumbTop + track.thumbHeight),
         round, round},
        brush.Get());

    if (grow <= 0.0f) {
        return;
    }
    auto drawArrow = [&](Arrow look, float centerY, bool up) {
        brush->SetColor(WashColor(look == Arrow::Rest
                                      ? theme.scrollThumbExpanded
                                      : theme.scrollArrowActive,
                                  alpha * grow));
        float size = look == Arrow::Pressed ? M::c_ScrollArrowPressed : 1.0f;
        FillArrow(d2d, brush.Get(), D2D1::Point2F(centerX, centerY),
                  size * _scale, up);
    };
    float center = M::c_ScrollArrowCenter * _scale;
    drawArrow(_drawn.up, _bounds.top + center, true);
    drawArrow(_drawn.down, _bounds.bottom - center, false);
}

} // namespace MacishType::Windows
