#pragma once

#include <windows.h>

#include <vector>

namespace MacishType::Windows {

// Light dismiss for a flyout that never takes the foreground: invisible
// windows under the panel that take the pointer instead of whatever is
// beneath them, plus a foreground watch for the ways out that never touch the
// pointer (Alt+Tab, a shortcut raising another window). Either one posts the
// dismiss message to the owner.
//
// A shield makes the pointer simply be over our window rather than theirs, so
// nothing else sees the mouse: no hover lights up underneath, and z-order
// does not care about elevation, so it takes the click an elevated window
// would have had. Alpha stays non-zero -- a fully transparent layered window
// is transparent to hit-testing too -- and WS_EX_NOACTIVATE with
// MA_NOACTIVATE keeps the click from moving focus. It shares the flyout's
// z-order band, so notifications and the start menu are beneath it too.
//
// It is two bands per monitor rather than one desktop-sized window: a window
// covering a whole monitor puts SHQueryUserNotificationState into QUNS_BUSY,
// which switches Do Not Disturb on for as long as the flyout is up. The
// shell's test is per window and by containment, so bands that each cover
// half a monitor are exempt while covering the same pixels.
class FlyoutShield {
public:
    FlyoutShield(HWND owner, UINT dismissMessage);
    ~FlyoutShield();
    FlyoutShield(const FlyoutShield &) = delete;
    FlyoutShield &operator=(const FlyoutShield &) = delete;

    // Covers every monitor; recomputed on each call, so a display change is
    // a matter of calling it again.
    void Show();
    // The foreground watch alone, for a flyout that goes on a key release
    // rather than a click and wants nothing under it.
    void Watch();
    void Hide();

private:
    static LRESULT CALLBACK ShieldProc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam);
    static void CALLBACK ForegroundHook(HWINEVENTHOOK hook, DWORD event,
                                        HWND window, LONG object, LONG child,
                                        DWORD thread, DWORD time);
    void Dismiss();

    HWND _owner;
    UINT _dismissMessage;
    std::vector<HWND> _bands;
    HWINEVENTHOOK _foregroundHook = nullptr;
    // The one shield up at a time; the hook callback has no other way back.
    static FlyoutShield *s_shown;
};

} // namespace MacishType::Windows
