#include "WinishStrings.h"

#include <windows.h>

#include <algorithm>

namespace MacishType::Windows {

std::wstring LoadPanelString(unsigned int id) {
    wchar_t buffer[128] = L"";
    int length = LoadStringW(GetModuleHandleW(nullptr), id, buffer, 128);
    return std::wstring(buffer, static_cast<size_t>(std::max(length, 0)));
}

} // namespace MacishType::Windows
