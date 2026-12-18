#!/bin/sh
# The `fullwidthInput` capability: on fcitx5 the host owns a full-width mode,
# per engine and persisted, toggled by FullwidthToggleKey (default
# Shift+Space), which never reaches the engine, or from the status-area
# action. While it is on, a key the engine declines commits its full-width
# form, after the staged prefix of a composition it ends; text the engine
# commits itself is never converted.
# Shift+Space typed with Shift held through other keys is an ordinary key.
# The engine reads and writes the mode as manifest.toggle.fullwidthInput, and
# a flip from the host side reaches it as togglechange.
# jshost/tests/RunContractTests.py does NOT parse this file (its checks need
# key presses and fcitx5's own key handling).
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

log=/tmp/fcitx5-macishtype-fullwidth.log
confhome="$(mktemp -d)"
trap 'rm -rf "$confhome"' EXIT

check() {
    if printf '%s\n' "$2" | grep -qF "$3"; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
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

check_re() {
    if printf '%s\n' "$2" | grep -qE "$3"; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        printf '%s\n' "$2" | tail -20 >&2
        exit 1
    fi
}

check_absent_re() {
    if printf '%s\n' "$2" | grep -qE "$3"; then
        echo "FAIL: $1" >&2
        printf '%s\n' "$2" | tail -20 >&2
        exit 1
    else
        echo "PASS: $1"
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

# The last candidate frame: the panel as the run left it.
last_cand() {
    printf '%s\n' "$1" | grep '"event": "candidates"' | tail -1
}

# The n-th key-result line, for keys that commit nothing either way.
key_result() {
    printf '%s\n' "$1" | grep '"event": "key-result"' | sed -n "${2}p"
}

commit() {
    printf '"event": "commit", "text": "%s"' "$1"
}

# The first n compositionEnded, Space-reaching-the-engine and full-width
# toggle lines, in log order, as ended/space/on/off tokens.
fullwidth_events() {
    printf '%s\n' "$1" |
        grep -oE 'fullwidthfx compositionEnded|fullwidthfx key=" "|fullwidthfixture: full-width o(n|ff)' |
        sed -e 's/.*compositionEnded/ended/' -e 's/.*key=.*/space/' \
            -e 's/.*full-width //' |
        head -"$2" | tr '\n' '|'
}

# The first n manifest.toggle writes, compositionEnded and togglechange
# lines, in log order, as write:VALUE/ended/change:VALUE tokens.
toggle_events() {
    printf '%s\n' "$1" |
        grep -oE 'fullwidthfx (write|togglechange key=fullwidthInput) value=(true|false)|fullwidthfx compositionEnded' |
        sed -e 's/.*compositionEnded/ended/' -e 's/.*write value=/write:/' \
            -e 's/.*togglechange key=fullwidthInput value=/change:/' |
        head -"$2" | tr '\n' '|'
}

# The first n keys the engine saw, with whether it was composing, and its
# compositionEnded lines, in log order, as KEY:true/KEY:false/ended tokens.
key_events() {
    printf '%s\n' "$1" |
        grep -oE 'fullwidthfx key="[^"]*" composing=(true|false)|fullwidthfx compositionEnded' |
        sed -e 's/.*compositionEnded/ended/' \
            -e 's/.*key="\([^"]*\)" composing=/\1:/' |
        head -"$2" | tr '\n' '|'
}

ideographic_space="$(printf '\343\200\200')"
full_notice='"auxUp": "(全形英數符號|Full-width characters)"'
half_notice='"auxUp": "(半形英數符號|Half-width characters)"'

# Keys: a 97:38, Shift+A 65:38:1, Space 32:65, Shift+Space 32:65:1 (with
# 1<<31, the same press as a key repeat), keypad 1 with NumLock 65457:87:16,
# Control+a 97:38:4, z 122:52, 1 49:10.
out="$(ISOLATED_LOG="$log" ISOLATED_CONFIG_HOME="$confhome" \
    "$root/test/Isolated.sh" fullwidthfixture \
    97:38 32:65:1 97:38 65:38:1 32:65 65457:87:16 97:38:4 \
    32:65:2147483649 97:38 \
    122:52 49:10 97:38)"
logtext="$(cat "$log")"

check "the toggle key's default is Shift+Space and starts off half-width" \
    "$(key_result "$out" 1)" '"keyval": 97, "handled": false'
check "the toggle key is consumed" \
    "$(key_result "$out" 2)" '"keyval": 32, "handled": true'
check_re "toggling on shows a notice on the message line" "$out" \
    "$full_notice"
check "a declined idle letter commits its full-width form" "$out" \
    "$(commit 'ａ')"
check "Shift carries through to the full-width form" "$out" \
    "$(commit 'Ａ')"
check "Space commits the ideographic space" "$out" \
    "$(commit "$ideographic_space")"
check "a keypad digit converts too" "$out" "$(commit '１')"
check "a Control shortcut is left alone" \
    "$(key_result "$out" 7)" '"keyval": 97, "handled": false'
check "a repeating toggle key is consumed" \
    "$(key_result "$out" 8)" '"keyval": 32, "handled": true'
check_count "a repeating toggle key does not toggle" "$logtext" \
    'fullwidthfixture: full-width' 1
check_absent_re "nor does it show the half-width notice" "$out" \
    "$half_notice"
check "the engine declines the 1 while composing" \
    "$logtext" 'fullwidthfx key="1" composing=true'
check_count "which commits its full-width form, like the keypad digit" \
    "$out" "$(commit '１')" 2
check_count "full-width stays on across the composition" "$out" \
    "$(commit 'ａ')" 3

# Half-width, a key the engine declines over a composition ends it as an
# in-app commit does before it goes on to the client: the staged prefix
# commits, the composing rest is dropped, and compositionEnded fires. Held
# with Control, it goes on as a shortcut and leaves the composition up, for
# the plain key after it to end. Keys: x 120:53 composes "xy" with "x"
# staged, Control+1 49:10:4, 1 49:10, then 1 again with nothing composing.
out="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" fullwidthfixture \
    120:53 49:10:4 49:10 49:10)"
logtext="$(cat "$log")"

check_count "a declined key over a composition commits its staged prefix" \
    "$out" "$(commit 'x')" 1
check_absent_re "and drops its composing rest" "$out" \
    '"event": "commit", "text": "x?y"'
check_count "every 1, Control or not, goes on to the client" "$out" \
    '"keyval": 49, "handled": false' 3
check "only the plain key ends the composition and fires compositionEnded" \
    "$(key_events "$logtext" 5)" 'x:false|1:true|1:true|ended|1:false|'

# The toggle key is the host's whatever the engine has up, and each time it
# ends that as a focus loss does before toggling: a composition (x 120:53
# composes "xy" with "x" staged), associated mode (q 113:24 holds "q" over a
# candidate list), and a message (m 109:58).
out="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" fullwidthfixture \
    120:53 32:65:1 97:38 113:24 32:65:1 109:58 32:65:1)"
