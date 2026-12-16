#!/bin/sh
# The single reload notice, end to end. Every engine change since the user
# last dismissed it folds into one notification (replaced in place), each
# engine listed once with its latest change: an edit is announced when it is
# detected, naming the file, while a load failure or a removal is reported
# when it happens. The restart action appears whenever a restart would
# apply something — a drifted entry or a vanished folder — regardless of
# what this round changed. Alpha is the engine in use, so its edits apply
# only when the client's refocus deactivates the session; a manifest that
# stops parsing then counts as a load failure, and a rename gains the
# restart action at that point, even with the notice dismissed in between.
# Pressing the action restarts fcitx5, after which the entry finally carries
# the new name.
#
# The client impersonates the desktop notification daemon, so nothing here
# touches the user's session or their running fcitx5. Each step waits for
# fcitx5's coalesced publish (waitnotify) before the next mutation.
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

data_home="$(mktemp -d)"
trap 'rm -rf "$data_home"' EXIT

engines="$data_home/fcitx5/macishtype/engines"
alpha="$engines/alpha"
beta="$engines/beta"

write_manifest() {
    cat > "$1/manifest.json" <<EOF
{ "entry": "index.js", "name": { "en": "$2" },
  "candidateWindow": { "layoutDirection": "horizontal" } }
EOF
}

write_index() {
    cat > "$1/index.js" <<EOF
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

# Both folders exist before fcitx starts, so they are part of the startup
# baseline. Beta's name carries a markup character on purpose.
mkdir -p "$alpha" "$beta"
write_manifest "$alpha" "Alpha"
write_index "$alpha" a1
write_manifest "$beta" "Beta & Co"
write_index "$beta" b1

log=/tmp/fcitx5-macishtype-restartaction.log
client_out=/tmp/fcitx5-macishtype-restartaction-client.log
: > "$client_out"
: > "$log"
LANGUAGE= LANG=C LC_ALL=C LC_MESSAGES=C \
ISOLATED_LOG="$log" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" alpha \
    --notifications \
    a \
    waitnotify:1 \
    waitnotify:2 \
    waitnotify:3 \
    refocus \
    waitnotify:4 \
    closenotify \
    waitnotify:5 \
    waitnotify:6 \
    waitnotify:7 \
    a \
    waitnotify:8 \
    closenotify \
    refocus \
    waitnotify:9 \
    iminfo \
    invokeaction:restart \
    'waitlog:2:Service name change: org.fcitx.Fcitx5' \
    iminfo \
    > "$client_out" 2>&1 &
runner_pid=$!

wait_for() {
    i=0
    while [ "$i" -lt 400 ]; do
        if grep -qF "$1" "$client_out"; then
            return 0
        fi
        if ! kill -0 "$runner_pid" 2>/dev/null; then
            break
        fi
        i=$((i + 1))
        sleep 0.1
    done
    echo "FAIL: timed out waiting for: $1" >&2
    grep -a . "$client_out" | tail -20 >&2
    kill "$runner_pid" 2>/dev/null
    exit 1
}

# 1. Burst: two engines edited back to back must coalesce into ONE notice.
wait_for '"text": "a1"}'
write_index "$alpha" a2
write_index "$beta" b2
# 2. Alpha again: it moves to the tail, and the notice is replaced in place.
wait_for '"event": "notify-count", "count": 1}'
write_index "$alpha" a3
# 3. Alpha's manifest stops parsing: announced as an edit, then a load
#    failure (the entry is never loaded against a stale manifest) once the
#    refocus deactivates the session holding the reload back.
wait_for '"event": "notify-count", "count": 2}'
printf '{ "entry": "index.js", "name": {\n' > "$alpha/manifest.json"
# 4. The user dismissed the notice; fixing the manifest starts a fresh one
#    through the failed-engine retry path.
wait_for '"event": "notify-closed"'
write_manifest "$alpha" "Alpha"
write_index "$alpha" a4
# 5. Beta's folder vanishes: its entry is parked, which alone warrants the
#    restart action (no entry field has drifted yet).
wait_for '"event": "notify-count", "count": 5}'
rm -rf "$beta"
# 6. Beta returns: no longer parked, so the action goes away again.
wait_for '"event": "notify-count", "count": 6}'
mkdir -p "$beta"
write_manifest "$beta" "Beta & Co"
write_index "$beta" b3
# 7. Alpha, back in use, is renamed: the drifted entry is known once the
#    refocus applies the reload, and warrants the action on its own — in a
#    fresh notice holding just the restart, since the user dismissed the
#    one that announced the edit.
wait_for '"text": "a4"}'
write_manifest "$alpha" "Alpha Renamed"
write_index "$alpha" a5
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

notify_line() {
    printf '%s\n' "$out" | grep -aF '"event": "notify"' | sed -n "${1}p"
}

body_of() {
    notify_line "$1" | sed 's/.*"body": "//; s/", "actions".*//'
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

expect_body() {
    expect_equal "$2" "$(body_of "$1")" "$3"
}

# The file a change names depends on how the watcher batched the writes,
# so the later steps compare bodies with it masked.
shape_of() {
    body_of "$1" | sed 's/a change to [^;]*;/a change to *;/g'
}

expect_shape() {
    expect_equal "$2" "$(shape_of "$1")" "$3"
}

updated() {
    printf '“%s” engine updated · Detected a change to %s; reloading automatically.' \
        "$1" "$2"
}

expect_equal "nine changes across two engines produced nine notices" \
    "$(printf '%s\n' "$out" | grep -acF '"event": "notify"' || true)" 9

# Either order: the two debounce timers fire within a few milliseconds.
body1="$(body_of 1)"
case "$body1" in
"$(updated Alpha index.js)\n$(updated 'Beta &amp; Co' index.js)" | \
"$(updated 'Beta &amp; Co' index.js)\n$(updated Alpha index.js)")
    echo "PASS: a burst of two edits coalesces into one notice, names escaped" ;;
*)
    echo "FAIL: burst body was '$body1'" >&2
    exit 1 ;;
