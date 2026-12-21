#pragma once

#include <windows.h>

#include <d2d1_1.h>

#include <optional>
#include <vector>

#include "FlyoutTiming.h"

namespace MacishType::Windows {

// Logical, scaled by DPI at draw time: the stock switcher's scrolling, measured
// off it.
namespace FlyoutScrollMetrics {

// The scrollbar in both of its states: parked it is a bare thumb held off the
// right edge, under the pointer it grows into a track, inset from the list's
// edges on all three sides, with a thumb and an arrow at each end. The ends
// belong to the arrows in both states: the thumb never travels into them.
inline constexpr float c_ScrollBarWidth = 2.0f;
inline constexpr float c_ScrollBarInset = 4.0f;
inline constexpr float c_ScrollBarExpanded = 12.0f;
inline constexpr float c_ScrollBarExpandedInset = 1.0f;
inline constexpr float c_ScrollBarBorder = 1.0f;
inline constexpr float c_ScrollThumbExpanded = 6.0f;
inline constexpr float c_ScrollThumbMin = 16.0f;
inline constexpr float c_ScrollEnd = 16.0f;
// From either end of the list to the middle of its arrow, and what a press
// shrinks the arrow to.
inline constexpr float c_ScrollArrowCenter = 9.0f;
inline constexpr float c_ScrollArrowPressed = 0.875f;

// Scrolling is not snapped to rows: the list comes to rest at arbitrary
// offsets. A wheel notch goes this share of the viewport.
inline constexpr float c_WheelShare = 0.15f;
inline constexpr float c_WheelMs = 250.0f;
inline constexpr float c_IntoViewMs = 160.0f;
// A press on an arrow goes this far, one on the track a viewport, both at
// once; held, they repeat.
inline constexpr float c_ArrowStep = 16.0f;
inline constexpr std::chrono::milliseconds c_RepeatDelay{500};
inline constexpr std::chrono::milliseconds c_RepeatInterval{65};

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

struct FlyoutScrollColors {
    D2D1_COLOR_F thumb;
    // The expanded bar's background, thumb and arrows, and an arrow under the
    // pointer or pressed.
    D2D1_COLOR_F track;
    D2D1_COLOR_F thumbExpanded;
    D2D1_COLOR_F arrowActive;
    // Around the expanded bar, inside its edge; transparent for none.
    D2D1_COLOR_F trackBorder;
};

// A flyout list's vertical scrolling: the offset and its glides, the wheel, a
// span brought into view, and the indicator scrollbar -- parked as a bare
// thumb, expanded under a resting pointer, dragged, stepped from its arrows
// and its track, held up by activity and faded after it. Offsets and heights
// are logical, measured down the content from its top; the bounds it scrolls
// in are device pixels in window coordinates, the owner's to set before each
// frame, and mouse points arrive in the same coordinates. UI thread only.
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
    // At rest at `offset`, held inside the range, with the scrollbar's
    // activity forgotten: where a fresh show starts.
    void Reset(float offset = 0.0f);
    // The panel has settled after sliding in: the scrollbar's first hold
    // counts from here.
    void Settled();

    bool Scrollable() const { return MaxOffset() > 0.0f; }
    // How far down the content the bounds' top edge is.
    float Offset() const { return _offset; }
    // Where the glides on their way take the offset.
    float Target() const { return _target; }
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
    // the rows until Release; on the thumb it starts a drag, anywhere else it
    // scrolls at once and goes on from Tick while it is held.
    bool Press(POINT point);
    bool Held() const { return _held != Part::None; }
    // Whether the scrollbar has the pointer, over it or holding it.
    bool HasPointer() const { return OverBar() || Held(); }
    // True when the scrollbar had the press.
    bool Release(POINT point);
    // Lets go without a release: the mouse was taken away.
    void DropPress() { _held = Part::None; }
    // False when there is nothing to scroll.
    bool Wheel(int delta);
    // Advances the glides and a held press; true while either is still running
    // or the scrollbar has a fade ahead of it. `repaint` says whether the
    // frame is stale.
    bool Tick(bool *repaint);
    // Whether what Draw last drew is out of date.
    bool Stale() const { return CurrentLook() != _drawn; }

    void Draw(ID2D1DeviceContext *d2d, const FlyoutScrollColors &colors);

private:
    // Down the scrollbar; Above and Below are the track either side of the
    // thumb.
    enum class Part { None, Up, Above, Thumb, Below, Down };
    enum class Arrow { Rest, Hovered, Pressed };
    // What the thumb travels in, and the thumb.
    struct Track {
        float top;
        float height;
        float thumbTop;
        float thumbHeight;
    };
    // A distance on its way to the target, and how it gets there.
    struct Glide {
        float distance;
        float ms;
        float (*ease)(float);
        FlyoutClock::time_point start;
    };
    // All that the clock and the pointer change about a frame.
    struct Look {
        float offset = 0.0f;
        float alpha = 0.0f;
        float expand = 0.0f;
        Arrow up = Arrow::Rest;
        Arrow down = Arrow::Rest;
        bool operator==(const Look &) const = default;
    };

    Look CurrentLook() const;
    Arrow ArrowLook(Part arrow) const;
    // Brings the offset up to now.
    void RunGlides();
    void GlideTo(float target, float ms, float (*ease)(float));
    // At once, dropping the glides on their way.
    void JumpTo(float offset);
    // How far one press of the part scrolls; zero for one that does not.
    float StepOf(Part part) const;
    void Repeat();
    float MaxOffset() const;
    float Hold() const;
    float Alpha() const;
    float Expand() const;
    // The bar's background, from parked (0) to widened (1).
    D2D1_RECT_F BarRect(float grow) const;
    Track ThumbTrack() const;
    Part PartAt(POINT point) const;
    bool OverBar() const { return _over != Part::None; }

    float _content = 0.0f;
    float _viewport = 0.0f;
    D2D1_RECT_F _bounds = {};
    float _scale = 1.0f;

    // The offset is the target less what the glides have left to go.
    float _offset = 0.0f;
    float _target = 0.0f;
    std::vector<Glide> _glides;

    // The activity clock: the scrollbar fades out a hold after the last
    // event, longer once the pointer has ever been over the panel.
    FlyoutClock::time_point _idle = {};
    FlyoutClock::time_point _hoverStart = {};
    float _openHold = FlyoutScrollMetrics::c_RailOpenHoldMs;
    bool _touched = false;
    std::optional<POINT> _pointer;
    Part _over = Part::None;
    Part _held = Part::None;
    // Whether the last move was still on the held part. The thumb arriving
    // under a pointer at rest does not count as leaving it.
    bool _onHeld = false;
    FlyoutClock::time_point _nextStep = {};
    // In a drag, from the top of the thumb down to the pointer.
    float _dragGrab = 0.0f;
    Look _drawn;
};

} // namespace MacishType::Windows
