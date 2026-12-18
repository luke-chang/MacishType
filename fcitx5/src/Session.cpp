#include "Session.h"

#include <algorithm>
#include <set>
#include <vector>

#include <fcitx/candidatelist.h>
#include <fcitx/inputpanel.h>
#include <fcitx/text.h>

#include "AlertSound.h"
#include <MacishType/Fullwidth.h>
#include <MacishType/GraphemeIndex.h>
#include <MacishType/HostSeams.h>
#include <MacishType/IndexLabels.h>
#include "Log.h"
#include "OneShotTimer.h"

namespace MacishType::Fcitx5 {

EngineSession::EngineSession(InputEngine *engine,
                             fcitx::InputContext *inputContext,
                             IntlCache &intl, AlertSound &alertSound,
                             fcitx::EventLoop &eventLoop)
    : engine_(engine), inputContext_(inputContext), intl_(intl),
      alertSound_(alertSound), eventLoop_(eventLoop),
      state_(engine->createState()) {}

EngineSession::~EngineSession() {
    // A context destroyed while active goes without its deactivate.
    if (activated_) {
        engine_->decrementActive();
    }
}

PageRange EngineSession::currentPageRange() const {
    auto *list = candidateList();
    if (!list) {
        return {};
    }
    // size() is the current page's count, already clamped on a short page.
    int start = list->currentPage() * std::max(1, list->pageSize());
    return {start, start + list->size()};
}

bool EngineSession::confirmCandidateOnPage(int pageIndex) {
    PageRange page = currentPageRange();
    if (pageIndex < 0 || pageIndex >= page.end - page.start) {
        return false;
    }
    confirmCandidateAt(static_cast<size_t>(page.start + pageIndex));
    return true;
}

// Key pipeline ------------------------------------------------------------

void EngineSession::handleKey(fcitx::KeyEvent &keyEvent,
                              const std::function<bool()> &fullwidthActive) {
    if (keyEvent.isRelease()) {
        return;
    }
    if (isStateOnlyKey(keyEvent.rawKey())) {
        // A key that only changes the keyboard's state never reaches engines
        // on macOS either.
        return;
    }
    // A host notice is a passing hint, gone once the user types on.
    if (panel_ == PanelContent::Notice) {
        retireMessage();
    }
    WebKeyEvent web = translateKeyEvent(keyEvent.rawKey());

    // Tier 1a: candidate window owns policy-gated keys.
    if (dispatchCandidateWindowKey(web)) {
        keyEvent.filterAndAccept();
        return;
    }

    // Tier 1b/2: associated mode. A handled key stops here; anything else
    // dismisses associated mode (committing the held char). An Escape-like
    // key ends there; other keys fall through to handleKey on the reset
    // context. Outside it, an engine may have the staged text committed
    // before a key starts a new composition.
    if (associating_) {
        if (applyResult(engine_->handleAssociatedKey(
                makeContext(), *state_, web, keyEvent.rawKey(),
                makeWindowState()))) {
            keyEvent.filterAndAccept();
            return;
        }
        applyAction(EngineAction::flushStaged());
        if (isEscapeLikeKey(web)) {
            keyEvent.filterAndAccept();
            return;
        }
    } else if (!markedText_.empty() &&
               engine_->shouldFlushStagedBeforeHandling(
                   makeContext(), *state_, web, makeWindowState())) {
        applyAction(EngineAction::flushStaged());
    }

    // A declined shortcut that finds a composition, as handleKey sees it
    // after any associated-mode flush, goes on and leaves everything up.
    const bool shortcutOverComposition =
        !markedText_.empty() && (web.ctrlKey || web.altKey || web.metaKey);
    if (applyResult(engine_->handleKey(makeContext(), *state_, web,
                                       keyEvent.rawKey(),
                                       makeWindowState()))) {
        keyEvent.filterAndAccept();
        return;
    }
    if (shortcutOverComposition) {
        return;
    }
    // Any other declined key ends whatever the engine has up, a composition
    // its actions just started included.
    std::optional<std::string> fullwidthText;
    if (fullwidthActive()) {
        fullwidthText = fullwidthTextFor(web);
    }
    if (!markedText_.empty()) {
        endCompositionAndNotify(stagedText_ +
                                fullwidthText.value_or(std::string()));
    } else {
        if (fullwidthText) {
            inputContext_->commitString(*fullwidthText);
        }
        if (candidatesVisible()) {
            hideCandidates();
        } else if (panel_ == PanelContent::Message) {
            retireMessage();
        }
    }
    if (fullwidthText) {
        keyEvent.filterAndAccept();
    }
}

bool EngineSession::dispatchCandidateWindowKey(const WebKeyEvent &web) {
    if (!candidatesVisible()) {
        return false;
    }
    if (web.ctrlKey || web.metaKey) {
        return false;
    }
    if (windowConfig_.handleIndexLabelKeys) {
        auto labelIndex = indexLabelPositionForKey(
            web, windowConfig_.indexLabels, windowConfig_.pageSize,
            windowConfig_.indexLabelDigitsRequireShift);
        if (labelIndex && confirmCandidateOnPage(*labelIndex)) {
            return true;
        }
    }
    if (windowConfig_.handleNavigationKeys) {
        if (std::optional<NavigationIntent> intent = navigationIntent(web)) {
            navigate(std::string(intent->direction), intent->wrapping);
            return true;
        }
        if (keyName(web) == "Enter" && !web.shiftKey && !web.altKey) {
            // Nothing picked in associated mode means no candidate to commit,
            // so Enter dismisses through the normal tiers instead.
            if (associating_ && selectedIndex() < 0) {
                return false;
            }
            applyAction(EngineAction::commitSelectedCandidate());
            return true;
        }
    }
    return false;
}

// Session lifecycle ---------------------------------------------------------

void EngineSession::activate(AssociatedSelectionKeys selectionKeys) {
    if (activated_) {
        return;
    }
    activated_ = true;
    // The engine releases its reverse index once neither a session nor a
    // Find Input Code lookup holds it.
    engine_->incrementActive();
    associatedSelectionKeys_ = selectionKeys;
    engine_->activate(*state_);
}

void EngineSession::resetFromClient() {
    // fcitx5's reset abandons the input; discard the whole composition
    // (staged and composing alike) rather than committing, matching the
    // platform convention. Unlike focus-out, reset does not auto-commit
    // the preedit, so nothing is left behind.
    endCompositionAndNotify("");
}

void EngineSession::deactivate(bool focusOut) {
    if (!activated_) {
        return;
    }
    activated_ = false;
    // macOS parity: deactivating commits the staged prefix and drops the
    // composing rest. On a focus-out with the preedit on the client, its
    // committable part (the staged prefix; the composing rest is flagged
    // DontCommit) is committed already, so committing again would duplicate
    // it. A preedit kept in the panel, or any other deactivation — switching
    // input method by hand — gets no such auto-commit, so we commit the
    // staged prefix ourselves.
    endCompositionAndNotify(focusOut && preeditOnClient_ ? std::string()
                                                         : stagedText_);
    engine_->deactivate(*state_);
    engine_->decrementActive();
}

void EngineSession::yieldToHost() {
    if (!engineIdle()) {
        endCompositionAndNotify(stagedText_);
    }
}

void EngineSession::endCompositionAndNotify(const std::string &insertion) {
    endComposition(insertion);
    engine_->compositionEnded(*state_);
}

// Action executor -----------------------------------------------------------

bool EngineSession::applyResult(EngineHandleResult result) {
    for (auto &action : result.actions) {
        applyAction(std::move(action));
    }
    return result.isHandled;
}

void EngineSession::applyAction(EngineAction action) {
    switch (action.kind) {
    case EngineAction::Kind::UpdateMarkedText:
        applyUpdateMarkedText(std::move(action));
        break;
    case EngineAction::Kind::UpdateCandidates:
        applyUpdateCandidates(std::move(action));
        break;
    case EngineAction::Kind::UpdateMessage:
        applyUpdateMessage(std::move(action));
        break;
    case EngineAction::Kind::Commit:
        confirmCandidate(action.candidate, -1);
        break;
    case EngineAction::Kind::CommitSelectedCandidate: {
        // Window verbs are no-ops without a visible window; with one, a
        // suspended highlight reports an empty commit so the engine
        // decides — the host never picks a candidate.
        auto *list = candidateList();
        if (list && !candidates_.empty()) {
            int cursor = list->globalCursorIndex();
            if (cursor < 0) {
                confirmCandidate(Candidate{}, -1);
            } else {
                confirmCandidateAt(static_cast<size_t>(cursor));
            }
        }
        break;
    }
    case EngineAction::Kind::CommitCandidateAtIndex:
        confirmCandidateOnPage(action.index);
        break;
    case EngineAction::Kind::NavigateCandidates:
        navigate(action.direction, action.wrapping);
        break;
    case EngineAction::Kind::ResetContext:
        endComposition("");
        break;
    case EngineAction::Kind::FlushStaged:
        endComposition(stagedText_ + action.text);
        break;
    case EngineAction::Kind::EnterAssociatedMode:
        enterAssociatedMode(action.text, std::move(action.followups));
        break;
    case EngineAction::Kind::Beep:
        MACISHTYPE_DEBUG() << engine_->id() << ": beep";
        alertSound_.play();
        break;
    }
}

void EngineSession::applyUpdateMarkedText(EngineAction action) {
    markedText_ = std::move(action.text);
    if (!action.staged && !action.cursor && !action.emphasis) {
        // Plain typing asks for no boundary inside the string, so every
        // offset the preedit needs sits at one end of it and a cluster
        // index would only recompute what size() already answers.
        stagedText_.clear();
        fcitx::Text plain;
        if (!markedText_.empty()) {
            fcitx::TextFormatFlags flags{fcitx::TextFormatFlag::Underline};
            flags |= fcitx::TextFormatFlag::DontCommit;
            plain.append(markedText_, flags);
            plain.setCursor(static_cast<int>(markedText_.size()));
        }
        publishPreedit(plain);
        return;
    }
    GraphemeIndex index(intl_, markedText_);
    int total = index.count();
    int stagedCount = 0;
    if (action.staged) {
        stagedCount = *action.staged < 0
                          ? total
                          : std::min(std::max(*action.staged, 0), total);
    }
    stagedText_ = index.prefix(stagedCount);

    fcitx::Text preedit;
    if (!markedText_.empty()) {
        // Split the preedit into uniform-flag runs at the staged boundary
        // and any emphasis range. The composing (post-staged) region is
        // flagged DontCommit, so fcitx5's focus-out auto-commit
        // (clientPreedit().toStringForCommit()) takes only the staged
        // prefix and drops the composing code — the macOS deactivate
        // behavior of committing staged text and discarding the rest,
        // without us committing it a second time.
        int emphasisStart =
            action.emphasis
                ? std::min(std::max(action.emphasis->first, 0), total)
                : -1;
        int emphasisEnd = action.emphasis
                              ? std::min(std::max(action.emphasis->second, 0),
                                         total)
                              : -1;
        std::set<int> cutSet{0, total, stagedCount};
        if (action.emphasis) {
            cutSet.insert(emphasisStart);
            cutSet.insert(emphasisEnd);
        }
        std::vector<int> cuts(cutSet.begin(), cutSet.end());
        for (size_t i = 0; i + 1 < cuts.size(); i++) {
            int from = cuts[i];
            int to = cuts[i + 1];
            fcitx::TextFormatFlags flags{fcitx::TextFormatFlag::Underline};
            if (from >= stagedCount) {
                flags |= fcitx::TextFormatFlag::DontCommit;
            }
            if (action.emphasis && from >= emphasisStart &&
                from < emphasisEnd) {
                flags |= fcitx::TextFormatFlag::HighLight;
            }
            size_t byteFrom = index.byteOffset(from);
            size_t byteTo = index.byteOffset(to);
            preedit.append(markedText_.substr(byteFrom, byteTo - byteFrom),
                           flags);
        }
        int cursorCharacters =
            action.cursor ? std::min(std::max(*action.cursor, 0), total)
                          : total;
        preedit.setCursor(static_cast<int>(index.byteOffset(cursorCharacters)));
    }
    publishPreedit(preedit);
}

void EngineSession::publishPreedit(const fcitx::Text &preedit) {
    auto &inputPanel = inputContext_->inputPanel();
    preeditOnClient_ = inputContext_->capabilityFlags().test(
        fcitx::CapabilityFlag::Preedit);
    if (preeditOnClient_) {
        // A panel preedit left from before the capability came back would
        // stay drawn beside the client's.
        if (!inputPanel.preedit().empty()) {
            inputPanel.setPreedit(fcitx::Text());
            inputContext_->updateUserInterface(
                fcitx::UserInterfaceComponent::InputPanel);
        }
        inputPanel.setClientPreedit(preedit);
        inputContext_->updatePreedit();
    } else {
        // A client preedit left from before the capability went away would
        // be what focus-out commits.
        inputPanel.setClientPreedit(fcitx::Text());
        inputPanel.setPreedit(preedit);
        inputContext_->updateUserInterface(
            fcitx::UserInterfaceComponent::InputPanel);
    }
}

void EngineSession::applyUpdateCandidates(EngineAction action) {
    candidates_ = std::move(action.candidates);

    if (candidates_.empty()) {
        hideCandidates();
        return;
    }

    windowConfig_ = baselineWindowConfig();
    applyCandidateWindowOverrides(windowConfig_, action.options);

    int total = static_cast<int>(candidates_.size());
    int initialHighlight = action.initialHighlight;
    int initialCursor =
        initialHighlight < 0 ? -1 : std::min(initialHighlight, total - 1);
    renderCandidates(initialCursor);
    // The initial selection counts as a selection change (macOS parity:
    // the window notifies when moving from no-selection to the initial
    // highlight), so engines can render replace previews on open.
    if (initialCursor >= 0) {
        fireSelectionChanged();
    }
}

void EngineSession::applyUpdateMessage(EngineAction action) {
    if (action.text.empty()) {
        // Retiring a message that is not up must leave candidates alone.
        if (panel_ == PanelContent::Message) {
            hideCandidates();
        }
        return;
    }
    renderAuxOnly(PanelContent::Message, std::move(action.text));
    startMessageCountdown(action.duration);
}

void EngineSession::showNotice(std::string text, int durationMilliseconds) {
    if (!engineIdle()) {
        return;
    }
    if (panel_ == PanelContent::Notice) {
        retireMessage();
    }
    renderAuxOnly(PanelContent::Notice, std::move(text));
    startMessageCountdown(durationMilliseconds);
}

void EngineSession::startMessageCountdown(int durationMilliseconds) {
    if (durationMilliseconds > 0) {
        messageTimer_ = scheduleOneShot(
            eventLoop_, static_cast<uint64_t>(durationMilliseconds) * 1000,
            [this] { retireMessage(); });
    }
}

// The panel is shared: a picker another module drew over the message
// (clipboard, quick phrase) is not ours to clear, so only the state goes.
void EngineSession::retireMessage() {
    const auto &inputPanel = inputContext_->inputPanel();
    if (inputPanel.candidateList() ||
        inputPanel.auxUp().toString() != auxText_) {
        setPanelContent(PanelContent::None);
        return;
    }
    hideCandidates();
}

// Candidate word pushed into the fcitx input panel; select() (mouse click)
// commits by absolute index.
class CandidateWord : public fcitx::CandidateWord {
public:
    CandidateWord(int index, const Candidate &candidate,
                  std::function<void(int)> onSelect)
        : fcitx::CandidateWord(fcitx::Text(candidate.text)), index_(index),
          onSelect_(std::move(onSelect)) {
        if (!candidate.annotation.empty()) {
            setComment(fcitx::Text(candidate.annotation));
        }
    }

