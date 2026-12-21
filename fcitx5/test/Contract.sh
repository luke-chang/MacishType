#!/bin/sh
# Small contract conformance fixes, each exercised at load by contractfixture
# and asserted here. Locale is pinned via LANGUAGE (LC_*/LANG set to C so
# preferredLanguages ignores them) to keep the language checks deterministic
# across machines.
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

log=/tmp/fcitx5-macishtype-contract.log
LANGUAGE="zh_TW:en_US" LANG=C LC_ALL=C LC_MESSAGES=C ISOLATED_LOG="$log" \
    "$root/test/Isolated.sh" contractfixture > /dev/null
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

check_absent() {
    if printf '%s\n' "$2" | grep -qF "$3"; then
        echo "FAIL: $1" >&2
        printf '%s\n' "$2" | tail -20 >&2
        exit 1
    else
        echo "PASS: $1"
    fi
}

check "navigator.languages carries the region->base fallback chain" "$out" \
    'nav-languages ["zh-TW","zh","en-US","en"]'
check "a name map with no match falls back to the lowest-sorted key" "$out" \
    'manifest-name AA'
check "an engine-root-absolute import resolves from the engine folder" "$out" \
    'root-import root-import-ok'
check "localStorage.key(index) reports keys alphabetically" "$out" \
    'key-order apple,mango,zebra'
check "an unpaired surrogate reaches the host as U+FFFD" "$out" \
    'lone-surrogate a�b'
check "a __proto__ settings key is an entry, and inherited members are not own" "$out" \
    'settings-proto keys=["__proto__"] value={"evil":1} evil=undefined toString=true,false constructor=function'
check "the manifest proxies inherit Object.prototype, host values first" "$out" \
    'proxy-shape true,true,true,true menu.toString=boolean string=[object Object]'
check "mutating a manifest proxy directly throws and leaves it intact" "$out" \
    'proxy-sealed TypeError,TypeError,TypeError,TypeError,ok,ok,ok after=[["toString"],["__proto__"],"undefined"]'
check "a write through a transparent wrapper reaches the host" "$out" \
    'proxy-wrapped false'
check "a __proto__ module name is an entry, not the container's prototype" "$out" \
    'modules-proto keys=["__proto__"] inherits=true'
check "per-implementation candidateWindow fields never reach the proxy" "$out" \
    'cw-impl expandable=undefined moveOnExpand=undefined macish=undefined fontSize=20 keys=["fontSize"]'
check "a non-ASCII indexLabels write is rejected, keeping the prior value" "$out" \
    'indexlabels-after-bad 12345'
check "pageSize 11 is accepted" "$out" \
    'pagesize-boundary 11'
check "a pageSize above 11 is rejected, keeping the prior value" "$out" \
    'pagesize-after-bad 11'
check "a fractional or NaN pageSize is rejected, keeping the prior value" "$out" \
    'pagesize-after-fraction 11'
check "fontSize 36 is accepted" "$out" \
    'fontsize-boundary 36'
check "a fontSize outside 8-36 or fractional is rejected, keeping the prior value" "$out" \
    'fontsize-after-bad 36'
check "indexLabelDigitsRequireShift is writable and reads back" "$out" \
    'requireshift-write true'
check "an out-of-vocabulary associatedModeIndexLabels write is rejected" "$out" \
    'assocmode-after-bad shiftNumbers'
check "an omitted Intl locale resolves to the preferred language" "$out" \
    'intl-default zh-TW zh-TW'
check "a requested locale ICU has no data for is skipped" "$out" \
    'intl-lookup de'
check "legacy language codes still reach the data ICU aliases them to" "$out" \
    'intl-legacy he tl'
check "null Intl locales and options, and primitive Segmenter options, throw TypeError" "$out" \
    'intl-null TypeError,TypeError,TypeError,TypeError,TypeError,TypeError'
check "malformed locale lists throw as ECMA-402 requires" "$out" \
    'intl-lists RangeError,TypeError,RangeError,RangeError zh-TW'
check "toLocaleUpperCase and toLocaleLowerCase follow the requested language" "$out" \
    'intl-case İ ı I I RangeError'
check "case mapping a long slice leaves the string it was cut from intact" "$out" \
    'intl-case-slice-intact true'
check "localeCompare and toLocale*String go through Intl" "$out" \
    'intl-builtins -1 -1 1.234.567,5 2026/9/27'
check "Date defaults are added over a frozen options object" "$out" \
    'intl-frozen 1/1/1970'
check "console.error prints an Error's message" "$out" \
    'console-error Error: logged by console'
check "console.error prints an Error's frames" "$out" \
    'at makeLoggedError (engine:///index.js'
check "console.warn with no Error appends the caller's stack" "$out" \
    'at warnWithoutError (engine:///index.js'
check_absent "console.error leaves the caller's stack out after an Error" "$out" \
    'at reportLoggedError'
check "an Error without a string stack still prints its message" "$out" \
    'console-stackless Error: no stack'
check "a plain object with a stack field prints as JSON" "$out" \
    'console-stackfield {"stack":"a\nb","count":1}'
check "an Error nested in an object prints as its message" "$out" \
    'console-nested {"error":"Error: inner"}'
check "an object with no JSON form prints through String" "$out" \
    'console-nojson [object Object]'
check "a value that cannot be printed prints as a placeholder" "$out" \
    'console-unprintable (a value that cannot be printed)'
check "a value that cannot be printed does not make console.* throw" "$out" \
    'console-unprintable threw=false'
check "dynamic import() of an already-loaded module is rejected" "$out" \
    'dynamic-import-loaded rejected dynamic import() is not supported'
check "dynamic import() of a loadable module is rejected" "$out" \
    'dynamic-import-fresh rejected dynamic import() is not supported'
check "fetch() refuses a backslash in a ./ path" "$out" \
    'fetch-refused fetch: backslashes and colons are not allowed: ./.\util.js'
check "fetch() refuses a backslash in an engine:/// path" "$out" \
    'fetch-refused fetch: backslashes and colons are not allowed: engine:///.\util.js'
check "fetch() refuses a colon in a ./ path" "$out" \
    'fetch-refused fetch: backslashes and colons are not allowed: ./C:/util.js'
check "fetch() refuses a colon in an engine:/// path" "$out" \
    'fetch-refused fetch: backslashes and colons are not allowed: engine:///util.js::$DATA'
echo "Contract conformance checks passed."
