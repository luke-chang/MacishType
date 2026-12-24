#include "ReorderList.h"

#include <algorithm>
#include <cmath>

#include "../Look/CardLook.h"
#include "../Look/Motion.h"

namespace MacishType::Windows {

float ReorderList::Layout(float left, float top, float width) {
    // WinUI's list leaves room under its last row.
    return StackChildren(*this, left, top, width, 4) + 3;
}

void ReorderList::Draw(Canvas &canvas) {
    for (auto &row : children) {
        if (row.get() != _draggingRow) {
            DrawChild(canvas, row.get());
        }
    }
    if (_draggingRow) {
        DrawChild(canvas, _draggingRow);
    }
}

size_t ReorderList::IndexOf(const ReorderItem *row) const {
    return static_cast<size_t>(
        std::ranges::find(children, row,
                          [](const std::unique_ptr<Widget> &child) {
                              return child.get();
                          }) -
        children.begin());
}

void ReorderList::BeginDrag(ReorderItem *row, D2D1_POINT_2F point) {
    _draggingRow = row;
    _draggedFrom = IndexOf(row);
    _grab = point.y - row->bounds.top;
    Invalidate();
}

void ReorderList::Drag(D2D1_POINT_2F point) {
    ReorderItem *row = _draggingRow;
    if (row == nullptr) {
        return;
    }
    float rowHeight = row->bounds.bottom - row->bounds.top;
    float desiredTop =
        std::clamp(point.y - _grab, bounds.top, bounds.bottom - rowHeight);
    float desiredCenter = desiredTop + rowHeight / 2;
    // Trades places with a neighbor, which stays where it is drawn and
    // slides on from there.
    auto swapWith = [&](size_t index, size_t neighbor) {
        auto *other = static_cast<ReorderItem *>(children[neighbor].get());
        float before = other->bounds.top + other->offset;
        std::swap(children[neighbor], children[index]);
        Layout(bounds.left, bounds.top, bounds.right - bounds.left);
        other->offset = before - other->bounds.top;
    };
    for (bool moved = true; moved;) {
        size_t index = IndexOf(row);
        // The drag is clamped to the list, so at the very top the row's
        // center can only reach the first row's center: equality has to
        // count, or the first slot is unreachable.
        if (index > 0 && desiredCenter <= Center(children[index - 1]->bounds)) {
            swapWith(index, index - 1);
        } else if (index + 1 < children.size() &&
                   desiredCenter >= Center(children[index + 1]->bounds)) {
            swapWith(index, index + 1);
        } else {
            moved = false;
        }
    }
    row->offset = desiredTop - row->bounds.top;
    StartAnimation();
    Invalidate();
}

void ReorderList::EndDrag() {
    ReorderItem *row = _draggingRow;
    _draggingRow = nullptr;
    if (row == nullptr) {
        return;
    }
    StartAnimation();
    if (onReordered && IndexOf(row) != _draggedFrom) {
        onReordered();
    }
    RaiseStructureChanged(OwnerWindow());
    Invalidate();
}

void ReorderItem::Draw(Canvas &canvas) {
    Look::ReorderItemVisual visual{offset, _hint, List()->_draggingRow == this};
    Look::DrawReorderItem(canvas, bounds, visual, [&] { DrawContent(canvas); });
}

void ReorderItem::OnPress(D2D1_POINT_2F point) {
    _pressPoint = point;
    _dragStarted = false;
}

void ReorderItem::OnDrag(D2D1_POINT_2F point) {
    if (!_dragStarted) {
        if (std::fabs(point.y - _pressPoint.y) < 4) {
            return;
        }
        _dragStarted = true;
        List()->BeginDrag(this, _pressPoint);
    }
    List()->Drag(point);
}

void ReorderItem::OnRelease(bool) {
    if (_dragStarted) {
        _dragStarted = false;
        List()->EndDrag();
    }
}

bool ReorderItem::Animate(float milliseconds) {
    ReorderItem *dragged = List()->_draggingRow;
    bool hinting = Approach(_hint, dragged && dragged != this ? 1.0f : 0.0f,
                            milliseconds / Look::c_ReorderHintMilliseconds);
    if (dragged == this) {
        return hinting;
    }
    return Approach(offset, 0,
                    milliseconds * Look::c_ReorderSettlePerMillisecond) ||
           hinting;
}

} // namespace MacishType::Windows
