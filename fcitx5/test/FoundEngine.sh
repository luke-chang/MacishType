#!/bin/sh
# An engine folder of the user's that comes to hold an engine while fcitx5
# runs is announced in the reload notice, once, with an Update and Open
# Settings action that lists it as configtool's Update would, then opens the
# fcitx5 settings to add it. Its manifest may land after the folder (a copy in
# progress), and a folder that was there from the start, broken, counts once
# it is fixed. A rename before it is listed updates the line in place. A
# folder deleted before it is listed takes its line back, and one whose name
# discovery skips is never announced. Update Now also serves an edit waiting
# for Update while AutoReloadEngines is off. Pressing it ends the notice's
# round, though a restart still needed stays on offer. Names that lead to one
# directory, a listed engine's included, each keep hearing of its changes, and
# a name stops hearing of a directory that was moved away.
#
# The client impersonates the desktop notification daemon, so nothing here
# touches the user's session or their running fcitx5.
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

log=/tmp/fcitx5-macishtype-foundengine.log
client_out=/tmp/fcitx5-macishtype-foundengine-client.log
data_home="$(mktemp -d)"
# Markers the shell drops once a step is written, for the client's waitfile:.
marks="$(mktemp -d)"
trap 'rm -rf "$data_home" "$marks"' EXIT
engines="$data_home/fcitx5/macishtype/engines"

write_manifest() {
    cat > "$engines/$1/manifest.json" <<EOF
{ "entry": "index.js", "name": { "en": "$2" } }
EOF
}

# Each version logs its load, for the client to wait on.
write_index() {
    cat > "$engines/$1/index.js" <<EOF
console.log("loaded $2");
export default class {
  handleKey(event) {
    if (event.key === "a") {
      event.commit("$2");
      return true;
    }
    return false;
  }
}
EOF
}

# There from the start, but its manifest does not parse: no engine yet.
mkdir -p "$engines/broken"
printf '{ "entry": "index.js", "name": {\n' > "$engines/broken/manifest.json"
write_index broken b1

: > "$client_out"
: > "$log"
LANGUAGE= LANG=C LC_ALL=C LC_MESSAGES=C \
ISOLATED_SETTINGS_LOG="$marks/settings" \
ISOLATED_LOG="$log" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" fixture \
    --notifications \
    checkupdate \
    "waitfile:$marks/written" \
    waitnotify:1 \
    "waitfile:$marks/edited" \
    invokeaction:update \
    'waitlog:1:Engine discovered: found' \
    "setgroupims:keyboard-us,macishtype-fixture,macishtype-found" \
    switchim:macishtype-found \
    a \
    waitnotify:2 \
    waitnotify:3 \
    'waitevent:2:"event": "notify-withdrawn"' \
    "setaddonopt:macishtype:AutoReloadEngines=False" \
    waitnotify:4 \
    invokeaction:update \
    'waitlog:1:[found] loaded f3' \
    a \
    waitnotify:5 \
    waitnotify:6 \
    waitnotify:7 \
    invokeaction:update \
    'waitlog:1:[found] loaded f4' \
    waitnotify:8 \
    waitnotify:9 \
    invokeaction:update \
    'waitlog:1:Engine discovered: late' \
    waitnotify:10 \
    waitnotify:11 \
    waitnotify:12 \
    "waitfile:$marks/done" \
    > "$client_out" 2>&1 &
runner_pid=$!

fail_run() {
    echo "FAIL: $1" >&2
    grep -a . "$client_out" | tail -20 >&2
    kill "$runner_pid" 2>/dev/null
    exit 1
}

# $1 the file to watch, $2 the text to wait for.
wait_in() {
    i=0
    while [ "$i" -lt 300 ]; do
        if grep -qF "$2" "$1" 2>/dev/null; then
            return 0
        fi
        if ! kill -0 "$runner_pid" 2>/dev/null; then
            break
        fi
        i=$((i + 1))
        sleep 0.1
    done
    fail_run "timed out waiting for: $2"
}

notify_count() {
    grep -acF '"event": "notify"' "$client_out" || true
}

