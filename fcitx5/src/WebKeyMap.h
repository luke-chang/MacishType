#pragma once

#include <string>

#include <fcitx-utils/key.h>

#include <MacishType/WebKeyEvent.h>

namespace MacishType::Fcitx5 {

// `rawKey` carries the layout-resolved keysym plus the X-style keycode
// (evdev + 8). Web `code` derives from the keycode alone (physical
// position); `key` from the keysym (layout-aware).
WebKeyEvent translateKeyEvent(const fcitx::Key &rawKey);

// Modifiers, lock keys, level shifts and layout group switches (Fn, Caps
// Lock, Num Lock, AltGr and the like, which fcitx::Key::isModifier() leaves
// out): pressing one alone only changes the keyboard's state.
bool isStateOnlyKey(const fcitx::Key &rawKey);

} // namespace MacishType::Fcitx5
