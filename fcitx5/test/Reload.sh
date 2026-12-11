#!/bin/sh
# Hot reload: editing an engine data file while fcitx5 runs takes effect
# once no context has the engine active — at once when none does, otherwise
# when the last one deactivates, so the session being typed in keeps the old
# engine.
# Builds a scratch engine from the repo's example engine, in an isolated
# user data layer so the developer's real engine folders are never touched.
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

data_home="$(mktemp -d)"
# A failed run can leave a directory without permissions behind.
trap 'chmod -R u+rwx "$data_home" || :; rm -rf "$data_home"' EXIT
fixture="$data_home/fcitx5/macishtype/engines/reloadtest"
mkdir -p "$fixture"
cp "$root/../engines/example/index.js" "$fixture/"
# A minimal manifest (no settings / intendedLanguage) keeps this test on the
# hot-reload path without associated mode intercepting the single-char commit.
printf '{ "entry": "index.js", "name": "Reload Test" }\n' > "$fixture/manifest.json"
printf 'hi 甲,乙\n' > "$fixture/demo.txt"

# The client types hi+space with idle gaps. During the first gap the shell
# writes a file the engine never read — reloads are scoped to the engine's
# tracked files, so nothing may happen while the client outwaits the
# watcher's debounce. During the second it rewrites demo.txt (tracked via
# fetch) under the still-focused context, whose session keeps the old table
# until the refocus deactivates it; the client resumes once the reloaded
# table is in. The third comes after switching to the keyboard, which leaves
# no context with the engine activated, so that edit reloads on the spot;
# the engine loads afresh when the client switches back. h=104:43 i=105:31
# space=32:65.
log_file=/tmp/fcitx5-macishtype-reload.log
client_out=/tmp/fcitx5-macishtype-reload-client.log
: > "$client_out"
ISOLATED_LOG="$log_file" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" \
    reloadtest \
    104:43 105:31 32:65 "waitfile:$fixture/notes.txt" sleep:700 \
    104:43 105:31 32:65 \
    'waitlog:1:reload deferred while a session has it active: reloadtest' \
    104:43 105:31 32:65 refocus 'waitlog:2:demo.txt loaded' \
    104:43 105:31 32:65 switchim:keyboard-us \
    'waitlog:2:reloading: reloadtest' \
    switchim:macishtype-reloadtest 'waitlog:3:demo.txt loaded' \
    104:43 105:31 32:65 > "$client_out" &
client=$!

# $1 the file to watch, $2 a line in it, $3 how many of them to wait for.
wait_for() {
    i=0
    while [ "$i" -lt 300 ]; do
        if [ "$(grep -cF "$2" "$1")" -ge "$3" ]; then
            return 0
        fi
        if ! kill -0 "$client" 2>/dev/null; then
            break
        fi
        i=$((i + 1))
        sleep 0.1
    done
    echo "FAIL: timed out waiting for: $2 x$3" >&2
    tail -20 "$1" >&2
    kill "$client" 2>/dev/null
    exit 1
}

# $1 description, $2 the count seen, $3 the count expected.
expect_count() {
    if [ "$2" -eq "$3" ]; then
        echo "PASS: $1"
    else
        echo "FAIL: $1 (saw $2)" >&2
        grep 'macishtype' "$log_file" | tail -20 >&2
        [ -z "$client" ] || kill "$client" 2>/dev/null
        exit 1
    fi
}

# $1 a fixed string; how many lines of the fcitx5 log hold it.
log_count() {
    grep -cF "$1" "$log_file" || true
}

# Each gap opens with the commit before it.
wait_for "$client_out" '{"event": "commit", "text": "甲"}' 1
printf 'not read by the engine\n' > "$fixture/notes.txt"
wait_for "$client_out" '{"event": "commit", "text": "甲"}' 2
printf 'hi 丙,丁\n' > "$fixture/demo.txt"
wait_for "$client_out" '"event": "im-switched-away"' 1
printf 'hi 戊,己\n' > "$fixture/demo.txt"
# Reaped, so its pid may be reused: nothing may signal it any more.
wait $client
client=
output="$(cat "$client_out")"

check() {
    if printf '%s\n' "$output" | grep -qF "$2"; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        printf '%s\n' "$output" >&2
        exit 1
    fi
}

check "typing before the edit uses the old table" \
    '{"event": "commit", "text": "甲"}'
check "typing after the refocus uses the reloaded table" \
    '{"event": "commit", "text": "丙"}'

