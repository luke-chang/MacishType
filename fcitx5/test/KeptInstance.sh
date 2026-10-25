#!/bin/sh
# An engine instance outlives deactivate: what the engine keeps on `this` is
# still there at the context's next activate, after a focus change or a
# switch to a non-engine input method. Switching the context to another
# engine ends its session, so coming back constructs anew. The assertions
# count log lines, so RunContractTests.py does NOT parse this file.
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

log=/tmp/fcitx5-macishtype-kept.log
client_out=/tmp/fcitx5-macishtype-kept-client.log

check() {
    if eval "$2"; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        tail -20 "$client_out" >&2
        grep -F 'kept' "$log" | tail -20 >&2
        exit 1
    fi
}

# a=97:38. The group change comes first, so whatever it does to the current
# input method happens before any key.
ISOLATED_LOG="$log" "$root/test/Isolated.sh" keptfixture \
    "setgroupims:keyboard-us,macishtype-keptfixture,macishtype-fixture" \
    97:38 refocus 97:38 \
    switchim:keyboard-us switchim:macishtype-keptfixture 97:38 \
    switchim:macishtype-fixture switchim:macishtype-keptfixture 97:38 \
    > "$client_out"

commits="$(grep -aF '"event": "commit"' "$client_out" |
    sed 's/.*"text": "//; s/".*//' | paste -sd, -)"
check "state on the instance survives refocus and a keyboard round trip" \
    "[ '$commits' = '1,2,3,1' ]"
check "a kept instance gets the activate hook again" \
    "grep -qF 'kept activate count=2' '$log'"
check "the constructor runs once per context, not once per activate" \
    "[ \$(grep -cF 'kept constructed' '$log') -eq 2 ]"

echo "Kept instance checks passed."
