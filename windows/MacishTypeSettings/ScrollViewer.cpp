#include "ScrollViewer.h"

#include <algorithm>
#include <cmath>

namespace MacishType::Windows {

void ScrollViewer::SetContent(std::unique_ptr<Widget> content,
                              bool keepScroll) {
    content->parent = this;
    if (children.empty()) {
        children.push_back(std::move(content));
    } else {
        children.front() = std::move(content);
    }
    if (keepScroll) {
        _target = _scroll;
    } else {
        _scroll = 0;
        _target = 0;
    }
}

void ScrollViewer::Arrange(D2D1_RECT_F viewport, float columnLeft,
                           float columnWidth) {
    bounds = viewport;
    if (Widget *content = Content()) {
        _contentHeight = content->Layout(columnLeft, 0, columnWidth);
    }
    float maximum = MaxScroll();
    _scroll = std::clamp(_scroll, 0.0f, maximum);
    _target = std::clamp(_target, 0.0f, maximum);
    if (Widget *content = Content()) {
        ForEachWidget(content, [](Widget *widget) { widget->OnScrolled(); });
    }
}

void ScrollViewer::Draw(Canvas &canvas) {
    canvas.PushClip(bounds);
    canvas.PushOffset(0, bounds.top - _scroll);
    if (Widget *content = Content()) {
        content->Draw(canvas);
        DrawFocusWithin(canvas, content);
    }
    canvas.PopOffset();
    canvas.PopClip();
    DrawScrollbar(canvas);
}

bool ScrollViewer::Animate(float milliseconds) {
    if (_scroll == _target) {
        return false;
    }
    float alpha = 1.0f - std::exp(-milliseconds / 45.0f);
    _scroll += (_target - _scroll) * alpha;
    if (std::fabs(_target - _scroll) < 0.5f) {
        _scroll = _target;
    }
    Scrolled();
    return _scroll != _target;
}

float ScrollViewer::MaxScroll() const {
    return std::max(0.0f, _contentHeight + 28 - (bounds.bottom - bounds.top));
}

void ScrollViewer::SetScroll(float value, bool animate) {
    value = std::clamp(value, 0.0f, MaxScroll());
    _target = value;
    if (animate) {
        StartAnimation();
    } else {
        _scroll = value;
        Scrolled();
    }
}

void ScrollViewer::BringIntoView(const Widget *widget) {
    const Widget *content = Content();
    if (content == nullptr || !IsWithin(widget, content)) {
        return;
    }
    // The widget's bounds in the content's space.
    D2D1_POINT_2F origin = OriginOf(widget);
    D2D1_POINT_2F contentOrigin = OriginOf(content);
    float shift = origin.y - contentOrigin.y;
    float height = bounds.bottom - bounds.top;
    float top = widget->bounds.top + shift - 12;
    float bottom = widget->bounds.bottom + shift + 12;
    if (top < _target) {
        SetScroll(top, true);
    } else if (bottom > _target + height) {
        SetScroll(bottom - height, true);
    }
}

bool ScrollViewer::OnWheel(int delta) {
    if (Window *window = OwnerWindow()) {
        window->ClosePopup();
        window->CancelTooltip();
    }
    Wheel(delta);
    return true;
}

void ScrollViewer::Wheel(int delta) {
    if (delta % WHEEL_DELTA == 0) {
        SetScroll(_target - static_cast<float>(delta / WHEEL_DELTA) * 100,
                  true);
    } else {
        SetScroll(_scroll - static_cast<float>(delta) * 100 / WHEEL_DELTA,
                  false);
    }
}

bool ScrollViewer::OnPageKey(UINT key) {
    float page = bounds.bottom - bounds.top - 48;
    switch (key) {
    case VK_PRIOR:
        SetScroll(_target - page, true);
        return true;
    case VK_NEXT:
        SetScroll(_target + page, true);
        return true;
    case VK_HOME:
        SetScroll(0, true);
        return true;
    case VK_END:
        SetScroll(MaxScroll(), true);
        return true;
    }
    return false;
}

void ScrollViewer::Scrolled() {
    if (Widget *content = Content()) {
        ForEachWidget(content, [](Widget *widget) { widget->OnScrolled(); });
    }
    Invalidate();
}

bool ScrollViewer::InScrollbar(D2D1_POINT_2F point) const {
    return MaxScroll() > 0 && point.x >= bounds.right - 16 &&
           point.y >= bounds.top;
}

Widget *ScrollViewer::HitChildren(D2D1_POINT_2F point) {
    return InScrollbar(point) ? nullptr : Widget::HitChildren(point);
}

void ScrollViewer::OnPress(D2D1_POINT_2F point) {
    Thumb thumb = ThumbGeometry();
    if (point.y >= thumb.top && point.y < thumb.top + thumb.height) {
        _grab = point.y - thumb.top;
        _dragging = true;
    } else {
        SetScroll(_target + (point.y < thumb.top ? -1.0f : 1.0f) * thumb.track,
                  true);
    }
}

void ScrollViewer::OnDrag(D2D1_POINT_2F point) {
    if (!_dragging) {
        return;
    }
    Thumb thumb = ThumbGeometry();
    float ratio = (point.y - _grab - bounds.top - 4) /
                  std::max(1.0f, thumb.track - thumb.height);
    SetScroll(ratio * MaxScroll(), false);
}

void ScrollViewer::OnRelease(bool) { _dragging = false; }

ScrollViewer::Thumb ScrollViewer::ThumbGeometry() const {
    float maximum = MaxScroll();
    float track = bounds.bottom - bounds.top - 8;
    float height = std::max(24.0f, track * track / (track + maximum));
    return {track, height,
            bounds.top + 4 +
                (maximum > 0 ? (track - height) * _scroll / maximum : 0)};
}

void ScrollViewer::DrawScrollbar(Canvas &canvas) {
    if (MaxScroll() <= 0) {
        return;
    }
    Thumb thumb = ThumbGeometry();
    bool wide = Hovered() || _dragging;
    float width = wide ? 6.0f : 2.0f;
    float right = bounds.right - 4;
    D2D1_RECT_F track =
        D2D1::RectF(right - 10, bounds.top + 2, right + 2, bounds.bottom - 2);
    D2D1_COLOR_F ink = Colors().scrollThumb;
    if (HighContrast()) {
        const SystemColors &s = Colors().system;
        if (wide) {
            ContrastFrame(canvas, track, 4,
                          {s.window, s.buttonText, s.buttonText});
        }
        ink = wide ? s.highlight : s.buttonText;
    } else if (wide) {
        canvas.FillRounded(track, 4, Colors().subtleHover);
    }
    canvas.FillRounded(
        D2D1::RectF(right - width, thumb.top, right, thumb.top + thumb.height),
        width / 2, ink);
}

} // namespace MacishType::Windows
