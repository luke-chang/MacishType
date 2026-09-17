#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <vector>

#include "../EventLoop.h"
#include "../ThemeMode.h"
#include "../UIThread.h"
#include "SwitcherTypes.h"

namespace MacishType::Windows {

class SwitcherPanel;

// Loop-thread face of the engine switcher flyout. Requests post to the UI
// thread where the panel lives; the panel's events come back through the
// loop stamped with the show they belong to, so a late event from a show
// this side has moved past is dropped.
class SwitcherFlyout {
public:
    using EventSink = std::function<void(SwitcherEvent kind, int index)>;

    SwitcherFlyout(EventLoop *loop, UIThread *uiThread, EventSink sink);
    ~SwitcherFlyout();
    SwitcherFlyout(const SwitcherFlyout &) = delete;
    SwitcherFlyout &operator=(const SwitcherFlyout &) = delete;

    // Opens the flyout, or refills one already up, with `selected` marked.
    // `anchor` is the screen point it was asked for, which picks the monitor.
    void Show(std::vector<SwitcherEntry> entries, int selected, bool chordHint,
              POINT anchor, ThemeMode themeMode);
    void Key(SwitcherKey key);
    // Takes the flyout down; a Closed event follows if it was up.
    void Dismiss();

private:
    void EnsureView();
    void OnViewEvent(SwitcherEvent kind, int index, uint64_t generation);

    EventLoop *_loop;
    UIThread *_uiThread;
    EventSink _sink;
    SwitcherPanel *_view = nullptr;
    uint64_t _generation = 0;
};

} // namespace MacishType::Windows
