// String-table ids shared with InputModeStrings.rc; the resource compiler
// includes this header too, so the C++ surface stays fenced off.

#define IDS_BUTTON_DESCRIPTION 201
#define IDS_MODE_CHINESE 202
#define IDS_MODE_ALPHANUMERIC 203

#ifndef RC_INVOKED
#pragma once

#include <string>

namespace MacishType::Windows {

// Reads the string table compiled into this DLL -- the host exe's module
// handle would miss it. LoadStringW negotiates against the user's
// preferred-language fallback chain.
std::wstring LoadModeString(unsigned int id);

} // namespace MacishType::Windows
#endif