# 1. A copy in progress: the folder and a file that is no engine first, its
#    manifest only once the folder has been looked at.
wait_in "$client_out" '"event": "checkupdate"'
mkdir "$engines/found"
echo notes > "$engines/found/notes.txt"
wait_in "$log" "nor a .cin table: \"$engines/found\""
write_manifest found "Found Engine"
write_index found f1
touch "$marks/written"
# 2. A later edit to the announced folder announces nothing more. Past the
#    watcher's debounce (300 ms, plus up to 250 ms of sd-event timer slack)
#    and the notice's coalescing (300 ms), it would have.
wait_in "$client_out" '"event": "notify-count", "count": 1}'
write_index found f2
sleep 1.2
touch "$marks/edited"
# 3. Listed through Update Now, it types. Then a folder discovery skips for
#    its name, and one renamed, then deleted, before it is listed.
wait_in "$client_out" '"text": "f2"}'
mkdir "$engines/bad.name"
write_manifest bad.name "Bad Name"
write_index bad.name x1
mkdir "$engines/gone"
write_manifest gone "Gone Engine"
write_index gone g1
wait_in "$client_out" '"event": "notify-count", "count": 2}'
write_manifest gone "Gone Renamed"
wait_in "$client_out" '"event": "notify-count", "count": 3}'
rm -rf "$engines/gone"
# 4. With AutoReloadEngines off, an edit waits for Update, which Update Now
#    serves too.
wait_in "$client_out" '"event": "addon-opt-set"'
write_index found f3
# 5. The folder broken from the start, fixed.
wait_in "$client_out" '"text": "f3"}'
notices_before_fix="$(notify_count)"
write_manifest broken "Broken Engine"
# 6. A second name for the listed engine's folder is announced too, and the
#    engine still notices its own edits.
wait_in "$client_out" '"event": "notify-count", "count": 5}'
ln -s "$engines/found" "$engines/twin"
wait_in "$client_out" '"event": "notify-count", "count": 6}'
write_index found f4
# 7. A listed engine's folder goes, which needs a restart. Then a folder is
#    moved away before it holds an engine, and another made in its place.
wait_in "$log" '[found] loaded f4'
rm -rf "$engines/broken"
wait_in "$client_out" '"event": "notify-count", "count": 8}'
mkdir "$engines/late"
echo notes > "$engines/late/notes.txt"
wait_in "$log" "nor a .cin table: \"$engines/late\""
mv "$engines/late" "$data_home/moved"
mkdir "$engines/late"
write_manifest late "Late Engine"
write_index late l1
# 8. What happens in the folder moved away is no news, long enough for a
#    notice to have come.
wait_in "$client_out" '"event": "notify-count", "count": 10}'
echo more > "$data_home/moved/notes.txt"
sleep 1.2
notices_after_move="$(notify_count)"
# 9. Two names for one folder that holds no engine yet: both are announced,
#    from the folder's own change, past the second look a new watch takes.
mkdir "$engines/pair"
ln -s "$engines/pair" "$engines/pairlink"
wait_in "$log" "nor a .cin table: \"$engines/pairlink\""
sleep 1
write_index pair p1
write_manifest pair "Pair Engine"
wait_in "$client_out" '"event": "notify-count", "count": 11}'
# 10. A listed engine renamed: its folder is announced under the new name,
#     and an edit there still reaches the line.
mv "$engines/late" "$engines/renamed"
wait_in "$log" 'listed at the next update: renamed'
sleep 1.2
write_manifest renamed "Renamed Engine"
wait_in "$client_out" "“Renamed Engine” added to the engines folder"
touch "$marks/done"
if ! wait "$runner_pid"; then
    echo "FAIL: the client run exited with an error" >&2
    grep -a . "$client_out" | tail -60 >&2
    exit 1
fi

out="$(cat "$client_out")"
flog="$(cat "$log")"

check() {
    if printf '%s\n' "$2" | grep -qF "$3"; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        printf '%s\n' "$2" | tail -30 >&2
        exit 1
    fi
}

expect_equal() {
    if [ "$2" = "$3" ]; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        echo "      want: $3" >&2
        echo "      got:  $2" >&2
        exit 1
    fi
}

notify_line() {
    printf '%s\n' "$out" | grep -aF '"event": "notify"' | sed -n "${1}p"
}

hint="After updating, use Add in the input method settings; reopen the settings if already open"
check "a folder whose manifest came later is announced" "$(notify_line 1)" \
    "\"summary\": \"New engine found\", \"body\": \"“Found Engine” added to the engines folder · $hint\""
check "the announcement offers the update and the settings" \
    "$(notify_line 1)" '"actions": ["update", "Update and Open Settings"]'
check "Update Now lists the engine, which then types" "$out" \
    '"text": "f2"}'
check "Update Now closes the notice" "$out" '"event": "notify-withdrawn"'
check "a folder discovery would list is announced alone" "$(notify_line 2)" \
    "\"body\": \"“Gone Engine” added to the engines folder · $hint\""
check "a rename before the update replaces the line in place" \
    "$(notify_line 3)" \
    "\"body\": \"“Gone Renamed” added to the engines folder · $hint\", \"actions\": [\"update\", \"Update and Open Settings\"], \"timeout\": 0, \"replaces\": 2,"
check "an edit waiting for Update offers Update Now" "$(notify_line 4)" \
    '"body": "Detected a change to index.js. Press Update in the input method settings to reload manually.", "actions": ["update", "Update Now"]'
