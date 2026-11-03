#include "Link.h"

#include <shellapi.h>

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
    ShellExecuteW(nullptr, L"open", _url.c_str(), nullptr, nullptr,
                  SW_SHOWNORMAL);
}

} // namespace MacishType::Windows
