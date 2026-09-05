#pragma once

#include <windows.h>

#include <dcomp.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

namespace MacishType::Windows {

// Drops a swap chain along with the frame it holds. The detach has to reach
// the compositor before the swap chain goes: the visual holds a reference
// of its own, and releasing an attached swap chain leaves the old frame on
// screen.
inline void DropSwapChain(IDCompositionDevice *dcomp,
                          IDCompositionVisual *visual,
                          Microsoft::WRL::ComPtr<IDXGISwapChain1> &swapChain,
                          SIZE &swapChainSize) {
    if (swapChain == nullptr) {
        return;
    }
    if (dcomp != nullptr && visual != nullptr) {
        visual->SetContent(nullptr);
        dcomp->Commit();
    }
    swapChain.Reset();
    swapChainSize = {};
}

} // namespace MacishType::Windows
