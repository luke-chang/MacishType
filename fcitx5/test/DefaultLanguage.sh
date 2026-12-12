#!/bin/sh
# The addon's DefaultEngineLanguage: an engine that declares no language takes
# it, read once at startup, and one that declares its own keeps it. Empty
# leaves such engines without a language. Changing the setting at runtime
# offers a restart, and warns when the value is not a language or a language
# and script. fixture declares no language; assocfixture declares zz.
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] ||
    make -s -C "$root" dev-install > /dev/null

# The notices are asserted in English.
export LANGUAGE= LANG=C LC_ALL=C LC_MESSAGES=C

scratch="$(mktemp -d)"
trap 'rm -rf "$scratch"' EXIT
log="$scratch/fcitx5.log"

check() {
    if printf '%s\n' "$2" | grep -qF "$3"; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        printf '%s\n' "$2" | tail -20 >&2
        exit 1
    fi
}

# A config home whose addon conf sets the option to $2.
config_home() {
    mkdir -p "$scratch/$1/fcitx5/conf"
    printf 'DefaultEngineLanguage=%s\n' "$2" \
        > "$scratch/$1/fcitx5/conf/macishtype.conf"
    echo "$scratch/$1"
}

info() {
    ISOLATED_LOG="$log" ISOLATED_CONFIG_HOME="$1" \
        "$root/test/Isolated.sh" "$2" iminfo
}

# --- Read at startup ---------------------------------------------------------
check "the shipped default is zh-Hant" \
    "$(ISOLATED_SHIPPED_LANGUAGE=1 "$root/test/Isolated.sh" fixture iminfo)" \
    '"language": "zh_TW"'
home="$(config_home ja '　ja　')"
check "an engine that declares no language takes the default, trimmed" \
    "$(info "$home" fixture)" '"language": "ja"'
check "one that declares its own keeps it" \
    "$(info "$home" assocfixture)" '"language": "zz"'
home="$(config_home region zh-TW)"
check "a value in the region form is used as written" \
    "$(info "$home" fixture)" '"language": "zh_TW"'
check "and logged as one engines will not match" "$(cat "$log")" \
    'DefaultEngineLanguage "zh-TW" is not in the language or language-script'
# Latin-1, as a hand-edited conf might hold.
home="$(config_home latin1 "$(printf 'fr\351')")"
check "a value that is not UTF-8 counts as empty" \
    "$(info "$home" fixture)" '"language": ""'
check "and is logged" "$(cat "$log")" 'DefaultEngineLanguage is not UTF-8'

# --- Changed at runtime ------------------------------------------------------
out="$("$root/test/Isolated.sh" fixture --notifications \
    setaddonopt:macishtype:DefaultEngineLanguage=ja waitnotify:1 iminfo \
    closenotify setaddonopt:macishtype:AlertSound=False \
    setaddonopt:macishtype:DefaultEngineLanguage=zh-TW waitnotify:2 \
    setaddonopt:macishtype:DefaultEngineLanguage= \
    'waitevent:1:"event": "notify-withdrawn"')"
notices="$(printf '%s\n' "$out" | grep -F '"event": "notify"')"
first="$(printf '%s\n' "$notices" | head -1)"
check "a changed setting offers a restart" "$first" \
    '"summary": "Default engine language changed", "body": "Restart fcitx5 to apply it."'
check "with the restart action" "$first" '"actions": ["restart", "Restart Now"]'
check "and applies only then: the empty startup value leaves no language" \
    "$out" '"language": ""'
check "a value in the region form is warned about" \
    "$(printf '%s\n' "$notices" | sed -n 2p)" \
    '“zh-TW” is not a language, or a language and script, such as zh-Hant'
check "going back to the startup value withdraws the notice" "$out" \
    '"event": "notify-withdrawn"'
count="$(printf '%s\n' "$notices" | wc -l)"
if [ "$count" -eq 2 ]; then
    echo "PASS: saving another option leaves a dismissed notice dismissed"
else
    echo "FAIL: saving another option leaves a dismissed notice dismissed:" \
        "$count notices" >&2
    printf '%s\n' "$notices" >&2
    exit 1
fi

# Saves in quick succession coalesce: going back before the notice is out
# shows none, instead of one the close could not reach.
out="$("$root/test/Isolated.sh" fixture --notifications \
    setaddonopt:macishtype:DefaultEngineLanguage=ja \
    setaddonopt:macishtype:DefaultEngineLanguage= sleep:700 iminfo)"
if printf '%s\n' "$out" | grep -qF '"event": "notify"'; then
    echo "FAIL: saves in quick succession coalesce" >&2
    printf '%s\n' "$out" | grep -F notify >&2
    exit 1
fi
echo "PASS: saves in quick succession coalesce"

echo "Default engine language checks passed."
