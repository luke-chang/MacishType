#include "Widgets.h"

#include <commctrl.h>
#include <oleacc.h>
#include <richedit.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>

#pragma comment(lib, "comctl32")

namespace MacishType::Windows {

namespace {

// oleacc.h only declares these; the values are the header's DEFINE_GUIDs.
constexpr GUID c_AccPropServices = {
    0xb5f8350b,
    0x0548,
    0x48b1,
    {0xa6, 0xee, 0x88, 0xbd, 0x00, 0xb4, 0xa5, 0xe7}};
constexpr GUID c_AccNameProperty = {
    0x608d3df8,
    0x8128,
    0x4aa7,
    {0xa4, 0x28, 0xf5, 0x5e, 0x49, 0x26, 0x72, 0x91}};
constexpr GUID c_AccStateProperty = {
    0xa8d4d5b0,
    0x0a21,
    0x42d0,
    {0xa5, 0xc0, 0x51, 0x4e, 0x98, 0x4f, 0x45, 0x7b}};

int g_nextId = 1;
std::unordered_map<int, Widget *> g_registry;

const Palette &Colors() { return TheApp().colors; }

const Fonts &Font() { return TheApp().fonts; }

float Pixel() { return 1.0f / TheApp().Scale(); }

// An outline's width in pixels: a hairline, or 1 epx in high contrast.
float OutlineWidth() { return HighContrast() ? TheApp().Scale() : 1.0f; }

float Center(const D2D1_RECT_F &rect) { return (rect.top + rect.bottom) / 2; }

float EaseOutCubic(float t) {
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

// A cross on a filled circle, marking an error.
void DrawErrorBadge(Canvas &canvas, D2D1_POINT_2F center, D2D1_COLOR_F fill,
                    D2D1_COLOR_F cross) {
    canvas.FillEllipse(center, 8, 8, fill);
    canvas.Glyph(
        L'\xE711', Font().glyph8.Get(),
        D2D1::RectF(center.x - 8, center.y - 8, center.x + 8, center.y + 8),
        cross);
}

// A high contrast input box: outlined in the selection color while lit.
ContrastLook InputContrastLook(bool active, bool lit) {
    const SystemColors &s = Colors().system;
    return {s.buttonFace,
            !active ? s.grayText
            : lit   ? s.highlight
                    : s.buttonText,
            active ? s.buttonText : s.grayText};
}

// Moves the focus to the item before or after the current one for the up
// and down arrows; true when the key is one of them.
template <typename T>
bool FocusNeighbor(const std::vector<T *> &items, const Widget *current,
                   UINT key) {
    if (key != VK_UP && key != VK_DOWN) {
        return false;
    }
    auto at = std::find(items.begin(), items.end(), current);
    if (at == items.end()) {
        return false;
    }
    if (key == VK_UP && at != items.begin()) {
        SetFocusWidget(*(at - 1), true);
    } else if (key == VK_DOWN && at + 1 != items.end()) {
        SetFocusWidget(*(at + 1), true);
    }
    return true;
}

// Stacks the children 4 apart and takes their extent as the bounds; returns
// its height.
float StackChildren(Widget &widget, float left, float top, float width) {
    float y = top;
    for (auto &child : widget.children) {
        y += child->Layout(left, y, width) + 4;
    }
    float height = widget.children.empty() ? 0 : y - top - 4;
    widget.bounds = D2D1::RectF(left, top, left + width, top + height);
    return height;
}

} // namespace

namespace {

// The WinUI NavigationView's indicator move, as measured: for the first
// third the indicator stretches from the old item toward the new one,
// anchored at its old end and easing in; for the rest it shrinks into the
// new item, anchored at its new end and easing out, while the old item's
// copy fades. Each item clips its own copy, so the stretch shows as a short
// grow in the old item and the shrink as a short one in the new.
constexpr float c_IndicatorDuration = 600;
constexpr float c_IndicatorHalf = 8;

struct IndicatorMove {
    std::wstring from;
    std::wstring to;
    float fromCenter = 0;
    float toCenter = 0;
    float elapsed = 0;
    bool active = false;
};

IndicatorMove &TheIndicatorMove() {
    static IndicatorMove move;
    return move;
}

// The indicator's extent for the item of pageId, in the pane's coordinates;
// false when that item shows none.
bool IndicatorSpan(const std::wstring &pageId, float middle, float &top,
                   float &bottom, float &opacity) {
    const IndicatorMove &move = TheIndicatorMove();
    opacity = 1;
    if (!move.active) {
        if (pageId != TheApp().pageId) {
            return false;
        }
        top = middle - c_IndicatorHalf;
        bottom = middle + c_IndicatorHalf;
        return true;
    }
    bool outgoing = pageId == move.from;
    if (!outgoing && pageId != move.to) {
        return false;
    }
    float progress = std::min(move.elapsed / c_IndicatorDuration, 1.0f);
    float distance = move.toCenter - move.fromCenter;
    bool down = distance > 0;
    if (progress < 1.0f / 3) {
        float stretch = std::abs(distance) *
                        CubicBezier(0.9f, 0.1f, 1.0f, 0.2f, progress * 3);
        top = move.fromCenter - c_IndicatorHalf - (down ? 0 : stretch);
        bottom = move.fromCenter + c_IndicatorHalf + (down ? stretch : 0);
        return true;
    }
    float settle =
        CubicBezier(0.1f, 0.9f, 0.2f, 1.0f, (progress - 1.0f / 3) * 1.5f);
    float travel = std::abs(distance) * settle;
    if (down) {
        top = move.fromCenter - c_IndicatorHalf + travel;
        bottom = move.toCenter + c_IndicatorHalf;
    } else {
        top = move.toCenter - c_IndicatorHalf;
        bottom = move.fromCenter + c_IndicatorHalf - travel;
    }
    if (outgoing) {
        opacity = 1 - settle;
    }
    return true;
}

// Moves value toward target by step; true while it has not arrived.
bool Approach(float &value, float target, float step) {
    if (value < target) {
        value = std::min(target, value + step);
    } else if (value > target) {
        value = std::max(target, value - step);
    }
    return value != target;
}

LRESULT CALLBACK RichEditSubclass(HWND edit, UINT message, WPARAM wParam,
                                  LPARAM lParam, UINT_PTR, DWORD_PTR data) {
    auto *box = reinterpret_cast<TextBox *>(data);
    if (message == WM_PAINT) {
        LRESULT result = DefSubclassProc(edit, message, wParam, lParam);
        if (!box->Placeholder().empty() && GetWindowTextLengthW(edit) == 0) {
            RECT format;
            SendMessageW(edit, EM_GETRECT, 0,
                         reinterpret_cast<LPARAM>(&format));
            HDC dc = GetDC(edit);
            HGDIOBJ previous = SelectObject(dc, TheApp().editFont);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, box->IsEnabled() ? Colors().editPlaceholder
                                              : Colors().editTextDisabled);
            DrawTextW(dc, box->Placeholder().c_str(), -1, &format,
                      DT_SINGLELINE | DT_NOPREFIX | DT_LEFT | DT_TOP);
            SelectObject(dc, previous);
            ReleaseDC(edit, dc);
        }
        return result;
    }
    if (!box->IsEnabled()) {
        switch (message) {
        case WM_SETFOCUS:
            SetFocus(TheApp().window);
            return 0;
        case WM_SETCURSOR:
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return TRUE;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_LBUTTONUP:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_MBUTTONDOWN:
        case WM_CONTEXTMENU:
            return 0;
        }
    }
    // A rich edit has no menu of its own.
    if (message == WM_CONTEXTMENU) {
        box->ShowContextMenu(lParam);
        return 0;
    }
    // Selecting through the end would include the final paragraph mark, which
    // the selection highlight draws as an extra cell.
    if (message == WM_KEYDOWN && wParam == 'A' && GetKeyState(VK_CONTROL) < 0 &&
        GetKeyState(VK_MENU) >= 0) {
        SendMessageW(edit, EM_SETSEL, 0, GetWindowTextLengthW(edit));
        return 0;
    }
    if (message == WM_GETOBJECT) {
        LRESULT result = 0;
        if (TextBoxGetObject(box, wParam, lParam, result)) {
            return result;
        }
    }
    // A focused number box takes the wheel.
    if (message == WM_MOUSEWHEEL && GetFocus() == edit && box->IsNumber()) {
        box->Wheel(GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    }
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(edit, RichEditSubclass, 1);
    }
    return DefSubclassProc(edit, message, wParam, lParam);
}

} // namespace

// ---------------------------------------------------------------- base

Widget::Widget() : id(g_nextId++) { g_registry[id] = this; }

Widget::~Widget() {
    g_registry.erase(id);
    App &app = TheApp();
    if (app.hovered == this) {
        app.hovered = nullptr;
    }
    if (app.pressed == this) {
        app.pressed = nullptr;
    }
    if (app.focused == this) {
        app.focused = nullptr;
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
        D2D1_POINT_2F offset = ChildOffset(child.get());
        std::optional<D2D1_RECT_F> clip = ChildClip(child.get());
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
}

Widget *Widget::HitChildren(D2D1_POINT_2F point) {
    for (auto child = children.rbegin(); child != children.rend(); ++child) {
        if (!ShowsChild(child->get())) {
            continue;
        }
        std::optional<D2D1_RECT_F> clip = ChildClip(child->get());
        if (clip && !Contains(*clip, point)) {
            continue;
        }
        D2D1_POINT_2F offset = ChildOffset(child->get());
        if (Widget *hit =
                HitTest(child->get(), D2D1::Point2F(point.x - offset.x,
                                                    point.y - offset.y))) {
            return hit;
        }
    }
    return nullptr;
}

bool Widget::Hovered() const {
    const App &app = TheApp();
    return app.hovered == this &&
           (app.pressed == nullptr || app.pressed == this);
}

bool Widget::Pressed() const {
    const App &app = TheApp();
    return app.pressed == this && app.hovered == this;
}

bool Widget::Focused() const { return TheApp().focused == this; }

bool Widget::IsEnabled() const {
    for (const Widget *widget = this; widget; widget = widget->parent) {
        if (!widget->enabled) {
            return false;
        }
    }
    return true;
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
    return clip;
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

void ForEachWidget(Widget *root, const std::function<void(Widget *)> &visit) {
    visit(root);
    for (auto &child : root->children) {
        ForEachWidget(child.get(), visit);
    }
}

// ---------------------------------------------------------------- pane

NavItem::NavItem(std::wstring page, wchar_t glyph, std::wstring badge,
                 std::wstring label, bool dimmed, bool failed)
    : pageId(std::move(page)), _glyph(glyph), _badge(std::move(badge)),
      _dimmed(dimmed), _failed(failed) {
    name = std::move(label);
}

bool NavItem::IsSelected() const { return TheApp().pageId == pageId; }

float NavItem::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left + 16, top + 2, left + width - 4, top + 38);
    return 40;
}

void NavItem::Draw(Canvas &canvas) {
    const Palette &colors = Colors();
    bool contrast = HighContrast();
    bool lit = Hovered() || IsSelected();
    SubtleFill(canvas, bounds, Pressed(), lit);
    float middle = Center(bounds);
    float top = 0;
    float bottom = 0;
    float opacity = 1;
    if (IndicatorSpan(pageId, middle, top, bottom, opacity)) {
        // Each item clips its own indicator, 1 inside its fill.
        canvas.PushClip(D2D1::RectF(bounds.left, bounds.top + 1,
                                    bounds.left + 3, bounds.bottom - 1));
        canvas.PushOpacity(opacity);
        canvas.FillRounded(
            D2D1::RectF(bounds.left, top, bounds.left + 3, bottom), 1.5f,
            contrast ? colors.system.highlightText : colors.accent);
        canvas.PopOpacity();
        canvas.PopClip();
    }
    // A disabled engine's item stays selectable, so high contrast keeps its
    // text out of the disabled gray.
    D2D1_COLOR_F color = contrast  ? (lit ? colors.system.highlightText
                                          : colors.system.buttonText)
                         : _dimmed ? colors.textDisabled
                                   : colors.textPrimary;
    D2D1_RECT_F icon = D2D1::RectF(bounds.left + 8, middle - 12,
                                   bounds.left + 32, middle + 12);
    if (!_badge.empty()) {
        canvas.Glyph(_badge[0], Font().badge.Get(), icon, color);
    } else {
        canvas.Glyph(_glyph, Font().glyph16.Get(), icon, color);
    }
    float right = bounds.right - (_failed ? 44 : 12);
    canvas.Text(name, Font().body.Get(),
                D2D1::RectF(bounds.left + 44, bounds.top, right, bounds.bottom),
                color, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (_failed) {
        const SystemColors &s = colors.system;
        DrawErrorBadge(canvas, D2D1::Point2F(bounds.right - 20, middle),
                       contrast ? (lit ? s.highlightText : s.highlight)
                                : colors.critical,
                       contrast ? (lit ? s.highlight : s.highlightText)
                                : colors.textOnAccent);
    }
}

void NavItem::Activate() { ShowPage(pageId); }

bool NavItem::OnKey(UINT key) {
    return FocusNeighbor(FindAll<NavItem>(TheApp().Pane()), this, key);
}

void MoveIndicator(const std::wstring &fromPage, const std::wstring &toPage) {
    IndicatorMove &move = TheIndicatorMove();
    move.active = false;
    if (fromPage == toPage || TheApp().Pane() == nullptr) {
        return;
    }
    auto itemOf = [](const std::wstring &pageId) {
        return FindFirst<NavItem>(TheApp().Pane(), [&](NavItem *item) {
            return item->pageId == pageId;
        });
    };
    NavItem *from = itemOf(fromPage);
    NavItem *to = itemOf(toPage);
    if (from == nullptr || to == nullptr) {
        return;
    }
    move.from = fromPage;
    move.to = toPage;
    move.fromCenter = Center(from->bounds);
    move.toCenter = Center(to->bounds);
    move.elapsed = 0;
    move.active = true;
}

bool StepIndicator(float milliseconds) {
    IndicatorMove &move = TheIndicatorMove();
    if (!move.active) {
        return false;
    }
    move.elapsed += milliseconds;
    move.active = move.elapsed < c_IndicatorDuration;
    return true;
}

float NavHeader::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left, top, left + width, top + 109.5f);
    return 109.5f;
}

