#pragma once

#include <cstdint>
#include <optional>

namespace MacishType::Windows {

// Recognizes a tap: a key pressed and released with nothing else pressed or
// released in between. It hears the tap key's presses and releases and
// whatever else rules a tap out; times are milliseconds on a steady clock.
class KeyTap {
public:
    // A press of the tap key; `repeat` is the event's own previous-state
    // flag. True for a fresh press, which starts a tap.
    bool Press(bool repeat, uint64_t now) {
        bool held = _state != State::Idle && now - _lastPress < c_RepeatGap;
        _lastPress = now;
        if (repeat || held) {
            return false;
        }
        _state = State::Armed;
        _pressedAt = now;
        return true;
    }

    // Anything that rules the tap out; whether one was under way. What
    // follows is still taken for the same press, until the release.
    bool Interrupt() {
        if (_state != State::Armed) {
            return false;
        }
        _state = State::Spoiled;
        return true;
    }

    // The release of the tap key: how long it was held, when it ends a tap.
    std::optional<uint64_t> Lift(uint64_t now) {
        std::optional<uint64_t> held;
        if (_state == State::Armed) {
            held = now - _pressedAt;
        }
        _state = State::Idle;
        return held;
    }

    // Starts over, for a press whose release may never arrive (focus
    // moved). A key still down is taken as held, so its repeats start no
    // tap where they come unflagged.
    void Reset(bool down, uint64_t now) {
        _state = down ? State::Spoiled : State::Idle;
        _lastPress = now;
    }

    bool Armed() const { return _state == State::Armed; }

    // A press of the tap key has been heard and its release has not.
    bool Down() const { return _state != State::Idle; }

private:
    enum class State { Idle, Armed, Spoiled };

    // A press of a key believed down is a repeat when it comes sooner than
    // this after the previous one, the longest keyboard repeat delay being
    // a second: WPF flags no repeat as one, and a lost release must not
    // leave the next real press taken for a repeat for long.
    static constexpr uint64_t c_RepeatGap = 1100;

    State _state = State::Idle;
    uint64_t _pressedAt = 0;
    uint64_t _lastPress = 0;
};

} // namespace MacishType::Windows
