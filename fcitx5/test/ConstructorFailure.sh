#!/bin/sh
# An engine whose constructor throws: the context shows the load-failure
# prompt, and the constructor runs again only at the context's next activate
# or after the engine reloads, never once per key event. A constructor the
# watchdog had to stop is not retried at all until the engine reloads. The
# assertions count log lines, so RunContractTests.py does NOT parse this
# file.
set -e

root="$(cd "$(dirname "$0")/.." && pwd)"
[ -n "$MACISHTYPE_TEST_INSTALLED" ] || make -s -C "$root" dev-install > /dev/null

log=/tmp/fcitx5-macishtype-constructor.log
client_out=/tmp/fcitx5-macishtype-constructor-client.log

# English prompt text regardless of the developer's locale.
export LANGUAGE= LANG=C LC_ALL=C LC_MESSAGES=C

check() {
    if eval "$2"; then
        echo "PASS: $1"
    else
        echo "FAIL: $1" >&2
        tail -20 "$client_out" >&2
        grep -F 'EngineHost.cpp' "$log" | tail -20 >&2
        exit 1
    fi
}

prompt='"text": "Engine load failed"'

# a=97:38 b=98:56
ISOLATED_LOG="$log" "$root/test/Isolated.sh" ctorthrowfixture \
    97:38 98:56 refocus 97:38 98:56 > "$client_out"
check "keys on a failed constructor show the load-failure prompt" \
    "grep -qF '$prompt' '$client_out'"
check "the constructor runs once per activate, not per key event" \
    "[ \$(grep -cF 'Engine constructor threw: Error: boom from constructor' '$log') -eq 2 ]"

# The loop runs in the constructor itself, or in a microtask it queued. The
# client prints preedits only while it pumps; waitevent: puts the first
# prompt ahead of the refocused line.
for fixture in ctorloopfixture ctorjobloopfixture; do
    ISOLATED_LOG="$log" "$root/test/Isolated.sh" "$fixture" \
        97:38 'waitevent:1:Engine load failed' refocus 97:38 98:56 \
        > "$client_out"
    check "$fixture: keys after the timeout show the load-failure prompt" \
        "[ \$(sed -n '/refocused/,\$p' '$client_out' | grep -cF '$prompt') -ge 1 ]"
    check "$fixture: the constructor is not retried at the next activate" \
        "[ \$(grep -cF 'Watchdog: terminating $fixture' '$log') -eq 1 ]"
done

# Reload recovery: the context stays focused while the constructor is fixed
# on disk, and its next key constructs on the reloaded engine.
data_home="$(mktemp -d)"
trap 'rm -rf "$data_home"' EXIT
engine="$data_home/fcitx5/macishtype/engines/ctorreloadtest"
mkdir -p "$engine"
printf '{ "entry": "index.js", "name": "Constructor Reload Test" }\n' \
    > "$engine/manifest.json"
cp "$root/test/fixtures/share/fcitx5/macishtype/engines/ctorthrowfixture/index.js" \
    "$engine/"
# Emptied up front: the background redirect opens the file only after the
# fork, and wait_for must not see the previous run's prompt.
: > "$client_out"
ISOLATED_LOG="$log" ISOLATED_DATA_HOME="$data_home" \
    "$root/test/Isolated.sh" ctorreloadtest \
    97:38 'waitlog:1:reloading: ctorreloadtest' 97:38 > "$client_out" &
runner_pid=$!

wait_for() {
    i=0
    while [ "$i" -lt 300 ]; do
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

wait_for "$prompt"
cat > "$engine/index.js" <<'EOF'
export default class {
  handleKey(event) {
    if (event.code === "KeyA") {
      event.commit("ok");
      return true;
    }
    return false;
  }
}
EOF
if ! wait "$runner_pid"; then
    echo "FAIL: the client did not finish after the reload" >&2
    tail -20 "$client_out" >&2
    exit 1
fi
check "a reload lets the still-focused context construct again" \
    "grep -qF '{\"event\": \"commit\", \"text\": \"ok\"}' '$client_out'"
check "the failed constructor did not run again before the reload" \
    "[ \$(grep -cF 'Engine constructor threw' '$log') -eq 1 ]"
echo "Constructor failure checks passed."
