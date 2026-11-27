#include "Link.h"

#include <shellapi.h>

#include "../../Common/Log.h"
#include "../../Common/StringConvert.h"
#include "../Look/ButtonLook.h"

namespace MacishType::Windows {

Link::Link(std::wstring text, std::wstring url) : _url(std::move(url)) {
    _text = std::move(text);
    name = _text;
}

float Link::DesiredWidth() { return Look::LinkWidth(_text, Language()); }

void Link::Draw(Canvas &canvas) {
    Look::DrawLink(canvas, bounds, _text, Language(), VisualOf(*this));
}

void Link::Activate() {
    Window *owner = OwnerWindow();
    // Values above 32 are success, any other is an error code.
    auto result = reinterpret_cast<INT_PTR>(
        ShellExecuteW(owner != nullptr ? owner->Hwnd() : nullptr, L"open",
                      _url.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (result <= 32) {
        MACISHTYPE_ERROR() << "link: cannot open " << Narrow(_url)
                           << ", error " << result;
    }
}

} // namespace MacishType::Windows
