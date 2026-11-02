#include "ThreadGraphics.h"

#include <winrt/base.h>

#include "../../Common/Log.h"
#include "UICompositor.h"

#pragma comment(lib, "coremessaging")
#pragma comment(lib, "windowsapp")

namespace MacishType::Windows {

namespace {

thread_local ThreadGraphics *t_graphics = nullptr;

} // namespace

D2DDevices &UIDevices() {
    if (t_graphics != nullptr) {
        return t_graphics->_devices;
    }
    thread_local D2DDevices own;
    return own;
}

winrt::Windows::UI::Composition::Compositor UICompositor() {
    if (t_graphics == nullptr) {
        return nullptr;
    }
    if (!t_graphics->_compositorTried) {
        t_graphics->_compositorTried = true;
        try {
            t_graphics->_compositor =
                winrt::Windows::UI::Composition::Compositor();
        } catch (winrt::hresult_error const &error) {
            MACISHTYPE_ERROR() << "compositor unavailable hr="
                               << LogHex(static_cast<long>(error.code()));
        }
    }
    return t_graphics->_compositor;
}

ThreadGraphics::ThreadGraphics() {
    // A Compositor can only be built on a thread that has a
    // DispatcherQueue, and both want the apartment; the controller lives
    // for as long as this does.
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        _apartment = true;
        DispatcherQueueOptions options = {sizeof(DispatcherQueueOptions),
                                          DQTYPE_THREAD_CURRENT,
                                          DQTAT_COM_NONE};
        HRESULT hr =
            CreateDispatcherQueueController(options, _dispatcherQueue.put());
        if (FAILED(hr)) {
            MACISHTYPE_ERROR() << "DispatcherQueue unavailable hr="
                               << LogHex(hr);
        }
    } catch (winrt::hresult_error const &error) {
        MACISHTYPE_ERROR() << "UI thread apartment init failed hr="
                           << LogHex(static_cast<long>(error.code()));
    }
    t_graphics = this;
}

ThreadGraphics::~ThreadGraphics() {
    t_graphics = nullptr;
    _devices = {};
    _compositor = nullptr;
    _dispatcherQueue = nullptr;
    if (_apartment) {
        winrt::uninit_apartment();
    }
}

} // namespace MacishType::Windows
