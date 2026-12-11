#!/bin/sh
# Storage events: an external write into an engine's storage raises the
# contract's storage event, while the engine's own writes stay silent. The
# fixture engine sits in the system XDG layer, so this also exercises the
# layer rule that routes its storage to XDG_STATE_HOME instead of the
# (read-only in production) engine folder. A second run covers a user-layer
# engine, whose storage lives inside its folder, while that folder is removed,
# and a third one a reload that unloads an engine no context has activated.
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

state_dir="$(mktemp -d)"
data_home="$(mktemp -d)"
trap 'rm -rf "$state_dir" "$data_home"' EXIT
storage_dir="$state_dir/fcitx5/macishtype/fixture"

# Starts a client run in the background, logging to files named after $1;
# wait_for and check read the current run's log_file and client_out.
start_client() {
    log_file="/tmp/fcitx5-macishtype-$1.log"
    client_out="/tmp/fcitx5-macishtype-$1-client.log"
    shift
    : > "$client_out"
    ISOLATED_LOG="$log_file" ISOLATED_STATE_HOME="$state_dir" \
    ISOLATED_DATA_HOME="$data_home" \
        "$root/test/Isolated.sh" "$@" > "$client_out" &
    client=$!
}

# The client activates the fixture (whose activate() writes key "own") and
# idles past the watcher's debounce, then presses digit5=53:14, which the
# fixture leaves unhandled, as the shell's cue to drop key "ext" plus a
# foreign file into the storage directory. It waits for the dispatched event,
# then idles once more so any event that should not exist would surface. Key
# files carry the cross-platform localStorage_ prefix.
start_client storage fixture sleep:600 53:14 \
    'waitlog:1:storage-event ext=external' sleep:500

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

wait_for '"keyval": 53'
printf 'external' > "$storage_dir/localStorage_ext"
printf 'not a key file' > "$storage_dir/foreign"
wait $client

check() {
    if eval "$2"; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        grep -E 'storage|fixture' "$log_file" | tail -20 >&2
        exit 1
    fi
}

check "self-write lands in the XDG state storage" \
    "[ -f '$storage_dir/localStorage_own' ]"
check "external write dispatches a storage event" \
    "grep -qF 'storage-event ext=external' '$log_file'"
check "the engine's own write does not echo back" \
    "! grep -qF 'storage-event own' '$log_file'"
check "the external write is the only dispatched event" \
    "[ \$(grep -cF 'storage-event' '$log_file') -eq 1 ]"

# Removing a user-layer engine folder deletes its _storage keys, and the
# engine stays loaded through the watcher's debounce, so the deleted key
# raises a storage event. The engine's once listener re-adds itself inside
# that dispatch, which arms the storage watch again; arming it must not bring
# the folder back holding only _storage, or the host keeps it as an engine
# without a manifest instead of noticing the removal.
engine_dir="$data_home/fcitx5/macishtype/engines/storageFixture"
mkdir -p "$engine_dir"
cat > "$engine_dir/manifest.json" <<'EOF'
{ "entry": "index.js", "name": { "en": "Storage Fixture" } }
EOF
cat > "$engine_dir/index.js" <<'EOF'
const onStorage = (event) => {
  console.log(`storage-event ${event.key}`);
  addEventListener("storage", onStorage, { once: true });
};
addEventListener("storage", onStorage, { once: true });
export default class {
  activate() {
    localStorage.setItem("seed", "1");
  }
  handleKey() {
    return false;
  }
}
EOF

# Same cue as above: digit5 tells the shell to remove the folder once the
# activation write has settled past the debounce. The client then waits until
# the re-armed watch has been skipped and the removal noticed.
start_client storage-gone storageFixture sleep:600 53:14 \
    'waitlog:1:Not watching the storage of storageFixture' \
    'waitlog:1:Engine folder removed: storageFixture'

wait_for '"keyval": 53'
rm -rf "$engine_dir"
wait $client

check "the removed folder's deleted key reaches the engine's listener" \
    "grep -qF '[storageFixture] storage-event seed' '$log_file'"
check "the removed folder stays gone" "[ ! -e '$engine_dir' ]"

# A reload while no context has the engine activated unloads it and leaves
# loading to the next session; its storage watch goes with it rather than
# feeding events to an engine that is not there.
engine_dir="$data_home/fcitx5/macishtype/engines/storageIdle"
mkdir -p "$engine_dir"
cat > "$engine_dir/manifest.json" <<'EOF'
{ "entry": "index.js", "name": { "en": "Storage Idle" } }
EOF
cat > "$engine_dir/index.js" <<'EOF'
addEventListener("storage", () => {});
export default class {
  handleKey() {
    return false;
  }
}
EOF

# The client leaves the engine for the keyboard, then presses digit5 as the
# shell's cue to edit the entry, which reloads the engine at once.
start_client storage-idle storageIdle sleep:600 switchim:keyboard-us 53:14 \
    'waitlog:1:Engine changed on disk, reloading: storageIdle' sleep:500

wait_for '"keyval": 53'
printf '\n' >> "$engine_dir/index.js"
wait $client

check "the engine's storage watch is armed while it is loaded" \
    "grep -qF 'Watching the storage of storageIdle' '$log_file'"
check "an idle reload stops watching the unloaded engine's storage" \
    "sed -n '/reloading: storageIdle/,\$p' '$log_file' | grep -qF 'Stopped watching the storage of storageIdle'"
echo "Storage event checks passed."
