#pragma once

#include <windows.h>

#include <d2d1_1.h>

#include <optional>

#include "FlyoutTheme.h"
#include "FlyoutTiming.h"

namespace MacishType::Windows {

// Logical, scaled by DPI at draw time: the stock switcher's scrolling, measured
// off it the way SwitcherMetrics is.
namespace FlyoutScrollMetrics {

// The scrollbar in both of its states: parked it is a bare thumb held off the
// right edge, under the pointer it grows into a track with a thumb and an
// arrow at each end, the thumb then traveling only between the arrows.
inline constexpr float c_ScrollBarWidth = 2.0f;
inline constexpr float c_ScrollBarInset = 3.0f;
inline constexpr float c_ScrollBarExpanded = 12.0f;
inline constexpr float c_ScrollBarExpandedInset = 1.0f;
inline constexpr float c_ScrollThumbExpanded = 6.0f;
inline constexpr float c_ScrollArrow = 6.0f;
inline constexpr float c_ScrollThumbMin = 16.0f;
// One wheel notch measured 64.5 physical pixels of content. Scrolling is not
// snapped to rows: the list comes to rest at arbitrary offsets.
inline constexpr float c_WheelStep = 32.0f;
inline constexpr float c_ScrollMs = 160.0f;

// The scrollbar is an indicator. It comes up with the panel and goes again
// about half a second after the panel settles; once the pointer has been over
// the panel it lingers about two seconds from the last pointer event, whether
// or not the pointer is still inside. Coming back is not animated at all.
// Resting on the bar holds it up and expands it after a delay; the widening
// itself is close enough to linear over its few frames.
inline constexpr float c_RailOpenHoldMs = 490.0f;
inline constexpr float c_RailIdleHoldMs = 2050.0f;
inline constexpr float c_RailFadeMs = 90.0f;
inline constexpr float c_RailExpandMs = 400.0f;
inline constexpr float c_RailGrowMs = 85.0f;

} // namespace FlyoutScrollMetrics

// A flyout list's vertical scrolling: the offset and its glide, a span
// brought into view, and the indicator scrollbar -- parked as a bare thumb,
// expanded under a resting pointer, dragged, wheeled, held up by activity and
// faded after it. Offsets and heights are logical, measured down the content
// from its top; the bounds it scrolls in are device pixels in window
// coordinates, the owner's to set before each frame, and mouse points arrive
// in the same coordinates. UI thread only.
class FlyoutScroller {
public:
    // The content's full height and how much of it the bounds show. The
    // offset is held inside the new range.
    void SetExtent(float content, float viewport);
    void SetBounds(const D2D1_RECT_F &bounds, float scale) {
        _bounds = bounds;
        _scale = scale;
    }
    // How long the scrollbar stays up after the panel settles before its
    // first fade.
    void SetOpenHold(float ms) { _openHold = ms; }
    // Back to the top, at rest, with the scrollbar's activity forgotten:
    // where a fresh show starts.
    void Reset();
    // The panel has settled after sliding in: the scrollbar's first hold
    // counts from here.
    void Settled();

    bool Scrollable() const { return MaxOffset() > 0.0f; }
    // How far down the content the bounds' top edge is.
    float Offset() const { return _offset; }
    // A row past either edge comes into view with half its height more of the
    // content showing beyond it, so the edge reads as "more this way" rather
    // than as the end of the list; a row already fully in view stays where it
    // is. The list ends clamp the peek away, which is what says "this is the
    // end".
    void ScrollIntoView(float top, float height, bool animate);
    // Anything the user did to the list: the scrollbar comes up and holds.
    void Activity();

    // The pointer moved over the panel, which counts as activity even when
    // it changes nothing else; in a drag the thumb follows it.
    void Move(POINT point);
    // The pointer left; true when it had been over the scrollbar.
    bool Leave();
    // Where the pointer is, for the row under it: none once it left, and
    // none while the scrollbar has it, which takes the hover from its row.
    // The list scrolls and the panel slides in under a pointer at rest, so
    // the owner asks before every frame of a panel at rest and works the
    // hover out again; a panel on the move keeps the hover it had.
    std::optional<POINT> TrackPointer();
    // True when the press landed on the scrollbar, which then keeps it from
    // the rows until Release; on the thumb it starts a drag.
    bool Press(POINT point);
    bool Held() const { return _held; }
    // True when the scrollbar had the press.
    bool Release(POINT point);
    // Lets go without a release: the mouse was taken away.
    void DropPress() {
        _held = false;
        _dragGrab.reset();
    }
    // False when there is nothing to scroll.
    bool Wheel(int delta);
    // Advances the glide; true while it is still running or the scrollbar
    // has a fade ahead of it. `repaint` says whether the frame is stale.
    bool Tick(bool *repaint);
    // Whether what Draw last drew is out of date.
    bool Stale() const { return CurrentLook() != _drawn; }

    void Draw(ID2D1DeviceContext *d2d, const FlyoutTheme &theme);

private:
    // What the thumb travels in, and how long it is.
    struct Track {
        float top;
        float height;
        float thumb;
    };
    // All that the clock and the pointer change about a frame.
    struct Look {
        float offset = 0.0f;
        float alpha = 0.0f;
        float expand = 0.0f;
        bool operator==(const Look &) const = default;
    };

    Look CurrentLook() const;
    // Brings the offset up to now.
    void Glide();
    void GlideTo(float target);
    float MaxOffset() const;
    float Hold() const;
    float Alpha() const;
    float Expand() const;
    // Parked, the whole height; the widening brings in an arrow at each end,
    // and the track between them.
    Track TrackAt(float grow) const;
    Track ExpandedTrack() const { return TrackAt(1.0f); }
    float ThumbTop(const Track &track) const;
    bool OverBar(POINT point) const;

    float _content = 0.0f;
    float _viewport = 0.0f;
    D2D1_RECT_F _bounds = {};
    float _scale = 1.0f;

    // Short of the target, the offset is gliding there.
    float _offset = 0.0f;
    float _target = 0.0f;
    float _from = 0.0f;
    FlyoutClock::time_point _start = {};

    // The activity clock: the scrollbar fades out a hold after the last
    // event, longer once the pointer has ever been over the panel.
    FlyoutClock::time_point _idle = {};
    FlyoutClock::time_point _hoverStart = {};
    float _openHold = FlyoutScrollMetrics::c_RailOpenHoldMs;
    bool _touched = false;
    std::optional<POINT> _pointer;
    bool _overBar = false;
    bool _held = false;
    // In a drag, from the top of the expanded thumb down to the pointer.
    std::optional<float> _dragGrab;
    Look _drawn;
};

} // namespace MacishType::Windows
