#pragma once

#include <chrono>

#include "App.h"
#include "ScrollViewer.h"

namespace MacishType::Windows {

// NavigationView's shell: a pane of items, docked at the left or, in a
// narrow window, overlaying the page from the title bar's pane button; to
// its right the selected page's title over a ScrollViewer holding the page.
// Its children, in Tab order, are the pane button, the pane and the viewer.
class NavigationView : public Widget {
public:
    static constexpr float c_PaneWidth = 300;

    NavigationView(std::unique_ptr<Widget> paneToggle,
                   std::unique_ptr<Widget> pane);

    // Lays the shell out over a client area of the size; true when the width
    // took it into or out of the narrow layout.
    bool Arrange(float width, float height);
    void Draw(Canvas &canvas) override;
    bool ShowsChild(const Widget *child) const override;
    D2D1_POINT_2F ChildOffset(const Widget *child) const override;
    Widget *HitChildren(D2D1_POINT_2F point) override;
    bool Animate(float milliseconds) override;

    Widget *PaneToggle() const { return children[0].get(); }
    Widget *Pane() const { return children[1].get(); }
    ScrollViewer &Scroller() const {
        return *static_cast<ScrollViewer *>(children[2].get());
    }
    void SetPane(std::unique_ptr<Widget> pane);
    void SetPage(std::unique_ptr<Widget> page, std::wstring title,
                 bool keepScroll);

    bool Narrow() const { return _narrow; }
    // Only ever while narrow.
    bool PaneOpen() const { return _paneOpen; }
    // Slides the overlaid pane open or shut.
    void SlidePane(bool open);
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
    D2D1_RECT_F ContentColumn() const;
    void DrawOverlay(Canvas &canvas);
    void DrawContrastPaneBorder(Canvas &canvas);

    std::wstring _title;
    bool _narrow = false;
    bool _paneOpen = false;
    // How far left of its docked place the pane is drawn.
    float _paneShift = 0;
    // The overlaid pane's slide; no slide runs while the duration is 0.
    std::chrono::steady_clock::time_point _paneStart;
    float _paneFrom = 0;
    float _paneTo = 0;
    float _paneDuration = 0;
};

} // namespace MacishType::Windows
