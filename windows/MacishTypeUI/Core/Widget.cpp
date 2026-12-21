#include "Widget.h"

#include <algorithm>
#include <unordered_map>

#include "Window.h"

namespace MacishType::Windows {

namespace {

// UI thread only, as every widget is.
int g_nextId = 1;
std::unordered_map<int, Widget *> g_registry;

} // namespace

Widget::Widget() : id(g_nextId++) { g_registry[id] = this; }

Widget::~Widget() {
    g_registry.erase(id);
    Window::Forget(this);
}

Window *Widget::OwnerWindow() const {
    const Widget *root = this;
    while (root->parent != nullptr) {
        root = root->parent;
    }
    return root->_window;
}

void Widget::Invalidate() const {
    if (Window *window = OwnerWindow()) {
        window->Invalidate();
    }
}

void Widget::Relayout() const {
    if (Window *window = OwnerWindow()) {
        window->Relayout();
    }
}

void Widget::StartAnimation() const {
    if (Window *window = OwnerWindow()) {
        window->StartAnimation();
    }
}

float Widget::Layout(float left, float top, float width) {
    float height = DesiredHeight();
    bounds = D2D1::RectF(left, top, left + width, top + height);
    return height;
}

void Widget::Draw(Canvas &canvas) { DrawChildren(canvas); }

void Widget::DrawChildren(Canvas &canvas) {
    if (!ChildrenVisible()) {
        return;
    }
    for (auto &child : children) {
        DrawChild(canvas, child.get());
    }
}

void Widget::DrawChildrenInView(Canvas &canvas) {
    if (!ChildrenVisible()) {
        return;
    }
    std::optional<D2D1_RECT_F> clip = ClipOf(this);
    float origin = OriginOf(this).y;
    for (auto &child : children) {
        if (!clip || (child->bounds.bottom + origin > clip->top &&
                      child->bounds.top + origin < clip->bottom)) {
            DrawChild(canvas, child.get());
        }
    }
}

void Widget::DrawChild(Canvas &canvas, Widget *child) {
    D2D1_POINT_2F offset = ChildOffset(child);
    std::optional<D2D1_RECT_F> clip = ChildClip(child);
    bool shifted = offset.x != 0 || offset.y != 0;
    if (clip) {
        canvas.PushClip(*clip);
    }
    if (shifted) {
        canvas.PushOffset(offset.x, offset.y);
    }
    child->Draw(canvas);
    if (shifted) {
        canvas.PopOffset();
    }
    if (clip) {
        canvas.PopClip();
    }
}

Widget *Widget::HitChildren(D2D1_POINT_2F point) {
    for (auto child = children.rbegin(); child != children.rend(); ++child) {
        if (Widget *hit = HitChild(child->get(), point)) {
            return hit;
        }
    }
    return nullptr;
}

Widget *Widget::HitChild(Widget *child, D2D1_POINT_2F point) {
    if (!ShowsChild(child)) {
        return nullptr;
    }
    std::optional<D2D1_RECT_F> clip = ChildClip(child);
    if (clip && !Contains(*clip, point)) {
        return nullptr;
    }
    D2D1_POINT_2F offset = ChildOffset(child);
    return HitTest(child,
                   D2D1::Point2F(point.x - offset.x, point.y - offset.y));
}

bool Widget::Hovered() const {
    const Window *window = OwnerWindow();
    return window != nullptr && window->HoveredWidget() == this &&
           (window->PressedWidget() == nullptr ||
            window->PressedWidget() == this);
}

bool Widget::Pressed() const {
    const Window *window = OwnerWindow();
    return window != nullptr && window->PressedWidget() == this &&
           window->HoveredWidget() == this;
}

bool Widget::Focused() const {
    const Window *window = OwnerWindow();
    return window != nullptr && window->FocusedWidget() == this;
}

bool Widget::IsEnabled() const {
    for (const Widget *widget = this; widget; widget = widget->parent) {
        if (!widget->enabled) {
            return false;
        }
    }
    return true;
}

std::wstring_view Widget::Language() const {
    for (const Widget *widget = this; widget; widget = widget->parent) {
        if (!widget->language.empty()) {
            return widget->language;
        }
    }
    return {};
}

Widget *FindWidget(int id) {
    auto found = g_registry.find(id);
    return found == g_registry.end() ? nullptr : found->second;
}

Widget *HitTest(Widget *root, D2D1_POINT_2F point) {
    if (!root->enabled) {
        return nullptr;
    }
    if (Widget *hit = root->HitChildren(point)) {
        return hit;
    }
    if (root->HitTestable() && root->HitSelf(point)) {
        return root;
    }
    return nullptr;
}

bool IsWithin(const Widget *widget, const Widget *ancestor) {
    for (; widget != nullptr; widget = widget->parent) {
        if (widget == ancestor) {
            return true;
        }
    }
    return false;
}

D2D1_POINT_2F OriginOf(const Widget *widget) {
    D2D1_POINT_2F origin{};
    for (; widget->parent != nullptr; widget = widget->parent) {
        D2D1_POINT_2F offset = widget->parent->ChildOffset(widget);
        origin.x += offset.x;
        origin.y += offset.y;
    }
    return origin;
}

std::optional<D2D1_RECT_F> ClipOf(const Widget *widget) {
    std::optional<D2D1_RECT_F> clip;
    for (; widget->parent != nullptr; widget = widget->parent) {
        std::optional<D2D1_RECT_F> own = widget->parent->ChildClip(widget);
        if (!own) {
            continue;
        }
        D2D1_POINT_2F origin = OriginOf(widget->parent);
        D2D1_RECT_F mapped =
            D2D1::RectF(own->left + origin.x, own->top + origin.y,
                        own->right + origin.x, own->bottom + origin.y);
        clip = clip ? D2D1::RectF(std::max(clip->left, mapped.left),
                                  std::max(clip->top, mapped.top),
                                  std::min(clip->right, mapped.right),
                                  std::min(clip->bottom, mapped.bottom))
                    : mapped;
    }
    // Disjoint clips leave nothing, not an inverted rect.
    if (clip) {
        clip->right = std::max(clip->right, clip->left);
        clip->bottom = std::max(clip->bottom, clip->top);
    }
    return clip;
}

bool IsShown(const Widget *widget) {
    for (; widget->parent != nullptr; widget = widget->parent) {
        if (!widget->parent->ShowsChild(widget)) {
            return false;
        }
    }
    return true;
}

void CollectFocusable(Widget *root, std::vector<Widget *> &out) {
    if (!root->enabled) {
        return;
    }
    if (root->Focusable()) {
        out.push_back(root);
    }
    for (auto &child : root->children) {
        if (root->ShowsChild(child.get())) {
            CollectFocusable(child.get(), out);
        }
    }
}

float StackChildren(Widget &widget, float left, float top, float width,
                    float gap) {
    float y = top;
    for (auto &child : widget.children) {
        y += child->Layout(left, y, width) + gap;
    }
    float height = widget.children.empty() ? 0 : y - top - gap;
    widget.bounds = D2D1::RectF(left, top, left + width, top + height);
    return height;
}

bool Approach(float &value, float target, float step) {
    if (value < target) {
        value = std::min(target, value + step);
    } else if (value > target) {
        value = std::max(target, value - step);
    }
    return value != target;
}

void ForEachWidget(Widget *root, const std::function<void(Widget *)> &visit) {
    visit(root);
    for (auto &child : root->children) {
        ForEachWidget(child.get(), visit);
    }
}

} // namespace MacishType::Windows
