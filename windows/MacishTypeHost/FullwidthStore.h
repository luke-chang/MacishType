#pragma once

#include "../Common/TextServiceSettings.h"

namespace MacishType::Windows {

class InputEngine;

// The full-width modes the user turned on, kept in the text service key for
// the TIPs to read. The host alone writes them, and keeps a copy to consult
// on every key. An engine that does not declare fullwidthInput has no mode
// to be on or to turn over. Loop thread only.
class FullwidthStore {
public:
    // Takes the stored state again: as the host starts, and whenever the
    // settings tree changes.
    void Reload();
    bool On(const InputEngine &engine) const;
    bool AlphanumericOn() const { return _state.alphanumeric; }
    // Stores `on` as `engine`'s mode and tells the TIPs when that changes
    // it; whether it was stored. A write that fails changes nothing.
    bool Set(const InputEngine &engine, bool on);
    // Turns alphanumeric mode's over the same way.
    bool ToggleAlphanumeric();

private:
    FullwidthState _state;
};

} // namespace MacishType::Windows
