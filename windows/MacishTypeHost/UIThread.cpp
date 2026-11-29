#include "UIThread.h"

#include "../Common/Log.h"
#include "../MacishTypeUI/Platform/ThreadGraphics.h"

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_WindowClass[] = L"MacishTypeUIThread";
constexpr UINT c_TaskMessage = WM_APP;

} // namespace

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
    ThreadGraphics graphics;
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
}

} // namespace MacishType::Windows
