#!/bin/sh
# CIN engines: an engine folder holding a .cin table and no manifest, typed
# by the host itself. Candidates show as the code is typed when no label key
# can extend a code (cinfixture); otherwise a code is typed in full and
# converted with Space or the end key (cinnormalfixture).
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

# "No match" and the load-failure prompt are asserted translated; pin the
# daemon's locale so that holds outside a zh_TW session (see Orientation.sh
# for why LC_ALL).
export LANGUAGE="zh_TW:en" LC_ALL=zh_TW.UTF-8

scratch="$(mktemp -d)"
trap 'rm -rf "$scratch"' EXIT
# A fontconfig without fonts, which the addon takes as every character
# covered: the candidates that show cannot hang on the machine's fonts, and
# the character set still tells the BMP from the planes past it.
printf '<?xml version="1.0"?>\n<fontconfig></fontconfig>\n' \
    > "$scratch/fonts.conf"
export FONTCONFIG_FILE="$scratch/fonts.conf"

check() {
    if printf '%s\n' "$2" | grep -qF "$3"; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        printf '%s\n' "$2" >&2
        exit 1
    fi
}

check_absent() {
    if printf '%s\n' "$2" | grep -qF "$3"; then
        echo "FAIL: $1" >&2
        printf '%s\n' "$2" >&2
        exit 1
    else
        echo "PASS: $1"
    fi
}

last() { printf '%s\n' "$1" | grep -F "\"event\": \"$2\"" | tail -1; }
rows() { printf 'waitevent:%s:"rows": ' "$1"; }

# a=97:38 b=98:56 c=99:54 1=49:10 2=50:11 ;=59:47 Space=32:65 BackSpace=65288:22
# Escape=65307:9 Right=65363:114 (the next candidate in the horizontal list).

# --- Discovery ---------------------------------------------------------------
# ja shows which table takes the default.
ja_home="$scratch/jaconfig"
mkdir -p "$ja_home/fcitx5/conf"
printf 'DefaultEngineLanguage=ja\n' > "$ja_home/fcitx5/conf/macishtype.conf"
info="$(ISOLATED_CONFIG_HOME="$ja_home" "$root/test/Isolated.sh" cinfixture \
    iminfo)"
check "a table names the engine with its %cname" "$info" '"name": "字表"'
check "and without %intended_language takes the default language" "$info" \
    '"language": "ja"'
info="$(ISOLATED_CONFIG_HOME="$ja_home" "$root/test/Isolated.sh" \
    cinnormalfixture iminfo)"
check "a table without one is named with its %ename" "$info" \
    '"name": "NormalFixture"'
check "and %intended_language, after its block, names its language" "$info" \
    '"language": "zz"'

# --- Candidates as the code is typed (cinfixture) -----------------------------
out="$("$root/test/Isolated.sh" cinfixture 97:38)"
check "a code shows its roots" "$(last "$out" preedit)" '"text": "甲"'
check "and its candidates at once, under the table's labels" "$out" \
    '"items": [{"label": "1 ", "text": "中"}, {"label": "2 ", "text": "申"}]'
out="$("$root/test/Isolated.sh" cinfixture 97:38 50:11)"
check "a label key picks its candidate" "$out" '{"event": "commit", "text": "申"}'
out="$("$root/test/Isolated.sh" cinfixture 97:38 32:65)"
check "Space commits the highlight" "$out" '{"event": "commit", "text": "中"}'
out="$("$root/test/Isolated.sh" cinfixture 97:38 59:47)"
check "the end key joins the code and commits its first candidate" "$out" \
    '{"event": "commit", "text": "由"}'
out="$("$root/test/Isolated.sh" cinfixture 97:38 98:56 65288:22)"
check "the code grows" "$out" '"text": "甲乙"'
check "and Backspace takes a key off" "$(last "$out" preedit)" '"text": "甲"'
out="$("$root/test/Isolated.sh" cinfixture 97:38 65307:9)"
check "Escape drops the code" "$(last "$out" preedit)" '"text": ""'
check_absent "committing nothing" "$out" '"event": "commit"'

# --- Converting with Space (cinnormalfixture) --------------------------------
out="$("$root/test/Isolated.sh" cinnormalfixture 97:38)"
check "a code shows only its roots" "$(last "$out" preedit)" '"text": "甲"'
check_absent "and no candidates" "$out" '"text": "中"'
out="$("$root/test/Isolated.sh" cinnormalfixture 97:38 32:65 65363:114)"
check "Space shows the candidates" "$out" \
    '"items": [{"label": "1 ", "text": "中"}, {"label": "2 ", "text": "申"}, {"label": "3 ", "text": "由"}]'
