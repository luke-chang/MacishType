#include "UIThread.h"

#include <unknwn.h>

#include <dispatcherqueue.h>
#include <winrt/base.h>

#include "../Common/Log.h"
#include "D2DDevices.h"
#include "UICompositor.h"

#pragma comment(lib, "coremessaging")
#pragma comment(lib, "windowsapp")

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_WindowClass[] = L"MacishTypeUIThread";
constexpr UINT c_TaskMessage = WM_APP;

// Lives on Run's stack, so the compositor goes before the apartment does.
struct CompositorSlot {
    winrt::Windows::UI::Composition::Compositor compositor{nullptr};
    bool attempted = false;
};

thread_local CompositorSlot *t_compositor = nullptr;
thread_local D2DDevices *t_devices = nullptr;

} // namespace

D2DDevices &UIDevices() {
    if (t_devices != nullptr) {
        return *t_devices;
    }
    thread_local D2DDevices own;
    return own;
}

winrt::Windows::UI::Composition::Compositor UICompositor() {
    if (t_compositor == nullptr) {
        return nullptr;
    }
    if (!t_compositor->attempted) {
        t_compositor->attempted = true;
        try {
            t_compositor->compositor =
                winrt::Windows::UI::Composition::Compositor();
        } catch (winrt::hresult_error const &error) {
            MACISHTYPE_ERROR() << "compositor unavailable hr="
                               << LogHex(static_cast<long>(error.code()));
        }
    }
    return t_compositor->compositor;
}

UIThread::UIThread() {
    // The hidden window must be created on the UI thread itself; hold the
    // constructor until it exists so Post can never race the startup.
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    _thread = std::thread([this, ready]() { Run(ready); });
    WaitForSingleObject(ready, INFINITE);
    CloseHandle(ready);
}

UIThread::~UIThread() {
    // Posted rather than sent directly, so the quit lines up after every
    // task already in the queue.
    Post([]() { PostQuitMessage(0); });
    if (_thread.joinable()) {
        _thread.join();
    }
}

void UIThread::Post(std::function<void()> task) {
    if (_window == nullptr) {
        return;
    }
    auto *heapTask = new std::function<void()>(std::move(task));
    if (!PostMessageW(_window, c_TaskMessage, 0,
                      reinterpret_cast<LPARAM>(heapTask))) {
        delete heapTask;
    }
}

LRESULT CALLBACK UIThread::WindowProc(HWND window, UINT message,
                                      WPARAM wparam, LPARAM lparam) {
    if (message == c_TaskMessage) {
        auto *task = reinterpret_cast<std::function<void()> *>(lparam);
        (*task)();
        delete task;
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

void UIThread::Run(HANDLE ready) {
    // A Compositor can only be built on a thread that has a
    // DispatcherQueue, and both want the apartment; the controller lives
    // for as long as the loop runs.
    bool apartment = false;
    winrt::com_ptr<ABI::Windows::System::IDispatcherQueueController>
        dispatcherQueue;
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        apartment = true;
        DispatcherQueueOptions options = {sizeof(DispatcherQueueOptions),
                                          DQTYPE_THREAD_CURRENT,
                                          DQTAT_COM_NONE};
        HRESULT hr =
            CreateDispatcherQueueController(options, dispatcherQueue.put());
        if (FAILED(hr)) {
            MACISHTYPE_ERROR() << "DispatcherQueue unavailable hr="
                               << LogHex(hr);
        }
    } catch (winrt::hresult_error const &error) {
        MACISHTYPE_ERROR() << "UI thread apartment init failed hr="
                           << LogHex(static_cast<long>(error.code()));
    }
    CompositorSlot compositor;
    t_compositor = &compositor;
    D2DDevices devices;
    t_devices = &devices;
    WNDCLASSW windowClass = {};
    windowClass.lpfnWndProc = &UIThread::WindowProc;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = c_WindowClass;
    RegisterClassW(&windowClass);
    _window = CreateWindowExW(0, c_WindowClass, L"", 0, 0, 0, 0, 0,
                              HWND_MESSAGE, nullptr,
                              GetModuleHandleW(nullptr), nullptr);
    if (_window == nullptr) {
        // Without the window no task reaches this thread, the quit
        // included, so there is no loop to run.
        MACISHTYPE_ERROR() << "cannot create the UI thread's window, error "
                           << GetLastError();
    }
    SetEvent(ready);
    MSG message;
    while (_window != nullptr && GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    DestroyWindow(_window);
    _window = nullptr;
    t_devices = nullptr;
    devices = {};
    t_compositor = nullptr;
    compositor.compositor = nullptr;
    dispatcherQueue = nullptr;
    if (apartment) {
        winrt::uninit_apartment();
    }
}

} // namespace MacishType::Windows
