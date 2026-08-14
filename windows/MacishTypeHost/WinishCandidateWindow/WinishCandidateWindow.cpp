#include "WinishCandidateWindow.h"

#include <algorithm>

#include "../../Common/StringConvert.h"
#include "WinishPanel.h"

namespace MacishType::Windows {

WinishCandidateWindow::~WinishCandidateWindow() {
    if (_view != nullptr && owner != nullptr) {
        // Posted destruction: FIFO guarantees every snapshot closure that
        // references the view has run before the delete does.
        WinishPanel *view = _view;
        owner->Ui()->Post([view]() { delete view; });
    }
}

size_t WinishCandidateWindow::PageSize() const {
    return static_cast<size_t>(std::max(owner->Configuration().pageSize, 1));
}

void WinishCandidateWindow::EnsureView() {
    if (_view != nullptr) {
        return;
    }
    EventLoop *loop = owner->Loop();
    CandidateWindow *router = owner;
    // The click sink runs on the UI thread: only marshal, never touch the
    // model there. The router validates the generation on arrival.
    _view = new WinishPanel(
        [loop, router](PanelEvent kind, int pageIndex, uint64_t generation) {
            loop->Post([router, kind, pageIndex, generation]() {
                switch (kind) {
                case PanelEvent::Candidate:
                    router->ViewClicked(pageIndex, generation);
                    break;
                case PanelEvent::PagePrevious:
                    router->ViewPaged(false, generation);
                    break;
                case PanelEvent::PageNext:
                    router->ViewPaged(true, generation);
                    break;
                case PanelEvent::WheelUp:
                    router->ViewScrolled(false, generation);
                    break;
                case PanelEvent::WheelDown:
                    router->ViewScrolled(true, generation);
                    break;
                case PanelEvent::ToggleExpand:
                    // Table view not wired yet.
                    break;
                }
            });
        });
}

void WinishCandidateWindow::PushSnapshot() {
    EnsureView();
    const CandidateWindowConfiguration &config = owner->Configuration();
    WinishPanel::Snapshot snapshot;
    size_t pageSize = PageSize();
    size_t pageEnd = std::min(_pageStart + pageSize, candidates.size());
    snapshot.rows.reserve(pageEnd - _pageStart);
    for (size_t i = _pageStart; i < pageEnd; i++) {
        WinishPanel::Row row;
        size_t slot = i - _pageStart;
        if (slot < config.indexLabels.size()) {
            // Labels are ASCII printable by contract: widen directly.
            row.label = static_cast<wchar_t>(config.indexLabels[slot]);
        }
        row.text = Widen(candidates[i].text);
        row.annotation = Widen(candidates[i].annotation);
        snapshot.rows.push_back(std::move(row));
    }
    snapshot.pageCount = static_cast<int>(
        (candidates.size() + pageSize - 1) / pageSize);
    snapshot.activePage = static_cast<int>(_pageStart / pageSize);
    // A short last page keeps the fullest page's height.
    snapshot.rowSlots =
        static_cast<int>(std::min(pageSize, candidates.size()));
    snapshot.highlight =
        HasSelection() && static_cast<size_t>(selectedIndex) >= _pageStart &&
                static_cast<size_t>(selectedIndex) < pageEnd
            ? static_cast<int>(selectedIndex - _pageStart)
            : -1;
    snapshot.anchor = owner->LastAnchor();
    snapshot.generation = owner->Generation();
    snapshot.fontSize = config.fontSize;
    WinishPanel *view = _view;
    owner->Ui()->Post([view, snapshot = std::move(snapshot)]() mutable {
        view->Show(std::move(snapshot));
    });
}

void WinishCandidateWindow::UpdateCandidates(std::vector<Candidate> items,
                                             int initialHighlight) {
    // Model only: the display cycle completes when the TIP's forward
    // arrives (ShowAt repaints, HideAt hides) — one paint per key.
    candidates = std::move(items);
    if (candidates.empty()) {
        selectedIndex = -1;
        _pageStart = 0;
        return;
    }
    selectedIndex = std::clamp(initialHighlight, 0,
                               static_cast<int>(candidates.size()) - 1);
    _pageStart = (static_cast<size_t>(selectedIndex) / PageSize()) * PageSize();
}

void WinishCandidateWindow::ShowNear(const RECT &anchor) {
    (void)anchor; // the snapshot reads the owner's stored anchor
    _shown = true;
    PushSnapshot();
}

void WinishCandidateWindow::Hide() {
    _shown = false;
    if (_view != nullptr) {
        WinishPanel *view = _view;
        owner->Ui()->Post([view]() { view->Hide(); });
    }
}

void WinishCandidateWindow::HandleNavigation(NavigationDirection direction) {
    if (candidates.empty()) {
        return;
    }
    size_t pageSize = PageSize();
    size_t lastIndex = candidates.size() - 1;
    size_t lastPageStart = (lastIndex / pageSize) * pageSize;
    size_t selected =
        HasSelection() ? static_cast<size_t>(selectedIndex) : 0;
    switch (direction) {
    case NavigationDirection::Down:
        selected = selected == lastIndex ? 0 : selected + 1;
        _pageStart = (selected / pageSize) * pageSize;
        break;
    case NavigationDirection::Up:
        selected = selected == 0 ? lastIndex : selected - 1;
        _pageStart = (selected / pageSize) * pageSize;
        break;
    // Arrow paging keeps the selection on the same index label; a short
    // landing page clamps to its last item.
    case NavigationDirection::Right:
    case NavigationDirection::Left: {
        size_t slot = selected >= _pageStart ? selected - _pageStart : 0;
        _pageStart = direction == NavigationDirection::Right
                         ? (_pageStart == lastPageStart ? 0
                                                        : _pageStart + pageSize)
                         : (_pageStart == 0 ? lastPageStart
                                            : _pageStart - pageSize);
        selected = std::min(_pageStart + slot, lastIndex);
        break;
    }
    case NavigationDirection::PageDown:
    case NavigationDirection::PageForward:
        _pageStart = _pageStart == lastPageStart ? 0 : _pageStart + pageSize;
        selected = _pageStart;
        break;
    case NavigationDirection::PageUp:
    case NavigationDirection::PageBackward:
        _pageStart = _pageStart == 0 ? lastPageStart : _pageStart - pageSize;
        selected = _pageStart;
        break;
    case NavigationDirection::Home:
        _pageStart = 0;
        selected = 0;
        break;
    case NavigationDirection::End:
        selected = lastIndex;
        _pageStart = lastPageStart;
        break;
    default:
        return;
    }
    selectedIndex = static_cast<int>(selected);
    NotifySelectionChanged();
    if (_shown) {
        PushSnapshot();
    }
}

void WinishCandidateWindow::CommitSelectedCandidate() {
    if (!HasSelection()) {
        CandidateWindowDelegate *delegate =
            owner != nullptr ? owner->Delegate() : nullptr;
        if (delegate != nullptr) {
            delegate->CandidateConfirmed(nullptr, -1);
        }
        return;
    }
    ConfirmAt(selectedIndex);
}

void WinishCandidateWindow::CommitCandidateAt(int pageIndex) {
    if (pageIndex < 0) {
        return;
    }
    size_t absolute = _pageStart + static_cast<size_t>(pageIndex);
    if (absolute >= candidates.size()) {
        // A label past the short last page is eaten, not typed.
        return;
    }
    ConfirmAt(static_cast<int>(absolute));
}

} // namespace MacishType::Windows
