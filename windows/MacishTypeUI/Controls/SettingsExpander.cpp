#include "SettingsExpander.h"

#include <algorithm>

#include "../Look/CardLook.h"
#include "../Look/Motion.h"

namespace MacishType::Windows {

namespace {

class ExpanderContent : public Widget {
public:
    explicit ExpanderContent(SettingsExpander *owner) : _owner(owner) {}
    bool ChildrenVisible() const override { return _owner->ItemsVisible(); }
    void Draw(Canvas &canvas) override { DrawChildrenInView(canvas); }

private:
    SettingsExpander *_owner;
};

} // namespace

SettingsExpander::SettingsExpander(wchar_t icon, ID2D1Bitmap *(*bitmap)(),
                                   std::wstring header,
                                   std::wstring description,
                                   std::unique_ptr<Widget> headerControl,
                                   bool expanded)
    : _icon(icon), _bitmap(bitmap), _header(std::move(header)),
      _description(std::move(description)), _expanded(expanded),
      _progress(1.0f) {
    name = _header;
    if (headerControl) {
        _headerControl = Add(std::move(headerControl));
    }
    _content = Add(std::make_unique<ExpanderContent>(this));
}

Widget *SettingsExpander::AddItem(std::unique_ptr<Widget> item) {
    return _content->Add(std::move(item));
}

float SettingsExpander::Layout(float left, float top, float width) {
    float controlWidth = _headerControl ? _headerControl->DesiredWidth() : 0;
    float textLeft = left + Look::c_CardPadding + IconSpace();
    float chevronLeft = left + width - 25 - Look::c_CardPadding;
    float textRight = chevronLeft - 8 -
                      (_headerControl ? controlWidth + Look::c_CardPadding : 0);
    float textWidth = std::max(textRight - textLeft, 40.0f);
    _text.Layout(_header, _description, Language(), textWidth);
    _headerHeight = std::max(68.0f, _text.Height() + 32);
    if (_headerControl) {
        float controlHeight = _headerControl->DesiredHeight();
        _headerControl->Layout(chevronLeft - 8 - controlWidth,
                               top + (_headerHeight - controlHeight) / 2,
                               controlWidth);
    }
    float height = _headerHeight;
    // There may be many items, and laying them out measures their text.
    if (ItemsVisible()) {
        _itemsHeight =
            StackChildren(*_content, left, top + _headerHeight, width, 0);
        height += _itemsHeight;
    }
    bounds = D2D1::RectF(left, top, left + width, top + height);
    return height;
}

float SettingsExpander::Shown() const {
    return Look::ExpanderShown(_progress, _expanded);
}

D2D1_POINT_2F SettingsExpander::ChildOffset(const Widget *child) const {
    if (child != _content || !ItemsVisible()) {
        return {};
    }
    return D2D1::Point2F(0, -_itemsHeight * (1.0f - Shown()));
}

std::optional<D2D1_RECT_F>
SettingsExpander::ChildClip(const Widget *child) const {
    if (child != _content) {
        return std::nullopt;
    }
    return D2D1::RectF(bounds.left, bounds.top + _headerHeight, bounds.right,
                       bounds.bottom);
}

bool SettingsExpander::HitSelf(D2D1_POINT_2F point) const {
    return Contains(D2D1::RectF(bounds.left, bounds.top, bounds.right,
                                bounds.top + _headerHeight),
                    point);
}

void SettingsExpander::Draw(Canvas &canvas) {
    Look::ExpanderVisual visual;
    visual.hovered = Hovered();
    visual.enabled = IsEnabled();
    visual.bitmap = _bitmap != nullptr ? _bitmap() : nullptr;
    visual.icon = _icon;
    visual.text = &_text;
    visual.textLeft = bounds.left + Look::c_CardPadding + IconSpace();
    visual.headerHeight = _headerHeight;
    visual.shown = Shown();
    Look::DrawExpander(canvas, bounds, visual,
                       [&] { DrawChild(canvas, _content); });
    if (_headerControl) {
        DrawChild(canvas, _headerControl);
    }
}

void SettingsExpander::SetExpanded(bool expanded) {
    if (expanded == _expanded) {
        return;
    }
    _expanded = expanded;
    _collapsing = !expanded;
    _progress = 0;
    StartAnimation();
    Relayout();
    RaiseStructureChanged(OwnerWindow());
}

bool SettingsExpander::Animate(float milliseconds) {
    if (_progress >= 1) {
        return false;
    }
    _progress = std::min(
        1.0f,
        _progress + milliseconds / (_expanded ? Look::c_ExpandMilliseconds
                                              : Look::c_CollapseMilliseconds));
    if (_progress >= 1 && _collapsing) {
        _collapsing = false;
        Relayout();
    }
    Invalidate();
    return _progress < 1;
}

} // namespace MacishType::Windows
