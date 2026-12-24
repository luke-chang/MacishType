#pragma once

#include <functional>

#include "ControlLook.h"

namespace MacishType::Windows {

class ReorderItem;

// A list whose rows the pointer drags into a new order, as a WinUI ListView
// that reorders its items. Its children are ReorderItems, or while it has
// none, one widget that stands in for them.
class ReorderList : public Widget {
public:
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override { return UIA_ListControlTypeId; }

    // A drag put the rows in a new order.
    std::function<void()> onReordered;

private:
    // The rows drive the drag.
    friend class ReorderItem;

    void BeginDrag(ReorderItem *row, D2D1_POINT_2F point);
    void Drag(D2D1_POINT_2F point);
    void EndDrag();
    size_t IndexOf(const ReorderItem *row) const;

    ReorderItem *_draggingRow = nullptr;
    // The row's place as the drag began.
    size_t _draggedFrom = 0;
    float _grab = 0;
};

// A row of a ReorderList: a card the pointer drags. What it shows over the
// card, DrawContent draws.
class ReorderItem : public Widget {
public:
    void Draw(Canvas &canvas) final;
    bool HitTestable() const override { return true; }
    bool Draggable() const override { return true; }
    void OnPress(D2D1_POINT_2F point) override;
    void OnDrag(D2D1_POINT_2F point) override;
    void OnRelease(bool inside) override;
    CONTROLTYPEID ControlType() const override {
        return UIA_ListItemControlTypeId;
    }
    bool Animate(float milliseconds) override;

    // Where the row is drawn from its place, as it settles there.
    float offset = 0;

protected:
    virtual void DrawContent(Canvas &canvas) = 0;

private:
    ReorderList *List() const { return static_cast<ReorderList *>(parent); }

    bool _dragStarted = false;
    D2D1_POINT_2F _pressPoint{};
    // 0 at rest, 1 while another row is being dragged: the row shrinks and
    // fades, as the WinUI list does during a reorder.
    float _hint = 0;
};

} // namespace MacishType::Windows
