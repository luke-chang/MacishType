#pragma once

#include <optional>
#include <string>
#include <vector>

#include "../Common/PipeProtocol.h"
#include "InputEngine.h"

namespace MacishType::Windows {

// One focused text field's engine session: owns composition and candidate
// paging state, handles the host-side keys (navigation, Enter, index
// labels), forwards the rest to the engine, and digests the engine's
// actions into display-level render ops for the TIP.
class EngineSession {
public:
    explicit EngineSession(InputEngine *engine);
    ~EngineSession();
    EngineSession(const EngineSession &) = delete;
    EngineSession &operator=(const EngineSession &) = delete;

    struct KeyReply {
        bool handled = false;
        std::vector<RenderOp> render;
    };

    KeyReply HandleKey(const WebKeyEvent &event);
    // Mouse selection in the candidate window; index is page-relative.
    KeyReply ConfirmIndex(int pageIndex);
    // The app is terminating the composition: returns the staged prefix
    // the TIP rewrites to and resets the session.
    std::string FocusOut();

private:
    static constexpr size_t c_PageSize = 9;
    static constexpr char c_IndexLabels[] = "123456789";

    bool Composing() const { return !_markedText.empty(); }
    bool CandidatesVisible() const { return !_candidates.empty(); }

    KeyReply ApplyActions(bool handled, std::vector<EngineAction> actions);
    RenderOp CandidatesRender() const;
    KeyReply ConfirmCandidate(size_t absoluteIndex);
    // nullopt = not a host key; the engine sees it instead.
    std::optional<KeyReply> HandleHostKey(const WebKeyEvent &event);
    void Clear();

    InputEngine *_engine;
    std::string _markedText;
    std::vector<Candidate> _candidates;
    size_t _pageStart = 0;
    size_t _highlight = 0; // absolute index into _candidates
};

} // namespace MacishType::Windows
