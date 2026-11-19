#pragma once

#include <guiddef.h>

#include "../Common/TipClsid.h"

// {78649aca-a815-44d6-a0a4-7a8816ab4e54}
inline constexpr GUID c_ProfileGuid = {
    0x78649aca, 0xa815, 0x44d6,
    {0xa0, 0xa4, 0x7a, 0x88, 0x16, 0xab, 0x4e, 0x54}};

// {3a3eabdb-c4f1-4e16-a2ae-0a869f4c4cb2} — composing-text display attribute.
inline constexpr GUID c_DisplayAttributeGuid = {
    0x3a3eabdb, 0xc4f1, 0x4e16,
    {0xa2, 0xae, 0x0a, 0x86, 0x9f, 0x4c, 0x4c, 0xb2}};

// {22dab546-17b6-4696-a112-ae7119c134c3} — emphasis-range display attribute.
inline constexpr GUID c_EmphasisAttributeGuid = {
    0x22dab546, 0x17b6, 0x4696,
    {0xa1, 0x12, 0xae, 0x71, 0x19, 0xc1, 0x34, 0xc3}};
