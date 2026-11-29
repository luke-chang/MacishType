#pragma once

#include <cstdint>

#include "MacishType/EngineHost.h"

#include "../InputEngine.h"

namespace MacishType::Windows {

class JsEngineState : public EngineState {
public:
    JsEngineState(MacishType::JsEngineHost &host, uint64_t instanceId)
        : _host(&host), _instanceId(instanceId) {}
    ~JsEngineState() override { _host->destroyInstance(_instanceId); }
    JsEngineState(const JsEngineState &) = delete;
    JsEngineState &operator=(const JsEngineState &) = delete;

    uint64_t InstanceId() const { return _instanceId; }

private:
    MacishType::JsEngineHost *_host;
    uint64_t _instanceId;
};

} // namespace MacishType::Windows