expect_count "the session in use keeps the old table past the edit" \
    "$(printf '%s\n' "$output" | grep -cF '"text": "甲"' || true)" 3
check "an edit with no session on the engine applies at once" \
    '{"event": "commit", "text": "戊"}'
expect_count "only the edit under a session in use was deferred" \
    "$(log_count 'reload deferred while a session has it active: reloadtest')" 1

expect_count "each tracked edit reloaded once, the untracked one never" \
    "$(log_count 'reloading: reloadtest')" 2

# Second engine: fetches a dotfile that exists and files it cannot read,
# and logs what it got on every load. The shell edits the dotfile, makes
# each unreadable file readable in turn, and edits files in directories that
# became reachable; every step must reload the engine exactly once. Moving a
# directory out again and editing it there must not, and neither may writing
# into the engine's own _storage folder; a _storage folder nested deeper is
# engine content like any other. Last, two targets turn up at once while the
# engine is active, deferring the reload; a file the engine never read,
# written while it waits, must not defer it again.
fixture="$data_home/fcitx5/macishtype/engines/reloadmissing"
mkdir -p "$fixture"
printf '{ "entry": "index.js", "name": "Reload Missing Test" }\n' \
    > "$fixture/manifest.json"
cat > "$fixture/index.js" <<'JS'
const names = [
  '.hidden.txt', 'late.txt', 'later/sub.txt', 'linked.txt', 'moved/data.txt',
  'blocked/x.txt', 'folder.txt', 'escaped.txt', 'walked/_storage/x.txt',
  'nested/_storage/x.txt', 'private.txt', 'locked/x.txt',
  'nosearch/sub/x.txt', 'deferred/a.txt', 'deferred/b.txt',
];
Promise.all(names.map((name) => fetch(`./${name}`)
  .then((response) => response.text())
  .then((text) => `${name}=${text.trim()}`, () => `${name}=missing`)))
  .then((parts) => console.info(`fetch state: ${parts.join(' ')}`));
export default class { handleKey() { return false; } }
JS
printf 'one\n' > "$fixture/.hidden.txt"
# A file where the fetch expects a directory.
printf 'file\n' > "$fixture/blocked"
# A directory where the fetch expects a file.
mkdir "$fixture/folder.txt"
# A symlink out of the folder, to a file that exists: a dangling one would
# fail as missing rather than as an escape.
printf 'outside\n' > "$data_home/outside.txt"
ln -s "$data_home/outside.txt" "$fixture/escaped.txt"
# The initial walk meets walked/_storage; nested/_storage turns up later, as an
# event in a watched folder.
mkdir -p "$fixture/walked/_storage"
mkdir "$fixture/nested"

# Permissions do not stop root (the CI container), so the steps that lift
# them only run where they bite.
printf 'probe\n' > "$data_home/probe"
chmod 000 "$data_home/probe"
if cat "$data_home/probe" > /dev/null 2>&1; then
    permission_steps=0
else
    permission_steps=5
    printf 'private\n' > "$fixture/private.txt"
    chmod 000 "$fixture/private.txt"
    mkdir "$fixture/locked"
    printf 'locked\n' > "$fixture/locked/x.txt"
    chmod 000 "$fixture/locked"
    # Listable but not enterable: its own watch takes, its subdirectory's
    # does not.
    mkdir -p "$fixture/nosearch/sub"
    printf 'nosearch\n' > "$fixture/nosearch/sub/x.txt"
    chmod 644 "$fixture/nosearch"
fi
rm -f "$data_home/probe"
loads=$((13 + permission_steps))

log_file=/tmp/fcitx5-macishtype-reload-missing.log
# The shell polls this log before fcitx5 starts and truncates it.
: > "$log_file"
: > "$client_out"
# Switching to the keyboard leaves no context with the engine activated, so
# each change reloads on the spot; the client switches back to load it and
# logs its state, then away again for the next step.
set -- switchim:keyboard-us
i=1
while [ "$i" -lt "$loads" ]; do
    set -- "$@" "waitlog:$i:reloading: reloadmissing" \
        switchim:macishtype-reloadmissing \
        "waitlog:$((i + 1)):fetch state:" switchim:keyboard-us
    i=$((i + 1))
done
# The last step keeps the engine active until the shell has seen the watcher
# pass over the file the engine never read.
set -- "$@" switchim:macishtype-reloadmissing \
    "waitfile:$data_home/cue" switchim:keyboard-us \
    "waitlog:$loads:reloading: reloadmissing" \
    switchim:macishtype-reloadmissing "waitlog:$((loads + 1)):fetch state:"
