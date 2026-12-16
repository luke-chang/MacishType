#!/bin/sh
# Find Input Code (the reverseLookup capability): the status-area action and
# its hotkey open the window on the client's selection, and the window looks
# characters up through the addon's DBus surface. Asserts the launch request
# the window takes, the engine list, each character's row (whole clusters,
# unnormalized, odd code values), the non-blocking fetch-backed prepare shared
# by overlapping lookups, the failure latch, and the hold that keeps engines
# and their indexes until the window leaves the bus.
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

check_absent() {
    if printf '%s\n' "$2" | grep -qF "$3"; then
        echo "FAIL: $1" >&2
        printf '%s\n' "$2" | tail -20 >&2
        exit 1
    else
        echo "PASS: $1"
    fi
}

check_equal() {
    if [ "$2" = "$3" ]; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        printf 'expected:\n%s\ngot:\n%s\n' "$3" "$2" >&2
        exit 1
    fi
}

count_of() { grep -cF "$2" "$1" || true; }
line_of() { grep -nF "$2" "$1" | head -1 | cut -d: -f1; }

# Ctrl+Alt+L reaches the engine as keysym 'l' (0x6c = 108) with Ctrl+Alt
# (state 12); fcitx normalizes that to the configured Control+Alt+L.
hotkey=108:46:12
# Wait for the Nth lookup answered with rows, or with an error.
rows() { printf 'waitevent:%s:"rows": ' "$1"; }
errors() { printf 'waitevent:%s:"error": ' "$1"; }

scratch="$(mktemp -d)"
trap 'rm -rf "$scratch"' EXIT

# The isolated fcitx5 has no display, so the addon runs from a copy whose
# window, in libexec/ beside it, is a stub that leaves a file behind; what it
# would open with, it takes over DBus.
mkdir -p "$scratch/addon/libexec"
cp "$HOME/.local/lib/fcitx5/libmacishtype.so" "$scratch/addon/"
printf '#!/bin/sh\ntouch "$STUB_OPENED"\n' \
    > "$scratch/addon/libexec/macishtype-find-input-code"
chmod +x "$scratch/addon/libexec/macishtype-find-input-code"
export ISOLATED_ADDON_DIRS="$scratch/addon:$("$root/test/SystemAddonDir.sh")"

# --- Opening the window ------------------------------------------------------
opened="$scratch/selection"
out="$(STUB_OPENED="$opened" "$root/test/Isolated.sh" reverselookupfixture \
    setsurrounding:甲乙 "$hotkey" "waitfile:$opened" takelaunch takelaunch)"
check "the hotkey is consumed on a capability engine" \
    "$out" '"keyval": 108, "handled": true'
check "the window opens on the engine, seeded with the selection" \
    "$out" '{"event": "launch-request", "engine": "reverselookupfixture", "text": "甲乙"}'
check "and the request is taken once" \
    "$out" '{"event": "launch-request", "engine": "", "text": ""}'

opened="$scratch/plain"
out="$(STUB_OPENED="$opened" "$root/test/Isolated.sh" reverselookupfixture \
    "$hotkey" "waitfile:$opened" takelaunch)"
check "with nothing selected it opens unseeded" \
    "$out" '{"event": "launch-request", "engine": "reverselookupfixture", "text": ""}'

# navfixture declares no reverseLookup capability: the hotkey is not
# intercepted (forwarded, handled=false) and nothing opens, which the absent
# request shows (the request is recorded right before every launch).
out="$("$root/test/Isolated.sh" navfixture \
    setsurrounding:甲 "$hotkey" takelaunch)"
check "the hotkey is inert on an engine without the capability" \
    "$out" '"keyval": 108, "handled": false'
check "and opens nothing" \
    "$out" '{"event": "launch-request", "engine": "", "text": ""}'

# Without its window beside the addon, Find Input Code is not offered: the
# hotkey reaches the engine like any other key.
mkdir -p "$scratch/bare"
cp "$HOME/.local/lib/fcitx5/libmacishtype.so" "$scratch/bare/"
log="$scratch/bare.log"
out="$(ISOLATED_ADDON_DIRS="$scratch/bare:$("$root/test/SystemAddonDir.sh")" \
    ISOLATED_LOG="$log" "$root/test/Isolated.sh" reverselookupfixture \
    setsurrounding:甲 "$hotkey")"
check "without its window the hotkey is not taken" \
    "$out" '"keyval": 108, "handled": false'
check "and the missing window is logged" \
    "$(cat "$log")" 'Find Input Code is not offered, its window is missing'

# --- What the window is told -------------------------------------------------
gear="$(printf '\342\232\231\357\270\216')" # U+2699 U+FE0E
compat="$(printf '\357\250\214')"           # U+FA0C
unified="$(printf '\345\205\200')"          # U+5140, its canonical equivalent
decomposed="$(printf 'e\314\201')"          # U+0065 U+0301
precomposed="$(printf '\303\251')"          # U+00E9
zwsp="$(printf '\342\200\213')"             # U+200B
log="$scratch/content.log"
out="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" reverselookupfixture \
    listengines \
    "lookup:reverselookupfixture:a ${zwsp}甲甲乙丙丁戊" "$(rows 1)" \
    "lookup:reverselookupfixture:a${gear}b" "$(rows 2)" \
    "lookup:reverselookupfixture:${compat}${unified}${decomposed}${precomposed}" \
    "$(rows 3)")"
