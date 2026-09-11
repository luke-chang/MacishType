#pragma once

#include "../CandidateWindow.h"

namespace MacishType::Windows {

class WinishPanel;

// The first style: a plain GDI vertical list (the M1 TIP panel, rehomed).
// This class is the loop-thread half — it owns the model and the paging
// math; the view is a stateless UI-thread mirror fed with snapshots.
class WinishCandidateWindow : public CandidateWindowImpl {
public:
    WinishCandidateWindow() = default;
    ~WinishCandidateWindow() override;

    bool IsVisible() const override { return _shown; }
    PageRange Page() const override;
    void UpdateCandidates(std::vector<Candidate> items,
                          int initialHighlight) override;
    void UpdateMessage(std::string text) override;
    void ShowNear(const RECT &anchor) override;
    void RepositionTo(const RECT &anchor) override;
    void Hide() override;
    void HandleNavigation(NavigationDirection direction,
                          bool wrapping) override;
    void CommitSelectedCandidate() override;
    void CommitCandidateAt(int pageIndex) override;
    void CommitCandidateInView(int viewSlot) override;
    bool CanToggleExpanded() const override;
    void ToggleExpanded() override;

private:
    size_t PageSize() const;
    void EnsureView();
    void PushSnapshot();

    // UI-thread object: every method call and the deletion are posted.
    WinishPanel *_view = nullptr;
    size_t _pageStart = 0;
    bool _expanded = false;
    bool _shown = false;
};

} // namespace MacishType::Windows
