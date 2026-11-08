#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "../Common/PipeProtocol.h"
#include "../Common/WebKeyEvent.h"
#include "EventLoop.h"
#include "FontSupplement.h"
#include "InputEngine.h"
#include "ThemeMode.h"
#include "UIThread.h"

namespace MacishType::Windows {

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
    // Ties the panel's z-order to a host window (it raises and lowers
    // with it) instead of floating topmost. Applies to views created
    // afterwards; set it before candidates first show.
    void SetOwnerWindow(HWND ownerWindow) { _ownerWindow = ownerWindow; }
    // Forces the panel's light/dark resolution instead of following the
    // system theme. Harness-only: not on CandidateWindowConfiguration,
    // whose fields engine JS can set by name.
    void SetThemeOverride(ThemeMode mode) { _themeOverride = mode; }
    // Installed fonts to draw what the system font fallback does not reach,
    // from the next time candidates show. Null leaves the fallback alone.
    void SetFontSupplement(std::shared_ptr<const FontSupplement> supplement) {
        _fontSupplement = std::move(supplement);
    }

    // Replaces the model; the display waits until the TIP's measured
    // anchor arrives with the same renderId (ShowAt).
    void UpdateCandidates(std::vector<Candidate> candidates,
                          int initialHighlight,
                          const CandidateWindowConfiguration &configuration,
                          uint32_t renderId);
    // Replaces the model with a message shown in the list's place: no
    // selection, paging, or clicks, and nothing reaches the delegate.
    // Shows on the matching ShowAt like candidates do.
    void ShowMessage(std::string text,
                     const CandidateWindowConfiguration &configuration,
                     uint32_t renderId);
    // Anchor is in physical screen pixels. A renderId other than the
    // latest is stale: ignored (a background app's late forward must not
    // move or hide the foreground app's window).
    void ShowAt(uint32_t renderId, const RECT &anchor,
                const std::optional<CompositionExtent> &composition);
    void HideAt(uint32_t renderId);
    // Lifecycle hide (session or connection went away); clears the model,
    // no renderId check.
    void Hide();

    void HandleNavigation(NavigationDirection direction, bool wrapping);
    // No parameter: the window resolves its own selection and reports the
    // result through the delegate.
    void CommitSelectedCandidate();
    // False when nothing was confirmed, as when that slot of the current
    // page holds no candidate.
    bool CommitCandidateAt(int pageIndex);
    // Switches between the collapsed and expanded views, when the window
    // can; nothing changes otherwise. A switch bumps the generation: it
    // changes what view-relative coordinates mean, so events posted against
    // the old layout must not land.
    void ToggleExpanded();

    // Model-level predicate: candidates exist as soon as UpdateCandidates
    // ran, before the anchor has shown them (the session's key gate must
    // not lag one round-trip behind).
    bool HasCandidates() const;
    // The message counterpart; the two are exclusive.
    bool HasMessage() const;
    bool HasSelection() const;
    PageRange Page() const;
    // The published configuration, already through Presentable.
    const CandidateWindowConfiguration &Configuration() const {
        return _configuration;
    }
    // `configuration` as the active style draws it: a field the style
    // cannot honor comes back at the value it shows instead.
    CandidateWindowConfiguration
    Presentable(CandidateWindowConfiguration configuration) const;

    // Shared state read by impls.
    EventLoop *Loop() const { return _loop; }
    UIThread *Ui() const { return _uiThread; }
    CandidateWindowDelegate *Delegate() const { return _delegate; }
    HWND OwnerWindow() const { return _ownerWindow; }
    ThemeMode ThemeOverride() const { return _themeOverride; }
    const std::shared_ptr<const FontSupplement> &Supplement() const {
        return _fontSupplement;
    }
    uint64_t Generation() const { return _generation; }
    const RECT &LastAnchor() const { return _lastAnchor; }
    const std::optional<CompositionExtent> &LastComposition() const {
        return _lastComposition;
    }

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
    HWND _ownerWindow = nullptr;
    ThemeMode _themeOverride = ThemeMode::Auto;
    std::shared_ptr<const FontSupplement> _fontSupplement;
    Style _style = Style::Winish;
    std::unique_ptr<CandidateWindowImpl> _impl;
    CandidateWindowConfiguration _configuration;
    uint32_t _currentRenderId = 0;
    bool _currentShown = false;
    uint64_t _generation = 0;
    RECT _lastAnchor = {};
    std::optional<CompositionExtent> _lastComposition;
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

    // The router keeps these two exclusive: setting one clears the other.
    std::vector<Candidate> candidates;
    std::string message;
    int selectedIndex = -1; // -1 = no selection
    bool HasSelection() const { return selectedIndex >= 0; }

    void NotifySelectionChanged();
    // Confirms `absoluteIndex` through the delegate (bounds-checked); false
    // when nothing was confirmed.
    bool ConfirmAt(int absoluteIndex);
    // The same, for a slot of the style's Page().
    bool CommitCandidateAt(int pageIndex);

    virtual bool IsVisible() const { return false; }
    virtual PageRange Page() const { return {}; }
    virtual void Apply(const CandidateWindowConfiguration & /*configuration*/) {}
    virtual void UpdateCandidates(std::vector<Candidate> /*items*/,
                                  int /*initialHighlight*/) {}
    virtual void UpdateMessage(std::string /*text*/) {}
    virtual void ShowNear(const RECT & /*anchor*/) {}
    // The anchor moved under an unchanged candidate set, so the drawn
    // content is already current.
    virtual void RepositionTo(const RECT &anchor) { ShowNear(anchor); }
    virtual void Hide() {}
    virtual void HandleNavigation(NavigationDirection /*direction*/,
                                  bool /*wrapping*/) {}
    virtual void CommitSelectedCandidate() {}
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