    void select(fcitx::InputContext *inputContext) const override {
        FCITX_UNUSED(inputContext);
        onSelect_(index_);
    }

private:
    int index_;
    std::function<void(int)> onSelect_;
};

// CommonCandidateList that funnels native paging (a click on the panel's
// prev/next arrows, or a client PrevPage/NextPage) back through navigate(), so
// mouse and keyboard paging share one path: both move the highlight onto the
// new page and fire candidateSelectionChanged.
class CandidateList : public fcitx::CommonCandidateList {
public:
    explicit CandidateList(
        std::function<void(const std::string &)> onPage)
        : onPage_(std::move(onPage)) {}

    void prev() override { onPage_("pageBackward"); }
    void next() override { onPage_("pageForward"); }

private:
    std::function<void(const std::string &)> onPage_;
};

fcitx::CommonCandidateList *EngineSession::candidateList() const {
    if (!candidatesVisible()) {
        return nullptr;
    }
    return dynamic_cast<fcitx::CommonCandidateList *>(
        inputContext_->inputPanel().candidateList().get());
}

CandidateWindowConfig EngineSession::baselineWindowConfig() const {
    CandidateWindowConfig config = engine_->windowConfiguration();
    if (!associating_) {
        return config;
    }
    return withAssociatedSelectionKeys(
        std::move(config), associatedSelectionKeys_,
        engine_->associatedModeIndexLabels(),
        engine_->associatedSelectionKeyConflicts());
}

int EngineSession::selectedIndex() const {
    auto *list = candidateList();
    return list ? list->globalCursorIndex() : -1;
}

void EngineSession::renderCandidates(int initialCursor) {
    setPanelContent(PanelContent::Candidates);

    // Full-list native pagination: append every candidate and let the list
    // page itself so hasPrev()/hasNext() drive the panel's page indicators and
    // mouse paging. The list owns cursor/page; initialCursor is an absolute
    // index, or -1 for a suspended (no-selection) highlight.
    auto list = std::make_unique<CandidateList>(
        [this](const std::string &direction) { navigate(direction, false); });
    int total = static_cast<int>(candidates_.size());
    int pageSize = std::max(1, windowConfig_.pageSize);
    list->setPageSize(pageSize);
    list->setLayoutHint(windowConfig_.vertical
                            ? fcitx::CandidateLayoutHint::Vertical
                            : fcitx::CandidateLayoutHint::Horizontal);

    // Blank labels are selection-disabled placeholders; the panels prepend
    // label text to the candidate, so render them as no label at all to keep
    // rows aligned. One page's worth; the list applies them per page.
    std::vector<std::string> labels;
    for (char label : shownIndexLabels(windowConfig_.indexLabels, pageSize)) {
        std::string labelText(1, label);
        if (label == ' ') {
            labels.push_back("");
            continue;
        }
        // A gated digit label must not read as a key that selects on its
        // own, so it shows the modifier it needs.
        if (windowConfig_.indexLabelDigitsRequireShift &&
            isDigitIndexLabel(label)) {
            labels.push_back("⇧" + labelText + " ");
            continue;
        }
        labels.push_back(labelText + " ");
    }
    labels.resize(pageSize, "");
    list->setLabels(labels);

    auto onSelect = [this](int absoluteIndex) {
        confirmCandidateAt(static_cast<size_t>(absoluteIndex));
    };
    for (int i = 0; i < total; i++) {
        list->append(
            std::make_unique<CandidateWord>(i, candidates_[i], onSelect));
    }
    // Cursor first, then page: with currentPage_ freshly 0 from setPageSize,
    // cursorIndex() reads -1 for an off-page cursor so setPage's
    // fixCursorAfterPaging leaves the global index intact.
    if (initialCursor < 0) {
        list->setGlobalCursorIndex(-1);
    } else {
        list->setGlobalCursorIndex(initialCursor);
        list->setPage(initialCursor / pageSize);
    }
    auto &inputPanel = inputContext_->inputPanel();
    inputPanel.setCandidateList(std::move(list));
    // A preedit kept in the panel shares the header's line, so the held text
    // stands alone there.
    inputPanel.setAuxUp(associating_ && preeditOnClient_
                            ? fcitx::Text(translated("Associated words"))
                            : fcitx::Text());
    inputContext_->updateUserInterface(
        fcitx::UserInterfaceComponent::InputPanel);
}

void EngineSession::renderAuxOnly(PanelContent content, std::string text) {
    candidates_.clear();
    setPanelContent(content);
    auxText_ = text;
    auto &inputPanel = inputContext_->inputPanel();
    inputPanel.setCandidateList(nullptr);
    // Text("") carries an empty piece where Text() carries none, and some
    // frontends care about the difference.
    inputPanel.setAuxUp(text.empty() ? fcitx::Text()
                                     : fcitx::Text(std::move(text)));
    inputContext_->updateUserInterface(
        fcitx::UserInterfaceComponent::InputPanel);
}

void EngineSession::hideCandidates() {
    renderAuxOnly(PanelContent::None, {});
}

// A message or notice, its text and its countdown only exist while the
// panel holds it; a new one starts a countdown of its own.
void EngineSession::setPanelContent(PanelContent content) {
    panel_ = content;
    messageTimer_.reset();
    auxText_.clear();
}

void EngineSession::navigate(const std::string &direction, bool wrapping) {
    auto *list = candidateList();
    if (!list || candidates_.empty()) {
        return;
    }
    int total = static_cast<int>(candidates_.size());
    int pageSize = std::max(1, list->pageSize());
    int cursor = list->globalCursorIndex();
    bool wasSuspended = cursor < 0;
    int pageStart = list->currentPage() * pageSize;
    if (wasSuspended) {
        // First navigation from a suspended highlight: arrow / item keys only
        // reveal the current page's first candidate without moving it, but
        // page keys and Home/End navigate right away, treating the suspended
        // state as index 0 of the page (macOS parity).
        cursor = pageStart;
        bool revealOnly = direction == "up" || direction == "down" ||
                          direction == "left" || direction == "right" ||
                          direction == "itemForward" ||
                          direction == "itemBackward";
        if (revealOnly) {
            list->setGlobalCursorIndex(cursor);
            inputContext_->updateUserInterface(
                fcitx::UserInterfaceComponent::InputPanel);
            fireSelectionChanged();
            return;
        }
    }

    std::string resolved = direction;
    if (windowConfig_.vertical) {
        if (direction == "up") {
            resolved = "itemBackward";
        } else if (direction == "down") {
            resolved = "itemForward";
        } else if (direction == "left") {
            resolved = "pageBackward";
        } else if (direction == "right") {
            resolved = "pageForward";
        }
    } else {
        if (direction == "left") {
            resolved = "itemBackward";
        } else if (direction == "right") {
            resolved = "itemForward";
        } else if (direction == "up") {
            resolved = "pageBackward";
        } else if (direction == "down") {
            resolved = "pageForward";
        }
    }
    if (resolved == "pageUp") {
        resolved = "pageBackward";
    } else if (resolved == "pageDown") {
        resolved = "pageForward";
    }

    int previousCursor = wasSuspended ? -1 : cursor;
    if (resolved == "itemForward") {
        if (cursor + 1 < total) {
            cursor++;
        } else if (wrapping) {
            cursor = 0;
        }
    } else if (resolved == "itemBackward") {
        if (cursor > 0) {
            cursor--;
        } else if (wrapping) {
            cursor = total - 1;
        }
    } else if (resolved == "pageForward") {
        int offset = cursor - pageStart;
        if (pageStart + pageSize < total) {
            pageStart += pageSize;
        } else if (wrapping) {
            pageStart = 0;
        }
        cursor = std::min(pageStart + offset, total - 1);
    } else if (resolved == "pageBackward") {
        int offset = cursor - pageStart;
        if (pageStart - pageSize >= 0) {
            pageStart -= pageSize;
        } else if (wrapping) {
            pageStart = (total - 1) / pageSize * pageSize;
        }
        cursor = std::min(pageStart + offset, total - 1);
    } else if (resolved == "home") {
        cursor = windowConfig_.vertical ? 0 : pageStart;
    } else if (resolved == "end") {
        cursor = windowConfig_.vertical
                     ? total - 1
                     : std::min(pageStart + pageSize, total) - 1;
    } else {
        MACISHTYPE_NOTICE() << engine_->id()
                            << ": unknown navigation direction: " << direction;
        return;
    }
    // Cursor first, then page (see renderCandidates): keeps the absolute cursor
    // intact when it crosses a page boundary.
    list->setGlobalCursorIndex(cursor);
    list->setPage(cursor / pageSize);
    inputContext_->updateUserInterface(
        fcitx::UserInterfaceComponent::InputPanel);
    if (cursor != previousCursor || wasSuspended) {
        fireSelectionChanged();
    }
}

// Confirm / selection flows ---------------------------------------------

void EngineSession::confirmCandidateAt(size_t absoluteIndex) {
    if (absoluteIndex >= candidates_.size()) {
        return;
    }
    confirmCandidate(candidates_[absoluteIndex],
                     static_cast<int>(absoluteIndex));
}

void EngineSession::confirmCandidate(const Candidate &candidate,
                                     int absoluteIndex) {
    // The engine's actions may replace the list `candidate` lives in: they
    // apply once its call returns, and the fallback needs only the text.
    std::string text = candidate.text;
    if (applyResult(engine_->candidateConfirmed(makeContext(), *state_,
                                                candidate, absoluteIndex,
                                                makeWindowState()))) {
        return;
    }
    // Host fallback: commit the staged prefix plus this candidate. A
    // single-character candidate can enter associated mode; the length gate
    // reads the candidate alone (not staged + candidate) and the staged
    // prefix folds into the held text so it is never dropped.
    std::string committed = stagedText_ + text;
    if (!associating_ && isSingleGrapheme(intl_, text)) {
        enterAssociatedMode(committed, std::nullopt);
        return;
    }
    endComposition(committed);
}

void EngineSession::fireSelectionChanged() {
    int index = selectedIndex();
    if (index < 0 || static_cast<size_t>(index) >= candidates_.size()) {
        return;
    }
    // The actions apply once the engine's call returns, so they may change
    // the list freely.
    applyResult(engine_->candidateSelectionChanged(
        makeContext(), *state_, candidates_[index], index, makeWindowState()));
}

void EngineSession::enterAssociatedMode(
    const std::string &heldChar,
    std::optional<std::vector<std::string>> candidates) {
    // Engine-supplied candidates always apply; without them, fall back to
    // the host dictionary only when the setting is on (contract semantics).
    std::vector<std::string> resolved =
        candidates ? std::move(*candidates)
        : engine_->associatedModeEnabled()
            ? engine_->associatedFollowups(heldChar)
            : std::vector<std::string>{};
    // The held text is what keeps the composition, and with it the keyboard,
    // under the follow-ups; with none there is no mode to enter.
    if (heldChar.empty()) {
        if (!resolved.empty()) {
            MACISHTYPE_NOTICE()
                << engine_->id()
                << ": enterAssociatedMode with an empty held text: "
                << resolved.size() << " follow-ups dropped, composition ended";
        }
        endComposition("");
        return;
    }
    if (resolved.empty()) {
        endComposition(heldChar);
        return;
    }
    clearCompositionState();
    associating_ = true;

    applyUpdateMarkedText(
        EngineAction::updateMarkedText(heldChar, std::nullopt, -1));

    std::vector<Candidate> followups;
    for (auto &text : resolved) {
        followups.push_back(Candidate{std::move(text), {}, {}});
    }
    applyUpdateCandidates(
        EngineAction::updateCandidates(std::move(followups), -1));
}

void EngineSession::endComposition(const std::string &insertion) {
    if (!insertion.empty()) {
        inputContext_->commitString(insertion);
    }
    applyUpdateMarkedText(EngineAction::updateMarkedText({}));
    hideCandidates();
    clearCompositionState();
}

void EngineSession::clearCompositionState() {
    markedText_.clear();
    stagedText_.clear();
    associating_ = false;
    state_->reset();
}

// Engine call snapshots -----------------------------------------------------

EngineContext EngineSession::makeContext() const {
    // Only the engine's own message is its message, never a host notice.
    static const std::string noMessage;
    return EngineContext{markedText_,
                         stagedText_,
                         panel_ == PanelContent::Message ? auxText_ : noMessage,
                         associating_,
                         *inputContext_};
}

CandidateWindowState EngineSession::makeWindowState() const {
    return CandidateWindowState{
        candidatesVisible(),
        candidatesVisible() ? windowConfig_ : baselineWindowConfig(),
        currentPageRange()};
}

} // namespace MacishType::Fcitx5
