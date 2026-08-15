#include "EngineSession.h"

#include "Log.h"

namespace MacishType::Windows {

EngineSession::EngineSession(InputEngine *engine, CandidateWindow *window,
                             RenderSink sink, RenderIdSource nextRenderId)
    : _engine(engine), _window(window), _sink(std::move(sink)),
      _nextRenderId(std::move(nextRenderId)) {
    _window->SetDelegate(this);
    _engine->Activate();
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

RenderOp EngineSession::PublishCandidates(std::vector<Candidate> items,
                                          int initialHighlight,
                                          int anchorAt) {
    uint32_t renderId = _nextRenderId();
    RenderOp op{RenderOp::Kind::Candidates};
    op.renderId = renderId;
    op.anchorAt = anchorAt;
    op.visible = !items.empty();
    _window->UpdateCandidates(std::move(items), initialHighlight,
                              _configuration, renderId);
    return op;
}

void EngineSession::ApplyActions(std::vector<EngineAction> actions) {
    std::vector<RenderOp> ops;
    for (EngineAction &action : actions) {
        switch (action.kind) {
        case EngineAction::Kind::UpdateMarkedText: {
            _markedText = std::move(action.text);
            RenderOp op{RenderOp::Kind::Composition};
            op.text = _markedText;
            ops.push_back(std::move(op));
            break;
        }
        case EngineAction::Kind::UpdateCandidates:
            ops.push_back(PublishCandidates(std::move(action.candidates),
                                            action.initialHighlight,
                                            action.anchorAt));
            break;
        case EngineAction::Kind::Commit: {
            RenderOp op{RenderOp::Kind::Commit};
            op.text = std::move(action.text);
            ops.push_back(std::move(op));
            _markedText.clear();
            if (_window->HasCandidates()) {
                ops.push_back(PublishCandidates({}, 0, 0));
            }
            break;
        }
        case EngineAction::Kind::ResetContext:
            _markedText.clear();
            ops.push_back(RenderOp{RenderOp::Kind::End});
            if (_window->HasCandidates()) {
                ops.push_back(PublishCandidates({}, 0, 0));
            }
            break;
        default:
            MACISHTYPE_WARN() << "session: unsupported action kind "
                              << static_cast<int>(action.kind);
            break;
        }
    }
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
                _window->HandleNavigation(*direction);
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

    EngineContext context{_markedText, Composing()};
    CandidateWindowState windowState{_window->HasCandidates()};
    EngineHandleResult result =
        _engine->HandleKey(context, event, windowState);
    reply.handled = result.handled;
    ApplyActions(std::move(result.actions));
    return reply;
}

void EngineSession::CandidateConfirmed(const Candidate *candidate,
                                       int absoluteIndex) {
    (void)absoluteIndex;
    if (candidate == nullptr) {
        // No active selection: the key is eaten, nothing commits.
        return;
    }
    EngineContext context{_markedText, Composing()};
    EngineHandleResult result =
        _engine->CandidateConfirmed(context, *candidate);
    if (!result.handled) {
        result.actions.clear();
        result.actions.push_back(EngineAction::Commit(candidate->text));
    }
    ApplyActions(std::move(result.actions));
}

void EngineSession::CandidateSelectionChanged(const Candidate &candidate,
                                              int absoluteIndex) {
    EngineContext context{_markedText, Composing()};
    EngineHandleResult result =
        _engine->CandidateSelectionChanged(context, candidate, absoluteIndex);
    if (result.handled) {
        ApplyActions(std::move(result.actions));
    }
}

std::string EngineSession::FocusOut() {
    // The native example stages nothing, so the whole composition drops;
    // engines with real staged text thread it through here.
    _markedText.clear();
    _window->Hide();
    return {};
}

} // namespace MacishType::Windows