check "with the highlight in place of the code" "$out" '"text": "中"'
check "which follows the selection" "$(last "$out" preedit)" '"text": "申"'
out="$("$root/test/Isolated.sh" cinnormalfixture 97:38 32:65 50:11)"
check "a label key picks its candidate" "$out" '{"event": "commit", "text": "申"}'
out="$("$root/test/Isolated.sh" cinnormalfixture 97:38 32:65 32:65)"
check "Space on a single page commits the highlight" "$out" \
    '{"event": "commit", "text": "中"}'
out="$("$root/test/Isolated.sh" cinnormalfixture 97:38 97:38 32:65 32:65)"
check "Space on several pages turns the page" "$(last "$out" candidates)" \
    '"items": [{"label": "1 ", "text": "團"}]'
check_absent "committing nothing" "$out" '"event": "commit"'
out="$("$root/test/Isolated.sh" cinnormalfixture 97:38 32:65 98:56)"
check "a code key while picking commits the highlight" "$out" \
    '{"event": "commit", "text": "中"}'
check "and starts the next code" "$(last "$out" preedit)" '"text": "乙"'
out="$("$root/test/Isolated.sh" cinnormalfixture 97:38 32:65 65288:22)"
check "Backspace while picking goes back to the code" \
    "$(last "$out" preedit)" '"text": "甲"'
check "and takes the candidates down" "$(last "$out" candidates)" '"items": []'
out="$("$root/test/Isolated.sh" cinnormalfixture 97:38 59:47 65288:22)"
check "the end key converts too" "$out" \
    '"items": [{"label": "1 ", "text": "心"}, {"label": "2 ", "text": "文"}]'
check "and Backspace takes it off the code" "$(last "$out" preedit)" \
    '"text": "甲"'
out="$("$root/test/Isolated.sh" cinnormalfixture 98:56 97:38 32:65)"
check "a code without candidates says so" "$(last "$out" candidates)" \
    '"auxUp": "無此字"'
check "keeping the code" "$(last "$out" preedit)" '"text": "乙甲"'
out="$("$root/test/Isolated.sh" cinnormalfixture 98:56 32:65)"
check "a code with one candidate commits it" "$out" \
    '{"event": "commit", "text": "包"}'
out="$("$root/test/Isolated.sh" cinnormalfixture 97:38 49:10 32:65)"
check "a label key that extends a code types it" "$out" \
    '{"event": "commit", "text": "存"}'

# --- Settings ----------------------------------------------------------------
# cinnormalfixture's zz reads the fixture dictionary.
out="$("$root/test/Isolated.sh" cinnormalfixture \
    setconfig:enableAssociatedMode=True refocus 97:38 32:65 49:10 49:10)"
check "a picked character opens its associated words" "$out" '"text": "文"'
check "and picking one commits both" "$out" \
    '{"event": "commit", "text": "中文"}'
out="$("$root/test/Isolated.sh" cinfixture \
    setconfig:previewCandidates=False refocus 97:38 'waitevent:1:"text": "甲"' \
    32:65)"
check_absent "turning preview off holds the candidates back" \
    "$(printf '%s\n' "$out" | sed '/"keyval": 32/,$d')" '"text": "中"'
check "until Space" "$(last "$out" candidates)" '"text": "中"'
out="$("$root/test/Isolated.sh" cinfixture 99:54)"
check "every character set but the standard one takes the planes past the BMP" \
    "$out" '"items": [{"label": "1 ", "text": "丙"}, {"label": "2 ", "text": "𠀀"}]'
out="$("$root/test/Isolated.sh" cinfixture \
    setconfig:characterSetScope=standard refocus 99:54)"
check "the standard one keeps to the BMP" "$(last "$out" candidates)" \
    '"items": [{"label": "1 ", "text": "丙"}]'

# --- Find Input Code ---------------------------------------------------------
out="$("$root/test/Isolated.sh" cinfixture "lookup:cinfixture:存中" "$(rows 1)")"
check "a character's codes arrive as roots" "$out" \
    '[["存", [["甲乙", ""]]], ["中", [["甲", ""]]]]'

# --- Folders only this run sees ----------------------------------------------
data_home="$scratch/data"
engines="$data_home/fcitx5/macishtype/engines"
mkdir -p "$engines/cinmanifest" "$engines/cindangling" "$engines/cintwo" \
    "$engines/cinbig5" "$engines/cinreload" "$engines/cinhidden" \
    "$engines/cinback" "$engines/cinregion"
printf '{ "entry": "table.cin" }\n' > "$engines/cinmanifest/manifest.json"
printf '%%chardef begin\na x\n%%chardef end\n' > "$engines/cinmanifest/table.cin"
printf '%%intended_language zh-TW\n%%chardef begin\na x\n%%chardef end\n' \
    > "$engines/cinregion/table.cin"
