#pragma once

#include <guiddef.h>

#include "../Common/TipProfile.h"

// {3a3eabdb-c4f1-4e16-a2ae-0a869f4c4cb2} — composing-text display attribute.
inline constexpr GUID c_DisplayAttributeGuid = {
    0x3a3eabdb, 0xc4f1, 0x4e16,
    {0xa2, 0xae, 0x0a, 0x86, 0x9f, 0x4c, 0x4c, 0xb2}};

// {22dab546-17b6-4696-a112-ae7119c134c3} — emphasis-range display attribute.
inline constexpr GUID c_EmphasisAttributeGuid = {
    0x22dab546, 0x17b6, 0x4696,
    {0xa1, 0x12, 0xae, 0x71, 0x19, 0xc1, 0x34, 0xc3}};

// {38b85188-e0fc-48e1-8772-750bf113ea1a} — the global compartment every
// thread shares its input mode through while the user has them share it:
// one value for the whole sign-in session, heard in every process,
// sandboxed and elevated ones included. A global compartment holds
// integers only.
inline constexpr GUID c_SharedInputModeCompartment = {
    0x38b85188, 0xe0fc, 0x48e1,
    {0x87, 0x72, 0x75, 0x0b, 0xf1, 0x13, 0xea, 0x1a}};