logtext="$(cat "$log")"

check_absent "the toggle key never reaches the engine" "$logtext" \
    'fullwidthfx key=" "'
check "a composition's staged prefix commits" "$out" "$(commit 'x')"
check_absent_re "and its composing rest is dropped" "$out" \
    '"event": "commit", "text": "x?y"'
check "associated mode's held text commits" "$out" "$(commit 'q')"
check "compositionEnded fires before each toggle" \
    "$(fullwidth_events "$logtext" 6)" 'ended|on|ended|off|ended|on|'
check "and before each togglechange, which reads the new value" \
    "$(toggle_events "$logtext" 6)" \
    'ended|change:true|ended|change:false|ended|change:true|'
check_re "the engine idle again, the notice shows" "$out" "$full_notice"
check "and the next letter commits full-width" "$out" "$(commit 'ａ')"
check_re "out of associated mode, the half-width notice shows" "$out" \
    "$half_notice"
check_re "and under the message, the notice takes its place" \
    "$(last_cand "$out")" "$full_notice"

# The engine flips the mode through manifest.toggle (w 119:25): idle, the
# write applies to the key it then declines; composing (z 122:52), it ends
# nothing, so the next key (a 97:38) still composes and the toggle key still
# finds the composition to end. Once l 108:46 has the listener write every
# flip back, the toggle key's notice shows the value the listener left.
out="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" fullwidthfixture \
    119:25 122:52 119:25 97:38 32:65:1 97:38 108:46 32:65:1 97:38)"
