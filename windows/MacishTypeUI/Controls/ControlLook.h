#pragma once

#include <wrl/client.h>

#include <algorithm>
#include <cstddef>

#include "../Core/Uia.h"
#include "../Core/Widget.h"
#include "../Core/Window.h"
#include "../Look/Primitives.h"

namespace MacishType::Windows {

using Microsoft::WRL::ComPtr;

// What a control shows of the pointer and whether it takes input, for its
// painter.
Look::ControlVisual VisualOf(const Widget &widget);

// `index` clamped to `count` choices; -1 when there are none.
inline int ClampedIndex(int index, size_t count) {
    return count == 0 ? -1
                      : std::clamp(index, 0, static_cast<int>(count) - 1);
}

} // namespace MacishType::Windows
