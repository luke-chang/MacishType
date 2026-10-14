#!/bin/sh
# Manifest menu and settings validation: every broken menu item, settings
# section, and settings field drops with a notice, and a duplicate key keeps
# its first valid declaration in both. All assertions are load-time log
# lines, so jshost/tests/RunContractTests.py parses this file's checks and
# asserts them against the headless CLI too.
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

log=/tmp/fcitx5-macishtype-menubad.log
ISOLATED_LOG="$log" "$root/test/Isolated.sh" menubadfixture > /dev/null
out="$(cat "$log")"

check() {
    if printf '%s\n' "$2" | grep -qF "$3"; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        printf '%s\n' "$2" | tail -20 >&2
        exit 1
    fi
}

check "the surviving toggle keeps the first declaration's default" "$out" \
    'menubadfx eval keys=["good","nullCondition"] good=false'
check "a JSON-null condition counts as absent, not broken" "$out" \
    'keys=["good","nullCondition"]'
check "a reserved settings. key is dropped" "$out" \
    'dropped (key prefix `settings.` is reserved)'
check "a duplicate key keeps the first declaration" "$out" \
    'dropped (duplicate key: good)'
check "a toggle missing label or default is dropped" "$out" \
    'dropped (toggle requires key, label, and a boolean default)'
check "an unknown item type is dropped" "$out" \
    'dropped (unknown menu item type: widget)'
check "an item without a type is dropped" "$out" \
    'dropped (missing type)'
check "a malformed condition drops its item" "$out" \
    'menu item 7 dropped (invalid condition)'
check "a non-object item is dropped" "$out" \
    'dropped (not an object)'
check "a label map with a non-string value drops the toggle" "$out" \
    'menu item 10 dropped (toggle requires key, label, and a boolean default)'
check "a settings section without a title is dropped" "$out" \
    'settings section 0 dropped (missing title)'
check "a settings section without fields is dropped" "$out" \
    'settings section 1 dropped (fields must be an array)'
check "an unknown settings field type is dropped" "$out" \
    'settings field 2.0 dropped (unknown settings field type: slider)'
check "an empty settings key is dropped" "$out" \
    'settings field 2.1 dropped (key must be a non-empty string)'
check "a toggle field without a default is dropped" "$out" \
    'settings field 2.2 dropped (toggle requires a boolean default)'
check "one broken picker option drops the whole field" "$out" \
    'settings field 2.3 dropped (invalid option 1)'
check "a mistyped optional property drops the field" "$out" \
    'settings field 2.4 dropped (invalid description)'
check "a malformed settings condition drops the field" "$out" \
    'settings field 2.5 dropped (invalid condition)'
check "an unsupported system key is dropped" "$out" \
    'settings field 2.6 dropped (unsupported system key: unknownFeature)'
check "a picker index beyond a 64-bit integer drops the field" "$out" \
    'settings field 2.7 dropped (invalid default)'
check "a broken duplicate drops as broken, so it never claims the key" "$out" \
    'settings field 4.0 dropped (toggle requires a boolean default)'
check "a duplicate settings key keeps the first declaration" "$out" \
    'settings field 4.1 dropped (duplicate key: dupSetting)'
echo "MenuBad checks passed."
