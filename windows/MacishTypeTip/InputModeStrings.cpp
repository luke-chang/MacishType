#include "InputModeStrings.h"

#include <windows.h>

extern HMODULE g_module; // DllMain.cpp

namespace MacishType::Windows {

std::wstring LoadModeString(unsigned int id) {
    wchar_t buffer[128] = L"";
    int length = LoadStringW(g_module, id, buffer, ARRAYSIZE(buffer));
    return std::wstring(buffer, static_cast<size_t>(length));
}

} // namespace MacishType::Windows
