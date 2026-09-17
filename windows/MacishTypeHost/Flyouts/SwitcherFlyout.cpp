#include "SwitcherFlyout.h"

#include "SwitcherPanel.h"

namespace MacishType::Windows {

SwitcherFlyout::SwitcherFlyout(EventLoop *loop, UIThread *uiThread,
                               EventSink sink)
    : _loop(loop), _uiThread(uiThread), _sink(std::move(sink)) {}

SwitcherFlyout::~SwitcherFlyout() {
    if (_view != nullptr) {
        // Posted destruction: the UI thread owns the window, and every task
        // already queued for it runs first.
        SwitcherPanel *view = _view;
        _uiThread->Post([view]() { delete view; });
    }
}

void SwitcherFlyout::EnsureView() {
    if (_view != nullptr) {
        return;
    }
    EventLoop *loop = _loop;
    SwitcherFlyout *self = this;
    // The sink runs on the UI thread: only marshal, never touch this side
    // there.
    _view = new SwitcherPanel(
        [loop, self](SwitcherEvent kind, int index, uint64_t generation) {
            loop->Post([self, kind, index, generation]() {
                self->OnViewEvent(kind, index, generation);
            });
        });
}

void SwitcherFlyout::OnViewEvent(SwitcherEvent kind, int index,
                                 uint64_t generation) {
    if (generation != _generation) {
        return;
    }
    if (_sink) {
        _sink(kind, index);
    }
}

void SwitcherFlyout::Show(std::vector<SwitcherEntry> entries, int selected,
                          bool chordHint, POINT anchor, ThemeMode themeMode) {
    EnsureView();
    SwitcherSnapshot snapshot;
    snapshot.entries = std::move(entries);
    snapshot.selected = selected;
    snapshot.chordHint = chordHint;
    snapshot.anchor = anchor;
    snapshot.themeMode = themeMode;
    snapshot.generation = ++_generation;
    SwitcherPanel *view = _view;
    _uiThread->Post([view, snapshot = std::move(snapshot)]() mutable {
        view->Show(std::move(snapshot));
    });
}

void SwitcherFlyout::Key(SwitcherKey key) {
    if (_view == nullptr) {
        return;
    }
    SwitcherPanel *view = _view;
    _uiThread->Post([view, key]() { view->Key(key); });
}

void SwitcherFlyout::Dismiss() {
    if (_view == nullptr) {
        return;
    }
    SwitcherPanel *view = _view;
    _uiThread->Post([view]() { view->Dismiss(); });
}

} // namespace MacishType::Windows
