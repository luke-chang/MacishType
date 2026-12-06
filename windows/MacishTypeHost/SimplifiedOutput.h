#pragma once

#include <string>
#include <vector>

#include "MacishType/TraditionalToSimplified.h"

namespace MacishType {
class IntlCache;
}

namespace MacishType::Windows {

class InputEngine;

// Simplified Chinese output (the contract's outputToSimplified): which
// engines offer it, which ones the user turned it on for, kept in each
// engine's key, and the conversion of what those engines commit. The host
// alone writes the stored choices, and keeps a copy to consult on every
// commit. Loop thread only.
class SimplifiedOutput {
public:
    // `intl` must outlive this.
    explicit SimplifiedOutput(const MacishType::IntlCache &intl)
        : _converter(intl) {}

    // Takes the stored choices again: as the host starts, and whenever the
    // settings tree changes. Choices that cannot be read keep the copy.
    void Reload();
    // Whether `engine` asks for the conversion and it can be delivered.
    bool Offered(const InputEngine &engine) const;
    bool On(const InputEngine &engine) const;
    // Stores `on` as `engine`'s choice; whether it was stored. A write that
    // fails changes nothing.
    bool Set(const InputEngine &engine, bool on);
    // `text` as `engine` commits it: converted while its choice is on.
    std::string Convert(const InputEngine &engine, std::string text);

private:
    MacishType::TraditionalToSimplified _converter;
    // Engine ids, as the registry holds them.
    std::vector<std::wstring> _engines;
    bool _refusalLogged = false;
};

} // namespace MacishType::Windows
