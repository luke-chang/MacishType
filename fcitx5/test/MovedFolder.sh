#!/bin/sh
# A listed engine's folder moved away and another put in its place, as when
# an old version is kept as a backup. The engine follows its folder's path:
# what happens in the directory moved away is not its news, and the new one
# hot-reloads. While a new folder comes in file by file, the version loaded
# goes on working until the new one holds an engine; a link pointed at
# another folder counts as one put in its place. One that then cannot load
# is reported, and recovers, as an engine broken in place is. An engine that failed in its own
# folder recovers as before, from a manifest below the top level too.
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

log=/tmp/fcitx5-macishtype-movedfolder.log
client_out=/tmp/fcitx5-macishtype-movedfolder-client.log
data_home="$(mktemp -d)"
# Markers the shell drops once a step is written, for the client's waitfile:.
marks="$(mktemp -d)"
trap 'rm -rf "$data_home" "$marks"' EXIT
engine="$data_home/fcitx5/macishtype/engines/moving"

# Each version logs its load, for the client to wait on.
write_index() {
    cat > "$1/index.js" <<EOF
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

write_manifest() {
    printf '{ "entry": "index.js", "name": { "en": "Moving" } }\n' \
        > "$1/manifest.json"
}

write_engine() {
    write_index "$1" "$2"
    write_manifest "$1"
}

mkdir -p "$engine"
write_engine "$engine" v1

: > "$client_out"
: > "$log"
# Types once per marker, out of focus while the shell works, but for what it
# does between markers 5 and 6.
steps="a focusout"
for mark in 1 2 3 4 5 6 7 8 9 10 11 12 13 14; do
    case "$mark" in
    5) steps="$steps waitfile:$marks/$mark refocus a" ;;
    6) steps="$steps waitfile:$marks/$mark focusout refocus a focusout" ;;
    *) steps="$steps waitfile:$marks/$mark refocus a focusout" ;;
    esac
done
LANGUAGE= LANG=C LC_ALL=C LC_MESSAGES=C \
ISOLATED_LOG="$log" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" moving --notifications $steps \
    > "$client_out" 2>&1 &
runner_pid=$!

# Lets the client type, and waits until $1 keys have been.
typed() {
    [ "$1" = 1 ] || touch "$marks/$(($1 - 1))"
    i=0
    while [ "$i" -lt 100 ]; do
        if [ "$(grep -acF '"event": "key-result"' "$client_out")" -ge "$1" ]
        then
            settle
            return 0
        fi
        if ! kill -0 "$runner_pid" 2>/dev/null; then
            break
        fi
        i=$((i + 1))
        sleep 0.1
    done
    echo "FAIL: timed out waiting for key $1" >&2
    grep -a . "$client_out" | tail -20 >&2
    kill "$runner_pid" 2>/dev/null
    exit 1
}

# Past the watcher's debounce (300 ms, plus up to 250 ms of sd-event timer
# slack).
settle() {
    sleep 1.5
}

# $1 the engine.
reloads() {
    grep -acF "Engine changed on disk, reloading: $1" "$log" || true
}

typed 1
# 1. Replaced at once: both changes reach the engine as one.
mv "$engine" "$data_home/backup1"
mkdir "$engine"
write_engine "$engine" v2
settle
before_backup_edit="$(reloads moving)"
echo "// edited" >> "$data_home/backup1/index.js"
settle
after_backup_edit="$(reloads moving)"
typed 2
# 2. Replaced file by file, the manifest last, and the old one deleted
#    before the new one is made, then once more after.
mv "$engine" "$data_home/backup2"
rm -rf "$data_home/backup2"
mkdir "$engine"
settle
mv "$engine" "$data_home/backup2"
mkdir "$engine"
echo "// late" > "$data_home/backup2/index.js"
rm -rf "$data_home/backup2"
settle
write_index "$engine" v3
settle
typed 3
# The JS host reads a leading slash as the engine folder.
printf '{ "entry": "/index.js", "name": { "en": "Moving" } }\n' \
    > "$engine/manifest.json"
settle
typed 4
# 3. The folder in place now is the one watched.
write_index "$engine" v4
settle
typed 5
# 4. Replaced while typing, with an edit waiting for the session to end.
typed 6
write_index "$engine" unseen
settle
mv "$engine" "$data_home/backup3"
mkdir "$engine"
settle
typed 7
# Its entry lies in a subfolder.
mkdir "$engine/lib"
settle
write_index "$engine/lib" v5
settle
typed 8
printf '{ "entry": "lib/index.js", "name": { "en": "Moving" } }\n' \
    > "$engine/manifest.json"