logtext="$(cat "$log")"

check "the key exists from the first evaluated statement" "$logtext" \
    'fullwidthfx eval value=false keys=["fullwidthInput"]'
check "an idle write applies to the key the engine then declines" "$out" \
    "$(commit 'ｗ')"
check "a write while composing ends nothing" "$logtext" \
    'fullwidthfx key="a" composing=true'
check "the toggle key ends the composition before togglechange" \
    "$(toggle_events "$logtext" 5)" \
    'write:true|write:false|ended|change:true|change:false|'
check_count "the engine's own writes never echo" "$logtext" \
    'fullwidthfx togglechange' 2
check_re "the second notice shows the value the listener left" \
    "$(printf '%s\n' "$out" | grep -E '"auxUp": "[^"]' | sed -n 2p)" \
    "$full_notice"
check_count "and so does the next letter" "$out" "$(commit 'ａ')" 2

# Shift+Space typed with Shift held through other keys, as in `HELP ME`, is
# an ordinary key: full-width, the engine declines it into the ideographic
# space; half-width, it goes to the client. The hold ends at a Shift release
# (Shift_R 65506:62:1, whose state keeps Shift so only the release counts;
# Shift_L would switch input methods through AltTriggerKeys) or at a key
# without Shift (a 97:38), and Shift+Space toggles again.
out="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" fullwidthfixture \
    32:65:1 65:38:1 32:65:1 65506:62:1 32:65:1 65:38:1 32:65:1 97:38 \
    32:65:1)"
logtext="$(cat "$log")"

check "Shift+Space after Shift+A reaches the engine until the hold ends" \
    "$(fullwidth_events "$logtext" 5)" 'on|space|off|space|on|'
check "full-width, it commits the ideographic space" "$out" \
    "$(commit "$ideographic_space")"
check "half-width, it goes to the client" \
    "$(key_result "$out" 7)" '"keyval": 32, "handled": false'

# The notice retires on its own after a second. The activation frame is the
# first empty aux line; the expiry draws the second. With nothing up after
# it, a full-width letter only commits and draws no third.
out="$("$root/test/Isolated.sh" fullwidthfixture \
    32:65:1 'waitevent:2:"auxUp": ""' 97:38 97:38 97:38)"
check_re "the notice shows" "$out" "$full_notice"
check_absent "the notice retires within the wait" "$out" 'waitevent-timeout'
check "the notice retires on its own" \
    "$(last_cand "$out")" \
    '"auxUp": ""'
check_count "with nothing up, each declined letter commits full-width" \
    "$out" "$(commit 'ａ')" 3
check_count "and none redraws a panel with nothing on it" "$out" \
    '"auxUp": ""' 2

# Typing on ends the notice at once, even a key that changes nothing on the
# panel: toggled on and back off, a half-width Shift+A goes to the client.
# The run ends 50 ms after its last key, well inside the notice's second.
out="$("$root/test/Isolated.sh" fullwidthfixture 32:65:1 32:65:1 65:38:1)"
check_re "toggling back off shows the half-width notice" "$out" \
    "$half_notice"
check "the next key typed ends the notice" \
    "$(last_cand "$out")" \
    '"auxUp": ""'

