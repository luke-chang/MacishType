#!/bin/sh
# The client-triggered ways composition ends, each following its platform
# convention:
#   focus-out (window switch) — fcitx5 auto-commits the committable client
#     preedit, so the staged prefix survives (committed exactly once, not
#     duplicated) while the composing rest is dropped. A preedit kept in the
#     panel (the client draws none, or Control+Alt+P turned it off) is not
#     the client's, so the session commits the staged prefix itself.
#   input-method switch (by hand) — fcitx5 does not auto-commit, so we commit
#     the staged prefix ourselves; the composing rest is dropped.
#   reset (in-app commit, cursor move, select-all) — fcitx5 abandons the
#     input, so the whole composition is discarded.
#   context destroyed while focused (a client quitting) — outside any focus
#     group, as here with no display, fcitx5 sends no focus-out, so the
#     session goes on the destroy itself, running no engine hook.
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

commit_count() {
    printf '%s\n' "$1" | grep -c '"event": "commit"' || true
}

# KeyA=97:38 stages 甲; KeyB=98:56 leaves 乙 composing. Control+Alt+P
# (112:33:12) is fcitx5's TogglePreedit, which keeps the preedit in the panel.
staged_focusout="$("$root/test/Isolated.sh" stagefixture 97:38 focusout)"
composing_focusout="$("$root/test/Isolated.sh" stagefixture 98:56 focusout)"
panel_staged_focusout="$("$root/test/Isolated.sh" stagefixture 112:33:12 \
    97:38 focusout)"
panel_composing_focusout="$("$root/test/Isolated.sh" stagefixture 112:33:12 \
    98:56 focusout)"
toggled_focusout="$("$root/test/Isolated.sh" stagefixture 97:38 112:33:12 \
    98:56 focusout)"
# A client that takes the preedit back mid-composition, with no reset in
# between (unlike Control+Alt+P), draws the next one itself.
returned_preedit="$("$root/test/Isolated.sh" stagefixture \
    setcapability:nopreedit 98:56 setcapability:preedit 97:38)"
staged_reset="$("$root/test/Isolated.sh" stagefixture 97:38 reset)"
composing_reset="$("$root/test/Isolated.sh" stagefixture 98:56 reset)"
staged_switch="$("$root/test/Isolated.sh" stagefixture 97:38 \
    switchim:keyboard-us)"
composing_switch="$("$root/test/Isolated.sh" stagefixture 98:56 \
    switchim:keyboard-us)"
log=/tmp/fcitx5-macishtype-compositionend.log
ISOLATED_LOG="$log" "$root/test/Isolated.sh" stagefixture 98:56 destroyic \
    > /dev/null
destroyed="$(cat "$log")"

check() {
    if eval "$2"; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        printf '%s\n' "$3" >&2
        exit 1
    fi
}

check "focus-out commits the staged prefix exactly once" \
    '[ "$(commit_count "$staged_focusout")" = 1 ] &&
     printf "%s\n" "$staged_focusout" |
         grep -qF "{\"event\": \"commit\", \"text\": \"甲\"}"' \
    "$staged_focusout"
check "focus-out discards the composing rest" \
    '[ "$(commit_count "$composing_focusout")" = 0 ]' "$composing_focusout"
check "focus-out commits a staged prefix kept in the panel exactly once" \
    '[ "$(commit_count "$panel_staged_focusout")" = 1 ] &&
     printf "%s\n" "$panel_staged_focusout" |
         grep -qF "{\"event\": \"commit\", \"text\": \"甲\"}"' \
    "$panel_staged_focusout"
check "focus-out discards a composing rest kept in the panel" \
    '[ "$(commit_count "$panel_composing_focusout")" = 0 ]' \
    "$panel_composing_focusout"
check "a preedit moved into the panel mid-composition commits nothing stale" \
    '[ "$(commit_count "$toggled_focusout")" = 0 ]' "$toggled_focusout"
check "a preedit moved back to the client leaves none in the panel" \
    'printf "%s\n" "$returned_preedit" |
         grep -qF "{\"event\": \"preedit\", \"text\": \"甲\"" &&
     printf "%s\n" "$returned_preedit" | grep -F "\"event\": \"candidates\"" |
         tail -1 | grep -qF "\"preedit\": \"\""' \
    "$returned_preedit"
check "reset discards staged text (fcitx5 abandon semantics)" \
    '[ "$(commit_count "$staged_reset")" = 0 ]' "$staged_reset"
check "reset discards composing text" \
    '[ "$(commit_count "$composing_reset")" = 0 ]' "$composing_reset"
check "switching input method commits the staged prefix once" \
    '[ "$(commit_count "$staged_switch")" = 1 ] &&
     printf "%s\n" "$staged_switch" |
         grep -qF "{\"event\": \"commit\", \"text\": \"甲\"}"' \
    "$staged_switch"
check "switching input method discards the composing rest" \
    '[ "$(commit_count "$composing_switch")" = 0 ]' "$composing_switch"
check "a destroyed context takes its session along" \
    'printf "%s\n" "$destroyed" |
         grep -qF "input context destroyed with an active session"' \
    "$(printf '%s\n' "$destroyed" | tail -20)"
echo "Composition-end checks passed."