void NavHeader::Draw(Canvas &canvas) {
    App &app = TheApp();
    canvas.Bitmap(AppIcon(), D2D1::RectF(bounds.left + 16, bounds.top + 24,
                                         bounds.left + 76, bounds.top + 84));
    float textTop = bounds.top + 35.5f;
    canvas.Text(
        L"MacishType", Font().bodyStrong.Get(),
        D2D1::RectF(bounds.left + 90, textTop, bounds.right, textTop + 20),
        app.colors.textPrimary);
    canvas.Text(
        L"版本 0.3.0", Font().caption.Get(),
        D2D1::RectF(bounds.left + 90, textTop + 20, bounds.right, textTop + 36),
        app.colors.textSecondary);
}

float Separator::Layout(float left, float top, float width) {
    bounds =
        D2D1::RectF(left + 16, top + 3, left + width - 4, top + 3 + Pixel());
    return 7;
}

void Separator::Draw(Canvas &canvas) {
    canvas.Fill(D2D1::RectF(bounds.left, bounds.top, bounds.right,
                            bounds.top + OutlineWidth() * Pixel()),
                Colors().divider);
}

float Pane::Layout(float left, float top, float width) {
    float y = top;
    for (auto &child : children) {
        if (child.get() != footer) {
            y += child->Layout(left, y, width);
        }
    }
    if (footer) {
        footer->Layout(left, TheApp().ClientHeight() - 44, width);
    }
    bounds = D2D1::RectF(left, top, left + width, TheApp().ClientHeight());
    return bounds.bottom - top;
}

// ---------------------------------------------------------------- page
// structure

float PageRoot::Layout(float left, float top, float width) {
    return StackChildren(*this, left, top, width);
}

// The page's first header takes no margin above.
float SectionHeader::Layout(float left, float top, float width) {
    float margin =
        parent && parent->children.front().get() == this ? 0.0f : 24.0f;
    bounds =
        D2D1::RectF(left + 1, top + margin, left + width, top + margin + 20);
    return margin + 24;
}

