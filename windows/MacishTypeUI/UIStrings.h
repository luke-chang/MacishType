// String-table ids of MacishTypeUI's own text. A static library carries no
// resources, so each app's .rc includes UIStrings.rc2; the framework's ids
// start at 0xE000 and an app's stay below. The resource compiler includes
// this header too, so the C++ surface stays fenced off.

#define IDS_UI_LANGUAGE 0xE000
#define IDS_UI_ON 0xE001
#define IDS_UI_OFF 0xE002
#define IDS_UI_NAME_SEPARATOR 0xE003
#define IDS_UI_TOGGLE_NAVIGATION 0xE004
#define IDS_UI_CUT 0xE010
#define IDS_UI_COPY 0xE011
#define IDS_UI_PASTE 0xE012
#define IDS_UI_SELECT_ALL 0xE013
#define IDS_UI_CUT_KEYS 0xE014
#define IDS_UI_COPY_KEYS 0xE015
#define IDS_UI_PASTE_KEYS 0xE016
#define IDS_UI_SELECT_ALL_KEYS 0xE017

#ifndef RC_INVOKED
#pragma once

#include <string>
#include <string_view>

#include "Platform/ResourceStrings.h"

namespace MacishType::Windows {

// The locale of the language the string tables answer in, which the UI's
// text is drawn in. Read once: the answer holds for the process.
inline std::wstring_view UILanguage() {
    static const std::wstring language = LoadResourceString(IDS_UI_LANGUAGE);
    return language;
}

} // namespace MacishType::Windows
#endif
