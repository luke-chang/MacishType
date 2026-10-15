#include "CandidateWindow.h"

#include <algorithm>
#include <string_view>

#include "MacishType/IndexLabels.h"
#include "WinishCandidateWindow/WinishCandidateWindow.h"

namespace MacishType::Windows {

std::optional<int> CandidateWindowConfiguration::CandidateIndexFor(
    const WebKeyEvent &event) const {
    return indexLabelPositionForKey(event, indexLabels, pageSize,
                                    indexLabelDigitsRequireShift);
}

bool CandidateWindowConfiguration::ShiftGatesDigitLabels() const {
    std::string_view shown = shownIndexLabels(indexLabels, pageSize);
    return indexLabelDigitsRequireShift &&
           std::any_of(shown.begin(), shown.end(), isDigitIndexLabel);
}

std::optional<NavigationIntent> NavigationIntentFor(const WebKeyEvent &event) {
    if (HasAnyModifier(event)) {
        return std::nullopt;
    }
    static constexpr std::pair<std::string_view, std::string_view> c_Keys[] = {
        {"ArrowDown", "down"},    {"ArrowUp", "up"},
        {"ArrowRight", "right"},  {"ArrowLeft", "left"},
        {"PageDown", "pageDown"}, {"PageUp", "pageUp"},
        {"Home", "home"},         {"End", "end"},
    };
    for (const auto &[code, direction] : c_Keys) {
        if (event.code == code) {
            return NavigationIntent{direction, true};
        }
    }
    return std::nullopt;
}

std::optional<NavigationDirection>
NavigationDirectionFor(const std::string &direction) {
    if (direction == "up") {
        return NavigationDirection::Up;
    }
    if (direction == "down") {
        return NavigationDirection::Down;
    }
    if (direction == "left") {
        return NavigationDirection::Left;
    }
    if (direction == "right") {
        return NavigationDirection::Right;
    }
    if (direction == "home") {
        return NavigationDirection::Home;
    }
    if (direction == "end") {
        return NavigationDirection::End;
    }
    if (direction == "pageUp") {
        return NavigationDirection::PageUp;
    }
    if (direction == "pageDown") {
        return NavigationDirection::PageDown;
    }
    if (direction == "itemForward") {
        return NavigationDirection::ItemForward;
    }
    if (direction == "itemBackward") {
        return NavigationDirection::ItemBackward;
    }
    if (direction == "pageForward") {
        return NavigationDirection::PageForward;
    }
    if (direction == "pageBackward") {
        return NavigationDirection::PageBackward;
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

bool CandidateWindowImpl::ConfirmAt(int absoluteIndex) {
    CandidateWindowDelegate *delegate =
        owner != nullptr ? owner->Delegate() : nullptr;
    if (delegate == nullptr || absoluteIndex < 0 ||
        absoluteIndex >= static_cast<int>(candidates.size())) {
        return false;
    }
    Candidate chosen = candidates[absoluteIndex];
    delegate->CandidateConfirmed(&chosen, absoluteIndex);
    return true;
}

bool CandidateWindowImpl::CommitCandidateAt(int pageIndex) {
    PageRange page = Page();
    if (pageIndex < 0 || pageIndex >= page.end - page.start) {
        return false;
    }
    return ConfirmAt(page.start + pageIndex);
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
    // Migrate the model (candidates and selection, or the message) and
    // visibility across the swap (macOS setStyle).
    std::vector<Candidate> saved = std::move(_impl->candidates);
    std::string savedMessage = std::move(_impl->message);
    int savedSelection = _impl->selectedIndex;
    bool wasVisible = _impl->IsVisible();
    _impl->Hide();
    _impl.reset(); // posted destruction of UI resources happens inside
    ++_generation;
    if (!saved.empty() || !savedMessage.empty()) {
        CandidateWindowImpl &fresh = ActiveImpl();
        if (savedMessage.empty()) {
            fresh.UpdateCandidates(std::move(saved), savedSelection);
        } else {
            fresh.UpdateMessage(std::move(savedMessage));
        }
        if (wasVisible) {
            fresh.ShowNear(_lastAnchor);
        }
    }
}

void CandidateWindow::UpdateCandidates(
    std::vector<Candidate> candidates, int initialHighlight,
    const CandidateWindowConfiguration &configuration, uint32_t renderId) {
    _configuration = Presentable(configuration);
    _currentRenderId = renderId;
    _currentShown = false;
    ++_generation;
    CandidateWindowImpl &impl = ActiveImpl();
    impl.Apply(_configuration);
    impl.message.clear();
    impl.UpdateCandidates(std::move(candidates), initialHighlight);
    // Every publish redeclares its selection so engines can render
    // replace previews on open; a suspended highlight stays silent.
    impl.NotifySelectionChanged();
}

void CandidateWindow::ShowMessage(
    std::string text, const CandidateWindowConfiguration &configuration,
    uint32_t renderId) {
    _configuration = Presentable(configuration);
    _currentRenderId = renderId;
    _currentShown = false;
    ++_generation;
    CandidateWindowImpl &impl = ActiveImpl();
    impl.Apply(_configuration);
    impl.candidates.clear();
    impl.selectedIndex = -1;
    impl.UpdateMessage(std::move(text));
}

void CandidateWindow::ShowAt(
    uint32_t renderId, const RECT &anchor,
    const std::optional<CompositionExtent> &composition) {
    if (renderId != _currentRenderId ||
        (!HasCandidates() && !HasMessage())) {
        return;
    }
    // Every content change pushes its own snapshot, so a window already
    // showing this renderId is drawn from the current content and only
    // needs moving.
    bool reposition = _currentShown && _impl != nullptr && _impl->IsVisible();
    _currentShown = true;
    _lastAnchor = anchor;
    _lastComposition = composition;
    if (reposition) {
        ActiveImpl().RepositionTo(anchor);
    } else {
        ActiveImpl().ShowNear(anchor);
    }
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
        _impl->message.clear();
        _impl->selectedIndex = -1;
        _impl->Hide();
    }
}

void CandidateWindow::HandleNavigation(NavigationDirection direction,
                                       bool wrapping) {
    if (!HasCandidates()) {
        return;
    }
    CandidateWindowImpl &impl = ActiveImpl();
    int previous = impl.selectedIndex;
    impl.HandleNavigation(direction, wrapping);
    if (impl.selectedIndex != previous) {
        impl.NotifySelectionChanged();
    }
}

void CandidateWindow::CommitSelectedCandidate() {
    if (!HasCandidates()) {
        return;
    }
    ActiveImpl().CommitSelectedCandidate();
}

bool CandidateWindow::CommitCandidateAt(int pageIndex) {
    if (!HasCandidates()) {
        return false;
    }
    return ActiveImpl().CommitCandidateAt(pageIndex);
}

void CandidateWindow::ToggleExpanded() {
    CandidateWindowImpl &impl = ActiveImpl();
    if (!impl.CanToggleExpanded()) {
        return;
    }
    ++_generation;
    impl.ToggleExpanded();
}

bool CandidateWindow::HasCandidates() const {
    return _impl != nullptr && !_impl->candidates.empty();
}

bool CandidateWindow::HasMessage() const {
    return _impl != nullptr && !_impl->message.empty();
}

CandidateWindowConfiguration
CandidateWindow::Presentable(CandidateWindowConfiguration configuration) const {
    switch (_style) {
    case Style::Winish:
        // Winish lays candidates out in a column only.
        configuration.vertical = true;
        break;
    }
    return configuration;
}

PageRange CandidateWindow::Page() const {
    return _impl != nullptr ? _impl->Page() : PageRange{};
}

bool CandidateWindow::HasSelection() const {
    return _impl != nullptr && _impl->HasSelection();
}

void CandidateWindow::ViewClicked(int viewSlot, uint64_t generation) {
    if (generation != _generation || _delegate == nullptr ||
        !HasCandidates()) {
        return;
    }
    ActiveImpl().CommitCandidateInView(viewSlot);
}

void CandidateWindow::ViewPaged(bool forward, uint64_t generation) {
    if (generation != _generation || !HasCandidates()) {
        return;
    }
    HandleNavigation(forward ? NavigationDirection::PageForward
                             : NavigationDirection::PageBackward,
                     true);
}

void CandidateWindow::ViewScrolled(bool forward, uint64_t generation) {
    if (generation != _generation || !HasCandidates()) {
        return;
    }
    HandleNavigation(forward ? NavigationDirection::Down
                             : NavigationDirection::Up,
                     true);
}

void CandidateWindow::ViewToggledExpand(uint64_t generation) {
    if (generation != _generation || !HasCandidates()) {
        return;
    }
    ToggleExpanded();
}

} // namespace MacishType::Windows
