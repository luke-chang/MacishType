#!/bin/sh
# The candidate window configuration event.candidateWindow reports. While a
# list is up it is that list's, per-update overrides included; with none up,
# a message included, it is what a list opened without overrides would use.
# manifest.candidateWindow writes apply from the next list the engine sends,
# the associated-mode one too, without waiting for an activate.
# jshost/tests/RunContractTests.py does NOT parse this file (its checks need
# the session's list state).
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

# windowconfigfixture declares labels "123" and pageSize 3. KeyA (97:38)
# opens a list overriding them with "45" and 2, KeyL (108:46) one without
# overrides; KeyB (98:56) takes the list down, KeyM (109:58) shows a message
# in its place; KeyW (119:25) writes labels "6789" and pageSize 4; KeyC
# (99:54) commits 中 into associated mode (dict: 中 -> 文 國 心), where KeyL
# resends the follow-ups overriding pageSize with 2; digit1 (49:10) picks
# under label 1. KeyZ (122:52) logs the snapshot as cw<n>, with
# candidateIndex("4") showing the helper answers from the same labels.
log=/tmp/fcitx5-macishtype-windowconfig.log
ISOLATED_LOG="$log" "$root/test/Isolated.sh" windowconfigfixture \
    97:38 122:52 98:56 122:52 97:38 109:58 122:52 > /dev/null
baseline="$(cat "$log")"
written_keys="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" \
    windowconfigfixture 108:46 119:25 122:52 49:10 122:52 \
    108:46 122:52 99:54 122:52 108:46 122:52)"
written="$(cat "$log")"

# --- Overrides belong to the list they came with ---
check "a list up reports its per-update overrides" \
    "$baseline" 'cw1 visible=true labels=45 pageSize=2 index=0'
check "a list taken down reports the values without overrides" \
    "$baseline" 'cw2 visible=false labels=123 pageSize=3 index=null'
check "a message in a list's place reports the values without overrides" \
    "$baseline" 'cw3 visible=false labels=123 pageSize=3 index=null'

# --- Writes apply from the next list ---
check "the list on screen keeps its configuration past a write" \
    "$written" 'cw1 visible=true labels=123 pageSize=3 index=null'
check "and the host still selects by that list's labels" \
    "$written_keys" '{"event": "commit", "text": "c0"}'
check "with no list up the snapshot reports the write" \
    "$written" 'cw2 visible=false labels=6789 pageSize=4 index=null'
check "the next list opens with the write" \
    "$written" 'cw3 visible=true labels=6789 pageSize=4 index=null'
# Digit selection keys replace the labels but keep the written page size.
check "the associated-mode list opens with the write too" \
    "$written" 'cw4 visible=true labels=1234567890 pageSize=4 index=3'
check "the engine's own associated-mode list keeps the selection keys" \
    "$written" 'cw5 visible=true labels=1234567890 pageSize=2 index=null'
echo "Window configuration checks passed."