esac
check "an edit carries no restart action" "$(notify_line 1)" \
    '"actions": []'
check "the notice never times out" "$(notify_line 1)" '"timeout": 0'
check "several lines take the neutral summary" "$(notify_line 1)" \
    '"summary": "Engine status changed"'

expect_body 2 "an engine changed again moves to the tail" \
    "$(updated 'Beta &amp; Co' index.js)\n$(updated Alpha index.js)"
id1="$(notify_line 1 | sed 's/.*"id": //; s/}.*//')"
check "the second notice replaces the first in place" "$(notify_line 2)" \
    "\"replaces\": $id1,"

expect_body 3 "the edit under the session in use is announced with its file" \
    "$(updated 'Beta &amp; Co' index.js)\n$(updated Alpha manifest.json)"

expect_body 4 "an unparsable manifest is a load failure at the refocus" \
    "$(updated 'Beta &amp; Co' index.js)\n“Alpha” failed to load · See the fcitx5 log for details"

check "a lone edit names the engine in the summary" "$(notify_line 5)" \
    '"summary": "“Alpha” engine updated"'
expect_shape 5 "a repaired manifest reloads and starts the next round from scratch" \
    "Detected a change to *; reloading automatically."
check "the fresh round is a new notification" "$(notify_line 5)" \
    '"replaces": 0,'

expect_shape 6 "a vanished folder joins the notice and calls for a restart" \
    "$(updated Alpha '*')\n“Beta &amp; Co” removed from disk · Restore the folder to recover\nRestart fcitx5 to update the input method list"
check "a parked entry alone offers the restart action" "$(notify_line 6)" \
    '"restart", "Restart Now"'

expect_shape 7 "the restored folder is announced as an edit" \
    "$(updated Alpha '*')\n$(updated 'Beta &amp; Co' '*')"
check "with nothing parked the action is withdrawn" "$(notify_line 7)" \
    '"actions": []'

expect_shape 8 "a rename under the session in use waits for its reload" \
    "$(updated 'Beta &amp; Co' '*')\n$(updated Alpha '*')"
check "the pending rename offers no restart yet" "$(notify_line 8)" \
    '"actions": []'

expect_body 9 "the applied rename calls for a restart on its own" \
    "Restart fcitx5 to update the input method list"
check "a dismissed round gets a fresh notice for it" "$(notify_line 9)" \
    '"replaces": 0,'
check "a drifted entry offers the restart action" "$(notify_line 9)" \
    '"restart", "Restart Now"'

expect_equal "the entry stays frozen until the action restarts fcitx5" \
    "$(printf '%s\n' "$out" | grep -aF '"event": "iminfo"' |
        sed 's/.*"name": "//; s/".*//' | paste -sd, -)" \
    "Alpha,Alpha Renamed"

restarts="$(printf '%s\n' "$flog" | grep -acF "MacishType " || true)"
if [ "$restarts" -ge 2 ]; then
    echo "PASS: fcitx5 came back up (addon loaded $restarts times)"
else
    echo "FAIL: addon loaded $restarts time(s), expected a restart" >&2
    exit 1
fi
check "the restart requirement is logged" "$flog" \
    'Entry fields changed, restart fcitx5 to update the input method list: alpha'

echo "Reload notice checks passed."
