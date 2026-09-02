#include "EngineSession.h"

#include <algorithm>

#include "../Common/Log.h"
#include "GraphemeIndex.h"

namespace MacishType::Windows {

namespace {
constexpr int c_MaxApplyDepth = 8;
} // namespace

EngineSession::EngineSession(InputEngine *engine, CandidateWindow *window,
                             MacishType::IntlCache *intl, RenderSink sink,
                             RenderIdSource nextRenderId)
    : _engine(engine), _window(window), _intl(intl), _sink(std::move(sink)),
      _nextRenderId(std::move(nextRenderId)) {
    _window->SetDelegate(this);
    _engine->Activate();
}

EngineContext EngineSession::MakeContext() const {
    return {.markedText = _markedText,
            .stagedText = _stagedText,
            .isComposing = Composing()};
}

EngineSession::~EngineSession() {
    _engine->Deactivate();
    _window->SetDelegate(nullptr);
    _window->Hide();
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

void EngineSession::PublishCandidates(std::vector<Candidate> items,
                                      int initialHighlight, int anchorAt) {
    uint32_t renderId = _nextRenderId();
    RenderOp op{RenderOp::Kind::Candidates};
    op.renderId = renderId;
    // The contract anchors at a grapheme index into the marked text (as
    // already updated by this batch); the wire carries UTF-16.
    op.anchorAt =
        anchorAt <= 0
            ? 0
            : GraphemeIndex(*_intl, _markedText).Utf16Offset(anchorAt);
    op.visible = !items.empty();
    // Push before the window call-out: the window may notify the engine
    // synchronously, and the nested batch's ops must land after this op.
    _ops->push_back(std::move(op));
    _window->UpdateCandidates(std::move(items), initialHighlight,
                              _configuration, renderId);
}

void EngineSession::DigestActions(std::vector<EngineAction> actions) {
    for (EngineAction &action : actions) {
        switch (action.kind) {
        case EngineAction::Kind::UpdateMarkedText: {
            _markedText = std::move(action.text);
            RenderOp op{RenderOp::Kind::Composition};
            op.text = _markedText;
            if (!action.staged && !action.cursor && !action.emphasis) {
                _stagedText.clear();
            } else {
                GraphemeIndex index(*_intl, _markedText);
                int total = index.Count();
                int stagedCount = 0;
                if (action.staged) {
                    stagedCount = *action.staged < 0
                                      ? total
                                      : std::clamp(*action.staged, 0, total);
                }
                _stagedText =
                    _markedText.substr(0, index.ByteOffset(stagedCount));
                op.staged = index.Utf16Offset(stagedCount);
                if (action.cursor) {
                    op.cursor = index.Utf16Offset(
                        std::clamp(*action.cursor, 0, total));
                }
                if (action.emphasis) {
                    int start = std::clamp(action.emphasis->first, 0, total);
                    int end = std::clamp(action.emphasis->second, 0, total);
                    if (end > start) {
                        op.emphasisStart = index.Utf16Offset(start);
                        op.emphasisEnd = index.Utf16Offset(end);
                    }
                }
            }
            _ops->push_back(std::move(op));
            break;
        }
        case EngineAction::Kind::UpdateCandidates:
            PublishCandidates(std::move(action.candidates),
                              action.initialHighlight, action.anchorAt);
            break;
        case EngineAction::Kind::Commit: {
            RenderOp op{RenderOp::Kind::Commit};
            op.text = std::move(action.text);
            _ops->push_back(std::move(op));
            _markedText.clear();
            _stagedText.clear();
            if (_window->HasCandidates()) {
                PublishCandidates({}, 0, 0);
            }
            break;
        }
        case EngineAction::Kind::ResetContext:
            _markedText.clear();
            _stagedText.clear();
            _ops->push_back(RenderOp{RenderOp::Kind::End});
            if (_window->HasCandidates()) {
                PublishCandidates({}, 0, 0);
            }
            break;
        case EngineAction::Kind::NavigateCandidates:
            if (auto direction = NavigationDirectionFor(action.direction)) {
                _window->HandleNavigation(*direction, action.wrapping);
            } else {
                MACISHTYPE_NOTICE()
                    << "session: unknown navigation direction "
                    << action.direction;
            }
            break;
        default:
            MACISHTYPE_NOTICE() << "session: unsupported action kind "
                                << static_cast<int>(action.kind);
            break;
        }
    }
}

void EngineSession::ApplyActions(std::vector<EngineAction> actions) {
    ++_applyDepth;
    struct DepthScope {
        EngineSession *session;
        ~DepthScope() { --session->_applyDepth; }
    } depth{this};

    if (_ops != nullptr) {
        DigestActions(std::move(actions));
        return;
    }
    std::vector<RenderOp> ops;
    _ops = &ops;
    struct OpsScope {
        EngineSession *session;
        ~OpsScope() { session->_ops = nullptr; }
    } scope{this};
    DigestActions(std::move(actions));
    _ops = nullptr;
    EmitRender(std::move(ops));
}

EngineSession::KeyReply EngineSession::HandleKey(const WebKeyEvent &event) {
    KeyReply reply;
    _currentReply = &reply;
    struct ReplyScope {
        EngineSession *session;
        ~ReplyScope() { session->_currentReply = nullptr; }
    } scope{this};

    if (_window->HasCandidates()) {
        const CandidateWindowConfiguration &config = _configuration;
        if (config.handleNavigationKeys) {
            if (auto direction = config.NavigationFor(event)) {
                _window->HandleNavigation(*direction, true);
                reply.handled = true;
                return reply;
            }
            if (!HasAnyModifier(event) &&
                (event.code == "Enter" || event.code == "NumpadEnter")) {
                _window->CommitSelectedCandidate();
                reply.handled = true;
                return reply;
            }
            // Tab and Shift+Tab toggle the expanded view, which a window
            // that does not expand ignores; the engine never sees them.
            if (!event.ctrlKey && !event.altKey && !event.metaKey &&
                event.code == "Tab") {
                _window->ToggleExpanded();
                reply.handled = true;
                return reply;
            }
        }
        // Labels match the typed character, which may take Shift to type;
        // Ctrl, Alt, or Meta keeps a key from being a label.
        bool labelModified = event.ctrlKey || event.altKey || event.metaKey;
        if (config.handleIndexLabelKeys && !labelModified) {
            if (auto pageIndex = config.CandidateIndexFor(event.key)) {
                _window->CommitCandidateAt(*pageIndex);
                reply.handled = true;
                return reply;
            }
        }
    }

    EngineContext context = MakeContext();
    CandidateWindowState windowState{_window->HasCandidates(),
                                     _configuration};
    EngineHandleResult result =
        _engine->HandleKey(context, event, windowState);
    reply.handled = result.handled;
    ApplyActions(std::move(result.actions));
    return reply;
}

void EngineSession::CandidateConfirmed(const Candidate *candidate,
                                       int absoluteIndex) {
    if (_applyDepth >= c_MaxApplyDepth) {
        MACISHTYPE_FAULT() << "session: candidate callback recursion capped";
        return;
    }
    EngineContext context = MakeContext();
    CandidateWindowState windowState{_window->HasCandidates(),
                                     _configuration};
    EngineHandleResult result = _engine->CandidateConfirmed(
        context, candidate, absoluteIndex, windowState);
    if (!result.handled) {
        // Host default: commit the candidate's text, or end the
        // composition empty for a suspended highlight's null confirm.
        // TODO: the contract's staged/associated fallback branches land
        // with staged text support.
        result.actions.push_back(EngineAction::Commit(
            candidate != nullptr ? candidate->text : std::string()));
    }
    ApplyActions(std::move(result.actions));
}

void EngineSession::CandidateSelectionChanged(const Candidate &candidate,
                                              int absoluteIndex) {
    if (_applyDepth >= c_MaxApplyDepth) {
        MACISHTYPE_FAULT() << "session: candidate callback recursion capped";
        return;
    }
    EngineContext context = MakeContext();
    CandidateWindowState windowState{_window->HasCandidates(),
                                     _configuration};
    EngineHandleResult result = _engine->CandidateSelectionChanged(
        context, candidate, absoluteIndex, windowState);
    // The actions apply whether or not the engine handled the change;
    // there is no host default to layer on top.
    ApplyActions(std::move(result.actions));
}

std::string EngineSession::FocusOut() {
    // The native example stages nothing, so the whole composition drops;
    // engines with real staged text thread it through here.
    _markedText.clear();
    _stagedText.clear();
    _window->Hide();
    return {};
}

} // namespace MacishType::Windows
