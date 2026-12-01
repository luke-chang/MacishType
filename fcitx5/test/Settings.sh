#!/bin/sh
# Manifest settings become a per-IM fcitx configuration: the DBus
# description carries the schema (tags as enum values, localized labels),
# gated system fields stay out of both the description and the pushed
# values, values persist as ini, and — matching the contract and the
# macOS host — a change applies only at the next session boundary, never
# mid-composition.
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

# Labels resolve against the daemon's locale; pin it so assertions hold.
# LC_ALL as well: gettext ignores LANGUAGE under the C locale, which is what
# a container or ssh session without LANG gets.
export LANGUAGE="zh_TW:en" LC_ALL=zh_TW.UTF-8

config_home="$(mktemp -d)"
log1=/tmp/fcitx5-macishtype-settings1.log
log2=/tmp/fcitx5-macishtype-settings2.log
log3=/tmp/fcitx5-macishtype-settings3.log
trap 'rm -rf "$config_home"' EXIT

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
        exit 1
    else
        echo "PASS: $1"
    fi
}

# Run 1: schema description, initial push, mid-session safety, persistence.
out1="$(ISOLATED_LOG="$log1" ISOLATED_CONFIG_HOME="$config_home" \
    "$root/test/Isolated.sh" fixture \
    getconfig setconfig:mode=alpha 'setconfig:%23%5Bodd%5D%2Fkey%3D%20=False' \
    sleep:300)"
log1content="$(cat "$log1")"

check "description carries picker tags as enum values" "$out1" '"Enum": {"0": "alpha"'
check "description carries localized enum labels" "$out1" '"EnumI18n": {"0": "甲模式"'
check "a condition names an object-valued option whatever its key order" "$out1" \
    '當「模式」為「甲模式」時，此設定不生效。'
check "an ini-hostile key is described under its encoded option name" "$out1" \
    '["%23%5Bodd%5D%2Fkey%3D%20", "Boolean", "Odd"'
check_absent "gated system field stays out of the description" "$out1" 'enableAssociatedMode'
check "initial push resolves picker token to its value" "$log1content" \
    'settings {"flag":true,"note":"hello","mode":{"kind":"b"},"#[odd]/key= ":true,"pick":"bopo","valueNotTag":"Pinyin","letters":["why","x"]}'
check "a picker's string default matches an option's tag" "$log1content" \
    '"pick":"bopo"'
check "a picker's string default never matches a value" "$log1content" \
    '"valueNotTag":"Pinyin"'
check "a multiSelect default resolves to its options' values" "$log1content" \
    '"letters":["why","x"]'
check_absent "gated system field is not pushed" "$log1content" '"enableAssociatedMode"'
check_absent "a mid-session config change does not disturb the session" \
    "$log1content" 'settings-changed'
check "the changed value persists as ini" \
    "$(cat "$config_home/fcitx5/macishtype/fixture.conf")" 'mode=alpha'
check "an ini-hostile key persists under its encoded option name" \
    "$(cat "$config_home/fcitx5/macishtype/fixture.conf")" \
    '%23%5Bodd%5D%2Fkey%3D%20=False'

# Run 2: the change takes effect at the next activate boundary (refocus).
ISOLATED_LOG="$log2" ISOLATED_CONFIG_HOME="$(mktemp -d)" \
    "$root/test/Isolated.sh" fixture \
    setconfig:mode=alpha refocus 'waitlog:1:settings-changed' > /dev/null
check "the change applies at the next activate, not before" "$(cat "$log2")" \
    'settings-changed {"flag":true,"note":"hello","mode":{"kind":"a","rank":1},"#[odd]/key= ":true,"pick":"bopo","valueNotTag":"Pinyin","letters":["why","x"]}'

# Run 3: a fresh daemon over the persisted config starts from the new value.
ISOLATED_LOG="$log3" ISOLATED_CONFIG_HOME="$config_home" \
    "$root/test/Isolated.sh" fixture > /dev/null
check "persisted values apply on the next load" "$(cat "$log3")" \
    'settings {"flag":true,"note":"hello","mode":{"kind":"a","rank":1},"#[odd]/key= ":false,"pick":"bopo","valueNotTag":"Pinyin","letters":["why","x"]}'

echo "Settings checks passed."
