#include "EngineSession.h"

#include <algorithm>
#include <chrono>
#include <limits>

#include "MacishType/Fullwidth.h"
#include "MacishType/GraphemeIndex.h"
#include "MacishType/Utf8.h"

#include "../Common/Log.h"
#include "../Common/StringConvert.h"
#include "AlertSound.h"
#include "SimplifiedOutput.h"

namespace MacishType::Windows {

namespace {
constexpr int c_MaxApplyDepth = 8;
} // namespace

EngineSession::EngineSession(InputEngine *engine, CandidateWindow *window,
                             EventLoop *loop, MacishType::IntlCache *intl,
                             AlertSound *alertSound,
                             SimplifiedOutput *simplified, RenderSink sink,
                             RenderIdSource nextRenderId)
    : _engine(engine), _window(window), _loop(loop), _intl(intl),
      _alertSound(alertSound), _simplified(simplified), _sink(std::move(sink)),
      _nextRenderId(std::move(nextRenderId)), _state(engine->CreateState()) {}

EngineContext EngineSession::MakeContext() const {
    return {.markedText = _markedText,
            .stagedText = _stagedText,
            .message = _message.text,
            .isComposing = Composing(),
            .isAssociating = _isAssociating};
}

CandidateWindowState EngineSession::MakeWindowState() const {
    return {_window->HasCandidates(), CurrentConfiguration(), _window->Page()};
}

CandidateWindowConfiguration EngineSession::EffectiveConfiguration() const {
    CandidateWindowConfiguration config = _engine->WindowConfiguration();
    config.fontSize = _engine->CandidateFontSize().value_or(_userFontSize);
    if (_isAssociating) {
        return withAssociatedSelectionKeys(
            std::move(config), _associatedKeys,
            _engine->AssociatedModeIndexLabels(),
            _engine->AssociatedSelectionKeyConflicts());
    }
    return config;
}

CandidateWindowConfiguration EngineSession::CurrentConfiguration() const {
    if (_window->Delegate() == this && _window->HasCandidates()) {
        return _window->Configuration();
    }
    return _window->Presentable(EffectiveConfiguration());
}

EngineSession::~EngineSession() { Deactivate(); }

void EngineSession::Activate(
    const MacishType::AssociatedDictionary::Handle *dictionary,
    AssociatedSelectionKeys associatedKeys, int fontSize) {
    // Activating an active session restarts it, keeping the engine's
    // activations paired with deactivations.
    if (_activated) {
        Deactivate();
    }
    _dictionary = dictionary;
    _associatedKeys = associatedKeys;
    _userFontSize = fontSize;
    _window->Hide();
    _window->SetDelegate(this);
    _engine->Activate(*_state);
    _activated = true;
}

void EngineSession::Deactivate() {
    ClearCompositionState();
    if (_window->Delegate() == this) {
        _window->Hide();
        _window->SetDelegate(nullptr);
    }
    if (_activated) {
        _engine->CompositionEnded(*_state);
        _engine->Deactivate(*_state);
        _activated = false;
    }
}

void EngineSession::EmitRender(std::vector<RenderOp> ops) {
    if (ops.empty()) {
        return;
    }
    if (_currentReply != nullptr) {
        for (RenderOp &op : ops) {
            _currentReply->render.push_back(std::move(op));
        }
    } else {
        _sink(std::move(ops));
    }
}

void EngineSession::SetMarkedText(std::string text) {
    _markedIndex.reset();
    // The TIP applies our UTF-16 offsets to Widen()'s output, so
    // ill-formed input has to become whatever Widen would produce.
    _markedText = isStrictUtf8(text) ? std::move(text) : Narrow(Widen(text));
}

const GraphemeIndex &EngineSession::MarkedIndex() {
    if (!_markedIndex) {
        _markedIndex.emplace(*_intl, _markedText);
    }
    return *_markedIndex;
}

uint32_t EngineSession::PushCandidatesOp(bool visible, int anchorAt) {
    RenderOp op{RenderOp::Kind::Candidates};
    op.renderId = _nextRenderId();
    // The contract anchors at a grapheme index into the marked text (as
    // already updated by this batch); the wire carries UTF-16.
    op.anchorAt = anchorAt <= 0 ? 0 : MarkedIndex().utf16Offset(anchorAt);
    op.visible = visible;
    uint32_t renderId = op.renderId;
    _ops->push_back(std::move(op));
    return renderId;
}

void EngineSession::PublishCandidates(std::vector<Candidate> items,
                                      int initialHighlight, int anchorAt,
                                      const CandidateOptions &options) {
    _message = {};
    CandidateWindowConfiguration config = EffectiveConfiguration();
    config.pageSize = options.pageSize.value_or(config.pageSize);
    config.indexLabels = options.indexLabels.value_or(config.indexLabels);
    config.vertical = options.vertical.value_or(config.vertical);
    config.handleNavigationKeys =
        options.handleNavigationKeys.value_or(config.handleNavigationKeys);
    config.handleIndexLabelKeys =
        options.handleIndexLabelKeys.value_or(config.handleIndexLabelKeys);
    config.indexLabelDigitsRequireShift =
        options.indexLabelDigitsRequireShift.value_or(
            config.indexLabelDigitsRequireShift);
    // Push before the window call-out: the window may notify the engine
    // synchronously, and the nested batch's ops must land after this op.
    uint32_t renderId = PushCandidatesOp(!items.empty(), anchorAt);
    _window->UpdateCandidates(std::move(items), initialHighlight, config,
                              renderId);
}

void EngineSession::PublishMessage(std::string text, int anchorAt,
                                   int duration) {
    if (text.empty()) {
        // Withdrawing only ever takes down a message; a showing candidate
        // list is left alone.
        if (!_message.text.empty()) {
            PublishCandidates({}, 0, 0);
        }
        return;
    }
    // Drops the previous countdown even when the text is the same.
    _message = {std::move(text), {}};
    uint32_t renderId = PushCandidatesOp(true, anchorAt);
    _window->ShowMessage(_message.text, EffectiveConfiguration(), renderId);
    if (duration > 0) {
        // Fires outside any key call, so the ops go out through the sink.
        _message.expiry = _loop->PostDelayed(
            std::chrono::milliseconds(duration),
            [this] { RunInOps([&] { PublishMessage({}, 0, 0); }); });
    }
}

void EngineSession::DigestActions(std::vector<EngineAction> actions) {
    for (EngineAction &action : actions) {
        switch (action.kind) {
        case EngineAction::Kind::UpdateMarkedText: {
            SetMarkedText(std::move(action.text));
            if (_markedText.empty()) {
                // Ends the composition without committing, as on the other
                // hosts. Candidates and messages stay; both may show with
                // no marked text.
                _stagedText.clear();
                _ops->push_back(RenderOp{RenderOp::Kind::End});
                break;
            }
            RenderOp op{RenderOp::Kind::Composition};
            op.text = _markedText;
            if (!action.staged && !action.cursor && !action.emphasis) {
                _stagedText.clear();
            } else {
                const GraphemeIndex &index = MarkedIndex();
                int total = index.count();
                int stagedCount = 0;
                if (action.staged) {
                    stagedCount = *action.staged < 0
                                      ? total
                                      : std::clamp(*action.staged, 0, total);
                }
                _stagedText =
                    _markedText.substr(0, index.byteOffset(stagedCount));
                if (action.cursor) {
                    op.cursor = index.utf16Offset(
                        std::clamp(*action.cursor, 0, total));
                }
                if (action.emphasis) {
                    int start = std::clamp(action.emphasis->first, 0, total);
                    int end = std::clamp(action.emphasis->second, 0, total);
                    if (end > start) {
                        op.emphasisStart = index.utf16Offset(start);
                        op.emphasisEnd = index.utf16Offset(end);
                    }
                }
            }
            _ops->push_back(std::move(op));
            break;
        }
        case EngineAction::Kind::UpdateCandidates:
            PublishCandidates(std::move(action.candidates),
                              action.initialHighlight, action.anchorAt,
                              action.options);
            break;
        case EngineAction::Kind::UpdateMessage:
            PublishMessage(std::move(action.text), action.anchorAt,
                           action.duration);
            break;
        case EngineAction::Kind::Commit: {
            // -1: no candidate-list index backs an engine-driven commit.
            Candidate candidate = action.candidates.empty()
                                      ? Candidate{}
                                      : std::move(action.candidates.front());
            CandidateConfirmed(&candidate, -1);
            break;
        }
        case EngineAction::Kind::ResetContext:
            EndComposition({});
            break;
        case EngineAction::Kind::FlushStaged:
            EndComposition(_stagedText + action.text);
            break;
        case EngineAction::Kind::EnterAssociatedMode:
            EnterAssociated(std::move(action.text),
                            std::move(action.associatedCandidates));
            break;
        case EngineAction::Kind::CommitSelectedCandidate:
            _window->CommitSelectedCandidate();
            break;
        case EngineAction::Kind::CommitCandidateAtIndex:
            _window->CommitCandidateAt(action.index);
            break;
        case EngineAction::Kind::NavigateCandidates:
            Navigate(action.direction, action.wrapping);
            break;
        case EngineAction::Kind::Beep:
            MACISHTYPE_DEBUG() << _engine->Id() << ": beep";
            _alertSound->Play();
            break;
        default:
            MACISHTYPE_NOTICE() << "session: unsupported action kind "
                                << static_cast<int>(action.kind);
            break;
        }
    }
}

void EngineSession::ClearCompositionState() {
    SetMarkedText({});
    _stagedText.clear();
    _message = {};
    _isAssociating = false;
    _state->Reset();
}

void EngineSession::EndComposition(std::string insertion) {
    if (insertion.empty()) {
        _ops->push_back(RenderOp{RenderOp::Kind::End});
    } else {
        RenderOp op{RenderOp::Kind::Commit};
        // In one piece, so a phrase converts as a phrase.
        op.text = _simplified->Convert(*_engine, std::move(insertion));
        _ops->push_back(std::move(op));
    }
    ClearCompositionState();
    if (_window->HasCandidates() || _window->HasMessage()) {
        PublishCandidates({}, 0, 0);
    }
}

void EngineSession::Terminate() {
    if (Idle()) {
        return;
    }
    RunInOps([&] { EndComposition(std::move(_stagedText)); });
}

void EngineSession::EnterAssociated(
    std::string heldText, std::optional<std::vector<Candidate>> candidates) {
    // The held text is what keeps the composition, and with it the keyboard,
    // under the follow-ups; with none there is no mode to enter.
    if (heldText.empty()) {
        if (candidates && !candidates->empty()) {
            MACISHTYPE_NOTICE()
                << _engine->Id()
                << ": enterAssociatedMode with an empty held text: "
                << candidates->size()
                << " follow-ups dropped, composition ended";
        }
        EndComposition({});
        return;
    }
    std::vector<Candidate> resolved;
    if (candidates) {
        resolved = std::move(*candidates);
    } else if (_dictionary != nullptr && *_dictionary) {
        for (std::string &text : _dictionary->followups(*_intl, heldText)) {
            resolved.push_back({std::move(text), {}});
        }
    }
    if (resolved.empty()) {
        // heldText already carries the staged prefix, so commit it
        // outright — FlushStaged would prepend the prefix a second time.
        EndComposition(std::move(heldText));
        return;
    }
    _isAssociating = true;
    EngineAction update = EngineAction::UpdateCandidates(std::move(resolved));
    // Past the held text's end; the publish clamps it there.
    update.anchorAt = std::numeric_limits<int>::max();
    update.initialHighlight = -1;
    std::vector<EngineAction> actions;
    actions.push_back(
        EngineAction::UpdateMarkedText(std::move(heldText), std::nullopt, -1));
    actions.push_back(std::move(update));
    DigestActions(std::move(actions));
}

void EngineSession::Navigate(std::string_view direction, bool wrapping) {
    if (auto known = NavigationDirectionFor(direction)) {
        _window->HandleNavigation(*known, wrapping);
    } else {
        MACISHTYPE_NOTICE() << "session: unknown navigation direction "
                            << direction;
    }
}

void EngineSession::ApplyActions(std::vector<EngineAction> actions) {
    ++_applyDepth;
    struct DepthScope {
        EngineSession *session;
        ~DepthScope() { --session->_applyDepth; }
    } depth{this};

    RunInOps([&] { DigestActions(std::move(actions)); });
}

EngineSession::KeyReply EngineSession::HandleKey(const WebKeyEvent &event,
                                                 Fullwidth fullwidth) {
    KeyReply reply;
    _currentReply = &reply;
    struct ReplyScope {
        EngineSession *session;
        ~ReplyScope() { session->_currentReply = nullptr; }
    } scope{this};

    bool fullwidthOffered = _engine->FullwidthInput() && HasInstance();
    if (fullwidthOffered && fullwidth.toggle) {
        reply.handled = true;
        // A held key repeats; only the press itself acts.
        if (!event.repeat) {
            if (!Idle()) {
                Terminate();
                _engine->CompositionEnded(*_state);
            }
            reply.toggleFullwidth = true;
        }
        return reply;
    }

    if (_window->HasCandidates()) {
        const CandidateWindowConfiguration config = CurrentConfiguration();
        if (config.handleNavigationKeys) {
            if (std::optional<NavigationIntent> intent =
                    NavigationIntentFor(event)) {
                Navigate(intent->direction, intent->wrapping);
                reply.handled = true;
                return reply;
            }
            if (!HasAnyModifier(event) && keyName(event) == "Enter") {
                // Contract exception: with nothing picked in associated
                // mode there is no candidate to commit, so Enter falls
                // through to dismiss instead.
                if (_window->HasSelection() || !_isAssociating) {
                    _window->CommitSelectedCandidate();
                    reply.handled = true;
                    return reply;
                }
            }
            // Tab and Shift+Tab toggle the expanded view, which a window
            // that does not expand ignores; the engine never sees them.
            if (!HasShortcutModifier(event) && keyName(event) == "Tab") {
                _window->ToggleExpanded();
                reply.handled = true;
                return reply;
            }
        }
        if (config.handleIndexLabelKeys) {
            // A label with no candidate behind it goes on to the engine.
            if (auto pageIndex = config.CandidateIndexFor(event);
                pageIndex && _window->CommitCandidateAt(*pageIndex)) {
                reply.handled = true;
                return reply;
            }
        }
    }

    if (_isAssociating) {
        EngineHandleResult result = _engine->HandleAssociatedKey(
            MakeContext(), *_state, event, MakeWindowState());
        ApplyActions(std::move(result.actions));
        if (result.handled) {
            reply.handled = true;
            return reply;
        }
        ApplyActions({EngineAction::FlushStaged()});
        if (isEscapeLikeKey(event)) {
            reply.handled = true;
            return reply;
        }
    }

    EngineContext context = MakeContext();
    CandidateWindowState windowState = MakeWindowState();
    // As the engine saw the key: a composition the engine's own actions
    // start is not one the key found.
    bool foundComposition = Composing();
    EngineHandleResult result =
        _engine->HandleKey(context, *_state, event, windowState);
    reply.handled = result.handled;
    ApplyActions(std::move(result.actions));
    if (reply.handled || (foundComposition && HasShortcutModifier(event))) {
        return reply;
    }
    std::string text;
    if (fullwidthOffered && fullwidth.on()) {
        text = fullwidthTextFor(event).value_or(std::string());
    }
    reply.handled = !text.empty();
    // The flush also takes down a list or message shown with nothing
    // composing.
    if (reply.handled || !Idle()) {
        bool composing = Composing();
        ApplyActions({EngineAction::FlushStaged(std::move(text))});
        if (composing) {
            _engine->CompositionEnded(*_state);
        }
    }
    return reply;
}

void EngineSession::CandidateConfirmed(const Candidate *candidate,
                                       int absoluteIndex) {
    if (_applyDepth >= c_MaxApplyDepth) {
        MACISHTYPE_FAULT() << "session: candidate callback recursion capped";
        return;
    }
    EngineContext context = MakeContext();
    CandidateWindowState windowState = MakeWindowState();
    EngineHandleResult result = _engine->CandidateConfirmed(
        context, *_state, candidate, absoluteIndex, windowState);
    RunInOps([&] {
        ApplyActions(std::move(result.actions));
        if (result.handled) {
            return;
        }
        // Host fallback, reading the state the engine's actions left
        // behind: flush the staged prefix together with this candidate,
        // detouring into associated mode when a lone grapheme committed.
        std::string committed =
            _stagedText +
            (candidate != nullptr ? candidate->text : std::string());
        if (_dictionary != nullptr && *_dictionary && !_isAssociating &&
            candidate != nullptr &&
            isSingleGrapheme(*_intl, candidate->text)) {
            EnterAssociated(std::move(committed), std::nullopt);
        } else {
            EndComposition(std::move(committed));
        }
    });
}

void EngineSession::CandidateSelectionChanged(const Candidate &candidate,
                                              int absoluteIndex) {
    if (_applyDepth >= c_MaxApplyDepth) {
        MACISHTYPE_FAULT() << "session: candidate callback recursion capped";
        return;
    }
    EngineContext context = MakeContext();
    CandidateWindowState windowState = MakeWindowState();
    EngineHandleResult result = _engine->CandidateSelectionChanged(
        context, *_state, candidate, absoluteIndex, windowState);
    // The actions apply whether or not the engine handled the change;
    // there is no host default to layer on top.
    ApplyActions(std::move(result.actions));
}

std::string EngineSession::FocusOut() {
    // The staged prefix survives the termination (the TIP rewrites the
    // composition to it); the composing rest drops.
    std::string staged =
        _simplified->Convert(*_engine, std::move(_stagedText));
    ClearCompositionState();
    if (_window->Delegate() == this) {
        _window->Hide();
    }
    if (_activated) {
        _engine->CompositionEnded(*_state);
    }
    return staged;
}

} // namespace MacishType::Windows
