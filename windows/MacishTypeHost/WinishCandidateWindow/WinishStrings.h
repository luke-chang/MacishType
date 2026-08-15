// String-table ids shared with WinishStrings.rc; the resource compiler
// includes this header too, so the C++ surface stays fenced off.

#define IDS_TOOLTIP_PREVIOUS_PAGE 101
#define IDS_TOOLTIP_NEXT_PAGE 102
#define IDS_TOOLTIP_OPEN_EXPANDED 103
#define IDS_TOOLTIP_CLOSE_EXPANDED 104

#ifndef RC_INVOKED
#pragma once

#include <string>

namespace MacishType::Windows {

// Reads the string table compiled into the current module. The table
// carries one LANGUAGE block per shipped language; LoadStringW negotiates
// against the user's preferred-language fallback chain.
std::wstring LoadPanelString(unsigned int id);

} // namespace MacishType::Windows
#endif
