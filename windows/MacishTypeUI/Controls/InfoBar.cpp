#include "InfoBar.h"

#include <algorithm>
#include <string>

#include "../Platform/D2DDevices.h"
#include "../Platform/DWriteHelpers.h"
#include "../UIStrings.h"

namespace MacishType::Windows {

namespace {

// The text left, past the border, the padding, the badge and its gap; the
// text keeps 16 clear of the right side.
constexpr float c_TextLeft = 47;
constexpr float c_TextRight = 17;
// The widest a text is laid out before it is known to need wrapping.
constexpr float c_Unwrapped = 100000;

} // namespace

InfoBar::InfoBar(Look::InfoBarSeverity severity, std::wstring title,
                 std::wstring message, std::unique_ptr<Widget> action)
    : _severity(severity), _title(std::move(title)),
      _message(std::move(message)) {
    name = _message.empty()
               ? _title
               : _title + LoadResourceString(IDS_UI_NAME_SEPARATOR) + _message;
    if (action) {
        _action = Add(std::move(action));
    }
}

float InfoBar::Layout(float left, float top, float width) {
    IDWriteFactory *dwrite = UIDevices().dwrite.Get();
    const Look::Fonts &fonts = Look::Font(Language());
    _titleLayout =
        WrappedLayout(dwrite, _title, fonts.textStrong.Get(), c_Unwrapped);
    _messageLayout =
        WrappedLayout(dwrite, _message, fonts.text.Get(), c_Unwrapped);
    float textLeft = left + c_TextLeft;
    float available = std::max(width - c_TextLeft - c_TextRight, 40.0f);
    float actionWidth = _action != nullptr ? _action->DesiredWidth() : 0;
    // InfoBarPanel's row, if it fits unwrapped: the message 12 after the
    // title, the action 16 after them.
    float right = textLeft + LayoutWidth(_titleLayout.Get());
    float messageLeft = right + 12;
    if (_messageLayout != nullptr) {
        right = messageLeft + LayoutWidth(_messageLayout.Get());
    }
    float actionLeft = right + 16;
    if (_action != nullptr) {
        right = actionLeft + actionWidth;
    }
    float bottom = top;
    if (right - textLeft <= available) {
        // The text 14 and the action 8 below the border, everything 48
        // high at least.
        _titleAt = D2D1::Point2F(textLeft, top + 15);
        _messageAt = D2D1::Point2F(messageLeft, top + 15);
        bottom = std::max({top + 49,
                           top + 15 + LayoutHeight(_titleLayout.Get()),
                           top + 15 + LayoutHeight(_messageLayout.Get())});
        if (_action != nullptr) {
            _action->Layout(actionLeft, top + 9, actionWidth);
            bottom = std::max(bottom, _action->bounds.bottom + 8);
        }
        bottom += 1;
    } else {
        // Stacked: the title 14 below the border, the message 4 below it,
        // the action 12 below them and 18 above the bottom.
        if (_titleLayout != nullptr) {
            _titleLayout->SetMaxWidth(available);
        }
        float y = top + 15;
        _titleAt = D2D1::Point2F(textLeft, y);
        y += LayoutHeight(_titleLayout.Get());
        if (_messageLayout != nullptr) {
            _messageLayout->SetMaxWidth(available);
            y += 4;
            _messageAt = D2D1::Point2F(textLeft, y);
            y += LayoutHeight(_messageLayout.Get());
        }
        if (_action != nullptr) {
            _action->Layout(textLeft, y + 12, actionWidth);
            y = _action->bounds.bottom;
        }
        bottom = y + 18 + 1;
    }
    bounds = D2D1::RectF(left, top, left + width, bottom);
    return bottom - top + 8;
}

void InfoBar::Draw(Canvas &canvas) {
    Look::DrawInfoBar(canvas, bounds, _severity);
    const Look::Palette &colors = Look::Colors();
    if (_titleLayout != nullptr) {
        canvas.Layout(_titleLayout.Get(), _titleAt, colors.textPrimary);
    }
    if (_messageLayout != nullptr) {
        canvas.Layout(_messageLayout.Get(), _messageAt, colors.textPrimary);
    }
    DrawChildren(canvas);
}

} // namespace MacishType::Windows
