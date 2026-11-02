#pragma once

#include <unknwn.h>

#include <dispatcherqueue.h>
#include <winrt/Windows.UI.Composition.h>

#include "D2DDevices.h"

namespace MacishType::Windows {

// What the surfaces of a UI thread draw and compose with: the apartment and
// the DispatcherQueue a compositor needs, the compositor, made on its first
// use, and the Direct2D devices. One lives on the thread's stack around its
// message loop, never more; meanwhile UICompositor() and UIDevices() on that
// thread hand out its own, and it takes the compositor down before the
// apartment.
class ThreadGraphics {
public:
    ThreadGraphics();
    ~ThreadGraphics();
    ThreadGraphics(const ThreadGraphics &) = delete;
    ThreadGraphics &operator=(const ThreadGraphics &) = delete;

private:
    friend winrt::Windows::UI::Composition::Compositor UICompositor();
    friend D2DDevices &UIDevices();

    bool _apartment = false;
    winrt::com_ptr<ABI::Windows::System::IDispatcherQueueController>
        _dispatcherQueue;
    winrt::Windows::UI::Composition::Compositor _compositor{nullptr};
    bool _compositorTried = false;
    D2DDevices _devices;
};

} // namespace MacishType::Windows
