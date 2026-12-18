#!/bin/sh
# Engine messages (updateMessage): one line of text in place of the candidate
# list. The host draws it as an aux-only panel, keeps the candidate window
# invisible so every key still reaches the engine, and clears it when the
# composition ends, its duration runs out, or the engine declines a key other
# than a shortcut that finds a composition. jshost/tests/RunContractTests.py
# does NOT parse this file (its checks need key presses and candidate frames).
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

check() {
    if printf '%s\n' "$2" | grep -qF "$3"; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        printf '%s\n' "$2" | tail -20 >&2
        exit 1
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

last_cand() {
    printf '%s\n' "$1" | grep '"event": "candidates"' | tail -1
}

last_preedit() {
    printf '%s\n' "$1" | grep '"event": "preedit"' | tail -1
}

# The n-th line of a run's logged keys.
seen_line() {
    printf '%s\n' "$1" | sed -n "${2}p"
}

# KeyA (97:38) composes and shows the message; KeyE (101:26) shows one with an
# 800 ms duration; KeyF (102:41) one with a negative duration; KeyB (98:56)
# replaces it with a candidate, or shows one with no marked text; KeyC (99:54)
# retires it; KeyG (103:42) shows one with no marked text; KeyH (104:43)
# shows one while declining its own key; KeyJ (106:44) enters associated mode
# with 字 while declining its own key; KeyD (100:40), Control+D (100:40:4)
# too, is declined and logged; Escape (65307:9) resets the context;
# Control+semicolon (59:47:4) opens fcitx5's clipboard picker; Control_L is
# 65507:37 and Caps Lock 65509:66. Over a composition, a declined KeyD ends
# it, while Control+D goes on as a shortcut and draws nothing, so the last
# candidate frame of a run ending on it is the last panel state the engine
# asked for.
log=/tmp/fcitx5-macishtype-message.log
shown="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" \
    messagefixture 97:38 100:40 100:40 97:38 100:40:4 100:40:4)"
shown_seen="$(grep 'seen KeyD' "$log" || true)"
retired="$("$root/test/Isolated.sh" messagefixture 97:38 99:54)"
kept="$("$root/test/Isolated.sh" messagefixture 97:38 98:56 99:54)"
reset="$("$root/test/Isolated.sh" messagefixture 97:38 65307:9)"
focusout="$("$root/test/Isolated.sh" messagefixture 97:38 focusout)"
# The expiry run ends on the cleared frame (the second empty aux line, after
# activation's): a later key would flush a pending panel update on its own.
# The other cases read the state through a trailing KeyD, which the engine
# sees whether or not the panel was redrawn; one run chains them, the fourth
# re-sending KeyE halfway through its countdown. Where nothing may change,
# the sleeps outlast the countdown, timer slack included.
cleared='waitevent:2:"auxUp": ""'
expired="$("$root/test/Isolated.sh" messagefixture 101:26 "$cleared")"
# The clipboard picker draws on the same panel without the engine knowing.
picker="$("$root/test/Isolated.sh" messagefixture 101:26 59:47:4 sleep:1500)"
# Each KeyD then ends the case it read, so the run can end on KeyJ, whose
# associated mode a next key would flush on its own (checked further down).
flushed="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" messagefixture \
    101:26 "$cleared" 100:40 \
    101:26 97:38 sleep:1500 100:40 \
    101:26 98:56 sleep:1500 100:40 \
    101:26 sleep:500 101:26 sleep:500 100:40 \
    102:41 sleep:1500 100:40 106:44)"
timed_seen="$(grep 'seen KeyD' "$log" || true)"
# With no display there is no focus group, so destroying the context sends no
# focus-out: a countdown left running would fire on a freed context and take
# fcitx5 down.
ISOLATED_LOG="$log" "$root/test/Isolated.sh" messagefixture \
    101:26 destroyic sleep:1500 > /dev/null
destroyed="$(cat "$log")"

check "a message shows on the aux line" \
    "$(last_cand "$shown")" '"auxUp": "No match"'
check "a message brings no candidate list" \
    "$(last_cand "$shown")" '"items": []'
check "the host consumes nothing while a message is up" \
    "$shown" '"keyval": 100, "handled": false'
check "candidates replace a message" \
    "$(last_cand "$kept")" '"text": "甲"'
