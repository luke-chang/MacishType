#pragma once

#include <chrono>
#include <string>

#include "../Look/Metrics.h"
#include "ControlLook.h"
#include "NavigationPane.h"
#include "ScrollViewer.h"

namespace MacishType::Windows {

// NavigationView's shell: a pane of items, docked at the left or, in a
// narrow window, overlaying the page from the title bar's pane button; to
// its right the selected page's title, or a header of the app's own, over a
// ScrollViewer holding the page. Its children, in Tab order, are the pane
// button, the pane, the header if there is one, and the viewer.
class NavigationView : public Widget {
public:
    explicit NavigationView(std::unique_ptr<NavigationPane> pane,
                            float paneWidth = Look::c_PaneWidth);

    void Arrange(float width, float height) override;
    void Draw(Canvas &canvas) override;
    bool ShowsChild(const Widget *child) const override;
    D2D1_POINT_2F ChildOffset(const Widget *child) const override;
    // The overlaid pane hides the page under it.
    std::optional<D2D1_RECT_F> ChildClip(const Widget *child) const override;
    Widget *HitChildren(D2D1_POINT_2F point) override;
    bool Animate(float milliseconds) override;
    // The wheel scrolls the page from anywhere but an open pane.
    bool OnWheel(int delta) override;
    // The page keys scroll the page while the pane is shut.
    bool OnDescendantKey(UINT key) override;
    // An open pane keeps the focus within it, as SplitView does.
    Widget *FocusScope() override {
        if (_paneOpen) {
            return Pane();
        }
        return this;
    }
    // While the pane is open, a press anywhere off it only closes it; on the
    // pane button too, which then shows no press, unless the press is
    // another button's.
    bool PressDismissesOverlay(D2D1_POINT_2F point,
                               bool primary) const override;
    bool DismissOverlay() override { return ClosePane(); }

    Widget *PaneToggle() const { return children[0].get(); }
    NavigationPane *Pane() const {
        return static_cast<NavigationPane *>(children[1].get());
    }
    // Null where the page's title shows.
    Widget *Header() const {
        return children.size() > 3 ? children[2].get() : nullptr;
    }
    ScrollViewer &Scroller() const {
        return *static_cast<ScrollViewer *>(children.back().get());
    }
    // The focus goes from an item of the pane before to the same page's, or
    // to the selected one when that page is gone.
    void SetPane(std::unique_ptr<NavigationPane> pane);
    // Shows the header in place of the page's title, as wide as the page; the
    // page starts right under it and scrolls without it. Set once.
    void SetHeader(std::unique_ptr<Widget> header);
    // The title is in `titleLanguage`, the UI's when empty.
    void SetPage(std::unique_ptr<Widget> page, std::wstring title,
                 std::wstring titleLanguage, bool keepScroll);

    // Only ever while narrow.
    bool PaneOpen() const { return _paneOpen; }
    // Like SplitView, takes the focus into the pane, onto the selected item.
    void OpenPane(bool keyboard);
    // Hands the focus back to the pane button when it was in the pane; false
    // when the pane was not open.
    bool ClosePane();
    // What the pane button does.
    void TogglePane();
    // Where the overlaid pane stops covering the page; 0 when nothing covers
    // it.
    float OverlayRight() const;
    // Over the pane while it overlays the page, open or opening, below the
    // title bar.
    bool OverOverlay(D2D1_POINT_2F point) const;
    bool OverToggle(D2D1_POINT_2F point) const;

private:
    // Lays out and announces a pane or a page just put in.
    void Replaced();
    // Slides the overlaid pane open or shut.
    void SlidePane(bool open);
    D2D1_RECT_F ContentColumn() const;

    const float _paneWidth;
    std::wstring _title;
    std::wstring _titleLanguage;
    bool _narrow = false;
    bool _paneOpen = false;
    // Whether the pane opened from the keyboard; the focus goes back to the
    // pane button as it was then.
    bool _paneKeyboard = false;
    // How far left of its docked place the pane is drawn.
    float _paneShift = 0;
    // The overlaid pane's slide; no slide runs while the duration is 0.
    std::chrono::steady_clock::time_point _paneStart;
    float _paneFrom = 0;
    float _paneTo = 0;
    float _paneDuration = 0;
};

} // namespace MacishType::Windows