ln -s missing.json "$engines/cindangling/manifest.json"
cp "$engines/cinmanifest/table.cin" "$engines/cindangling/table.cin"
cp "$engines/cinmanifest/table.cin" "$engines/cintwo/one.cin"
cp "$engines/cinmanifest/table.cin" "$engines/cinback/table.cin"
printf '%%chardef begin\na y\n%%chardef end\n' > "$engines/cintwo/two.cin"
# The AppleDouble file macOS leaves beside a table copied through FAT, exFAT,
# SMB or a zip: hidden, so it is no second table.
printf '%%chardef begin\na 乙\n%%chardef end\n' \
    > "$engines/cinhidden/table.cin"
printf '\000\005\026\007\000\002\000\000' > "$engines/cinhidden/._table.cin"
# Big5 for 中, not UTF-8.
printf '%%chardef begin\na \244\244\n%%chardef end\n' \
    > "$engines/cinbig5/table.cin"
# The table a symlink to a file further in, which is what gets edited first.
mkdir "$engines/cinreload/data"
printf '%%chardef begin\na 甲\n%%chardef end\n' \
    > "$engines/cinreload/data/source.cin"
ln -s data/source.cin "$engines/cinreload/table.cin"

log="$data_home/folders.log"
out="$(ISOLATED_LOG="$log" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" cinbig5 97:38)"
check "a table that is not UTF-8 fails to load" "$out" \
    '"text": "引擎載入失敗"'
check "saying why" "$(cat "$log")" 'the table is not UTF-8'
check "a table's %intended_language in the region form is logged" \
    "$(cat "$log")" \
    '%intended_language "zh-TW" is not in the language or language-script form'
check "a folder with two tables and no manifest is skipped" "$(cat "$log")" \
    'several .cin tables'
check "and so is one whose manifest is a dangling link, table or not" \
    "$(grep -F 'without a valid manifest.json' "$log")" 'cindangling'
check_absent "a hidden file beside a table is no second table" \
    "$(grep -F 'several .cin tables' "$log")" 'cinhidden'
out="$(ISOLATED_LOG="$log" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" cinhidden 97:38 32:65)"
check "so its table types" "$out" '{"event": "commit", "text": "乙"}'
out="$(ISOLATED_LOG="$log" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" cinmanifest 97:38)"
check "a folder with a manifest is a JS engine, whatever its entry" "$out" \
    '"text": "引擎載入失敗"'
check "running the table as a module" "$(cat "$log")" \
    'Entry module compile failed'

# The table changes once the engine is idle, first through its symlink, then
# by a file taking the symlink's place; each next load reads it.
log="$data_home/reload.log"
client_out="$data_home/reload.out"
ISOLATED_LOG="$log" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" cinreload 97:38 32:65 switchim:keyboard-us \
    "waitfile:$data_home/edited" 'waitlog:1:reloading: cinreload' \
    switchim:macishtype-cinreload 97:38 32:65 switchim:keyboard-us \
    "waitfile:$data_home/replaced" 'waitlog:2:reloading: cinreload' \
    switchim:macishtype-cinreload 97:38 32:65 > "$client_out" &
client=$!
wait_for() {
    i=0
    while [ "$i" -lt 300 ]; do
        if grep -qF "$1" "$client_out"; then
            return 0
        fi
        if ! kill -0 "$client" 2>/dev/null; then
            break
        fi
        i=$((i + 1))
        sleep 0.1
    done
    echo "FAIL: timed out waiting for: $1" >&2
    tail -20 "$client_out" >&2
    kill "$client" 2>/dev/null
    exit 1
}
wait_for '{"event": "commit", "text": "甲"}'
printf '%%chardef begin\na 乙\n%%chardef end\n' \
    > "$engines/cinreload/data/source.cin"
touch "$data_home/edited"
wait_for '{"event": "commit", "text": "乙"}'
rm "$engines/cinreload/table.cin"
printf '%%chardef begin\na 丙\n%%chardef end\n' > "$engines/cinreload/table.cin"
touch "$data_home/replaced"
wait "$client" || true
out="$(cat "$client_out")"
check "the table typed before the edit" "$out" '{"event": "commit", "text": "甲"}'
check "an edit through the table's symlink reloads it" "$out" \
    '{"event": "commit", "text": "乙"}'
check "and so does a file taking the symlink's place" "$out" \
    '{"event": "commit", "text": "丙"}'

# A folder moved out and back: the notice names the table, as there is no
# manifest to name.
log="$data_home/back.log"
client_out="$data_home/back.out"
ISOLATED_LOG="$log" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" cinback --notifications checkupdate \
    waitnotify:1 "waitfile:$data_home/restored" waitnotify:2 \
    > "$client_out" &
client=$!
wait_for '"event": "checkupdate"'
mv "$engines/cinback" "$scratch/cinback"
wait_for '"event": "notify"'
mv "$scratch/cinback" "$engines/cinback"
touch "$data_home/restored"
wait "$client" || true
back="$(grep -aF '"event": "notify"' "$client_out" | tail -1)"
check "a folder moved back names its table in the notice" "$back" 'table.cin'
check_absent "not a manifest it lacks" "$back" 'manifest.json'

echo "CIN checks passed."
