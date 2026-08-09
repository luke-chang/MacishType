#include "EngineSession.h"

#include <algorithm>
#include <cstring>

#include "Log.h"

namespace MacishType::Windows {

EngineSession::EngineSession(InputEngine *engine) : _engine(engine) {
    _engine->Activate();
}

EngineSession::~EngineSession() { _engine->Deactivate(); }

void EngineSession::Clear() {
    _markedText.clear();
    _candidates.clear();
    _pageStart = 0;
    _highlight = 0;
}

RenderOp EngineSession::CandidatesRender() const {
    RenderOp op{RenderOp::Kind::Candidates};
    op.visible = CandidatesVisible();
    if (!op.visible) {
        return op;
    }
    size_t pageEnd = std::min(_pageStart + c_PageSize, _candidates.size());
    for (size_t i = _pageStart; i < pageEnd; i++) {
        RenderOp::Item item;
        item.text = _candidates[i].text;
        item.annotation = _candidates[i].annotation;
        item.label = std::string(1, c_IndexLabels[i - _pageStart]);
        op.items.push_back(std::move(item));
    }
    op.highlight = static_cast<int>(_highlight - _pageStart);
    op.hasPrev = _pageStart > 0;
    op.hasNext = pageEnd < _candidates.size();
    return op;
}

EngineSession::KeyReply
EngineSession::ApplyActions(bool handled, std::vector<EngineAction> actions) {
    KeyReply reply;
    reply.handled = handled;
    for (EngineAction &action : actions) {
        switch (action.kind) {
        case EngineAction::Kind::UpdateMarkedText: {
            _markedText = std::move(action.text);
            RenderOp op{RenderOp::Kind::Composition};
            op.text = _markedText;
            reply.render.push_back(std::move(op));
            break;
        }
        case EngineAction::Kind::UpdateCandidates:
            _candidates = std::move(action.candidates);
            _pageStart = 0;
            _highlight = 0;
            reply.render.push_back(CandidatesRender());
            break;
        case EngineAction::Kind::Commit: {
            RenderOp op{RenderOp::Kind::Commit};
            op.text = std::move(action.text);
            reply.render.push_back(std::move(op));
            Clear();
            break;
        }
        case EngineAction::Kind::ResetContext:
            Clear();
            reply.render.push_back(RenderOp{RenderOp::Kind::End});
            break;
        default:
            MACISHTYPE_WARN() << "session: unsupported action kind "
                              << static_cast<int>(action.kind);
            break;
        }
    }
    return reply;
}

EngineSession::KeyReply
EngineSession::ConfirmCandidate(size_t absoluteIndex) {
    if (absoluteIndex >= _candidates.size()) {
        return {true, {}};
    }
    Candidate candidate = _candidates[absoluteIndex];
    EngineContext context{_markedText, Composing()};
    EngineHandleResult result =
        _engine->CandidateConfirmed(context, candidate);
    if (result.handled) {
        return ApplyActions(true, std::move(result.actions));
    }
    return ApplyActions(true, std::vector<EngineAction>{EngineAction::Commit(
                                  std::move(candidate.text))});
}

std::optional<EngineSession::KeyReply>
EngineSession::HandleHostKey(const WebKeyEvent &event) {
    // Modified keys are never host keys.
    if (event.ctrlKey || event.altKey || event.metaKey || event.shiftKey) {
        return std::nullopt;
    }

    auto rerender = [&]() {
        KeyReply reply;
        reply.handled = true;
        reply.render.push_back(CandidatesRender());
        return reply;
    };

    size_t lastIndex = _candidates.size() - 1;
    if (event.code == "ArrowDown") {
        _highlight = std::min(_highlight + 1, lastIndex);
        if (_highlight >= _pageStart + c_PageSize) {
            _pageStart += c_PageSize;
        }
        return rerender();
    }
    if (event.code == "ArrowUp") {
        if (_highlight > 0) {
            _highlight--;
        }
        if (_highlight < _pageStart) {
            _pageStart -= std::min(_pageStart, c_PageSize);
        }
        return rerender();
    }
    if (event.code == "PageDown" || event.code == "ArrowRight") {
        if (_pageStart + c_PageSize <= lastIndex) {
            _pageStart += c_PageSize;
            _highlight = _pageStart;
        }
        return rerender();
    }
    if (event.code == "PageUp" || event.code == "ArrowLeft") {
        _pageStart -= std::min(_pageStart, c_PageSize);
        _highlight = _pageStart;
        return rerender();
    }
    if (event.code == "Home") {
        _pageStart = 0;
        _highlight = 0;
        return rerender();
    }
    if (event.code == "End") {
        _highlight = lastIndex;
        _pageStart = (lastIndex / c_PageSize) * c_PageSize;
        return rerender();
    }
    if (event.code == "Enter" || event.code == "NumpadEnter") {
        return ConfirmCandidate(_highlight);
    }
    if (event.key.size() == 1) {
        const char *found = strchr(c_IndexLabels, event.key[0]);
        if (found != nullptr) {
            size_t pageIndex = static_cast<size_t>(found - c_IndexLabels);
            size_t absolute = _pageStart + pageIndex;
            if (absolute < _candidates.size()) {
                return ConfirmCandidate(absolute);
            }
            // A label past the short last page is eaten, not typed.
            return KeyReply{true, {}};
        }
    }
    return std::nullopt;
}

EngineSession::KeyReply EngineSession::HandleKey(const WebKeyEvent &event) {
    if (Composing() && CandidatesVisible()) {
        if (std::optional<KeyReply> hostReply = HandleHostKey(event)) {
            return std::move(*hostReply);
        }
    }
    EngineContext context{_markedText, Composing()};
    CandidateWindowState window{CandidatesVisible()};
    EngineHandleResult result = _engine->HandleKey(context, event, window);
    return ApplyActions(result.handled, std::move(result.actions));
}

EngineSession::KeyReply EngineSession::ConfirmIndex(int pageIndex) {
    if (pageIndex < 0 ||
        _pageStart + static_cast<size_t>(pageIndex) >= _candidates.size()) {
        return {false, {}};
    }
    return ConfirmCandidate(_pageStart + static_cast<size_t>(pageIndex));
}

std::string EngineSession::FocusOut() {
    // The native example stages nothing, so the whole composition drops;
    // engines with real staged text thread it through here.
    Clear();
    return {};
}

} // namespace MacishType::Windows
