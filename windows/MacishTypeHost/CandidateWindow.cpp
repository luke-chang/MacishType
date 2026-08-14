#include "CandidateWindow.h"

#include <algorithm>

#include "WinishCandidateWindow/WinishCandidateWindow.h"

namespace MacishType::Windows {

std::optional<int>
CandidateWindowConfiguration::CandidateIndexFor(const std::string &key) const {
    if (key.size() != 1 || key[0] == ' ') {
        return std::nullopt;
    }
    size_t limit = std::min(indexLabels.size(),
                            static_cast<size_t>(std::max(pageSize, 0)));
    for (size_t i = 0; i < limit; i++) {
        if (indexLabels[i] == key[0]) {
            return static_cast<int>(i);
        }
    }
    return std::nullopt;
}

std::optional<NavigationIntent> CandidateWindowConfiguration::NavigationIntentFor(
    const WebKeyEvent &event) const {
    if (HasAnyModifier(event)) {
        return std::nullopt;
    }
    const std::string &code = event.code;
    if (code == "ArrowDown") {
        return NavigationIntent{NavigationDirection::Down};
    }
    if (code == "ArrowUp") {
        return NavigationIntent{NavigationDirection::Up};
    }
    if (code == "ArrowRight") {
        return NavigationIntent{NavigationDirection::Right};
    }
    if (code == "ArrowLeft") {
        return NavigationIntent{NavigationDirection::Left};
    }
    if (code == "PageDown") {
        return NavigationIntent{NavigationDirection::PageDown};
    }
    if (code == "PageUp") {
        return NavigationIntent{NavigationDirection::PageUp};
    }
    if (code == "Home") {
        return NavigationIntent{NavigationDirection::Home};
    }
    if (code == "End") {
        return NavigationIntent{NavigationDirection::End};
    }
    return std::nullopt;
}

void CandidateWindowImpl::NotifySelectionChanged() {
    CandidateWindowDelegate *delegate =
        owner != nullptr ? owner->Delegate() : nullptr;
    if (delegate == nullptr || !HasSelection() ||
        selectedIndex >= static_cast<int>(candidates.size())) {
        return;
    }
    // Locals only past this point: the delegate may re-enter the window.
    Candidate selected = candidates[selectedIndex];
    int index = selectedIndex;
    delegate->CandidateSelectionChanged(selected, index);
}

void CandidateWindowImpl::ConfirmAt(int absoluteIndex) {
    CandidateWindowDelegate *delegate =
        owner != nullptr ? owner->Delegate() : nullptr;
    if (delegate == nullptr || absoluteIndex < 0 ||
        absoluteIndex >= static_cast<int>(candidates.size())) {
        return;
    }
    Candidate chosen = candidates[absoluteIndex];
    delegate->CandidateConfirmed(&chosen, absoluteIndex);
}

CandidateWindow::CandidateWindow(EventLoop *loop, UIThread *uiThread)
    : _loop(loop), _uiThread(uiThread) {}

CandidateWindow::~CandidateWindow() = default;

CandidateWindowImpl &CandidateWindow::ActiveImpl() {
    if (_impl == nullptr) {
        switch (_style) {
        case Style::Winish:
            _impl = std::make_unique<WinishCandidateWindow>();
            break;
        }
        _impl->owner = this;
        _impl->Apply(_configuration);
    }
    return *_impl;
}

void CandidateWindow::SetDelegate(CandidateWindowDelegate *delegate) {
    _delegate = delegate;
    ++_generation;
}

void CandidateWindow::SetStyle(Style style) {
    if (_impl != nullptr && style == _style) {
        return;
    }
    _style = style;
    if (_impl == nullptr) {
        return;
    }
    // Migrate candidates and visibility across the swap (macOS setStyle).
    std::vector<Candidate> saved = std::move(_impl->candidates);
    bool wasVisible = _impl->IsVisible();
    _impl->Hide();
    _impl.reset(); // posted destruction of UI resources happens inside
    ++_generation;
    if (!saved.empty()) {
        CandidateWindowImpl &fresh = ActiveImpl();
        fresh.UpdateCandidates(std::move(saved), 0);
        if (wasVisible) {
            fresh.ShowNear(_lastAnchor);
        }
    }
}

void CandidateWindow::UpdateCandidates(
    std::vector<Candidate> candidates, int initialHighlight,
    const CandidateWindowConfiguration &configuration, uint32_t renderId) {
    _configuration = configuration;
    _currentRenderId = renderId;
    ++_generation;
    CandidateWindowImpl &impl = ActiveImpl();
    impl.Apply(_configuration);
    impl.UpdateCandidates(std::move(candidates), initialHighlight);
}

void CandidateWindow::ShowAt(uint32_t renderId, const RECT &anchor) {
    if (renderId != _currentRenderId || !HasCandidates()) {
        return;
    }
    _lastAnchor = anchor;
    ActiveImpl().ShowNear(anchor);
}

void CandidateWindow::HideAt(uint32_t renderId) {
    if (renderId != _currentRenderId) {
        return;
    }
    Hide();
}

void CandidateWindow::Hide() {
    ++_generation;
    if (_impl != nullptr) {
        _impl->candidates.clear();
        _impl->selectedIndex = -1;
        _impl->Hide();
    }
}

void CandidateWindow::HandleNavigation(NavigationDirection direction,
                                       bool wrapping) {
    ActiveImpl().HandleNavigation(direction, wrapping);
}

void CandidateWindow::CommitSelectedCandidate() {
    ActiveImpl().CommitSelectedCandidate();
}

void CandidateWindow::CommitCandidateAt(int pageIndex) {
    ActiveImpl().CommitCandidateAt(pageIndex);
}

bool CandidateWindow::HasCandidates() const {
    return _impl != nullptr && !_impl->candidates.empty();
}

void CandidateWindow::ViewClicked(int pageIndex, uint64_t generation) {
    if (generation != _generation || _delegate == nullptr ||
        !HasCandidates()) {
        return;
    }
    // Past the generation gate a click is exactly an index-label press.
    ActiveImpl().CommitCandidateAt(pageIndex);
}

void CandidateWindow::ViewPaged(bool forward, uint64_t generation) {
    if (generation != _generation || !HasCandidates()) {
        return;
    }
    // The footer paging buttons wrap around; keyboard paging does not.
    ActiveImpl().HandleNavigation(forward
                                      ? NavigationDirection::PageForward
                                      : NavigationDirection::PageBackward,
                                  true);
}

} // namespace MacishType::Windows