check "Update Now applies the waiting edit" "$out" '"text": "f3"}'
check "a folder broken from the start is announced once fixed" \
    "$(notify_line 5)" \
    "\"body\": \"“Broken Engine” added to the engines folder · $hint\""
expect_equal "the edit to the announced folder announced nothing more" \
    "$notices_before_fix" 4
check "several found folders share a line" "$(notify_line 6)" \
    "\"body\": \"“Broken Engine”, “Found Engine” added to the engines folder · $hint\""
check "a second name for its folder leaves a listed engine its watch" \
    "$(notify_line 7)" '“Found Engine” engine updated · Detected a change to index.js.'
check "both actions show when both apply" "$(notify_line 9)" \
    '"actions": ["update", "Update and Open Settings", "restart", "Restart Now"]'
check "a restart still needed stays on offer after Update Now" \
    "$(notify_line 10)" \
    '"body": "Restart fcitx5 to update the input method list", "actions": ["restart", "Restart Now"]'
expect_equal "a folder moved away reports nothing more" \
    "$notices_after_move" 10
check "two names for one new folder are both announced" "$(notify_line 11)" \
    "“Pair Engine”, “Pair Engine” added to the engines folder · $hint"
check "a listed engine's folder is followed under its new name" \
    "$(printf '%s\n' "$out" | grep -aF '"event": "notify"' | tail -1)" \
    '“Pair Engine”, “Pair Engine”, “Renamed Engine” added to the engines folder'
expect_equal "each Update Now and the deleted folder closed the notice" \
    "$(printf '%s\n' "$out" | grep -acF '"event": "notify-withdrawn"')" 5
expect_equal "the found folder was logged once" \
    "$(printf '%s\n' "$flog" | grep -acF 'Engine folder found, listed at the next update: found')" 1
# Four presses, one of them on an edit waiting alone.
expect_equal "the settings open for the presses that listed an engine" \
    "$(printf '%s\n' "$flog" | grep -acF 'Opening the fcitx5 settings')" 3
if command -v fcitx5-configtool > /dev/null 2>&1; then
    expect_equal "through the settings program of the desktop" \
        "$(grep -c opened "$marks/settings")" 3
fi
check "the button's update is logged" "$flog" \
    'Updating the input method list from the reload notice'
if printf '%s\n' "$flog" | grep -qF 'listed at the next update: bad.name'; then
    echo "FAIL: a folder discovery skips for its name was announced" >&2
    exit 1
fi
echo "PASS: a folder discovery skips for its name is not announced"

# A second run, for what an update meets halfway. A listed engine in use
# whose manifest is broken at the update keeps to its own watches, so with
# AutoReloadEngines off the fix still waits for Update. A found folder whose
# manifest is being written at that moment is not listed, so it is announced
# again once the manifest is whole. In between, a table is announced only
# once it loads. Last, folders copied in slowly: one is announced once its
# entry is there, not its manifest alone, and not while a file is still
# being written, when what there is would do: a table halfway, or a table
# that belongs to an engine whose manifest comes after it. Update Now lists
# what was announced, and leaves such a folder for when it is. An announced
# folder replaced by another is announced anew.
data_home2="$(mktemp -d)"
trap 'rm -rf "$data_home" "$data_home2" "$marks"' EXIT
engines="$data_home2/fcitx5/macishtype/engines"
log=/tmp/fcitx5-macishtype-foundengine2.log
client_out=/tmp/fcitx5-macishtype-foundengine-client2.log
mkdir -p "$engines/known"
write_manifest known "Known Engine"
write_index known k1
: > "$client_out"
: > "$log"
LANGUAGE= LANG=C LC_ALL=C LC_MESSAGES=C \
ISOLATED_LOG="$log" ISOLATED_DATA_HOME="$data_home2" \
    "$root/test/Isolated.sh" known \
    --notifications \
    a \
    'waitlog:1:reload deferred while a session has it active: known' \
    "setaddonopt:macishtype:AutoReloadEngines=False" \
    refresh \
    focusout \
    'waitlog:1:reload deferred to the next update: known' \
    "waitfile:$marks/fixed" \
    closenotify \
    'waitevent:1:“Tab Engine” added' \
    "waitfile:$marks/announce" \
    'waitevent:1:“Half Engine” added' \
    "waitfile:$marks/half" \
    invokeaction:update \
    'waitevent:2:“Half Engine” added' \
    'waitevent:1:“Slow Engine” added' \
    'waitevent:1:“Rows Engine” added' \
    'waitevent:1:“Mixed Engine” added' \
    'waitevent:1:“Synced Engine” added' \
    "waitfile:$marks/late" \
    invokeaction:update \
    'waitevent:1:“Late Engine” added' \
    'waitevent:2:“Late Engine” added' \
    > "$client_out" 2>&1 &
