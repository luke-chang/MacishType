#pragma once

#include <cstdint>
#include <functional>

#include "../EventLoop.h"
#include "../UIThread.h"
#include "FlyoutKey.h"

namespace MacishType::Windows {

// What the host holds whichever flyout is up by.
class Flyout {
public:
    virtual void Key(FlyoutKey key) = 0;
    // Takes the flyout down; nothing it reports from here on reaches the
    // sink.
    virtual void Dismiss() = 0;

protected:
    ~Flyout() = default;
};

// Loop-thread face of a flyout whose panel lives on the UI thread. Requests
// post to the UI thread where the panel lives; the panel's events -- `Event`,
// followed by the generation of the show it stamps them with -- come back
// through the loop, and are dropped once this side has moved past that show:
// a newer one, or a dismissal, whose owner whoever dismissed the flyout has
// already told. The member definitions are in FlyoutProxyImpl.h, for the one
// file per flyout that instantiates them.
template <typename Panel, typename Snapshot, typename... Event>
class FlyoutProxy : public Flyout {
public:
    using EventSink = std::function<void(Event...)>;

    FlyoutProxy(EventLoop *loop, UIThread *uiThread, EventSink sink);
    ~FlyoutProxy();
    FlyoutProxy(const FlyoutProxy &) = delete;
    FlyoutProxy &operator=(const FlyoutProxy &) = delete;

    // Opens the flyout, or refills one already up; the snapshot's generation
    // is stamped here.
    void Show(Snapshot snapshot);
    void Key(FlyoutKey key) override;
    void Dismiss() override;

private:
    void EnsureView();
    void OnViewEvent(uint64_t generation, Event... event);

    EventLoop *_loop;
    UIThread *_uiThread;
    EventSink _sink;
    Panel *_view = nullptr;
    uint64_t _generation = 0;
};

} // namespace MacishType::Windows
