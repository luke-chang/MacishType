#pragma once

#include <windows.h>

#include <guiddef.h>

#include "TipClsid.h"

// The language profile the text service registers; a user's keyboard list
// names it as "0404:{CLSID}{profile}". make.ps1 holds its own copy of the
// language and reads the profile back from the registration.
inline constexpr LANGID c_ProfileLangId = 0x0404; // zh-TW

// {78649aca-a815-44d6-a0a4-7a8816ab4e54}
inline constexpr GUID c_ProfileGuid = {
    0x78649aca, 0xa815, 0x44d6,
    {0xa0, 0xa4, 0x7a, 0x88, 0x16, 0xab, 0x4e, 0x54}};