runner_pid=$!

wait_in "$client_out" '"text": "k1"}'
printf '{ "entry": "index.js",\n' > "$engines/known/manifest.json"
wait_in "$log" 'reload deferred to the next update: known'
write_manifest known "Known Engine"
sleep 1.2
reloads="$(grep -acF 'reloading: known' "$log" || true)"
touch "$marks/fixed"
wait_in "$client_out" '"event": "notify-closed"'
mkdir "$engines/tab"
: > "$engines/tab/table.cin"
wait_in "$log" 'CIN table does not load'
printf '%%ename Tab Engine\n%%chardef begin\na b\n%%chardef end\n' \
    > "$data_home2/table.cin"
chmod 000 "$data_home2/table.cin"
mv -f "$data_home2/table.cin" "$engines/tab/table.cin"
# Permissions do not stop root (the CI container), who reads it at once.
if ! cat "$engines/tab/table.cin" > /dev/null 2>&1; then
    wait_in "$log" 'cannot be read'
    sleep 1
fi
chmod 644 "$engines/tab/table.cin"
wait_in "$client_out" '“Tab Engine” added'
mkdir "$engines/half"
write_manifest half "Half Engine"
write_index half h1
touch "$marks/announce"
wait_in "$client_out" '“Half Engine” added'
sleep 1
# Within the watcher's debounce of each other, or the folder is seen broken
# in between and announced again for that reason.
listed='input method(s) in addon macishtype'
updates="$(grep -acF "$listed" "$log" || true)"
printf '{ "entry": "index.js",\n' > "$engines/half/manifest.json"
touch "$marks/half"
i=0
while [ "$(grep -acF "$listed" "$log" || true)" = "$updates" ] &&
    [ "$i" -lt 500 ]; do
    i=$((i + 1))
    sleep 0.01
done
write_manifest half "Half Engine"
wait_in "$log" 'listed at the next update: half'
mkdir "$engines/slow"
write_manifest slow "Slow Engine"
sleep 1.5
early="$(grep -acF 'next update: slow' "$log" || true)"
write_index slow s1
wait_in "$client_out" '“Slow Engine” added'
# $1 the folder, $2 the name its table gives.
write_slowly() {
    mkdir "$engines/$1"
    exec 3> "$engines/$1/table.cin"
    printf '%%ename %s\n%%chardef begin\na b\n' "$2" >&3
    for row in c d e f g h i j k l m n o p q; do
        sleep 0.1
        printf 'b%s c\n' "$row" >&3
    done
    early="$early,$(grep -acF "next update: $1" "$log" || true)"
    printf '%%chardef end\n' >&3
    exec 3>&-
}
write_slowly rows "Rows Engine"
wait_in "$client_out" '“Rows Engine” added'
write_slowly mixed "Mixed Table"
write_manifest mixed "Mixed Engine"
write_index mixed m1
wait_in "$client_out" '“Mixed Engine” added'
# As rsync copies: each file under a hidden name first.
mkdir "$engines/synced"
write_manifest synced "Synced Engine"
write_index synced y1
exec 3> "$engines/synced/.data.txt.Ab12Cd"
for row in c d e f g h i j k l m n o p q; do
    sleep 0.1
    echo "$row" >&3
done
early="$early,$(grep -acF 'next update: synced' "$log" || true)"
exec 3>&-
mv "$engines/synced/.data.txt.Ab12Cd" "$engines/synced/data.txt"
wait_in "$client_out" '“Synced Engine” added'
mkdir "$engines/late"
printf '%%ename Late Table\n%%chardef begin\na b\n%%chardef end\n' \
    > "$engines/late/table.cin"
touch "$marks/late"
wait_in "$log" 'Engine discovered: mixed'
write_manifest late "Late Engine"
write_index late l1
wait_in "$client_out" '“Late Engine” added'
mv "$engines/late" "$data_home2/late"
mkdir "$engines/late"
write_manifest late "Late Engine"
write_index late l2
if ! wait "$runner_pid"; then
    echo "FAIL: an update meeting a half-written folder" >&2
    grep -a . "$client_out" | tail -20 >&2
    exit 1
fi
echo "PASS: a folder half-written at the update is announced again"
expect_equal "a folder still being copied in is not announced" "$early" 0,0,0,0
expect_equal "Update Now leaves one not announced yet" \
    "$(grep -acF 'Engine discovered: late' "$log" || true)" 0
expect_equal "nor as the table it holds for a while" \
    "$(grep -acF 'Mixed Table' "$client_out" || true)" 0
expect_equal "a table is announced only once it loads" \
    "$(grep -acF '"body": "“tab” added' "$client_out" || true)" 0
expect_equal "a listed engine's fix waits for Update as any edit does" \
    "$reloads" 0

echo "Found engine checks passed."
