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
        if (row.get() != draggingRow) {
            row->Draw(canvas);
        }
    }
    if (draggingRow) {
        draggingRow->Draw(canvas);
    }
}

void ReorderList::BeginDrag(ReorderItem *row, D2D1_POINT_2F point) {
    draggingRow = row;
    _grab = point.y - row->bounds.top;
    Invalidate();
}

void ReorderList::Drag(D2D1_POINT_2F point) {
    ReorderItem *row = draggingRow;
    if (row == nullptr) {
        return;
    }
    float rowHeight = row->bounds.bottom - row->bounds.top;
    float desiredTop =
        std::clamp(point.y - _grab, bounds.top, bounds.bottom - rowHeight);
    float desiredCenter = desiredTop + rowHeight / 2;
    auto indexOf = [&]() {
        for (size_t i = 0; i < children.size(); i++) {
            if (children[i].get() == row) {
                return i;
            }
        }
        return size_t{0};
    };
    for (bool moved = true; moved;) {
        moved = false;
        size_t index = indexOf();
        if (index > 0) {
            auto *previous =
                static_cast<ReorderItem *>(children[index - 1].get());
            // The drag is clamped to the list, so at the very top the row's
            // center can only reach the first row's center: equality has to
            // count, or the first slot is unreachable.
            if (desiredCenter <= Center(previous->bounds)) {
                float before = previous->bounds.top + previous->offset;
                std::swap(children[index - 1], children[index]);
                Layout(bounds.left, bounds.top, bounds.right - bounds.left);
                previous->offset = before - previous->bounds.top;
                moved = true;
                continue;
            }
        }
        if (index + 1 < children.size()) {
            auto *next = static_cast<ReorderItem *>(children[index + 1].get());
            if (desiredCenter >= Center(next->bounds)) {
                float before = next->bounds.top + next->offset;
                std::swap(children[index + 1], children[index]);
                Layout(bounds.left, bounds.top, bounds.right - bounds.left);
                next->offset = before - next->bounds.top;
                moved = true;
            }
        }
    }
    row->offset = desiredTop - row->bounds.top;
    StartAnimation();
    Invalidate();
}

void ReorderList::EndDrag() {
    ReorderItem *row = draggingRow;
    draggingRow = nullptr;
    if (row == nullptr) {
        return;
    }
    StartAnimation();
    if (onReordered) {
        onReordered();
    }
    RaiseStructureChanged(OwnerWindow());
    Invalidate();
}

void ReorderItem::Draw(Canvas &canvas) {
    Look::ReorderItemVisual visual{offset, _hint, List()->draggingRow == this};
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
    ReorderItem *dragged = List()->draggingRow;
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
