#include "WinishCandidateWindow.h"

#include <algorithm>

#include "../../Common/StringConvert.h"
#include "../../MacishTypeUI/Platform/ResourceStrings.h"
#include "WinishPanel.h"
#include "WinishStrings.h"

namespace MacishType::Windows {

namespace {

// Pages group into views of four; the last view borrows earlier pages to
// stay four columns wide instead of collapsing.
constexpr size_t c_PagesPerView = 4;

size_t ViewStartFor(size_t activePage, size_t pageCount) {
    size_t viewStart = (activePage / c_PagesPerView) * c_PagesPerView;
    return std::min(viewStart, pageCount > c_PagesPerView
                                   ? pageCount - c_PagesPerView
                                   : 0);
}

// Whether the direction only reveals a suspended highlight (per-item
// intent) instead of navigating through it (paging intent). Classified
// on the raw direction, before any layout resolve.
bool RevealsOnly(NavigationDirection direction) {
    switch (direction) {
    case NavigationDirection::Up:
    case NavigationDirection::Down:
    case NavigationDirection::Left:
    case NavigationDirection::Right:
    case NavigationDirection::ItemForward:
    case NavigationDirection::ItemBackward:
        return true;
    default:
        return false;
    }
}

// The engine's own prompt, else a note that the digit labels take Shift.
std::wstring PromptFor(const CandidateWindowConfiguration &config) {
    if (!config.prompt.empty()) {
        return WidenLine(config.prompt);
    }
    return config.ShiftGatesDigitLabels()
               ? LoadResourceString(IDS_PROMPT_SHIFT_DIGITS)
               : std::wstring();
}

} // namespace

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

PageRange WinishCandidateWindow::Page() const {
    if (candidates.empty()) {
        return {};
    }
    size_t end = std::min(_pageStart + PageSize(), candidates.size());
    return {static_cast<int>(_pageStart), static_cast<int>(end)};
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
        [loop, router](PanelEvent kind, int viewSlot, uint64_t generation) {
            loop->Post([router, kind, viewSlot, generation]() {
                switch (kind) {
                case PanelEvent::Candidate:
                    router->ViewClicked(viewSlot, generation);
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
                    router->ViewToggledExpand(generation);
                    break;
                }
            });
        },
        owner->OwnerWindow());
}

void WinishCandidateWindow::PushSnapshot() {
    EnsureView();
    const CandidateWindowConfiguration &config = owner->Configuration();
    WinishPanel::Snapshot snapshot;
    snapshot.anchor = owner->LastAnchor();
    snapshot.composition = owner->LastComposition();
    snapshot.generation = owner->Generation();
    snapshot.themeMode = owner->ThemeOverride();
    snapshot.fontSupplement = owner->Supplement();
    snapshot.fontSize = config.fontSize;
    snapshot.rowSlotsMax = static_cast<int>(PageSize());
    auto post = [this](WinishPanel::Snapshot built) {
        WinishPanel *view = _view;
        owner->Ui()->Post([view, built = std::move(built)]() mutable {
            view->Show(std::move(built));
        });
    };
    if (!message.empty()) {
        snapshot.message = WidenLine(message);
        post(std::move(snapshot));
        return;
    }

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
                // labels, which is all the contract allows.
                row.label = static_cast<wchar_t>(config.indexLabels[slot]);
            }
            row.text = WidenLine(candidates[i].text);
            row.annotation = WidenLine(candidates[i].annotation);
            column.rows.push_back(std::move(row));
        }
        return column;
    };

    snapshot.expanded = _expanded;
    if (_expanded) {
        size_t viewStart = ViewStartFor(activePage, pageCount);
        size_t viewEnd = std::min(viewStart + c_PagesPerView, pageCount);
        for (size_t page = viewStart; page < viewEnd; page++) {
            snapshot.columns.push_back(
                buildColumn(page, page == activePage));
        }
        snapshot.activeColumn = static_cast<int>(activePage - viewStart);
        snapshot.dotCount = static_cast<int>(
            (pageCount + c_PagesPerView - 1) / c_PagesPerView);
        snapshot.activeDot =
            static_cast<int>(activePage / c_PagesPerView);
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
    snapshot.expandShown = config.expandable;
    snapshot.expandEnabled = CanToggleExpanded();
    snapshot.indexColumn = !config.indexLabels.empty();
    snapshot.prompt = PromptFor(config);
    post(std::move(snapshot));
}

void WinishCandidateWindow::UpdateCandidates(std::vector<Candidate> items,
                                             int initialHighlight) {
    // Model only: the display cycle completes when the TIP's forward
    // arrives (ShowAt repaints, HideAt hides) — one paint per key.
    candidates = std::move(items);
    _expanded = false;
    // A negative highlight suspends the selection: nothing is selected
    // until the first navigation reveals it.
    if (candidates.empty() || initialHighlight < 0) {
        selectedIndex = -1;
        _pageStart = 0;
        return;
    }
    selectedIndex = std::clamp(initialHighlight, 0,
                               static_cast<int>(candidates.size()) - 1);
    _pageStart = (static_cast<size_t>(selectedIndex) / PageSize()) * PageSize();
}

