#!/bin/sh
# The outputToSimplified capability: the host owns a Traditional→Simplified
# commit conversion (ICU's Hant-Hans), per engine and persisted, toggled by
# SimplifiedToggleKey (default Control+Shift+F), by the status-area action,
# or by the engine through manifest.toggle. Declared true it is available
# without a language, absent it follows an intendedLanguage starting with
# zh-Hant, and declared false removes it. What the engine commits and what
# fcitx commits from the preedit on a focus-out convert; the preedit itself
# stays as the engine wrote it.
# jshost/tests/RunContractTests.py does NOT parse this file (its checks need
# key presses and fcitx5's own key handling).
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

log=/tmp/fcitx5-macishtype-toggle.log
confhome="$(mktemp -d)"
conflicthome="$(mktemp -d)"
trap 'rm -rf "$confhome" "$conflicthome"' EXIT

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

# The n-th key-result line, for keys that commit nothing either way.
key_result() {
    printf '%s\n' "$1" | grep '"event": "key-result"' | sed -n "${2}p"
}

commit() {
    printf '"event": "commit", "text": "%s"' "$1"
}

simplified_notice='"auxUp": "(啟用簡體中文轉換|Simplified Chinese conversion on)"'
traditional_notice='"auxUp": "(停用簡體中文轉換|Simplified Chinese conversion off)"'

# Keys: a 97:38 (self-write on, commits 國語), s 115:39 (stages 頭髮),
# b 98:56 (reads, commits 國語), Control+Shift+F 70:41:5. The first refocus
# has fcitx commit the staged text with the toggle on; the toggle key then
# flips it off mid-composition, and the second refocus commits under that.
out="$(ISOLATED_LOG="$log" ISOLATED_CONFIG_HOME="$confhome" \
    "$root/test/Isolated.sh" togglefixture \
    97:38 115:39 refocus 115:39 70:41:5 refocus 98:56 70:41:5)"
logtext="$(cat "$log")"

check "the toggle exists (and reads false) from the first evaluated statement, with no language declared" \
    "$logtext" 'togglefx eval value=false keys=["outputToSimplified"]'
check "a JS write acts immediately" "$logtext" \
    'togglefx self-write value=true'
check "what the engine commits converts" "$out" "$(commit '国语')"
check "the staged text shows as the engine wrote it" "$out" \
    '"event": "preedit", "text": "頭髮"'
check_absent "the preedit is never converted" "$out" \
    '"event": "preedit", "text": "头发"'
check_count "fcitx's focus-out commit of the staged text converts" "$out" \
    "$(commit '头发')" 1
check "the toggle key is consumed" "$(key_result "$out" 4)" \
    '"keyval": 70, "handled": true'
check "the user flip reaches the engine as togglechange" "$logtext" \
    'togglefx togglechange key=outputToSimplified value=false'
check "a flip mid-composition leaves it composing, and its commit follows the flip" \
    "$out" "$(commit '頭髮')"
check_absent_re "and shows no notice over the composition" "$out" \
    "$traditional_notice"
check "the flipped value reads back" "$logtext" 'togglefx read value=false'
check "off, the engine's commit stays as written" "$out" "$(commit '國語')"
check "the toggle key flips it back on" "$logtext" \
    'togglefx togglechange key=outputToSimplified value=true'
check_re "idle, the flip shows a notice" "$out" "$simplified_notice"
check_count "the JS self-write does not echo togglechange" "$logtext" \
    'togglefx togglechange' 2
check_absent "the default hotkeys do not overlap" "$logtext" \
    'is bound to both'

selfwrite_line="$(printf '%s\n' "$logtext" | grep -an "togglefx self-write" | head -1 | cut -d: -f1)"
change_line="$(printf '%s\n' "$logtext" | grep -an "togglefx togglechange" | head -1 | cut -d: -f1)"
if [ -n "$selfwrite_line" ] && [ -n "$change_line" ] &&
    [ "$selfwrite_line" -lt "$change_line" ]; then
    echo "PASS: togglechange follows the self-write (key flip, not echo)"
