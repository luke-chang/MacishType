#pragma once

#include <windows.h>

#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <optional>
#include <vector>

#include "FlyoutTheme.h"
#include "FlyoutTiming.h"
#include "SwitcherMetrics.h"
#include "SwitcherTypes.h"

namespace MacishType::Windows {

// The list both switcher surfaces show: rows carrying a badge, a language
// line and a name, the selection's accent bar, hover and press, the focus
// ring, and the indicator scrollbar. Geometry is logical and scaled at draw
// time; the bounds it draws into are the owner's to set before each frame,
// and mouse points arrive in the owner's window coordinates. UI thread only.
class SwitcherList {
public:
    // A selection on a disabled row moves on to the next enabled one.
    void SetEntries(std::vector<SwitcherEntry> entries, int selected);
    // The text formats bake their size, so a new scale means new formats. A
    // badge that cannot be shaped leaves its row without one.
    bool PrepareFormats(IDWriteFactory *dwrite, float scale);
    // Where the list draws, in window coordinates.
    void SetBounds(const D2D1_RECT_F &bounds) { _bounds = bounds; }
    // Forgets the ring, the hover, the press, the accent bar's crossfade and
    // the scrollbar's activity, and brings the selection into view: where a
    // fresh show starts.
    void ResetTransient();
    // The panel has settled after sliding in: the scrollbar's first hold
    // counts from here.
    void Settled();
    // How long the scrollbar stays up after the panel settles before its
    // first fade; the HUD holds it longer than the full flyout does.
    void SetRailOpenHold(float ms) { _railOpenHold = ms; }

    int Count() const { return static_cast<int>(_entries.size()); }
    // A row that exists and can be picked.
    bool Enabled(int row) const {
        return row >= 0 && row < Count() &&
               _entries[static_cast<size_t>(row)].enabled;
    }
    int Selected() const { return _selected; }
    void SetSelected(int index);
    // The next enabled row, wrapping, brought into view: what a completed
    // chord does. Animated, the scroll glides and the accent bar crossfades
    // over; a panel not on screen yet takes the step at rest.
    void SelectNext(bool animate);
    // Logical: the rows it has, up to the stock maximum; past that it
    // scrolls.
    float Height() const;

    // The ring's position: -1 for none, a row, or one of the stops past the
    // last row that the owner draws (the footer).
    int Focus() const { return _focus; }
    void SetFocus(int focus) { _focus = focus; }
    // Steps the ring, wrapping over the enabled rows and `extraStops` more;
    // from no ring, a step starts at the selection. A row is scrolled into
    // view.
    void MoveFocus(int step, int extraStops);

    void Draw(ID2D1DeviceContext *d2d, const FlyoutTheme &theme,
              const D2D1_COLOR_F &accent);

    // Mouse. Each reports whether a repaint is due.
    bool OnMouseMove(POINT point);
    bool OnMouseLeave();
    // True when the press landed on something (a row or the thumb); the
    // owner captures the mouse for the release.
    bool OnButtonDown(POINT point);
    // The row a click completed on, if any.
    std::optional<int> OnButtonUp(POINT point);
    bool OnWheel(int delta);
    bool Pressed() const { return _pressedRow >= 0 || _draggingThumb; }
    // Advances the animations; true while one is still running or the
    // scrollbar has a fade ahead of it. `moved` says whether this frame moved
    // anything, counting the one after the last that did.
    bool Tick(bool *moved);

private:
    struct Badge {
        Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
        D2D1_RECT_F ink = {};
    };
    // The expanded scrollbar's track, between its two arrows.
    struct Track {
        float top;
        float height;
        float thumb;
    };
    // A bar still going out after the selection left its row.
    struct Fade {
        int row;
        FlyoutClock::time_point start;
    };

    bool MakeBadge(IDWriteFactory *dwrite, const std::wstring &glyph,
                   Badge *badge) const;
    // The stop `step` away from `from`, wrapping over `stops` and passing
    // over disabled rows; the stops past the last row always count. `from`
    // itself when nothing else does.
    int Step(int from, int step, int stops) const;
    float MaxScroll() const;
    void ScrollRowIntoView(int row, bool animate);
    // Back to the selected row's bar alone, at full strength.
    void DropCrossfade();
    void Activity();
    float RailHold() const {
        return _railTouched ? SwitcherMetrics::c_RailIdleHoldMs : _railOpenHold;
    }
    float RailAlpha() const;
    float RailExpand() const;
    float IndicatorHeight(bool pressed) const;
    // The track between the arrows, which the widening brings in.
    Track TrackAt(float grow) const;
    Track ExpandedTrack() const { return TrackAt(1.0f); }
    float ThumbTop(const Track &track) const;
    int RowAt(POINT point) const;
    bool OverScrollBar(POINT point) const;
    void DrawRow(ID2D1DeviceContext *d2d, const FlyoutTheme &theme,
                 const D2D1_COLOR_F &accent, int index, float rowTop);
    void DrawRing(ID2D1DeviceContext *d2d, const FlyoutTheme &theme);
    void DrawScrollBar(ID2D1DeviceContext *d2d, const FlyoutTheme &theme);

    std::vector<SwitcherEntry> _entries;
    // One per entry; a row whose badge has no format draws without one.
    std::vector<Badge> _badges;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _titleFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _subtitleFormat;
    float _scale = 1.0f;
    D2D1_RECT_F _bounds = {};

    int _selected = 0;
    int _hoverRow = -1;
    int _pressedRow = -1;
    // Where the keyboard is, which is not where the selection is: the ring
    // moves on its own and only Enter moves the selection.
    int _focus = -1;

    // Logical scroll offset and its animation.
    float _scroll = 0.0f;
    float _scrollFrom = 0.0f;
    float _scrollTarget = 0.0f;
    FlyoutClock::time_point _scrollStart = {};
    bool _scrolling = false;

    // The accent bar's collapse-and-spring on press and release.
    FlyoutClock::time_point _indicatorStart = {};
    // Its crossfade when a chord moves the selection: when the selected row's
    // bar started coming in, and the bars still going out, each on its own
    // clock.
    FlyoutClock::time_point _selectionStart = {};
    std::vector<Fade> _fading;
    // The scrollbar's activity clock: it fades out a hold after the last
    // pointer event, longer once the pointer has ever been over the panel.
    FlyoutClock::time_point _railIdle = {};
    FlyoutClock::time_point _railHover = {};
    float _railOpenHold = SwitcherMetrics::c_RailOpenHoldMs;
    bool _wasMoving = false;
    bool _railTouched = false;
    bool _overBar = false;
    bool _draggingThumb = false;
    float _dragGrab = 0.0f;
};

} // namespace MacishType::Windows