ISOLATED_LOG="$log_file" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" reloadmissing "$@" > "$client_out" &
client=$!

hidden=one late=missing sub=missing linked=missing moved=missing
blocked=missing folder=missing escaped=missing walked=missing
nested=missing private=missing locked=missing nosearch=missing
deferred=missing

# $1 description, $2 load count; the expected state comes from the
# variables above.
check_state() {
    wait_for "$log_file" 'fetch state:' "$2"
    state="$(grep -F 'fetch state:' "$log_file" | tail -1)"
    expected="fetch state: .hidden.txt=$hidden late.txt=$late"
    expected="$expected later/sub.txt=$sub linked.txt=$linked"
    expected="$expected moved/data.txt=$moved blocked/x.txt=$blocked"
    expected="$expected folder.txt=$folder escaped.txt=$escaped"
    expected="$expected walked/_storage/x.txt=$walked"
    expected="$expected nested/_storage/x.txt=$nested private.txt=$private"
    expected="$expected locked/x.txt=$locked nosearch/sub/x.txt=$nosearch"
    expected="$expected deferred/a.txt=$deferred deferred/b.txt=$deferred"
    case "$state" in
    *"$expected")
        echo "PASS: $1" ;;
    *)
        echo "FAIL: $1" >&2
        echo "  got: $state" >&2
        kill "$client" 2>/dev/null
        exit 1 ;;
    esac
}

check_state "missing fetch targets load as missing" 1
printf 'two\n' > "$fixture/.hidden.txt"
hidden=two
check_state "editing a fetched dotfile reloads" 2
printf 'late\n' > "$fixture/late.txt"
late=late
check_state "creating a missing fetch target reloads" 3
mkdir "$fixture/later"
printf 'sub\n' > "$fixture/later/sub.txt"
sub=sub
check_state "creating a missing target in a new directory reloads" 4
# The symlink's target is an untracked file, so writing it reloads nothing.
printf 'target\n' > "$fixture/target.txt"
sleep 0.7
ln -s target.txt "$fixture/linked.txt"
linked=target
check_state "creating a missing target as a symlink reloads" 5
mkdir -p "$data_home/staging/moved"
printf 'moved\n' > "$data_home/staging/moved/data.txt"
mv "$data_home/staging/moved" "$fixture/moved"
moved=moved
check_state "moving in a directory with a missing target reloads" 6
printf 'edited\n' > "$fixture/moved/data.txt"
moved=edited
check_state "editing a file in a moved-in directory reloads" 7
# A stray reload here would log a state that fails the next check.
mv "$fixture/moved" "$data_home/staging/gone"
sleep 0.7
printf 'outside\n' > "$data_home/staging/gone/data.txt"
sleep 0.7
rm "$fixture/blocked"
mkdir "$fixture/blocked"
printf 'x\n' > "$fixture/blocked/x.txt"
moved=missing blocked=x
check_state "a directory replacing a blocking file reloads" 8
rmdir "$fixture/folder.txt"
printf 'folder\n' > "$fixture/folder.txt"
folder=folder
check_state "a file replacing a fetched directory reloads" 9
# Removed first: writing to the symlink would land outside the folder.
rm "$fixture/escaped.txt"
printf 'inside\n' > "$fixture/escaped.txt"
escaped=inside
check_state "a file replacing a symlink out of the folder reloads" 10
printf 'walked\n' > "$fixture/walked/_storage/x.txt"
walked=walked
check_state "creating a missing target in a nested _storage folder reloads" 11
mkdir "$fixture/nested/_storage"
printf 'nested\n' > "$fixture/nested/_storage/x.txt"
nested=nested
check_state "a new nested _storage folder with a missing target reloads" 12
printf 'edited\n' > "$fixture/nested/_storage/x.txt"
nested=edited
check_state "editing a file in a new nested _storage folder reloads" 13
# Were the watcher to pass these on, the reload policy would log ignoring them.
ignored='Ignoring untracked file change(s) in reloadmissing'
ignores="$(log_count "$ignored")"
mkdir -p "$fixture/_storage"
printf 'value' > "$fixture/_storage/localStorage_key"
sleep 0.7
expect_count "the engine folder's own _storage is not watched for reloads" \
    "$(log_count "$ignored")" "$ignores"