else
    echo "FAIL: unexpected order (self-write at $selfwrite_line, togglechange at $change_line)" >&2
    exit 1
fi

# Switching input methods by hand commits the staged text during the
# engine's deactivate, which still converts.
out="$("$root/test/Isolated.sh" togglefixture 97:38 115:39 \
    switchim:keyboard-us)"
check "a staged text committed by an input method switch converts" "$out" \
    "$(commit '头发')"

# Same config home, fresh daemon: the state persisted. A rebound toggle key
# (Control+period 46:60:4) takes over, and Control+Shift+F then reaches the
# engine like any other key.
out="$(ISOLATED_LOG="$log" ISOLATED_CONFIG_HOME="$confhome" \
    "$root/test/Isolated.sh" togglefixture \
    98:56 setaddonconfig:macishtype:SimplifiedToggleKey=Control+period \
    70:41:5 46:60:4 98:56)"
logtext="$(cat "$log")"

check "the state survives a restart" "$logtext" 'togglefx eval value=true'
check "and the commit converts" "$out" "$(commit '国语')"
check "Control+Shift+F is an ordinary key once the toggle key moved" \
    "$(key_result "$out" 2)" '"keyval": 70, "handled": false'
check "the rebound key flips it" "$logtext" \
    'togglefx togglechange key=outputToSimplified value=false'
check "and the commit after it stays as written" "$out" "$(commit '國語')"

# Bound to Shift+Space, the key follows the full-width toggle key's rule:
# typed with Shift held through other keys (Shift+A 65:38:1), it is an
# ordinary key; once the hold ends (Shift_R 65506:62:1 released), it flips
# the toggle again.
out="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" togglefixture \
    setaddonconfig:macishtype:SimplifiedToggleKey=Shift+space \
    65:38:1 32:65:1 65506:62:1 32:65:1)"
logtext="$(cat "$log")"

check "a Shift+Space typed after Shift+A goes to the client" \
    "$(key_result "$out" 2)" '"keyval": 32, "handled": false'
check "a Shift+Space after the hold ends is the toggle key again" \
    "$(key_result "$out" 4)" '"keyval": 32, "handled": true'
check_count "so only that one flips it" "$logtext" \
    'togglefx togglechange key=outputToSimplified' 1

# A key bound to two hotkey options is logged, from a save (the run above,
# as Shift+space is also FullwidthToggleKey's default) and from the config
# read at startup: only the first one checked sees it.
conflict='Shift+space is bound to both FullwidthToggleKey and SimplifiedToggleKey'
check "a key bound to two hotkey options is logged on save" "$logtext" \
    "$conflict"
mkdir -p "$conflicthome/fcitx5/conf"
printf '[FullwidthToggleKey]\n0=Shift+space\n\n[SimplifiedToggleKey]\n0=Shift+space\n' \
    > "$conflicthome/fcitx5/conf/macishtype.conf"
ISOLATED_LOG="$log" ISOLATED_CONFIG_HOME="$conflicthome" \
    "$root/test/Isolated.sh" togglefixture > /dev/null
check "and at startup" "$(cat "$log")" "$conflict"

# The hotkeys are checked in the order the settings list them, so a toggle
# keeps a key it shares with Find Input Code. menufixture declares both
# fullwidthInput and reverseLookup; Find Input Code opens its window (a stub
# here, which leaves a file behind) on Control+Alt+L 108:46:12, the default
# key. The addon runs from a copy whose window, in libexec/ beside it, is the
# stub.
opened="$confhome/find-input-code-opened"
addon="$confhome/addon"
mkdir -p "$addon/libexec"
cp "$HOME/.local/lib/fcitx5/libmacishtype.so" "$addon/"
printf '#!/bin/sh\ntouch "%s"\n' "$opened" \
    > "$addon/libexec/macishtype-find-input-code"
