#include "InfoBar.h"

#include <algorithm>
#include <string>

#include "../Look/CardLook.h"
#include "../Platform/D2DDevices.h"
#include "../Platform/DWriteHelpers.h"
#include "../UIStrings.h"

namespace MacishType::Windows {

InfoBar::InfoBar(std::wstring title, std::wstring message,
                 std::unique_ptr<Widget> action)
    : _title(std::move(title)), _message(std::move(message)) {
    name = _title + LoadResourceString(IDS_UI_NAME_SEPARATOR) + _message;
    _action = Add(std::move(action));
}

float InfoBar::Layout(float left, float top, float width) {
    float textLeft = left + 16 + 16 + 12;
    float textWidth = std::max(left + width - 16 - textLeft, 40.0f);
    std::wstring text = _title + L"  " + _message;
    _layout = MakeLayout(UIDevices().dwrite.Get(), text,
                         Look::Font(Language()).body.Get(), textWidth);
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
    Look::DrawInfoBar(canvas, bounds, _layout.Get());
    DrawChildren(canvas);
}

} // namespace MacishType::Windows
