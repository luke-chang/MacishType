#!/bin/sh
# getModifierState reports the lock states a host can see, not just the held
# modifiers. NumLock and AltGraph are the host-dependent ones, so a key
# carrying Mod2 or Mod5 must surface as true. Keys arrive through the DBus
# frontend here, which covers the translate -> session -> JS path; whether
# Mod2 reaches the addon in a real session is separate (it does not in a
# GNOME Wayland one). The lock, level and group keys themselves, pressed
# alone, never reach the engine, as modifiers do not.
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

log=/tmp/fcitx5-macishtype-modifier.log

check() {
    if printf '%s\n' "$2" | grep -qF "$3"; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        printf '%s\n' "$2" | tail -20 >&2
        exit 1
    fi
}

check_count() {
    count="$(printf '%s\n' "$2" | grep -cF "$3" || true)"
    if [ "$count" = "$4" ]; then
        echo "PASS: $1"
    else
        echo "FAIL: $1 (expected $4, saw $count)" >&2
        printf '%s\n' "$2" | tail -20 >&2
        exit 1
    fi
}

check_absent() {
    if printf '%s\n' "$2" | grep -qF "$3"; then
        echo "FAIL: $1" >&2
        printf '%s\n' "$2" | tail -20 >&2
        exit 1
    else
        echo "PASS: $1"
    fi
}

# a=97:38, A=65:38, b=98:56, c=99:54. The third field is a fcitx KeyStates
# bitmask: 16 = NumLock (Mod2), 17 = NumLock + Shift, 128 = Mod5, 32 = Mod3.
# Mod5 is AltGr in the common maps; fcitx names Mod3 Hyper. Caps_Lock
# 65509:66, Num_Lock 65407:77, ISO_Level3_Shift (AltGr) 65027:108 and
# ISO_Next_Group 65032:50 are the keys fcitx does not count as modifiers, as
# is Fn 268964304:472 (XF86Fn), which has no web code to grep for; z=122:52
# after them shows the run got past them. Keypad = (KP_Equal) is 65469:125.
ISOLATED_LOG="$log" "$root/test/Isolated.sh" modifierfixture \
    "97:38" "97:38:16" "65:38:17" "98:56:128" "99:54:32" \
    "65509:66" "65407:77" "65027:108" "65032:50" "268964304:472" \
    "122:52" "65469:125" > /dev/null
out="$(cat "$log")"

check "a key with no modifiers reports every state off" "$out" \
    'modifierfx KeyA states=[]'
check "NumLock reaches the engine as a live state" "$out" \
    'modifierfx KeyA states=[NumLock]'
check "NumLock composes with a held modifier" "$out" \
    'modifierfx KeyA states=[Shift,NumLock]'
check "AltGr reaches the engine as a live state" "$out" \
    'modifierfx KeyB states=[AltGraph]'
# The contract says Hyper / ScrollLock / Fn are false on every host; this
# pins that down and catches a stray mapping onto Alt or Meta.
check "a Hyper-level modifier surfaces no state" "$out" \
    'modifierfx KeyC states=[]'
check_absent "Caps Lock alone never reaches the engine" "$out" \
    'modifierfx CapsLock'
check_absent "nor does Num Lock" "$out" 'modifierfx NumLock'
check_absent "nor AltGr" "$out" 'modifierfx AltRight'
check_absent "nor a layout group switch" "$out" 'modifierfx ShiftLeft'
check_count "nor Fn: only the seven ordinary keys are logged" "$out" \
    'modifierfx ' 7
check "an ordinary key sits at location 0" "$out" \
    'modifierfx KeyZ states=[] location=0'
check "keypad = sits on the numpad like its code says" "$out" \
    'modifierfx NumpadEqual states=[] location=3'
check "while the key after them does" "$out" 'modifierfx KeyZ'
echo "Modifier state checks passed."
