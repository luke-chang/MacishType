#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../Common/WebKeyEvent.h"
#include "EventLoop.h"
#include "InputEngine.h"
#include "UIThread.h"

namespace MacishType::Windows {

enum class NavigationDirection {
    Up,
    Down,
    Left,
    Right,
    Home,
    End,
    PageUp,
    PageDown,
    ItemForward,
    ItemBackward,
    PageForward,
    PageBackward,
};

// Effective candidate window behavior. The policy helpers live here so
// the session's key gate and the window read one vocabulary.
struct CandidateWindowConfiguration {
    std::string indexLabels = "123456789";
    int pageSize = 9;
    bool vertical = true;
    int fontSize = 14;
    bool handleNavigationKeys = true;
    bool handleIndexLabelKeys = true;
    // The window may offer the expanded (multi-column) view; when false,
    // Left/Right page instead of collapsing/expanding and Tab does nothing.
    bool expandable = true;

    // Page-relative index when `key` is a label character; whitespace and
    // multi-unit keys are never labels.
    std::optional<int> CandidateIndexFor(const std::string &key) const;
    // Direction for a plain navigation key; modified keys never navigate.
    std::optional<NavigationDirection>
    NavigationFor(const WebKeyEvent &event) const;
};

// absoluteIndex indexes the candidates array of the latest
// UpdateCandidates. candidate is null (index -1) when a commit was
// requested with no active selection.
class CandidateWindowDelegate {
public:
    virtual ~CandidateWindowDelegate() = default;
    virtual void CandidateConfirmed(const Candidate *candidate,
                                    int absoluteIndex) = 0;
    virtual void CandidateSelectionChanged(const Candidate &candidate,
                                           int absoluteIndex) = 0;
};

class CandidateWindowImpl;

// The single entry point to the candidate UI: owns the configuration,
// the display generation, and one style impl; SetStyle swaps the impl
// while candidates are live. Loop thread only — the UI thread never
// touches this class directly (views marshal clicks back through
// EventLoop::Post).
class CandidateWindow {
public:
    enum class Style { Winish };

    CandidateWindow(EventLoop *loop, UIThread *uiThread);
    ~CandidateWindow();
    CandidateWindow(const CandidateWindow &) = delete;
    CandidateWindow &operator=(const CandidateWindow &) = delete;

    void SetDelegate(CandidateWindowDelegate *delegate);
    void SetStyle(Style style);

    // Replaces the model; the display waits until the TIP's measured
    // anchor arrives with the same renderId (ShowAt).
    void UpdateCandidates(std::vector<Candidate> candidates,
                          int initialHighlight,
                          const CandidateWindowConfiguration &configuration,
                          uint32_t renderId);
    // Anchor is in physical screen pixels. A renderId other than the
    // latest is stale: ignored (a background app's late forward must not
    // move or hide the foreground app's window).
    void ShowAt(uint32_t renderId, const RECT &anchor);
    void HideAt(uint32_t renderId);
    // Lifecycle hide (session or connection went away); clears the model,
    // no renderId check.
    void Hide();

    void HandleNavigation(NavigationDirection direction);
    // No parameter: the window resolves its own selection and reports the
    // result through the delegate.
    void CommitSelectedCandidate();
    void CommitCandidateAt(int pageIndex);
    // Switches between the collapsed and expanded views, when the window
    // can; nothing changes otherwise. A switch bumps the generation: it
    // changes what view-relative coordinates mean, so events posted against
    // the old layout must not land.
    void ToggleExpanded();

    // Model-level predicate: candidates exist as soon as UpdateCandidates
    // ran, before the anchor has shown them (the session's key gate must
    // not lag one round-trip behind).
    bool HasCandidates() const;
    const CandidateWindowConfiguration &Configuration() const {
        return _configuration;
    }

    // Shared state read by impls.
    EventLoop *Loop() const { return _loop; }
    UIThread *Ui() const { return _uiThread; }
    CandidateWindowDelegate *Delegate() const { return _delegate; }
    uint64_t Generation() const { return _generation; }
    const RECT &LastAnchor() const { return _lastAnchor; }

    // A view reported a click; already marshaled to the loop thread. The
    // slot is presenter-relative (the impl interprets it against its own
    // layout). The generation gates clicks that raced a model change, a
    // hide, a layout toggle, or a session swap.
    void ViewClicked(int viewSlot, uint64_t generation);
    // A footer paging button, same gating.
    void ViewPaged(bool forward, uint64_t generation);
    // A wheel detent, same gating.
    void ViewScrolled(bool forward, uint64_t generation);
    // The footer's expand/collapse button, same gating.
    void ViewToggledExpand(uint64_t generation);

private:
    CandidateWindowImpl &ActiveImpl();

    EventLoop *_loop;
    UIThread *_uiThread;
    CandidateWindowDelegate *_delegate = nullptr;
    Style _style = Style::Winish;
    std::unique_ptr<CandidateWindowImpl> _impl;
    CandidateWindowConfiguration _configuration;
    uint32_t _currentRenderId = 0;
    uint64_t _generation = 0;
    RECT _lastAnchor = {};
};

// Style controller base: impls own the candidates and the selection;
// shared state reads through the owner. Discipline: copy the candidate
// and index to locals before any delegate call-out (the delegate
// re-enters UpdateCandidates) and never touch members afterwards. UI
// resources are destroyed by posting to the UI thread (posted
// destruction), never directly from the loop thread.
class CandidateWindowImpl {
public:
    virtual ~CandidateWindowImpl() = default;

    CandidateWindow *owner = nullptr;

    std::vector<Candidate> candidates;
    int selectedIndex = -1; // -1 = no selection
    bool HasSelection() const { return selectedIndex >= 0; }

    void NotifySelectionChanged();
    // Confirms `absoluteIndex` through the delegate (bounds-checked).
    void ConfirmAt(int absoluteIndex);

    virtual bool IsVisible() const { return false; }
    virtual void Apply(const CandidateWindowConfiguration & /*configuration*/) {}
    virtual void UpdateCandidates(std::vector<Candidate> /*items*/,
                                  int /*initialHighlight*/) {}
    virtual void ShowNear(const RECT & /*anchor*/) {}
    virtual void Hide() {}
    virtual void HandleNavigation(NavigationDirection /*direction*/) {}
    virtual void CommitSelectedCandidate() {}
    virtual void CommitCandidateAt(int /*pageIndex*/) {}
    // A presenter-relative click slot; single-column impls read it as the
    // page-relative index.
    virtual void CommitCandidateInView(int viewSlot) {
        CommitCandidateAt(viewSlot);
    }
    virtual bool CanToggleExpanded() const { return false; }
    // Called only when CanToggleExpanded() holds.
    virtual void ToggleExpanded() {}
};

} // namespace MacishType::Windows
