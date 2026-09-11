#pragma once

#include "MacishType/WebKeyEvent.h"

namespace MacishType::Windows {

inline bool HasAnyModifier(const WebKeyEvent &event) {
    return event.ctrlKey || event.altKey || event.metaKey || event.shiftKey;
}

} // namespace MacishType::Windows