if [ "$permission_steps" -gt 0 ]; then
    chmod 644 "$fixture/private.txt"
    private=private
    check_state "making an unreadable fetched file readable reloads" 14
    chmod 755 "$fixture/locked"
    locked=locked
    check_state "opening a directory that blocked a fetch reloads" 15
    printf 'edited\n' > "$fixture/locked/x.txt"
    locked=edited
    check_state "editing a file in an opened directory reloads" 16
    chmod 755 "$fixture/nosearch"
    nosearch=nosearch
    check_state "making a listable directory enterable reloads" 17
    printf 'edited\n' > "$fixture/nosearch/sub/x.txt"
    nosearch=edited
    check_state "editing below a directory made enterable reloads" 18
else
    echo "SKIP: permission steps (permissions do not apply to this user)"
fi
deferral='reload deferred while a session has it active: reloadmissing'
wait_for "$client_out" '"to": "macishtype-reloadmissing"' "$loads"
deferrals="$(log_count "$deferral")"
ignores="$(log_count "$ignored")"
mkdir "$data_home/staging/deferred"
printf 'deferred\n' > "$data_home/staging/deferred/a.txt"
printf 'deferred\n' > "$data_home/staging/deferred/b.txt"
mv "$data_home/staging/deferred" "$fixture/deferred"
wait_for "$log_file" "$deferral" $((deferrals + 1))
printf 'not read by the engine\n' > "$fixture/notes.txt"
# The move itself names no file the engine read, so it was ignored too, before
# the recheck behind it found the targets.
wait_for "$log_file" "$ignored" $((ignores + 2))
: > "$data_home/cue"
deferred=deferred
check_state "targets turning up under an active session reload once" \
    $((loads + 1))
wait $client
client=

expect_count "each step reloaded exactly once" \
    "$(log_count 'reloading: reloadmissing')" "$loads"
expect_count "an unread file written while the reload waits does not count" \
    "$(log_count "$deferral")" $((deferrals + 1))

# Third engine, never loaded, its folder a symlink to one kept elsewhere: the
# watcher names its files under the real folder, and an edit to its manifest
# reloads it all the same.
linked="$data_home/elsewhere/reloadlinked"
mkdir -p "$linked"
printf '{ "entry": "index.js", "name": "Reload Linked Test" }\n' \
    > "$linked/manifest.json"
printf 'export default class { handleKey() { return false; } }\n' \
    > "$linked/index.js"
ln -s "$linked" "$data_home/fcitx5/macishtype/engines/reloadlinked"
log_file=/tmp/fcitx5-macishtype-reload-linked.log
: > "$log_file"
: > "$client_out"
ISOLATED_LOG="$log_file" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" reloadtest "waitfile:$data_home/linked-edited" \
    'waitlog:1:reloading: reloadlinked' > "$client_out" &
client=$!
wait_for "$client_out" '"event": "im-switched"' 1
printf '{ "entry": "index.js", "name": "Reload Linked Test", "label": "L" }\n' \
    > "$linked/manifest.json"
: > "$data_home/linked-edited"
wait "$client" || true
client=
expect_count "an edit to an unloaded engine behind a symlink reloads it" \
    "$(log_count 'reloading: reloadlinked')" 1

# Fourth engine, never loaded either, its entry a symlink to a file further
# in: the watcher names that file, and an edit to it reloads the engine.
entrylinked="$data_home/fcitx5/macishtype/engines/reloadentrylinked"
mkdir -p "$entrylinked/src"
printf '{ "entry": "index.js", "name": "Reload Entry Linked Test" }\n' \
    > "$entrylinked/manifest.json"
printf 'export default class { handleKey() { return false; } }\n' \
    > "$entrylinked/src/main.js"
ln -s src/main.js "$entrylinked/index.js"
log_file=/tmp/fcitx5-macishtype-reload-entry-linked.log
: > "$log_file"
: > "$client_out"
ISOLATED_LOG="$log_file" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" reloadtest \
    "waitfile:$data_home/entry-linked-edited" \
    'waitlog:1:reloading: reloadentrylinked' > "$client_out" &
client=$!
wait_for "$client_out" '"event": "im-switched"' 1
printf 'export default class { handleKey() { return true; } }\n' \
    > "$entrylinked/src/main.js"
: > "$data_home/entry-linked-edited"
wait "$client" || true
client=
expect_count "an edit through an unloaded engine's symlinked entry reloads it" \
    "$(log_count 'reloading: reloadentrylinked')" 1
echo "Hot reload checks passed."
