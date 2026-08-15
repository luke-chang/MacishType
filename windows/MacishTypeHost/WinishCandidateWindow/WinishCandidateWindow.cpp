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
    size_t pageCount = (candidates.size() + pageSize - 1) / pageSize;
    size_t activePage = _pageStart / pageSize;

    auto buildColumn = [&](size_t page, bool labeled) {
        WinishPanel::Column column;
        size_t begin = page * pageSize;
        size_t end = std::min(begin + pageSize, candidates.size());
        column.rows.reserve(end - begin);
        for (size_t i = begin; i < end; i++) {
            WinishPanel::Row row;
            size_t slot = i - begin;
            if (labeled && slot < config.indexLabels.size()) {
                // Widening a byte is exact only for ASCII printable
                // labels, which is all the contract allows. TODO:
                // enforce that at the parse boundary once manifests
                // and settings can supply labels.
                row.label = static_cast<wchar_t>(config.indexLabels[slot]);
            }
            row.text = Widen(candidates[i].text);
            row.annotation = Widen(candidates[i].annotation);
            column.rows.push_back(std::move(row));
        }
        return column;
    };

    snapshot.expanded = _expanded;
    if (_expanded) {
        // Pages group into views of four. A page always shows inside its
        // own view, and the last view borrows earlier pages to stay four
        // columns wide instead of collapsing.
        constexpr size_t viewSize = 4;
        size_t viewIndex = activePage / viewSize;
        size_t viewStart =
            std::min(viewIndex * viewSize,
                     pageCount > viewSize ? pageCount - viewSize : 0);
        size_t viewEnd = std::min(viewStart + viewSize, pageCount);
        for (size_t page = viewStart; page < viewEnd; page++) {
            snapshot.columns.push_back(
                buildColumn(page, page == activePage));
        }
        snapshot.activeColumn = static_cast<int>(activePage - viewStart);
        snapshot.dotCount =
            static_cast<int>((pageCount + viewSize - 1) / viewSize);
        snapshot.activeDot = static_cast<int>(viewIndex);
    } else {
        snapshot.columns.push_back(buildColumn(activePage, true));
        snapshot.activeColumn = 0;
        snapshot.dotCount = static_cast<int>(pageCount);
        snapshot.activeDot = static_cast<int>(activePage);
    }
    // A short last page keeps the fullest page's height.
    snapshot.rowSlots =
        static_cast<int>(std::min(pageSize, candidates.size()));
    size_t activeBegin = activePage * pageSize;
    snapshot.highlight =
        HasSelection() &&
                static_cast<size_t>(selectedIndex) >= activeBegin &&
                static_cast<size_t>(selectedIndex) <
                    std::min(activeBegin + pageSize, candidates.size())
            ? static_cast<int>(selectedIndex - activeBegin)
            : -1;
    snapshot.selectedAbsolute = selectedIndex;
    snapshot.pagingEnabled =
        (_expanded ? snapshot.dotCount : static_cast<int>(pageCount)) > 1;
    snapshot.expandShown = true;
    snapshot.expandEnabled = _expanded || pageCount > 1;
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
