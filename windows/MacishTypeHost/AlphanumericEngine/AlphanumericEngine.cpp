#include "AlphanumericEngine.h"

namespace MacishType::Windows {

EngineHandleResult
AlphanumericEngine::HandleKey(const EngineContext &,
                              const WebKeyEvent &,
                              const CandidateWindowState &) {
    return EngineHandleResult::NotHandled();
}

} // namespace MacishType::Windows