engines="$(printf '%s\n' "$out" | grep '"event": "lookup-engines"')"
check "the window lists the engines declaring the capability" \
    "$engines" '["reverselookupfixture", "ReverseLookup Fixture", '
check_absent "and not the others" "$engines" '"navfixture"'

# The window lists engines as the input method group does, then the ones the
# group leaves out by folder name. The fixtures' ids, in list order:
order="$("$root/test/Isolated.sh" reverselookupfixture \
    setgroupims:keyboard-us,macishtype-reverselookupfixture,macishtype-cinnormalfixture,macishtype-cinfixture \
    listengines | grep '"event": "lookup-engines"' |
    grep -o '\["[a-z]*fixture"' | tr -d '["' | paste -sd' ' -)"
check_equal "engines in the group come in its order, the rest by folder name" \
    "$order" "reverselookupfixture cinnormalfixture cinfixture menufixture reverselookupfailfixture reverselookuphangfixture"

check "a character's codes arrive with their annotations" \
    "$out" '["甲", [["ab", ""], ["cd", "alt"]]]'
check "a character with no codes gets an empty row" "$out" '["乙", []]'
check "every code arrives, with no cap" "$out" '["cC", ""], ["cD", ""]]]'
check "an ASCII character is looked up too" "$out" '[["a", []], ["甲", '
check_absent "whitespace is skipped" "$out" '[" ", '
check_absent "the zero width space too" "$out" "[\"$zwsp\", "
check "a repeated character gets one row, in first-seen order" \
    "$out" '["甲", [["ab", ""], ["cd", "alt"]]], ["乙", []], ["丙", '
check "number codes and annotations stringify, and empty codes drop" \
    "$out" '["丁", [["5001", ""], ["7", "8"]]]'
check "a character whose codes are all empty gets an empty row" \
    "$out" '["戊", []]'
check "a variation sequence is one row" "$out" "[\"${gear}\", []]"
check_absent "not split at its variation selector" "$out" '["⚙", []]'
check "a compatibility ideograph reaches the engine unnormalized" \
    "$out" "[\"${compat}\", [[\"FA0C\", \"\"]]]"
check "its unified equivalent keeps a row of its own" \
    "$out" "[\"${unified}\", [[\"5140\", \"\"]]]"
check "a decomposed sequence reaches the engine uncomposed" \
    "$out" "[\"${decomposed}\", [[\"0065+0301\", \"\"]]]"
check "a precomposed character reaches the engine undecomposed" \
    "$out" "[\"${precomposed}\", [[\"00E9\", \"\"]]]"

# The fetched index resolves off the main loop: the per-character lookups run
# only once prepare's promise has.
built="$(line_of "$log" 'revfix prepare:built')"
lookup="$(line_of "$log" 'revfix lookup:甲')"
if [ -n "$built" ] && [ -n "$lookup" ] && [ "$built" -lt "$lookup" ]; then
    echo "PASS: per-character lookups run after the fetched index resolves"
else
    echo "FAIL: per-character lookups run after the fetched index resolves" >&2
    grep -nE 'revfix' "$log" >&2
    exit 1
fi
check_equal "later lookups reuse the built index" \
    "$(count_of "$log" 'revfix prepare:built')" 1

# A lookup sent while the caller's previous one still waits for the prepare
# replaces it: the earlier is answered as canceled, and one prepare serves.
log="$scratch/overlap.log"
out="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" reverselookupfixture \
    lookup:reverselookupfixture:甲 lookup:reverselookupfixture:乙 \
    "$(rows 1)" "$(errors 1)")"
check "the replaced lookup is answered as canceled" \
    "$out" '"error": "net.lukechang.inputmethod.MacishType1.Error.Canceled"'
check "the later one gets its rows" "$out" '"rows": [["乙", '
check_absent "the replaced one gets none" "$out" '"rows": [["甲", '
check_equal "one prepare serves the later lookup" \
    "$(count_of "$log" 'revfix prepare:enter')" 1

# Lookups from two callers in flight at once share one prepare, and both are
# answered.
log="$scratch/shared.log"
out="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" reverselookupfixture \
    lookupaside:reverselookupfixture:甲 lookup:reverselookupfixture:乙 \
    "$(rows 2)")"
check "one caller gets its rows" "$out" '"rows": [["甲", '
check "and so does the other" "$out" '"rows": [["乙", '
check_equal "one prepare serves both" \
    "$(count_of "$log" 'revfix prepare:enter')" 1