chmod +x "$addon/libexec/macishtype-find-input-code"
addon_dirs="$addon:$("$root/test/SystemAddonDir.sh")"
ISOLATED_ADDON_DIRS="$addon_dirs" "$root/test/Isolated.sh" \
    menufixture 108:46:12 "waitfile:$opened" > /dev/null
echo "PASS: Find Input Code opens on its own key"
out="$(ISOLATED_ADDON_DIRS="$addon_dirs" ISOLATED_LOG="$log" \
    "$root/test/Isolated.sh" menufixture \
    setaddonconfig:macishtype:FindInputCodeKey=Shift+space 32:65:1 \
    takelaunch)"
check "the full-width toggle takes a key it shares with Find Input Code" \
    "$(cat "$log")" 'menufixture: full-width on'
# The request is recorded right before every launch.
check "and Find Input Code does not open" \
    "$out" '{"event": "launch-request", "engine": "", "text": ""}'

# The status-area action: its icon pair tracks the state, and a click flips
# it. kimpanel's TriggerProperty activates on a coarse timer, so the flip is
# awaited through the engine's log line.
out="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" togglefixture --kimpanel \
    sleep:300 props \
    trigger:macishtype-simplified 'waitlog:1:togglefx togglechange' \
    sleep:300 props 98:56)"
logtext="$(cat "$log")"
props1="$(printf '%s\n' "$out" | grep -F '"seq": 1' || true)"
props2="$(printf '%s\n' "$out" | grep -F '"seq": 2' || true)"

check "the panel impersonation came up" "$out" '"event": "kimpanel", "ready": true'
check_re "the action is composed, unchecked" "$props1" \
    'macishtype-simplified:(轉換輸出為簡體中文|Convert to Simplified Chinese):macishtype\.checkbox-symbolic:'
check_re "a click checks it" "$props2" \
    'macishtype-simplified:[^:"]*:macishtype\.checkbox-checked-symbolic:'
check "the click reaches the engine as togglechange" "$logtext" \
    'togglefx togglechange key=outputToSimplified value=true'
check "and turns the conversion on" "$out" "$(commit '国语')"
check_absent_re "a click shows no notice" "$out" "$simplified_notice"

# capability false removes the toggle even for a Traditional-Chinese engine,
# and the toggle key goes to the engine. 32:65:1 = Shift+Space, the default
# full-width toggle key, which only a declared fullwidthInput takes.
out="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" toggleofffixture \
    a 32:65:1 70:41:5)"
logtext="$(cat "$log")"

check "capability false removes the manifest.toggle key" "$logtext" \
    'toggleofffx eval value=undefined keys=[]'
check "a write to the unavailable key is ignored" "$logtext" \
    'toggleofffx write-after value=undefined'
check "the ignored write is warned about" "$logtext" \
    'toggle: write to unavailable key ignored'
check "a malformed capability flag is warned about" "$logtext" \
    'capabilities.fullwidthInput must be a boolean'
check "the malformed fullwidthInput leaves the toggle key to the engine" \
    "$out" '"keyval": 32, "handled": false'
check "capability false leaves Control+Shift+F to the engine" \
    "$(key_result "$out" 3)" '"keyval": 70, "handled": false'

# Undeclared, the language gate decides: zh-Hant opens it, and no language
# keeps it closed. In the second run the full-width action is the positive
# control: the properties that lack the Simplified action did arrive.
ISOLATED_LOG="$log" "$root/test/Isolated.sh" togglegatefixture > /dev/null
check "a zh-Hant intendedLanguage makes the toggle available" \
    "$(cat "$log")" 'togglegatefx eval keys=["outputToSimplified"]'

out="$("$root/test/Isolated.sh" fullwidthfixture --kimpanel sleep:300 props)"
check "an engine without a language composes its other actions" "$out" \
    'macishtype-fullwidth:'
check_absent "but no Simplified action" "$out" 'macishtype-simplified:'

echo "Toggle-capability checks passed."