# Full-width on, a declined shortcut under the message, which has no
# full-width form, ends it on its way to the client; a declined letter ends
# it the same way and commits its full-width form. The next logged key shows
# each takedown (z 122:52).
out="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" fullwidthfixture \
    32:65:1 109:58 97:38:4 109:58 97:38 122:52)"
logtext="$(cat "$log")"
check "a declined shortcut under the message goes to the client" \
    "$(key_result "$out" 3)" '"keyval": 97, "handled": false'
check "and takes the message down" \
    "$(printf '%s\n' "$logtext" | grep 'fullwidthfx key="m"' | sed -n 2p)" \
    'message=null'
check "a declined letter under the message commits full-width" "$out" \
    "$(commit 'ａ')"
check "and takes the message down too" "$logtext" \
    'fullwidthfx key="z" composing=false message=null'

# Same config home, fresh daemon: the state persisted. A rebound toggle key
# takes over, and Shift+Space then reaches the engine like any declined key.
out="$(ISOLATED_LOG="$log" ISOLATED_CONFIG_HOME="$confhome" \
    "$root/test/Isolated.sh" fullwidthfixture \
    97:38 setaddonconfig:macishtype:FullwidthToggleKey=Control+period \
    32:65:1 46:60:4 97:38)"
logtext="$(cat "$log")"

check "the full-width state survives a restart" "$out" "$(commit 'ａ')"
check "Shift+Space is an ordinary key once the toggle key moved" "$logtext" \
    'fullwidthfx key=" " composing=false'
check "so a declined idle Shift+Space commits the ideographic space" "$out" \
    "$(commit "$ideographic_space")"
check_re "the rebound key toggles back to half-width" "$out" "$half_notice"
check "and the letter after it stays half-width" \
    "$(key_result "$out" 4)" '"keyval": 97, "handled": false'

# The status-area action: present for a capable engine, its icon pair tracks
# the state, a click flips it, and so does the engine's write (w 119:25).
# kimpanel's TriggerProperty activates on a coarse timer, so the flip is
# awaited through the engine's log line.
out="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" fullwidthfixture \
    --kimpanel sleep:300 props \
    trigger:macishtype-fullwidth 'waitlog:1:fullwidthfx togglechange' \
    sleep:300 props 97:38 119:25 sleep:300 props)"
logtext="$(cat "$log")"
props1="$(printf '%s\n' "$out" | grep -F '"seq": 1' || true)"
props2="$(printf '%s\n' "$out" | grep -F '"seq": 2' || true)"
props3="$(printf '%s\n' "$out" | grep -F '"seq": 3' || true)"

check "the panel impersonation came up" "$out" '"event": "kimpanel", "ready": true'
check_re "the action is composed, unchecked" "$props1" \
    'macishtype-fullwidth:(使用全形英數符號|Use Full-Width Characters):macishtype\.checkbox-symbolic:'
check_re "a click checks it" "$props2" \
    'macishtype-fullwidth:[^:"]*:macishtype\.checkbox-checked-symbolic:'
check "the click reaches the engine as togglechange" "$logtext" \
    'fullwidthfx togglechange key=fullwidthInput value=true'
check "and turns full-width on" "$out" "$(commit 'ａ')"
check_absent_re "a click shows no notice" "$out" "$full_notice"
check_re "the engine's write unchecks it" "$props3" \
    'macishtype-fullwidth:[^:"]*:macishtype\.checkbox-symbolic:'
check_absent_re "and shows no notice either" "$out" "$half_notice"

# An engine without the capability gets no action, and Shift+Space is its own.
out="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" modifierfixture \
    --kimpanel sleep:300 props 32:65:1)"
logtext="$(cat "$log")"

check_absent "a plain engine has no full-width action" "$out" \
    'macishtype-fullwidth:'
check "a plain engine receives Shift+Space" "$logtext" \
    'modifierfx Space states=[Shift]'

echo "Full-width checks passed."