# A prepare that never settles is abandoned once nobody waits on it, so the
# next window's lookup asks the engine again; the run fails on a timeout
# waiting for that second prepare.
ISOLATED_LOG="$scratch/hang.log" "$root/test/Isolated.sh" \
    reverselookuphangfixture \
    lookupaside:reverselookuphangfixture:甲 'waitlog:1:revhang prepare' \
    closeaside 'waitlog:1:Find Input Code caller left the bus' \
    lookup:reverselookuphangfixture:甲 'waitlog:2:revhang prepare' > /dev/null
echo "PASS: a prepare nobody waits on is abandoned for the next lookup"

# --- Errors ------------------------------------------------------------------
unavailable='"error": "net.lukechang.inputmethod.MacishType1.Error.Unavailable"'
out="$("$root/test/Isolated.sh" reverselookupfixture \
    lookup:navfixture:甲 "$(errors 1)" lookup:nosuchfixture:甲 \
    "$(errors 2)")"
check "an engine without the capability is unavailable" \
    "$out" "{\"event\": \"lookup-error\", \"engine\": \"navfixture\", $unavailable}"
check "so is an unknown one" \
    "$out" "{\"event\": \"lookup-error\", \"engine\": \"nosuchfixture\", $unavailable}"

# A failed prepare answers every lookup as failed without preparing again
# while the engine stays held; a window that comes later prepares again.
log="$scratch/fail.log"
failunloaded='Unloaded the engine Find Input Code loaded: reverselookupfailfixture'
out="$(ISOLATED_LOG="$log" "$root/test/Isolated.sh" navfixture \
    lookupaside:reverselookupfailfixture:甲 "$(errors 1)" closeaside \
    "waitlog:1:$failunloaded" \
    lookup:reverselookupfailfixture:甲 "$(errors 2)" \
    lookup:reverselookupfailfixture:甲 "$(errors 3)")"
check_equal "a failed prepare answers three lookups as failed" \
    "$(printf '%s\n' "$out" | grep -c 'MacishType1.Error.LoadFailed')" 3
check_equal "and runs again only for a later window" \
    "$(count_of "$log" 'revfail prepare')" 2

# --- Holding the index ------------------------------------------------------
# With the grace period cut short, the index stays while the window holds it,
# even with no session on the engine: a lookup after the grace period finds
# it still built.
log="$scratch/held.log"
MACISHTYPE_REVERSE_LOOKUP_RELEASE_MS=200 ISOLATED_LOG="$log" \
    "$root/test/Isolated.sh" reverselookupfixture \
    lookup:reverselookupfixture:甲 "$(rows 1)" switchim:keyboard-us \
    sleep:600 lookup:reverselookupfixture:甲 "$(rows 2)" > /dev/null
check_equal "a held index outlasts the grace period" \
    "$(count_of "$log" 'revfix prepare:cached')" 1

# Coming back to the engine within the grace period keeps the index: a lookup
# after the period finds it still built.
log="$scratch/regrace.log"
MACISHTYPE_REVERSE_LOOKUP_RELEASE_MS=600 ISOLATED_LOG="$log" \
    "$root/test/Isolated.sh" reverselookupfixture \
    lookupaside:reverselookupfixture:甲 "$(rows 1)" closeaside \
    'waitlog:1:Find Input Code caller left the bus' switchim:keyboard-us \
    sleep:300 switchim:macishtype-reverselookupfixture sleep:800 \
    lookup:reverselookupfixture:甲 "$(rows 2)" > /dev/null
check_equal "coming back within the grace period keeps the index" \
    "$(count_of "$log" 'revfix prepare:built')" 1

# A window that quits releases what it held; the run fails on a timeout
# waiting for the release in the log.
log="$scratch/vanished.log"
MACISHTYPE_REVERSE_LOOKUP_RELEASE_MS=200 ISOLATED_LOG="$log" \
    "$root/test/Isolated.sh" reverselookupfixture switchim:keyboard-us \
    lookupaside:reverselookupfixture:甲 "$(rows 1)" closeaside \
    'waitlog:1:revfix end' > /dev/null
echo "PASS: the index is released once the looking-up client leaves the bus"

# An engine loaded only for the lookup is unloaded when the window quits; the
# next window loads it afresh.
log="$scratch/unload.log"
unloaded='Unloaded the engine Find Input Code loaded: reverselookupfixture'
ISOLATED_LOG="$log" "$root/test/Isolated.sh" navfixture \
    lookupaside:reverselookupfixture:甲 "$(rows 1)" closeaside \
    "waitlog:1:$unloaded" lookup:reverselookupfixture:甲 "$(rows 2)" \
    > /dev/null
echo "PASS: an engine loaded for the lookup goes when the window quits"
ended="$(line_of "$log" 'revfix end')"
gone="$(line_of "$log" "$unloaded")"
if [ -n "$ended" ] && [ -n "$gone" ] && [ "$ended" -lt "$gone" ]; then
    echo "PASS: and hears its lookup end first"
else
    echo "FAIL: and hears its lookup end first" >&2
    grep -nE "revfix|Unloaded" "$log" >&2
    exit 1
fi
check_equal "and the next window loads it again" \
    "$(count_of "$log" 'revfix prepare:built')" 2

echo "Reverse-lookup checks passed."
