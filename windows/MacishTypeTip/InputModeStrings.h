// String-table ids shared with InputModeStrings.rc; the resource compiler
// includes this header too, so the C++ surface stays fenced off.

#define IDS_BUTTON_DESCRIPTION 201
#define IDS_MODE_ALPHANUMERIC 203
#define IDS_TOOLTIP_CYCLE_ENGINE 204
#define IDS_TOOLTIP_TOGGLE_MODE 205
#define IDS_TOOLTIP_TOGGLE_MODE_SHIFT 206
#define IDS_TOOLTIP_TOGGLE_MODE_LEFT_SHIFT 207
#define IDS_TOOLTIP_TOGGLE_MODE_RIGHT_SHIFT 208
#define IDS_TOOLTIP_TOGGLE_MODE_CAPS_LOCK 209

#ifndef RC_INVOKED
#pragma once

#include <string>

namespace MacishType::Windows {

// Reads the string table compiled into this DLL -- the host exe's module
// handle would miss it -- in the user's preferred UI languages.
std::wstring LoadModeString(unsigned int id);

} // namespace MacishType::Windows
#endif