check "the aux line clears when candidates take over" \
    "$(last_cand "$kept")" '"auxUp": ""'
check "an empty message leaves candidates alone" \
    "$(last_cand "$kept")" '"items": [{'
check "an empty message retires it" \
    "$(last_cand "$retired")" '"auxUp": ""'
check "retiring leaves nothing behind" \
    "$(last_cand "$retired")" '"items": []'
check "ending the composition clears the message" \
    "$(last_cand "$reset")" '"auxUp": ""'
check "focus-out clears the message" \
    "$(last_cand "$focusout")" '"auxUp": ""'
check "a message with a duration shows" \
    "$expired" '"auxUp": "Short-lived"'
check "the duration running out retires the message" \
    "$(last_cand "$expired")" '"auxUp": ""'
check "the message field is null once the duration runs out" \
    "$(seen_line "$timed_seen" 1)" 'message=null visible=false'
check "a new message stops the old countdown" \
    "$(seen_line "$timed_seen" 2)" 'message=No match visible=false'
check "the duration running out leaves candidates alone" \
    "$(seen_line "$timed_seen" 3)" 'message=null visible=true'
check "re-sending a message restarts its countdown" \
    "$(seen_line "$timed_seen" 4)" 'message=Short-lived visible=false'
check "a negative duration keeps the message up" \
    "$(seen_line "$timed_seen" 5)" 'message=Stays visible=false'
check_re "the duration running out leaves another module's picker alone" \
    "$(last_cand "$picker")" '"auxUp": "(剪貼簿|Clipboard)'
check "fcitx5 outlives a countdown whose context is gone" \
    "$destroyed" 'Unloading addon macishtype'

# A key the engine declines ends whatever the engine has up, even what it
# raised for that key, then goes on to the client; over a composition, a key
# held with Control goes on and leaves everything up (the shown run above).
# Each run here reads the state through the logged KeyDs and ends on a
# takedown frame. KeyH's message never reaches a frame, since its takedown
# lands in the same panel update; the contract runner pins that KeyH does
# raise it.
idle_list="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" messagefixture \
    104:43 100:40 98:56 100:40 100:40)"
idle_list_seen="$(grep 'seen KeyD' "$log" || true)"
idle_message="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" messagefixture \
    103:42 65507:37 65509:66 100:40 100:40 103:42 100:40:4)"
idle_message_seen="$(grep 'seen KeyD' "$log" || true)"

check "a message raised while declining goes" \
    "$(seen_line "$idle_list_seen" 1)" 'message=null visible=false'
check "and its key still goes on to the client" \
    "$idle_list" '"keyval": 104, "handled": false'
check "the engine sees its idle list before declining" \
    "$(seen_line "$idle_list_seen" 2)" 'message=null visible=true'
check "a declined key takes the idle list down" \
    "$(seen_line "$idle_list_seen" 3)" 'message=null visible=false'
check "and the list leaves the panel" \
    "$(last_cand "$idle_list")" '"items": []'
check "the declined key goes on to the client" \
    "$idle_list" '"keyval": 100, "handled": false'
check "a modifier or lock key alone leaves the idle message up" \
    "$(seen_line "$idle_message_seen" 1)" 'message=Idle visible=false'
check "a declined key takes the idle message down" \
    "$(seen_line "$idle_message_seen" 2)" 'message=null visible=false'
check "so does a declined shortcut, off the panel too" \
    "$(last_cand "$idle_message")" '"auxUp": ""'
check "keys still reach the engine over a composition and its message" \
    "$(seen_line "$shown_seen" 1)" \
    'message=No match visible=false composing=true'
check "a declined one ends both, and the message field reads null" \
    "$(seen_line "$shown_seen" 2)" \
    'message=null visible=false composing=false'
check "a Control key over a composition leaves it up" \
    "$(seen_line "$shown_seen" 4)" \
    'message=No match visible=false composing=true'
check "a composition started while declining is flushed" \
    "$flushed" '{"event": "commit", "text": "字"}'
check "leaving no preedit behind" \
    "$(last_preedit "$flushed")" \
    '"text": ""'
check "nor its follow-ups" "$(last_cand "$flushed")" '"items": []'
check "while its key still goes on to the client" \
    "$flushed" '"keyval": 106, "handled": false'
echo "Message checks passed."