settle
typed 9
# 5. Deleted, and a link to a folder still empty made at once. Its manifest
#    names an entry that is missing at first.
mkdir "$data_home/linked"
rm -rf "$engine"
ln -s "$data_home/linked" "$engine"
settle
typed 10
write_manifest "$data_home/linked"
settle
typed 11
missing_entry="$(grep -acF '“Moving” failed to load' "$client_out" || true)"
write_index "$data_home/linked" v6
settle
typed 12
failed_before="$(grep -acF 'no longer holds an engine' "$log" || true)"
# 6. Broken in place: its manifest is a link below the top level. The next
#    change fails the engine, one more finds it failed, and then the manifest
#    lands.
mkdir "$data_home/linked/dist"
mv "$data_home/linked/manifest.json" "$data_home/linked/dist/manifest.json"
ln -s dist/manifest.json "$data_home/linked/manifest.json"
settle
rm "$data_home/linked/dist/manifest.json"
settle
write_index "$data_home/linked" v7
settle
echo notes > "$data_home/linked/notes.txt"
settle
write_manifest "$data_home/linked/dist"
settle
typed 13
# 7. Replaced by an empty folder, and that by one whose table is written
#    slowly: what is there halfway would load, and the old folder's deletion
#    comes due along with the replacement.
rm "$engine"
mkdir "$engine"
echo notes > "$engine/notes.txt"
settle
typed 14
mv "$engine" "$data_home/backup4"
mkdir "$engine"
rm -rf "$data_home/backup4"
before_table="$(reloads moving)"
exec 3> "$engine/table.cin"
printf '%%chardef begin\na b\n' >&3
for row in c d e f g h i j k l m n o p q; do
    sleep 0.1
    printf 'b%s c\n' "$row" >&3
done
halfway_table="$(reloads moving)"
printf '%%chardef end\n' >&3
exec 3>&-
settle
touch "$marks/14"
wait "$runner_pid" || true

expect_equal() {
    if [ "$2" = "$3" ]; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        echo "      want: $3" >&2
        echo "      got:  $2" >&2
        failed=1
    fi
}

failed=0
expect_equal "an edit in the folder moved away reloads nothing" \
    "$after_backup_edit" "$before_backup_edit"
