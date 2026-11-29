#pragma once

#include <d2d1_1.h>
#include <wrl/client.h>

namespace MacishType::Windows {

// The executable's icon resource `id` at `size` pixels, scaled from the
// nearest frame when it has none that size, as a bitmap on the context's
// device; null when it cannot be read.
Microsoft::WRL::ComPtr<ID2D1Bitmap>
LoadIconResource(ID2D1DeviceContext *context, int id, int size);

} // namespace MacishType::Windows