void WinishCandidateWindow::UpdateMessage(std::string text) {
    message = std::move(text);
    _expanded = false;
    _pageStart = 0;
}

void WinishCandidateWindow::ShowNear(const RECT &anchor) {
    (void)anchor; // the snapshot reads the owner's stored anchor
    _shown = true;
    PushSnapshot();
}

// Skips the snapshot: the panel keeps the one it is drawn from and moves
// itself.
void WinishCandidateWindow::RepositionTo(const RECT &anchor) {
    if (_view == nullptr) {
        ShowNear(anchor);
        return;
    }
    WinishPanel *view = _view;
    std::optional<CompositionExtent> span = owner->LastComposition();
    owner->Ui()->Post(
        [view, anchor, span]() { view->Reposition(anchor, span); });
}

void WinishCandidateWindow::Hide() {
    _shown = false;
    if (_view != nullptr) {
        WinishPanel *view = _view;
        owner->Ui()->Post([view]() { view->Hide(); });
    }
}

void WinishCandidateWindow::HandleNavigation(NavigationDirection direction,
                                             bool wrapping) {
    if (candidates.empty()) {
        return;
    }
    size_t pageSize = PageSize();
    size_t lastIndex = candidates.size() - 1;
    size_t lastPageStart = (lastIndex / pageSize) * pageSize;
    // Expandable semantics replace horizontal paging: Right opens the
    // expanded view, Left closes it once the first page can go no
    // further back.
    if (owner->Configuration().expandable) {
        if (direction == NavigationDirection::Right && !_expanded) {
            owner->ToggleExpanded();
            return;
        }
        if (direction == NavigationDirection::Left && !_expanded) {
            return;
        }
        if (direction == NavigationDirection::Left && _expanded &&
            _pageStart == 0) {
            owner->ToggleExpanded();
            return;
        }
    }
    bool suspended = !HasSelection();
    size_t selected = suspended ? _pageStart : static_cast<size_t>(selectedIndex);
    // A suspended highlight reveals in place on per-item directions and
    // navigates through on paging directions.
    if (!suspended || !RevealsOnly(direction)) {
        switch (direction) {
        case NavigationDirection::Down:
            if (selected == lastIndex && !wrapping) {
                return;
            }
            selected = selected == lastIndex ? 0 : selected + 1;
            _pageStart = (selected / pageSize) * pageSize;
            break;
        case NavigationDirection::Up:
            if (selected == 0 && !wrapping) {
                return;
            }
            selected = selected == 0 ? lastIndex : selected - 1;
            _pageStart = (selected / pageSize) * pageSize;
            break;
        // ItemForward/ItemBackward duplicate Down/Up today (the panel is
        // vertical); they stay separate cases because Down/Up will
        // resolve by layout direction and these never do.
        case NavigationDirection::ItemForward:
            if (selected == lastIndex && !wrapping) {
                return;
            }
            selected = selected == lastIndex ? 0 : selected + 1;
            _pageStart = (selected / pageSize) * pageSize;
            break;
        case NavigationDirection::ItemBackward:
            if (selected == 0 && !wrapping) {
                return;
            }
            selected = selected == 0 ? lastIndex : selected - 1;
            _pageStart = (selected / pageSize) * pageSize;
            break;
        // Arrow paging keeps the selection on the same index label; a short
        // landing page clamps to its last item.
        case NavigationDirection::Right:
        case NavigationDirection::Left: {
            if (!wrapping && (direction == NavigationDirection::Right
                                  ? _pageStart == lastPageStart
                                  : _pageStart == 0)) {
                return;
            }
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
            if (_pageStart == lastPageStart && !wrapping) {
                return;
            }
            _pageStart = _pageStart == lastPageStart ? 0 : _pageStart + pageSize;
            selected = _pageStart;
            break;
        case NavigationDirection::PageUp:
        case NavigationDirection::PageBackward:
            if (_pageStart == 0 && !wrapping) {
                return;
            }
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
    }
    selectedIndex = static_cast<int>(selected);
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

void WinishCandidateWindow::CommitCandidateInView(int viewSlot) {
    if (viewSlot < 0) {
        return;
    }
    if (!_expanded) {
        CommitCandidateAt(viewSlot);
        return;
    }
    size_t pageSize = PageSize();
    size_t pageCount = (candidates.size() + pageSize - 1) / pageSize;
    size_t viewStart = ViewStartFor(_pageStart / pageSize, pageCount);
    size_t absolute = viewStart * pageSize + static_cast<size_t>(viewSlot);
    if (absolute >= candidates.size()) {
        return;
    }
    ConfirmAt(static_cast<int>(absolute));
}

bool WinishCandidateWindow::CanToggleExpanded() const {
    // Expanding takes a second page to show.
    return _expanded || (owner->Configuration().expandable &&
                         candidates.size() > PageSize());
}

void WinishCandidateWindow::ToggleExpanded() {
    _expanded = !_expanded;
    if (_shown) {
        PushSnapshot();
    }
}

} // namespace MacishType::Windows