expect_equal "each folder put in place is typed with, and its edits too" \
    "$(sed -n 's/.*"event": "commit", "text": "\([^"]*\)".*/\1/p' \
        "$client_out" | paste -sd, -)" v1,v2,v2,v3,v4,v4,v4,v4,v5,v5,v6,v7,v7
expect_equal "a folder coming in is no failure" "$failed_before" 0
expect_equal "one that cannot load is reported" "$missing_entry" 1
expect_equal "a table still being written does not" \
    "$halfway_table" "$before_table"
expect_equal "a table put in place takes the engine over" \
    "$(grep -acF '"items": [{"label": "1 ", "text": "b"}]' "$client_out" || true)" 1

# A folder of the engine's name in another layer is not the engine's own: an
# empty one made right after an edit does not lose the edit, nor keep out a
# new version of the engine's folder, made before it or after, nor cut short
# the wait for one when it goes. For the user's own engine, one coming
# and going in the system layer is no change at all.
layer="$data_home/system/fcitx5/macishtype/engines/layered"
mkdir -p "$layer"
write_engine "$layer" v1
client_out=/tmp/fcitx5-macishtype-movedfolder-client2.log
log=/tmp/fcitx5-macishtype-movedfolder2.log
: > "$client_out"
: > "$log"
LANGUAGE= LANG=C LC_ALL=C LC_MESSAGES=C \
XDG_DATA_DIRS="$data_home/system:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
ISOLATED_LOG="$log" \
ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" layered a focusout "waitfile:$marks/layered" \
    refocus a focusout "waitfile:$marks/shadowed" refocus a focusout \
    "waitfile:$marks/slow" refocus a \
    > "$client_out" 2>&1 &
runner_pid=$!
shadow="$data_home/fcitx5/macishtype/engines/layered"
typed 1
write_index "$layer" v2
mkdir "$shadow"
settle
touch "$marks/layered"
while [ "$(grep -acF '"event": "focused-out"' "$client_out")" -lt 2 ]; do
    sleep 0.1
done
rmdir "$shadow"
settle
mv "$layer" "$data_home/backup5"
mkdir "$layer"
write_engine "$layer" v3
# Once the replacement is being waited for, and before it is quiet.
i=0
while ! grep -qF 'Engine folder replaced' "$log" && [ "$i" -lt 100 ]; do
    i=$((i + 1))
    sleep 0.01
done
mkdir "$shadow"
settle
touch "$marks/shadowed"
while [ "$(grep -acF '"event": "focused-out"' "$client_out")" -lt 3 ]; do
    sleep 0.1
done
mv "$layer" "$data_home/backup6"
mkdir "$layer"
write_manifest "$layer"
before_slow="$(reloads layered)"
exec 3> "$layer/data.txt"
for row in c d e f g h i j k l m n o p q; do
    sleep 0.1
    echo "$row" >&3
    [ "$row" != f ] || rmdir "$shadow"
done
during_slow="$(reloads layered)"
write_index "$layer" v4
exec 3>&-
settle
touch "$marks/slow"
wait "$runner_pid" || true
expect_equal "a folder going from another layer cuts no wait short" \
    "$during_slow" "$before_slow"
expect_equal "an edit outlives a folder made in another layer" \
    "$(sed -n 's/.*"event": "commit", "text": "\([^"]*\)".*/\1/p' \
        "$client_out" | paste -sd, -)" v1,v2,v3,v4

# The user's own engine, with an edit waiting for Update.
own="$data_home/fcitx5/macishtype/engines/owned"
mkdir -p "$own"
write_engine "$own" v1
client_out=/tmp/fcitx5-macishtype-movedfolder-client3.log
log=/tmp/fcitx5-macishtype-movedfolder3.log
: > "$client_out"
: > "$log"
LANGUAGE= LANG=C LC_ALL=C LC_MESSAGES=C \
XDG_DATA_DIRS="$data_home/system:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
ISOLATED_LOG="$log" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" owned \
    "setaddonopt:macishtype:AutoReloadEngines=False" a focusout \
    "waitfile:$marks/owned" refocus a > "$client_out" 2>&1 &
runner_pid=$!
typed 1
write_index "$own" v2
settle
mkdir "$data_home/system/fcitx5/macishtype/engines/owned"
settle
rmdir "$data_home/system/fcitx5/macishtype/engines/owned"
settle
touch "$marks/owned"
wait "$runner_pid" || true
expect_equal "a folder in another layer leaves an edit waiting for Update" \
    "$(sed -n 's/.*"event": "commit", "text": "\([^"]*\)".*/\1/p' \
        "$client_out" | paste -sd, -)" v1,v1

# An engine's storage goes with its folder: deleting the old one, at once or
# later, is not the engine's data being erased.
keeper="$data_home/fcitx5/macishtype/engines/keeper"
write_keeper() {
    cat > "$keeper/index.js" <<EOF
addEventListener("storage", (event) => {
  console.log("storage " + event.key + "=" + event.newValue);
});
export default class {
  handleKey(event) {
    if (event.key === "a") {
      localStorage.setItem("kept", "yes");
      event.commit("$1");
      return true;
    }
    return false;
  }
}
EOF
    write_manifest "$keeper"
}
mkdir -p "$keeper"
write_keeper k1
client_out=/tmp/fcitx5-macishtype-movedfolder-client4.log
log=/tmp/fcitx5-macishtype-movedfolder4.log
: > "$client_out"
: > "$log"
LANGUAGE= LANG=C LC_ALL=C LC_MESSAGES=C \
ISOLATED_LOG="$log" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" keeper a focusout \
    "waitfile:$marks/keeper1" refocus a focusout \
    "waitfile:$marks/keeper2" refocus a > "$client_out" 2>&1 &
runner_pid=$!
typed 1
printf 'outside' > "$keeper/_storage/localStorage_ext"
settle
mv "$keeper" "$data_home/keeper1"
mkdir "$keeper"
rm -rf "$data_home/keeper1"
settle
write_keeper k2
settle
touch "$marks/keeper1"
while [ "$(grep -acF '"event": "focused-out"' "$client_out")" -lt 2 ]; do
    sleep 0.1
done
settle
mv "$keeper" "$data_home/keeper2"
mkdir "$keeper"
settle
rm -rf "$data_home/keeper2"
settle
touch "$marks/keeper2"
wait "$runner_pid" || true
expect_equal "deleting the old folder erases none of the engine's data" \
    "$(sed -n 's/.*\[keeper\] \(storage .*\)/\1/p' "$log" | paste -sd, -)" \
    "storage ext=outside"
expect_equal "and the version loaded serves until the new one is in" \
    "$(sed -n 's/.*"event": "commit", "text": "\([^"]*\)".*/\1/p' \
        "$client_out" | paste -sd, -)" k1,k2,k2
[ "$failed" = 0 ] || exit 1
echo "Moved folder checks passed."
