#include "NavigationPane.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "../Look/Motion.h"
#include "NavItem.h"

namespace MacishType::Windows {

namespace {

constexpr float c_IndicatorHalf = 8;

} // namespace

float NavigationPane::Layout(float left, float top, float width) {
    float y = top;
    for (auto &child : children) {
        if (child.get() != footer) {
            y += child->Layout(left, y, width);
        }
    }
    Window *window = OwnerWindow();
    float bottom = window != nullptr ? window->ClientHeight() : top;
    if (footer) {
        footer->Layout(left, bottom - 44, width);
    }
    bounds = D2D1::RectF(left, top, left + width, bottom);
    return bounds.bottom - top;
}

bool NavigationPane::Animate(float milliseconds) {
    if (!_move.active) {
        return false;
    }
    _move.elapsed += milliseconds;
    _move.active = _move.elapsed < Look::c_IndicatorMilliseconds;
    return true;
}

void NavigationPane::Select(const std::wstring &pageId) {
    _move.active = false;
    std::wstring from = std::exchange(_selected, pageId);
    if (from == pageId) {
        return;
    }
    NavItem *fromItem = ItemOf(from);
    NavItem *toItem = ItemOf(pageId);
    if (fromItem == nullptr || toItem == nullptr) {
        return;
    }
    _move.from = from;
    _move.fromCenter = Center(fromItem->bounds);
    _move.toCenter = Center(toItem->bounds);
    _move.elapsed = 0;
    _move.active = true;
    StartAnimation();
}

NavItem *NavigationPane::ItemOf(const std::wstring &pageId) {
    return FindFirst<NavItem>(
        this, [&pageId](NavItem *item) { return item->pageId == pageId; });
}

std::optional<Look::IndicatorSpan>
NavigationPane::IndicatorFor(const std::wstring &pageId, float middle) const {
    if (!_move.active) {
        if (pageId != _selected) {
            return std::nullopt;
        }
        return Look::IndicatorSpan{middle - c_IndicatorHalf,
                                   middle + c_IndicatorHalf, 1};
    }
    bool outgoing = pageId == _move.from;
    if (!outgoing && pageId != _selected) {
        return std::nullopt;
    }
    float progress =
        std::min(_move.elapsed / Look::c_IndicatorMilliseconds, 1.0f);
    float distance = _move.toCenter - _move.fromCenter;
    bool down = distance > 0;
    if (progress < 1.0f / 3) {
        float stretch =
            std::abs(distance) * Look::IndicatorStretch(progress * 3);
        return Look::IndicatorSpan{
            _move.fromCenter - c_IndicatorHalf - (down ? 0 : stretch),
            _move.fromCenter + c_IndicatorHalf + (down ? stretch : 0), 1};
    }
    float settle = Look::IndicatorSettle((progress - 1.0f / 3) * 1.5f);
    float travel = std::abs(distance) * settle;
    Look::IndicatorSpan span{0, 0, outgoing ? 1 - settle : 1};
    if (down) {
        span.top = _move.fromCenter - c_IndicatorHalf + travel;
        span.bottom = _move.toCenter + c_IndicatorHalf;
    } else {
        span.top = _move.toCenter - c_IndicatorHalf;
        span.bottom = _move.fromCenter + c_IndicatorHalf - travel;
    }
    return span;
}

} // namespace MacishType::Windows
