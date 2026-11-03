#pragma once

#include <chrono>
#include <functional>
#include <string>

#include "ControlLook.h"
#include "ScrollViewer.h"

namespace MacishType::Windows {

// NavigationView's shell: a pane of items, docked at the left or, in a
// narrow window, overlaying the page from the title bar's pane button; to
// its right the selected page's title over a ScrollViewer holding the page.
// Its children, in Tab order, are the pane button, the pane and the viewer.
class NavigationView : public Widget {
public:
    NavigationView(std::unique_ptr<Widget> paneToggle,
                   std::unique_ptr<Widget> pane);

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
    Widget *FocusScope() override { return _paneOpen ? Pane() : this; }
    // While the pane is open, a press anywhere off it only closes it; on the
    // pane button too, which then shows no press, unless the press is
    // another button's.
    bool PressDismissesOverlay(D2D1_POINT_2F point,
                               bool primary) const override;
    bool DismissOverlay() override { return ClosePane(); }

    Widget *PaneToggle() const { return children[0].get(); }
    Widget *Pane() const { return children[1].get(); }
    ScrollViewer &Scroller() const {
        return *static_cast<ScrollViewer *>(children[2].get());
    }
    void SetPane(std::unique_ptr<Widget> pane);
    // The title is in `titleLanguage`, the UI's when empty.
    void SetPage(std::unique_ptr<Widget> page, std::wstring title,
                 std::wstring titleLanguage, bool keepScroll);

    bool Narrow() const { return _narrow; }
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

    // The window's own title bar content, drawn over an overlaid pane that
    // reaches the top and under the pane button.
    std::function<void(Canvas &)> drawTitleBar;

private:
    // Slides the overlaid pane open or shut.
    void SlidePane(bool open);
    D2D1_RECT_F ContentColumn() const;
    void DrawOverlay(Canvas &canvas);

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
