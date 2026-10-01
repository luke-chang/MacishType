#pragma once

#include <utility>

#include "FlyoutProxy.h"

namespace MacishType::Windows {

template <typename Panel, typename Snapshot, typename... Event>
FlyoutProxy<Panel, Snapshot, Event...>::FlyoutProxy(EventLoop *loop,
                                                    UIThread *uiThread,
                                                    EventSink sink)
    : _loop(loop), _uiThread(uiThread), _sink(std::move(sink)) {}

template <typename Panel, typename Snapshot, typename... Event>
FlyoutProxy<Panel, Snapshot, Event...>::~FlyoutProxy() {
    if (_view != nullptr) {
        // Posted destruction: the UI thread owns the window, and every task
        // already queued for it runs first.
        Panel *view = _view;
        _uiThread->Post([view]() { delete view; });
    }
}

template <typename Panel, typename Snapshot, typename... Event>
void FlyoutProxy<Panel, Snapshot, Event...>::EnsureView() {
    if (_view != nullptr) {
        return;
    }
    EventLoop *loop = _loop;
    FlyoutProxy *self = this;
    // The sink runs on the UI thread: only marshal, never touch this side
    // there.
    _view = new Panel([loop, self](Event... event, uint64_t generation) {
        loop->Post([self, generation, ... event = std::move(event)]() mutable {
            self->OnViewEvent(generation, std::move(event)...);
        });
    });
}

template <typename Panel, typename Snapshot, typename... Event>
void FlyoutProxy<Panel, Snapshot, Event...>::OnViewEvent(uint64_t generation,
                                                         Event... event) {
    if (generation != _generation) {
        return;
    }
    if (_sink) {
        _sink(std::move(event)...);
    }
}

template <typename Panel, typename Snapshot, typename... Event>
void FlyoutProxy<Panel, Snapshot, Event...>::Show(Snapshot snapshot) {
    EnsureView();
    snapshot.generation = ++_generation;
    Panel *view = _view;
    _uiThread->Post([view, snapshot = std::move(snapshot)]() mutable {
        view->Show(std::move(snapshot));
    });
}

template <typename Panel, typename Snapshot, typename... Event>
void FlyoutProxy<Panel, Snapshot, Event...>::Key(FlyoutKey key) {
    if (_view == nullptr) {
        return;
    }
    Panel *view = _view;
    _uiThread->Post([view, key]() { view->Key(key); });
}

template <typename Panel, typename Snapshot, typename... Event>
void FlyoutProxy<Panel, Snapshot, Event...>::Dismiss() {
    if (_view == nullptr) {
        return;
    }
    ++_generation;
    Panel *view = _view;
    _uiThread->Post([view]() { view->Dismiss(); });
}

} // namespace MacishType::Windows