void SectionHeader::Draw(Canvas &canvas) {
    canvas.Text(name, Font().bodyStrong.Get(), bounds, Colors().textPrimary,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

float SectionFooter::Layout(float left, float top, float width) {
    _layout = WrappedLayout(UIDevices().dwrite.Get(), name,
                            Font().caption.Get(), width - 2);
    float height = LayoutHeight(_layout.Get());
    bounds = D2D1::RectF(left + 1, top + 4, left + width - 1, top + 4 + height);
    return 4 + height;
}

void SectionFooter::Draw(Canvas &canvas) {
    canvas.Layout(_layout.Get(), D2D1::Point2F(bounds.left, bounds.top),
                  Colors().textSecondary);
}

void TextPair::Layout(const std::wstring &header,
                      const std::wstring &description, float width) {
    _header = WrappedLayout(UIDevices().dwrite.Get(), header, Font().body.Get(),
                            width);
    _description = WrappedLayout(UIDevices().dwrite.Get(), description,
                                 Font().caption.Get(), width);
}

float TextPair::Height() const {
    return LayoutHeight(_header.Get()) + LayoutHeight(_description.Get());
}

void TextPair::Draw(Canvas &canvas, D2D1_POINT_2F origin,
                    D2D1_COLOR_F headerColor,
                    D2D1_COLOR_F descriptionColor) const {
    if (_header) {
        canvas.Layout(_header.Get(), origin, headerColor);
    }
    if (_description) {
        canvas.Layout(
            _description.Get(),
            D2D1::Point2F(origin.x, origin.y + LayoutHeight(_header.Get())),
            descriptionColor);
    }
}

Card::Card(wchar_t icon, std::wstring header, std::wstring description,
           std::unique_ptr<Widget> control)
    : _icon(icon), _header(std::move(header)),
      _description(std::move(description)) {
    name = _header;
    if (control) {
        if (control->name.empty()) {
            control->name = _header;
        }
        _control = Add(std::move(control));
    }
}

float Card::Layout(float left, float top, float width) {
    float controlWidth = _control ? _control->DesiredWidth() : 0;
    float textLeft = left + 16 + (_icon ? 42.0f : 0.0f);
    float textRight = left + width - 16 - (_control ? controlWidth + 16 : 0);
    float textWidth = std::max(textRight - textLeft, 40.0f);
    _text.Layout(_header, _description, textWidth);
    float textHeight = _text.Height();
    float height = std::max(68.0f, textHeight + 32);
    _textTop = top + (height - textHeight) / 2;
    bounds = D2D1::RectF(left, top, left + width, top + height);
    if (_control) {
        float controlHeight = _control->DesiredHeight();
        _control->Layout(left + width - 16 - controlWidth,
                         top + (height - controlHeight) / 2, controlWidth);
    }
    return height;
}

void Card::Draw(Canvas &canvas) {
    const Palette &colors = Colors();
    canvas.FillRounded(bounds, 4, colors.cardBackground);
    canvas.StrokeRounded(bounds, 4, colors.cardStroke, OutlineWidth());
    float middle = Center(bounds);
    bool active = IsEnabled();
    D2D1_COLOR_F primary = active ? colors.textPrimary : colors.textDisabled;
    if (_icon) {
        canvas.Glyph(_icon, Font().glyph20.Get(),
                     D2D1::RectF(bounds.left + 18, middle - 12,
                                 bounds.left + 38, middle + 12),
                     primary);
    }
    float textLeft = bounds.left + 16 + (_icon ? 42.0f : 0.0f);
    _text.Draw(canvas, D2D1::Point2F(textLeft, _textTop), primary,
               active ? colors.textSecondary : colors.textDisabled);
    DrawChildren(canvas);
}

InfoBar::InfoBar(std::wstring title, std::wstring message,
                 std::unique_ptr<Widget> action)
    : _title(std::move(title)), _message(std::move(message)) {
    name = _title + L"：" + _message;
    _action = Add(std::move(action));
}

float InfoBar::Layout(float left, float top, float width) {
    float textLeft = left + 16 + 16 + 12;
    float textWidth = std::max(left + width - 16 - textLeft, 40.0f);
    std::wstring text = _title + L"  " + _message;
    _layout = MakeLayout(UIDevices().dwrite.Get(), text, Font().body.Get(),
                         textWidth);
    _layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    _layout->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD,
                           {0, static_cast<UINT32>(_title.size())});
    float textHeight = LayoutHeight(_layout.Get());
    _action->Layout(textLeft, top + 14 + textHeight + 8,
                    _action->DesiredWidth());
    float height = 14 + textHeight + 8 + 32 + 14;
    bounds = D2D1::RectF(left, top, left + width, top + height);
    return height + 8;
}

void InfoBar::Draw(Canvas &canvas) {
    const Palette &colors = Colors();
    canvas.FillRounded(bounds, 4, colors.criticalBackground);
    canvas.StrokeRounded(bounds, 4, colors.cardStroke, OutlineWidth());
    DrawErrorBadge(canvas, D2D1::Point2F(bounds.left + 24, bounds.top + 24),
                   colors.critical,
                   HighContrast() ? colors.system.window : colors.textOnAccent);
    canvas.Layout(_layout.Get(),
                  D2D1::Point2F(bounds.left + 44, bounds.top + 14),
                  colors.textPrimary);
    DrawChildren(canvas);
}

// ---------------------------------------------------------------- toggle
// switch

ToggleSwitch::ToggleSwitch(bool on, std::function<void(bool)> onChange)
    : _on(on), _knob(on ? 1.0f : 0.0f), _onChange(std::move(onChange)) {}

float ToggleSwitch::DesiredWidth() {
    return std::max(MeasureTextWidth(UIDevices().dwrite.Get(),
                                     Font().body.Get(), L"開啟"),
                    MeasureTextWidth(UIDevices().dwrite.Get(),
                                     Font().body.Get(), L"關閉")) +
           12 + 40;
}

void ToggleSwitch::Draw(Canvas &canvas) {
    const Palette &colors = Colors();
    float middle = Center(bounds);
    bool active = IsEnabled();
    canvas.Text(
        _on ? L"開啟" : L"關閉", Font().body.Get(),
        D2D1::RectF(bounds.left, bounds.top, bounds.right - 52, bounds.bottom),
        active ? colors.textPrimary : colors.textDisabled,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    D2D1_RECT_F track =
        D2D1::RectF(bounds.right - 40, middle - 10, bounds.right, middle + 10);
    bool hover = Hovered();
    D2D1_COLOR_F knob = !active ? (_on ? colors.textOnAccentDisabled
                                       : colors.controlStrongFillDisabled)
                        : _on   ? colors.textOnAccent
                                : colors.controlStrong;
    if (HighContrast()) {
        // Hovered or held, on and off trade their colors.
        const SystemColors &s = colors.system;
        ContrastLook look =
            !active ? ContrastLook{s.window, s.grayText, s.grayText}
            : _on
                ? (hover
                       ? ContrastLook{s.buttonFace, s.buttonText, s.buttonText}
                       : ContrastLook{s.highlight, s.highlight,
                                      s.highlightText})
                : (hover
                       ? ContrastLook{s.highlightText, s.highlight, s.highlight}
                       : ContrastLook{s.buttonFace, s.buttonText,
                                      s.buttonText});
        ContrastFrame(canvas, track, 10, look);
        knob = look.text;
    } else if (!active) {
        // Off loses its fill; on keeps a gray one.
        if (_on) {
            canvas.FillRounded(track, 10, colors.accentDisabled);
        } else {
            canvas.StrokeRounded(track, 10, colors.controlStrongStrokeDisabled);
        }
    } else if (_on) {
        canvas.FillRounded(track, 10,
                           hover ? colors.accentSecondary : colors.accent);
    } else {
        canvas.FillRounded(track, 10,
                           hover ? colors.controlAltHover : colors.controlAlt);
        canvas.StrokeRounded(track, 10, colors.controlStrong);
    }
    float position = EaseOutCubic(_knob);
    float x = track.left + 10 + (track.right - track.left - 20) * position;
    float radius = hover ? 7.0f : 6.0f;
    float halfWidth = Pressed() ? 8.5f : radius;
    canvas.FillRounded(D2D1::RectF(x - halfWidth, middle - radius,
                                   x + halfWidth, middle + radius),
                       radius, knob);
}

void ToggleSwitch::Toggle() {
    ToggleState before = GetToggleState();
    _on = !_on;
    StartAnimation();
    Invalidate();
    if (_onChange) {
        _onChange(_on);
    }
    RaiseToggleChanged(this, before, GetToggleState());
}

bool ToggleSwitch::Animate(float milliseconds) {
    return Approach(_knob, _on ? 1.0f : 0.0f, milliseconds / 167.0f);
}

// ---------------------------------------------------------------- combo box

ComboBox::ComboBox(std::vector<std::wstring> options, int index,
                   std::function<void(int)> onChange)
    : _options(std::move(options)), _index(index),
      _onChange(std::move(onChange)) {}

float ComboBox::DesiredWidth() {
    float widest = 0;
    for (const auto &option : _options) {
        widest = std::max(widest, MeasureTextWidth(UIDevices().dwrite.Get(),
                                                   Font().body.Get(), option));
    }
    return std::max(200.0f, widest + 11 + 12 + 12 + 14);
}

void ComboBox::Draw(Canvas &canvas) {
    const Palette &colors = Colors();
    D2D1_COLOR_F fill = Pressed()   ? colors.controlFillPressed
                        : Hovered() ? colors.controlFillHover
                                    : colors.controlFill;
    bool active = IsEnabled();
    D2D1_COLOR_F text = !active     ? colors.textDisabled
                        : Pressed() ? colors.textSecondary
                                    : colors.textPrimary;
    D2D1_COLOR_F chevron = active ? colors.textSecondary : colors.textDisabled;
    if (HighContrast()) {
        ContrastLook look = InputContrastLook(active, Hovered());
        ContrastFrame(canvas, bounds, 4, look);
        text = chevron = look.text;
    } else {
        ControlFrame(canvas, bounds, fill, active);
    }
    canvas.Text(Value(), Font().body.Get(),
                D2D1::RectF(bounds.left + 11, bounds.top, bounds.right - 40,
                            bounds.bottom),
                text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    float middle = Center(bounds);
    canvas.Glyph(L'\xE70D', Font().glyph12.Get(),
                 D2D1::RectF(bounds.right - 32, middle - 8, bounds.right - 12,
                             middle + 8),
                 chevron);
}

void ComboBox::Activate() { SetExpanded(true); }

void ComboBox::Choose(int index) {
    index = std::clamp(index, 0, static_cast<int>(_options.size()) - 1);
    if (index == _index) {
        return;
    }
    _index = index;
    Invalidate();
    if (_onChange) {
        _onChange(index);
    }
}

bool ComboBox::OnKey(UINT key) {
    bool alt = GetKeyState(VK_MENU) < 0;
    if ((key == VK_DOWN && alt) || key == VK_F4) {
        Activate();
        return true;
    }
    if (key == VK_UP || key == VK_DOWN) {
        Choose(_index + (key == VK_DOWN ? 1 : -1));
        return true;
    }
    return false;
}

ExpandCollapseState ComboBox::GetExpandState() const {
    return PopupOpen() && PopupAnchor() == this ? ExpandCollapseState_Expanded
                                                : ExpandCollapseState_Collapsed;
}

void ComboBox::SetExpanded(bool expanded) {
    if (!expanded) {
        ClosePopup();
        return;
    }
    std::vector<PopupItem> items;
    for (const auto &option : _options) {
        items.push_back({option});
    }
    OpenPopup(this, std::move(items), _index, true,
              [this](int chosen) { Choose(chosen); });
}

// ---------------------------------------------------------------- buttons

Button::Button(std::wstring text, bool accent, std::function<void()> onClick)
    : _accent(accent), _onClick(std::move(onClick)) {
    name = std::move(text);
}

float Button::DesiredWidth() {
    return std::max(120.0f, MeasureTextWidth(UIDevices().dwrite.Get(),
                                             Font().body.Get(), name) +
                                22);
}

void Button::Draw(Canvas &canvas) {
    const Palette &colors = Colors();
    D2D1_COLOR_F text = colors.textPrimary;
    bool active = IsEnabled();
    if (HighContrast()) {
        ContrastLook look =
            ButtonContrastLook(_accent, Hovered(), Pressed(), active);
        ContrastFrame(canvas, bounds, 4, look);
        text = look.text;
    } else if (_accent && !active) {
        canvas.FillRounded(bounds, 4, colors.accentDisabled);
        text = colors.textOnAccentDisabled;
    } else if (_accent) {
        D2D1_COLOR_F fill = Pressed()   ? colors.accentTertiary
                            : Hovered() ? colors.accentSecondary
                                        : colors.accent;
        canvas.FillRounded(bounds, 4, fill);
        text = colors.textOnAccent;
    } else {
        D2D1_COLOR_F fill = Pressed()   ? colors.controlFillPressed
                            : Hovered() ? colors.controlFillHover
                                        : colors.controlFill;
        ControlFrame(canvas, bounds, fill, active);
        if (!active) {
            text = colors.textDisabled;
        } else if (Pressed()) {
            text = colors.textSecondary;
        }
    }
    canvas.Text(name, Font().body.Get(), bounds, text,
                DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void Button::Activate() {
    if (_onClick) {
        _onClick();
    }
}

GlyphButton::GlyphButton(wchar_t glyph, std::wstring accessibleName,
                         std::function<void()> onClick, std::wstring tooltip)
    : _glyph(glyph), _onClick(std::move(onClick)),
      _tooltip(std::move(tooltip)) {
    name = std::move(accessibleName);
}

void GlyphButton::Draw(Canvas &canvas) {
    D2D1_COLOR_F glyph = GlyphColor();
    if (HighContrast()) {
        ContrastLook look = HighContrastLook();
        ContrastFrame(canvas, bounds, 4, look);
        glyph = look.text;
    } else {
        SubtleFill(canvas, bounds, Pressed(), Hovered());
    }
    float scale = GlyphWidthScale();
    if (scale != 1) {
        float center = (bounds.left + bounds.right) / 2;
        canvas.PushTransform(
            D2D1::Matrix3x2F::Scale(scale, 1, D2D1::Point2F(center, 0)));
    }
    canvas.Glyph(_glyph, Font().glyph16.Get(), bounds, glyph);
    if (scale != 1) {
        canvas.PopTransform();
    }
}

D2D1_COLOR_F GlyphButton::GlyphColor() const { return Colors().textPrimary; }

// WinUI's subtle button, which high contrast outlines.
ContrastLook GlyphButton::HighContrastLook() const {
    return ButtonContrastLook(false, Hovered(), Pressed(), IsEnabled());
}

namespace {

// As measured on the WinUI button: held, the lines narrow to about half;
// released, they spring back past full width.
constexpr float c_SqueezedWidth = 0.53f;
constexpr float c_SqueezeDuration = 120;
constexpr float c_SpringDuration = 200;

} // namespace

void PaneToggle::OnPress(D2D1_POINT_2F) {
    _held = true;
    _moving = true;
    _clock = 0;
    StartAnimation();
}

void PaneToggle::OnRelease(bool inside) {
    _held = false;
    _moving = true;
    _clock = 0;
    _from = _squeeze;
    StartAnimation();
    GlyphButton::OnRelease(inside);
}

bool PaneToggle::Animate(float milliseconds) {
    if (!_moving) {
        return false;
    }
    _clock += milliseconds;
    float t = 0;
    if (_held) {
        t = std::min(1.0f, _clock / c_SqueezeDuration);
        _squeeze = 1 - (1 - c_SqueezedWidth) * CubicBezier(0, 0, 0, 1, t);
    } else {
        t = std::min(1.0f, _clock / c_SpringDuration);
        _squeeze = _from + (1 - _from) * CubicBezier(0.8f, 0, 0.4f, 1.2f, t);
    }
    _moving = t < 1;
    return _moving;
}

D2D1_COLOR_F PaneToggle::GlyphColor() const {
    const Palette &colors = Colors();
    return !TheApp().active ? colors.textTertiary
           : Pressed()      ? colors.textSecondary
                            : colors.textPrimary;
}

// The TitleBar control's button takes no outline, and as on Settings it does
// not dim while the window is inactive.
ContrastLook PaneToggle::HighContrastLook() const {
    const SystemColors &s = Colors().system;
    D2D1_COLOR_F none = D2D1::ColorF(0, 0.0f);
    return Hovered() ? ContrastLook{s.highlight, none, s.highlightText}
                     : ContrastLook{none, none, s.buttonText};
}

void GlyphButton::Activate() {
    if (_onClick) {
        _onClick();
    }
}

CheckBox::CheckBox(std::wstring label, bool checked) : _checked(checked) {
    name = std::move(label);
}

float CheckBox::DesiredWidth() {
    return 28 +
           MeasureTextWidth(UIDevices().dwrite.Get(), Font().body.Get(), name);
}

void CheckBox::Draw(Canvas &canvas) {
    const Palette &colors = Colors();
    float middle = Center(bounds);
    D2D1_RECT_F box =
        D2D1::RectF(bounds.left, middle - 10, bounds.left + 20, middle + 10);
    bool active = IsEnabled();
    if (HighContrast()) {
        const SystemColors &s = colors.system;
        bool held = Pressed();
        bool hot = Hovered();
        ContrastLook look =
            !active
                ? (_checked ? ContrastLook{s.grayText, s.grayText, s.window}
                            : ContrastLook{s.window, s.grayText, s.grayText})
            : _checked
                ? (held ? ContrastLook{s.buttonFace, s.buttonFace, s.buttonText}
                   : hot
                       ? ContrastLook{s.buttonText, s.buttonText, s.buttonFace}
                       : ContrastLook{s.highlight, s.highlight,
                                      s.highlightText})
            : held ? ContrastLook{s.highlight, s.highlight, s.highlightText}
            : hot  ? ContrastLook{s.highlightText, s.highlight, s.highlight}
                   : ContrastLook{s.buttonFace, s.buttonText, s.buttonFace};
        ContrastFrame(canvas, box, 4, look);
        if (_checked) {
            canvas.Glyph(L'\xE73E', Font().glyph12.Get(), box, look.text);
        }
        canvas.Text(name, Font().body.Get(),
                    D2D1::RectF(bounds.left + 28, bounds.top, bounds.right,
                                bounds.bottom),
                    active ? s.buttonText : s.grayText,
                    DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }
    if (_checked && !active) {
        canvas.FillRounded(box, 4, colors.accentDisabled);
        canvas.Glyph(L'\xE73E', Font().glyph12.Get(), box,
                     colors.textOnAccentDisabled);
    } else if (_checked) {
        canvas.FillRounded(box, 4,
                           Hovered() ? colors.accentSecondary : colors.accent);
        canvas.Glyph(L'\xE73E', Font().glyph12.Get(), box, colors.textOnAccent);
    } else if (!active) {
        canvas.StrokeRounded(box, 4, colors.controlStrongStrokeDisabled);
    } else {
        canvas.FillRounded(
            box, 4, Hovered() ? colors.controlAltHover : colors.controlAlt);
        canvas.StrokeRounded(box, 4, colors.controlStrong);
    }
    canvas.Text(
        name, Font().body.Get(),
        D2D1::RectF(bounds.left + 28, bounds.top, bounds.right, bounds.bottom),
        active ? colors.textPrimary : colors.textDisabled,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void CheckBox::Toggle() {
    ToggleState before = GetToggleState();
    _checked = !_checked;
    Invalidate();
    RaiseToggleChanged(this, before, GetToggleState());
}

float Label::DesiredWidth() {
    return MeasureTextWidth(UIDevices().dwrite.Get(), Font().body.Get(), name);
}

void Label::Draw(Canvas &canvas) {
    canvas.Text(name, Font().body.Get(), bounds, Colors().textSecondary,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

Link::Link(std::wstring text, std::wstring url) : _url(std::move(url)) {
    name = std::move(text);
}

float Link::DesiredWidth() {
    return MeasureTextWidth(UIDevices().dwrite.Get(), Font().body.Get(), name) +
           22;
}

void Link::Draw(Canvas &canvas) {
    const Palette &colors = Colors();
    if (HighContrast()) {
        const SystemColors &s = colors.system;
        canvas.Text(name, Font().body.Get(), bounds,
                    Pressed()   ? s.highlight
                    : Hovered() ? s.windowText
                                : s.hotlight,
                    DWRITE_TEXT_ALIGNMENT_CENTER,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }
    SubtleFill(canvas, bounds, Pressed(), Hovered());
    canvas.Text(name, Font().body.Get(), bounds, colors.accentText,
                DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void Link::Activate() {
    ShellExecuteW(nullptr, L"open", _url.c_str(), nullptr, nullptr,
                  SW_SHOWNORMAL);
}

// ---------------------------------------------------------------- text box

TextBox *TextBoxOf(HWND edit) {
    DWORD_PTR box = 0;
    return edit && GetWindowSubclass(edit, RichEditSubclass, 1, &box)
               ? reinterpret_cast<TextBox *>(box)
               : nullptr;
}

TextBox::TextBox(std::wstring text, std::wstring placeholder, float width,
                 bool number, double minimum, double maximum, double step)
    : _placeholder(std::move(placeholder)), _width(width), _number(number),
      _minimum(minimum), _maximum(maximum), _step(step) {
    // A whole step shows whole numbers; a fractional one as many decimals as
    // it has itself.
    wchar_t digits[32];
    swprintf_s(digits, L"%.6f", _step);
    std::wstring fraction = wcschr(digits, L'.') + 1;
    fraction.erase(fraction.find_last_not_of(L'0') + 1);
    _decimals = static_cast<int>(fraction.size());
    App &app = TheApp();
    _edit = CreateWindowExW(WS_EX_LAYERED, MSFTEDIT_CLASS, text.c_str(),
                            WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, app.window,
                            nullptr, GetModuleHandleW(nullptr), nullptr);
    SetLayeredWindowAttributes(_edit, 0, 255, LWA_ALPHA);
    SendMessageW(_edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                 MAKELPARAM(0, 0));
    SendMessageW(_edit, EM_SETEDITSTYLE, SES_USECTF, SES_USECTF);
    SendMessageW(_edit, EM_SETEDITSTYLEEX, SES_EX_NOACETATESELECTION,
                 SES_EX_NOACETATESELECTION);
    SendMessageW(_edit, EM_SETEVENTMASK, 0, ENM_CHANGE);
    SetWindowSubclass(_edit, RichEditSubclass, 1,
                      reinterpret_cast<DWORD_PTR>(this));
    if (_number) {
        _value = std::clamp(Parse(text).value_or(_minimum), _minimum, _maximum);
        SetWindowTextW(_edit, Format(_value).c_str());
    }
    ApplyFont();
    _empty = GetWindowTextLengthW(_edit) == 0;
}

std::wstring TextBox::Format(double value) const {
    wchar_t text[64];
    swprintf_s(text, L"%.*f", _decimals, value);
    return text;
}

std::optional<double> TextBox::Parse(const std::wstring &text) {
    wchar_t *end = nullptr;
    double value = std::wcstod(text.c_str(), &end);
    while (end && *end == L' ') {
        end++;
    }
    if (text.empty() || end == text.c_str() || *end != L'\0' ||
        !std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

TextBox::~TextBox() {
    RemoveWindowSubclass(_edit, RichEditSubclass, 1);
    CloseSpin(this);
    DestroyWindow(_edit);
}

void TextBox::ApplyFont() {
    HFONT font = TheApp().editFont;
    SendMessageW(_edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    HDC dc = GetDC(_edit);
    HGDIOBJ previous = SelectObject(dc, font);
    TEXTMETRICW metrics;
    GetTextMetricsW(dc, &metrics);
    SelectObject(dc, previous);
    ReleaseDC(_edit, dc);
    _editHeight = metrics.tmHeight + 2;
    ApplyColors();
}

void TextBox::ApplyColors() {
    const Palette &colors = Colors();
    bool focused = Focused();
    bool active = IsEnabled();
    SendMessageW(_edit, EM_SETBKGNDCOLOR, 0,
                 !active   ? colors.editBackgroundDisabled
                 : focused ? colors.editBackgroundFocused
                           : colors.editBackground);
    CHARFORMAT2W format{};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_COLOR;
    format.crTextColor = active ? colors.editText : colors.editTextDisabled;
    SendMessageW(_edit, EM_SETCHARFORMAT, SCF_DEFAULT,
                 reinterpret_cast<LPARAM>(&format));
    SendMessageW(_edit, EM_SETCHARFORMAT, SCF_ALL,
                 reinterpret_cast<LPARAM>(&format));
    InvalidateRect(_edit, nullptr, TRUE);
}

float TextBox::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left, top, left + width, top + 32);
    static ComPtr<IAccPropServices> services;
    if (services == nullptr) {
        CoCreateInstance(c_AccPropServices, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(&services));
    }
    if (services && !name.empty()) {
        services->SetHwndPropStr(_edit, static_cast<DWORD>(OBJID_CLIENT),
                                 CHILDID_SELF, c_AccNameProperty, name.c_str());
    }
    // A disabled edit window would paint the system's gray, so a disabled box
    // keeps it enabled but read-only, and the subclass turns input away.
    bool active = IsEnabled();
    if (active != _appliedEnabled) {
        _appliedEnabled = active;
        SendMessageW(_edit, EM_SETREADONLY, !active, 0);
        if (services) {
            VARIANT state{};
            state.vt = VT_I4;
            state.lVal = active ? 0 : STATE_SYSTEM_UNAVAILABLE;
            services->SetHwndProp(_edit, static_cast<DWORD>(OBJID_CLIENT),
                                  CHILDID_SELF, c_AccStateProperty, state);
        }
        if (!active && GetFocus() == _edit) {
            SetFocus(TheApp().window);
        }
        ApplyColors();
    }
    PlaceWindow();
    return 32;
}

void TextBox::PlaceWindow() {
    App &app = TheApp();
    float scale = app.Scale();
    D2D1_RECT_F rect = app.ToWindow(this, bounds);
    // The text stops 6 short of the buttons drawn at the right end.
    float textRight = DeleteVisible() ? IndicatorWidth() + 46
                      : _number       ? IndicatorWidth() + 6
                                      : 8;
    int left = static_cast<int>(std::lround((rect.left + 11) * scale));
    int right = static_cast<int>(std::lround((rect.right - textRight) * scale));
    int top = static_cast<int>(
        std::lround(rect.top * scale + (32 * scale - _editHeight) / 2));
    // A plain container child would paint opaque over the composition
    // content, so the edit clips itself to what its ancestors show, and away
    // from an overlaid pane, with a region.
    D2D1_RECT_F viewport =
        ClipOf(this).value_or(D2D1::RectF(-1e6f, -1e6f, 1e6f, 1e6f));
    RECT placed{left, top, right, top + _editHeight};
    RECT visible{
        std::max(left,
                 static_cast<int>(std::lround(app.OverlayRight() * scale))),
        std::max(top, static_cast<int>(std::lround(viewport.top * scale))),
        right,
        std::min(top + _editHeight,
                 static_cast<int>(std::lround(viewport.bottom * scale)))};
    if (IsRectEmpty(&visible)) {
        placed = visible = {};
    }
    if (!EqualRect(&placed, &_placed) || !EqualRect(&visible, &_visible)) {
        _placed = placed;
        _visible = visible;
        if (IsRectEmpty(&placed)) {
            ShowWindow(_edit, SW_HIDE);
        } else {
            SetWindowPos(_edit, nullptr, left, top, right - left, _editHeight,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            SetWindowRgn(_edit,
                         EqualRect(&visible, &placed)
                             ? nullptr
                             : CreateRectRgn(visible.left - left,
                                             visible.top - top, right - left,
                                             visible.bottom - top),
                         TRUE);
        }
    }
    if (_number && GetFocus() == _edit) {
        PlaceSpin();
    }
}

void TextBox::Draw(Canvas &canvas) {
    const Palette &colors = Colors();
    bool focused = Focused();
    bool active = IsEnabled();
    D2D1_COLOR_F fill = !active     ? colors.controlFillDisabled
                        : focused   ? colors.inputActive
                        : Hovered() ? colors.controlFillHover
                                    : colors.controlFill;
    D2D1_COLOR_F glyph = active ? colors.textSecondary : colors.textDisabled;
    if (HighContrast()) {
        ContrastLook look = InputContrastLook(active, focused || Hovered());
        ContrastFrame(canvas, bounds, 4, look);
        if (active && focused) {
            canvas.Fill(D2D1::RectF(bounds.left + 2, bounds.bottom - 2,
                                    bounds.right - 2, bounds.bottom),
                        colors.system.highlight);
        }
        glyph = look.text;
    } else {
        canvas.FillRounded(bounds, 4, fill);
        canvas.StrokeRounded(bounds, 4, colors.controlStroke);
        // A disabled box keeps the plain outline all round.
        if (active && focused) {
            canvas.Fill(D2D1::RectF(bounds.left + 2, bounds.bottom - 2,
                                    bounds.right - 2, bounds.bottom),
                        colors.accent);
        } else if (active) {
            canvas.Fill(D2D1::RectF(bounds.left + 2, bounds.bottom - Pixel(),
                                    bounds.right - 2, bounds.bottom),
                        colors.controlStrong);
        }
    }
    float middle = Center(bounds);
    if (_number) {
        canvas.Glyph(L'\xEC8F', Font().glyph12.Get(),
                     D2D1::RectF(bounds.right - 20, middle - 8,
                                 bounds.right - 8, middle + 8),
                     glyph);
    }
    if (DeleteVisible()) {
        D2D1_RECT_F button = DeleteRect();
        bool hot = Hovered() && _deleteHovered;
        bool held = hot && _deletePressed;
        const SystemColors &s = colors.system;
        if (HighContrast()) {
            if (held) {
                canvas.FillRounded(button, 4, s.highlight);
            }
            canvas.Glyph(L'\xE894', Font().glyph12.Get(), button,
                         held  ? s.highlightText
                         : hot ? s.highlight
                               : s.buttonText);
        } else {
            SubtleFill(canvas, button, held, hot);
            canvas.Glyph(L'\xE894', Font().glyph12.Get(), button,
                         held ? colors.textTertiary : colors.textSecondary);
        }
    }
}

// The clear button shows while the box has the focus and some text.
bool TextBox::DeleteVisible() const {
    return IsEnabled() && GetFocus() == _edit &&
           GetWindowTextLengthW(_edit) > 0;
}

D2D1_RECT_F TextBox::DeleteRect() const {
    float right = bounds.right - IndicatorWidth();
    return D2D1::RectF(right - 40, bounds.top + 4, right - 4,
                       bounds.bottom - 4);
}

void TextBox::Activate() { SetFocus(_edit); }

bool TextBox::OnDeleteButton(D2D1_POINT_2F point) const {
    return DeleteVisible() && Contains(DeleteRect(), point);
}

void TextBox::OnHover(D2D1_POINT_2F point) {
    bool over = OnDeleteButton(point);
    if (over != _deleteHovered) {
        _deleteHovered = over;
        Invalidate();
    }
}

void TextBox::OnPress(D2D1_POINT_2F point) {
    OnHover(point);
    _deletePressed = _deleteHovered;
}

void TextBox::OnRelease(bool inside) {
    bool clear = _deletePressed && inside && _deleteHovered;
    _deletePressed = false;
    if (clear) {
        SetWindowTextW(_edit, L"");
    }
    if (inside) {
        Activate();
    }
    Invalidate();
}

void TextBox::FocusChanged(bool focused) {
    PlaceWindow();
    Invalidate();
    if (!_number) {
        return;
    }
    if (focused) {
        OpenSpin(this, [this](int delta) { Step(delta); });
        UpdateSpin(_value<_maximum, _value> _minimum);
    } else {
        CloseSpin(this);
    }
}

// The placeholder and the clear button turn on whether the box is empty.
void TextBox::TextChanged() {
    bool empty = GetWindowTextLengthW(_edit) == 0;
    if (empty == _empty) {
        return;
    }
    _empty = empty;
    InvalidateRect(_edit, nullptr, TRUE);
    PlaceWindow();
    Invalidate();
}

bool TextBox::OnEditKey(UINT key) {
    if (!_number) {
        return false;
    }
    switch (key) {
    case VK_UP:
        Step(1);
        return true;
    case VK_DOWN:
        Step(-1);
        return true;
    case VK_PRIOR:
        Step(10);
        return true;
    case VK_NEXT:
        Step(-10);
        return true;
    case VK_RETURN:
        Commit();
        return true;
    }
    return false;
}

// The commands WinUI offers on a text box: cut and copy with a selection,
// paste with text on the clipboard, select all with any text.
void TextBox::ShowContextMenu(LPARAM lParam) {
    CHARRANGE range{};
    SendMessageW(_edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&range));
    std::vector<PopupItem> items;
    std::vector<UINT> commands;
    if (range.cpMin != range.cpMax) {
        items.push_back({L"剪下", L'\xE8C6', true, L"Ctrl+X"});
        commands.push_back(WM_CUT);
        items.push_back({L"複製", L'\xE8C8', true, L"Ctrl+C"});
        commands.push_back(WM_COPY);
    }
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        items.push_back({L"貼上", L'\xE77F', true, L"Ctrl+V"});
        commands.push_back(WM_PASTE);
    }
    if (GetWindowTextLengthW(_edit) > 0) {
        items.push_back({L"全選", 0, true, L"Ctrl+A"});
        commands.push_back(EM_SETSEL);
    }
    if (items.empty()) {
        return;
    }
    POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    // From the keyboard the menu opens under the caret.
    bool keyboard = point.x == -1 && point.y == -1;
    if (keyboard) {
        GetCaretPos(&point);
        RECT client;
        GetClientRect(_edit, &client);
        point.y = client.bottom;
        ClientToScreen(_edit, &point);
    }
    HWND edit = _edit;
    OpenContextMenu(
        point, keyboard, std::move(items), [edit, commands](int chosen) {
            UINT command = commands[static_cast<size_t>(chosen)];
            if (command == EM_SETSEL) {
                SendMessageW(edit, EM_SETSEL, 0, GetWindowTextLengthW(edit));
            } else {
                SendMessageW(edit, command, 0, 0);
            }
        });
}

void TextBox::Wheel(int delta) {
    _wheel += delta;
    for (; _wheel >= WHEEL_DELTA; _wheel -= WHEEL_DELTA) {
        Step(1);
    }
    for (; _wheel <= -WHEEL_DELTA; _wheel += WHEEL_DELTA) {
        Step(-1);
    }
}

std::wstring TextBox::Text() const {
    std::wstring text(static_cast<size_t>(GetWindowTextLengthW(_edit)) + 1,
                      L'\0');
    text.resize(static_cast<size_t>(
        GetWindowTextW(_edit, text.data(), static_cast<int>(text.size()))));
    return text;
}

double TextBox::Number() const { return Parse(Text()).value_or(_value); }

void TextBox::SetText(const std::wstring &text) {
    SetWindowTextW(_edit, text.c_str());
    Commit();
}

void TextBox::Step(int steps) { SetNumber(Number() + steps * _step); }

void TextBox::SetNumber(double value) {
    double before = _value;
    double scale = std::pow(10.0, _decimals);
    _value = std::round(std::clamp(value, _minimum, _maximum) * scale) / scale;
    std::wstring text = Format(_value);
    if (text != Text()) {
        SetWindowTextW(_edit, text.c_str());
    }
    SendMessageW(_edit, EM_SETSEL, text.size(), text.size());
    if (GetFocus() == _edit) {
        UpdateSpin(_value<_maximum, _value> _minimum);
    }
    if (_value != before) {
        RaiseNumberChanged(this, before, _value);
    }
    Invalidate();
}

// Takes what the box shows when it is a number, clamped; anything else puts
// back the last value.
void TextBox::Commit() {
    if (_number) {
        SetNumber(Number());
    }
}

// ---------------------------------------------------------------- expander

namespace {

class ExpanderContent : public Widget {
public:
    explicit ExpanderContent(Expander *owner) : _owner(owner) {}
    bool ChildrenVisible() const override { return _owner->ItemsVisible(); }

private:
    Expander *_owner;
};

} // namespace

Expander::Expander(wchar_t icon, ID2D1Bitmap *(*bitmap)(), std::wstring header,
                   std::wstring description,
                   std::unique_ptr<Widget> headerControl, bool expanded)
    : _icon(icon), _bitmap(bitmap), _header(std::move(header)),
      _description(std::move(description)), _expanded(expanded),
      _progress(1.0f) {
    name = _header;
    if (headerControl) {
        _headerControl = Add(std::move(headerControl));
    }
    _content = Add(std::make_unique<ExpanderContent>(this));
}

Widget *Expander::AddItem(std::unique_ptr<Widget> item) {
    return _content->Add(std::move(item));
}

float Expander::Layout(float left, float top, float width) {
    float controlWidth = _headerControl ? _headerControl->DesiredWidth() : 0;
    float textLeft = left + 16 + IconSpace();
    float chevronLeft = left + width - 25 - 16;
    float textRight =
        chevronLeft - 8 - (_headerControl ? controlWidth + 16 : 0);
    float textWidth = std::max(textRight - textLeft, 40.0f);
    _text.Layout(_header, _description, textWidth);
    _headerHeight = std::max(68.0f, _text.Height() + 32);
    if (_headerControl) {
        float controlHeight = _headerControl->DesiredHeight();
        _headerControl->Layout(chevronLeft - 8 - controlWidth,
                               top + (_headerHeight - controlHeight) / 2,
                               controlWidth);
    }
    float y = top + _headerHeight;
    for (auto &item : _content->children) {
        y += item->Layout(left, y, width);
    }
    _itemsHeight = y - top - _headerHeight;
    _content->bounds = D2D1::RectF(left, top + _headerHeight, left + width, y);
    float height = _headerHeight + (ItemsVisible() ? _itemsHeight : 0.0f);
    bounds = D2D1::RectF(left, top, left + width, top + height);
    return height;
}

bool Expander::HitSelf(D2D1_POINT_2F point) const {
    return Contains(D2D1::RectF(bounds.left, bounds.top, bounds.right,
                                bounds.top + _headerHeight),
                    point);
}

void Expander::Draw(Canvas &canvas) {
    const Palette &colors = Colors();
    canvas.FillRounded(bounds, 4, colors.cardBackground);
    D2D1_RECT_F header = D2D1::RectF(bounds.left, bounds.top, bounds.right,
                                     bounds.top + _headerHeight);
    if (Hovered()) {
        canvas.FillRounded(header, 4, colors.cardBackgroundHover);
    }
    // How far through the slide the content is: 0 hidden above, 1 in place.
    float shown = _progress >= 1 ? (_expanded ? 1.0f : 0.0f)
                  : _expanded    ? CubicBezier(0, 0, 0, 1, _progress)
                                 : 1.0f - CubicBezier(1, 1, 0, 1, _progress);
    if (ItemsVisible()) {
        D2D1_RECT_F items = D2D1::RectF(bounds.left, header.bottom,
                                        bounds.right, bounds.bottom);
        canvas.PushClip(items);
        canvas.PushOffset(0, -_itemsHeight * (1.0f - shown));
        _content->Draw(canvas);
        canvas.PopOffset();
        canvas.PopClip();
    }
    canvas.StrokeRounded(bounds, 4, colors.cardStroke, OutlineWidth());
    float middle = Center(header);
    bool active = IsEnabled();
    D2D1_COLOR_F primary = active ? colors.textPrimary : colors.textDisabled;
    // High contrast draws the header as a button: its own outline, and its
    // title and chevron in the button colors.
    D2D1_COLOR_F title = primary;
    if (HighContrast()) {
        const SystemColors &s = colors.system;
        title = !active ? s.grayText : Hovered() ? s.highlight : s.buttonText;
        canvas.StrokeRounded(header, 4, title, TheApp().Scale());
    }
    if (_bitmap != nullptr) {
        canvas.Bitmap(_bitmap(), D2D1::RectF(bounds.left + 16, middle - 16,
                                             bounds.left + 48, middle + 16));
    } else if (_icon) {
        canvas.Glyph(_icon, Font().glyph20.Get(),
                     D2D1::RectF(bounds.left + 18, middle - 12,
                                 bounds.left + 38, middle + 12),
                     primary);
    }
    float textTop = header.top + (_headerHeight - _text.Height()) / 2;
    _text.Draw(canvas, D2D1::Point2F(bounds.left + 16 + IconSpace(), textTop),
               title, active ? colors.textSecondary : colors.textDisabled);
    // Measured on the WinUI expander: the chevron's center 25 from the card's
    // right edge, the glyph at 14.
    D2D1_POINT_2F pivot = D2D1::Point2F(bounds.right - 25, middle + 0.75f);
    D2D1_RECT_F chevron =
        D2D1::RectF(pivot.x - 16, pivot.y - 16, pivot.x + 16, pivot.y + 16);
    canvas.PushTransform(D2D1::Matrix3x2F::Rotation(180.0f * shown, pivot));
    canvas.Glyph(L'\xE70D', Font().glyph14.Get(), chevron, title);
    canvas.PopTransform();
    if (_headerControl) {
        _headerControl->Draw(canvas);
    }
}

void Expander::SetExpanded(bool expanded) {
    if (expanded == _expanded) {
        return;
    }
    _expanded = expanded;
    _collapsing = !expanded;
    _progress = 0;
    StartAnimation();
    Relayout();
    RaiseStructureChanged();
}

// WinUI's timing: 333ms in on cubic-bezier(0, 0, 0, 1), 167ms out on
// cubic-bezier(1, 1, 0, 1).
bool Expander::Animate(float milliseconds) {
    if (_progress >= 1) {
        return false;
    }
    _progress = std::min(1.0f, _progress + milliseconds /
                                               (_expanded ? 333.0f : 167.0f));
    if (_progress >= 1 && _collapsing) {
        _collapsing = false;
        Relayout();
    }
    Invalidate();
    return _progress < 1;
}

ExpanderItem::ExpanderItem(std::wstring header, std::wstring description,
                           std::unique_ptr<Widget> control, bool leading)
    : _header(std::move(header)), _description(std::move(description)),
      _leading(leading) {
    name = _header;
    if (control && control->name.empty()) {
        control->name = _header;
    }
    _control = control ? Add(std::move(control)) : nullptr;
}

float ExpanderItem::Layout(float left, float top, float width) {
    float height = 52;
    if (_leading) {
        _control->Layout(left + 58, top + (height - 32) / 2,
                         _control->DesiredWidth());
    } else {
        float controlWidth = _control ? _control->DesiredWidth() : 0;
        float textLeft = left + 58;
        float textRight =
            left + width - 44 - (_control ? controlWidth + 16 : 0);
        float textWidth = std::max(textRight - textLeft, 40.0f);
        _text.Layout(_header, _description, textWidth);
        height = std::max(52.0f, _text.Height() + 16);
        if (_control) {
            float controlHeight = _control->DesiredHeight();
            _control->Layout(left + width - 44 - controlWidth,
                             top + (height - controlHeight) / 2, controlWidth);
        }
    }
    bounds = D2D1::RectF(left, top, left + width, top + height);
    return height;
}

void ExpanderItem::Draw(Canvas &canvas) {
    const Palette &colors = Colors();
    // In high contrast the header's own outline divides it from the first item.
    bool first = parent && parent->children.front().get() == this;
    if (!(HighContrast() && first)) {
        canvas.Fill(D2D1::RectF(bounds.left, bounds.top, bounds.right,
                                bounds.top + OutlineWidth() * Pixel()),
                    colors.cardStroke);
    }
    if (!_leading) {
        bool active = IsEnabled();
        float textTop =
            bounds.top + (bounds.bottom - bounds.top - _text.Height()) / 2;
        _text.Draw(canvas, D2D1::Point2F(bounds.left + 58, textTop),
                   active ? colors.textPrimary : colors.textDisabled,
                   active ? colors.textSecondary : colors.textDisabled);
    }
    DrawChildren(canvas);
}

// ---------------------------------------------------------------- engine order

float OrderList::Layout(float left, float top, float width) {
    // WinUI's list leaves room under its last row.
    return StackChildren(*this, left, top, width) + 3;
}

void OrderList::Draw(Canvas &canvas) {
    for (auto &row : children) {
        if (row.get() != draggingRow) {
            row->Draw(canvas);
        }
    }
    if (draggingRow) {
        draggingRow->Draw(canvas);
    }
}

void OrderList::BeginDrag(OrderRow *row, D2D1_POINT_2F point) {
    draggingRow = row;
    _grab = point.y - row->bounds.top;
    Invalidate();
}

void OrderList::Drag(D2D1_POINT_2F point) {
    OrderRow *row = draggingRow;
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
            auto *previous = static_cast<OrderRow *>(children[index - 1].get());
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
            auto *next = static_cast<OrderRow *>(children[index + 1].get());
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

void OrderList::EndDrag() {
    OrderRow *row = draggingRow;
    draggingRow = nullptr;
    if (row == nullptr) {
        return;
    }
    StartAnimation();
    std::vector<std::wstring> order;
    for (auto &child : children) {
        order.push_back(static_cast<OrderRow *>(child.get())->engineId);
    }
    auto &engines = Engines();
    std::stable_sort(engines.begin(), engines.end(),
                     [&](const Engine &a, const Engine &b) {
                         return std::find(order.begin(), order.end(), a.id) <
                                std::find(order.begin(), order.end(), b.id);
                     });
    RebuildPane();
    RaiseStructureChanged();
    Invalidate();
}

OrderRow::OrderRow(const Engine &engine)
    : engineId(engine.id), _title(DisplayName(engine)),
      _kind(engine.native ? L"內建" : L"JavaScript 引擎"), _name(engine.name),
      _native(engine.native), _dimmed(!engine.enabled) {
    name = _title;
    Add(std::make_unique<RowMenuButton>(
        L'\xE712', _name + L" 的更多選項", [this] { OpenMenu(); },
        L"更多選項"));
}

void OrderRow::OpenMenu() {
    int index = EngineIndex(engineId);
    int last = static_cast<int>(Engines().size()) - 1;
    std::vector<PopupItem> items = {{L"選項", L'\xE713'},
                                    {L"上移", L'\xE74A', index > 0},
                                    {L"下移", L'\xE74B', index < last},
                                    {L"移除", L'\xE74D', !_native}};
    // Copies, since a choice can rebuild the page and the row with it.
    OpenPopup(MenuButton(), std::move(items), -1, false,
              [key = engineId, title = _name, index,
               anchorId = MenuButton()->id](int chosen) {
                  switch (chosen) {
                  case 0:
                      ShowPage(key);
                      break;
                  case 1:
                  case 2: {
                      // The focus follows the engine to its new place.
                      bool keyboard = TheApp().focusVisible;
                      MoveEngine(key, chosen == 1 ? index - 1 : index + 1);
                      SetFocusWidget(EngineMenuButton(key), keyboard);
                      break;
                  }
                  case 3:
                      if (Widget *button = FindWidget(anchorId)) {
                          OpenConfirm(button, L"要移除「" + title + L"」嗎？",
                                      L"引擎儲存的資料會一起移到資源回收筒。",
                                      L"是", [key]() { RemoveEngine(key); });
                      }
                      break;
                  }
              });
}

bool RowMenuButton::OnKey(UINT key) {
    std::vector<Widget *> buttons;
    for (auto &row : parent->parent->children) {
        buttons.push_back(static_cast<OrderRow *>(row.get())->MenuButton());
    }
    return FocusNeighbor(buttons, this, key);
}

Widget *EngineMenuButton(const std::wstring &engineId) {
    Widget *page = TheApp().Page();
    OrderRow *row =
        page ? FindFirst<OrderRow>(page,
                                   [&](OrderRow *candidate) {
                                       return candidate->engineId == engineId;
                                   })
             : nullptr;
    return row ? row->MenuButton() : nullptr;
}

float OrderRow::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left, top, left + width, top + 68);
    MenuButton()->Layout(left + width - 16 - 40, top + 18, 40);
    return 68;
}

void OrderRow::Draw(Canvas &canvas) {
    const Palette &colors = Colors();
    bool dragging = List()->draggingRow == this;
    float middle = Center(bounds);
    canvas.PushOffset(0, offset);
    float hint = EaseOutCubic(_hint);
    float scale = 1.0f - 0.05f * hint;
    canvas.PushTransform(D2D1::Matrix3x2F::Scale(
        scale, scale, D2D1::Point2F((bounds.left + bounds.right) / 2, middle)));
    // High contrast keeps every row opaque.
    canvas.PushOpacity(HighContrast() ? 1.0f
                       : dragging     ? 0.8f
                                      : 1.0f - 0.5f * hint);
    canvas.FillRounded(bounds, 4,
                       dragging ? colors.cardBackgroundSolid
                                : colors.cardBackground);
    canvas.StrokeRounded(bounds, 4, colors.cardStroke, OutlineWidth());
    for (int column = 0; column < 2; column++) {
        for (int row = -1; row <= 1; row++) {
            canvas.FillEllipse(
                D2D1::Point2F(bounds.left + 23.75f +
                                  7.5f * static_cast<float>(column),
                              middle + 6.25f * static_cast<float>(row)),
                1.5f, 1.5f, colors.textPrimary);
        }
    }
    canvas.Text(_title, Font().body.Get(),
                D2D1::RectF(bounds.left + 58, middle - 18, bounds.right - 64,
                            middle + 2),
                _dimmed ? colors.textDisabled : colors.textPrimary);
    canvas.Text(_kind, Font().caption.Get(),
                D2D1::RectF(bounds.left + 58, middle + 2, bounds.right - 64,
                            middle + 18),
                colors.textSecondary);
    DrawChildren(canvas);
    canvas.PopOpacity();
    canvas.PopTransform();
    canvas.PopOffset();
}

void OrderRow::OnPress(D2D1_POINT_2F point) {
    _pressPoint = point;
    _dragStarted = false;
}

void OrderRow::OnDrag(D2D1_POINT_2F point) {
    if (!_dragStarted) {
        if (std::fabs(point.y - _pressPoint.y) < 4) {
            return;
        }
        _dragStarted = true;
        List()->BeginDrag(this, _pressPoint);
    }
    List()->Drag(point);
}

void OrderRow::OnRelease(bool) {
    if (_dragStarted) {
        _dragStarted = false;
        List()->EndDrag();
    }
}

bool OrderRow::Animate(float milliseconds) {
    OrderRow *dragged = List()->draggingRow;
    bool hinting = Approach(_hint, dragged && dragged != this ? 1.0f : 0.0f,
                            milliseconds / 200.0f);
    if (dragged == this) {
        return hinting;
    }
    return Approach(offset, 0, milliseconds * 0.6f) || hinting;
}

} // namespace MacishType::Windows
