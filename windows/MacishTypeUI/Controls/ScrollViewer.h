#pragma once

#include "ControlLook.h"

namespace MacishType::Windows {

// A viewport over content taller than it, scrolled by the wheel, the page
// keys and a scrollbar along its right edge. Its bounds are the viewport;
// its one child is the content, laid out from the top of a column.
class ScrollViewer : public Widget {
public:
    Widget *Content() const {
        return children.empty() ? nullptr : children.front().get();
    }
    // `keepScroll` keeps the place the old content was scrolled to.
    void SetContent(std::unique_ptr<Widget> content, bool keepScroll);
    // Lays the content out across the column within the viewport.
    void Arrange(D2D1_RECT_F viewport, float columnLeft, float columnWidth);
    // The tallest content that needs no scrolling.
    float Room() const;

    void Draw(Canvas &canvas) override;
    D2D1_POINT_2F ChildOffset(const Widget *) const override {
        return {0, bounds.top - _scroll};
    }
    std::optional<D2D1_RECT_F> ChildClip(const Widget *) const override {
        return bounds;
    }
    bool Animate(float milliseconds) override;
    bool OnWheel(int delta) override;
    // Page Up, Page Down, Home and End scroll the content.
    bool OnDescendantKey(UINT key) override { return OnPageKey(key); }
    // Scrolls the widget, with a margin, into view.
    void BringIntoView(const Widget *widget) override;

    // The viewer itself is its scrollbar, over the content.
    Widget *HitChildren(D2D1_POINT_2F point) override;
    bool HitTestable() const override { return true; }
    bool HitSelf(D2D1_POINT_2F point) const override {
        return InScrollbar(point);
    }
    bool Draggable() const override { return true; }
    // Grabs the thumb, or pages toward the point off it.
    void OnPress(D2D1_POINT_2F point) override;
    void OnDrag(D2D1_POINT_2F point) override;
    void OnRelease(bool inside) override;

    // Page Up, Page Down, Home and End; false for other keys.
    bool OnPageKey(UINT key);

private:
    float MaxScroll() const;
    void SetScroll(float value, bool animate);
    void Wheel(int delta);
    // The track's length, the thumb's height, and where the thumb starts.
    struct Thumb {
        float track;
        float height;
        float top;
    };
    Thumb ThumbGeometry() const;
    // The scrollbar, under points in the viewer's own space.
    bool InScrollbar(D2D1_POINT_2F point) const;
    void DrawScrollbar(Canvas &canvas);

    float _scroll = 0;
    float _target = 0;
    float _contentHeight = 0;
    // Where in the thumb a drag holds it.
    float _grab = 0;
    bool _dragging = false;
};

} // namespace MacishType::Windows
