#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace MacishType::Windows {

// Puts Caps Lock back after a tap of it. The system has toggled it by the
// time the press reaches the TIP, and only a key sent through the input
// stream moves it back everywhere, the keyboard light included; keys
// already queued behind the release go by the thread's own key state, which
// the caller sets at once. The keys sent come back through the key sink,
// and this tells them from the user's: by their lack of a scan code where
// the host passes scan codes on, and as the next press and release of that
// key where it does not (WPF). Times are milliseconds on a steady clock.
class CapsLockRestore {
public:
    enum class Key { CapsLock, Shift };

    struct Plan {
        // Sent down and up.
        Key key = Key::CapsLock;
        // Whether Caps Lock ends up on.
        bool on = false;
    };

    // A tap's press: Caps Lock as the press left it, and whether the host
    // showed the press with a scan code.
    void Pressed(bool onAtPress, bool scanCode) {
        _onAtPress = onAtPress;
        _scanCodes = scanCode;
    }

    // What takes Caps Lock from `now` back to where it was before the press,
    // which toggled it, if anything. Under `shiftLock` Shift turns it off and
    // Caps Lock only turns it on; a press on Caps Lock already on comes with
    // no key-down there, so no tap's press finds it on before.
    std::optional<Plan> Undo(bool now, bool shiftLock) const {
        bool before = !_onAtPress;
        if (now == before) {
            return std::nullopt;
        }
        if (!before && shiftLock) {
            return Plan{Key::Shift, false};
        }
        return Plan{Key::CapsLock, before};
    }

    // Whether another plan's keys may go out. Two taps can complete before
    // the first pair comes back; past that the pairs are taken as never
    // coming back, so keys that look like taps cannot keep sending more.
    bool MaySend(uint64_t now) {
        Expire(now);
        return _count < c_MaxPending;
    }

    // The plan's keys went out.
    void Sent(const Plan &plan, uint64_t now) {
        if (_count == c_MaxPending) {
            return;
        }
        _pending[_count++] = plan.key;
        _sentAt = now;
        _back.reset();
    }

    struct Verdict {
        // One of the keys sent: the caller passes it on and does nothing
        // else with it.
        bool ours = false;
        // The sent Caps Lock press toggled the thread's key state, which the
        // caller had already set to where the pair leaves Caps Lock: toggle
        // it back. Relative, so a press of the user's that got in between
        // still counts.
        bool toggleBack = false;
    };

    // A press or release of `key` as one sink phase sees it; a host may
    // show the same event to the test sink and the real one.
    Verdict Hear(Key key, bool down, bool scanCode, uint64_t now) {
        Expire(now);
        bool unmarked = !(_scanCodes && scanCode);
        if (_count > 0 && key == _pending[0] && unmarked) {
            if (down) {
                _pressed = true;
                return {true, false};
            }
            if (_pressed) {
                _back = _pending[0];
                _pending[0] = _pending[1];
                --_count;
                _pressed = false;
                return {true, key == Key::CapsLock};
            }
            // A release ahead of the press: another phase of an earlier
            // release, the user's or the last pair's.
        }
        if (_back && key == *_back && unmarked) {
            if (!down) {
                return {true, false};
            }
            // Someone else's press of the same key.
            _back.reset();
        }
        return {};
    }

private:
    // Longer than any queue a responsive app lets build up; pairs still
    // unseen by then are taken as lost.
    static constexpr uint64_t c_Expiry = 2000;
    static constexpr size_t c_MaxPending = 2;

    void Expire(uint64_t now) {
        if (_count > 0 && now - _sentAt > c_Expiry) {
            _count = 0;
            _pressed = false;
        }
    }

    bool _onAtPress = false;
    bool _scanCodes = false;
    Key _pending[c_MaxPending] = {};
    size_t _count = 0;
    // The first pending pair's press has come back.
    bool _pressed = false;
    uint64_t _sentAt = 0;
    // The key of the last pair back, for another phase of its release.
    std::optional<Key> _back;
};

} // namespace MacishType::Windows
