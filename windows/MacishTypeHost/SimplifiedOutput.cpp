#include "SimplifiedOutput.h"

#include <optional>
#include <utility>

#include "../Common/Log.h"
#include "../Common/StringConvert.h"
#include "../Common/TextServiceSettings.h"
#include "InputEngine.h"
#include "SettingsStore.h"

namespace MacishType::Windows {

void SimplifiedOutput::Reload() {
    if (std::optional<std::vector<std::wstring>> engines =
            ReadSimplifiedOutputEngines()) {
        _engines = std::move(*engines);
    }
}

bool SimplifiedOutput::Offered(const InputEngine &engine) const {
    return _converter.available() &&
           outputToSimplifiedRequested(engine.OutputToSimplifiedDeclared(),
                                       engine.IntendedLanguage());
}

bool SimplifiedOutput::On(const InputEngine &engine) const {
    return Offered(engine) && ContainsEngineId(_engines, engine.Id());
}

bool SimplifiedOutput::Set(const InputEngine &engine, bool on) {
    // An engine loaded while the conversion was offered keeps its toggle
    // after the transform fails to open, and may write it on every key.
    if (!Offered(engine)) {
        if (!_refusalLogged) {
            _refusalLogged = true;
            MACISHTYPE_NOTICE() << engine.Id()
                                << ": Simplified Chinese output is "
                                   "unavailable; changes to it are ignored";
        }
        return false;
    }
    // The copy lags the key only for engines that are gone or after a read
    // that failed, so an engine that writes what it reads costs nothing.
    if (ContainsEngineId(_engines, engine.Id()) == on) {
        return true;
    }
    std::wstring id = Widen(engine.Id());
    if (!WriteSimplifiedOutput(id, on)) {
        return false;
    }
    EraseEngineId(_engines, id);
    if (on) {
        _engines.push_back(std::move(id));
    }
    MACISHTYPE_INFO() << engine.Id() << ": Simplified Chinese output "
                      << (on ? "on" : "off");
    return true;
}

std::string SimplifiedOutput::Convert(const InputEngine &engine,
                                      std::string text) {
    if (!On(engine)) {
        return text;
    }
    return _converter.convert(text);
}

} // namespace MacishType::Windows
