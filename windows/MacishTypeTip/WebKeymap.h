#pragma once

#include <windows.h>

#include "../Common/WebKeyEvent.h"

namespace MacishType::Windows {

// Translates a WM_KEYDOWN-shaped (wparam=VK, lparam) pair as delivered to
// ITfKeyEventSink. `code` derives from the scan code (physical position),
// `key` from the active layout via ToUnicodeEx with the no-side-effect
// flag (live dead-key state stays untouched); `keyIgnoringModifiers`
// strips Ctrl/Alt but keeps Shift.
WebKeyEvent TranslateKeyEvent(WPARAM wparam, LPARAM lparam);

} // namespace MacishType::Windows
