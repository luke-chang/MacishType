#!/bin/sh
# Restarts the live fcitx5 with $1 as its FCITX_ADDON_DIRS; $2 is the dev
# install's addon directory. A non-empty LOG_DEBUG turns on per-key Debug
# logging for the new instance.
#
# An fcitx5 that kwin launched holds the Wayland input-method connection kwin
# handed it, so `fcitx5 -r` cannot take over its bus name. kwin relaunches an
# input method that dies abnormally, so that instance gets SIGKILL instead
# (SIGTERM is a clean exit, which kwin leaves down). The relaunched instance
# inherits kwin's environment, not this script's.
set -u
addon_dirs=$1
user_lib=$2
log_rule=macishtype=5
uid=$(id -u)

# Only kwin's own child counts: the test harness runs further fcitx5
# instances under this uid, each on its own session bus.
kwin=$(pgrep -d, -x -u "$uid" kwin_wayland)
pid=
if [ -n "$kwin" ]; then
    pid=$(pgrep -x -u "$uid" -P "$kwin" fcitx5)
fi

if [ -z "$pid" ]; then
    set -x
    FCITX_ADDON_DIRS="$addon_dirs" exec systemd-cat -t fcitx5 \
        fcitx5 -rd ${LOG_DEBUG:+--verbose "$log_rule"}
fi

if [ -f "$user_lib/libmacishtype.so" ] &&
    ! tr '\0' '\n' < "/proc/$pid/environ" |
        grep -qxF "FCITX_ADDON_DIRS=$addon_dirs"; then
    echo "kwin launched fcitx5 without FCITX_ADDON_DIRS=$addon_dirs" >&2
    echo "and would relaunch it the same way, so the dev install would not" >&2
    echo "load. Run \`make dev-env\` and log in again." >&2
    exit 1
fi

# A kill skips fcitx5's exit-time save, so ask for one first; without it
# everything since the last autosave (user dictionaries, profile edits) is
# lost.
if ! busctl --user --auto-start=no call org.fcitx.Fcitx5 /controller \
    org.fcitx.Fcitx.Controller1 Save > /dev/null; then
    echo "fcitx5 did not save; changes since its last autosave are lost." >&2
fi
echo "Killing fcitx5 (pid $pid) for kwin to relaunch"
kill -KILL "$pid" || exit 1
tries=0
while new=$(pgrep -x -u "$uid" -P "$kwin" fcitx5); [ -z "$new" ] || [ "$new" = "$pid" ]; do
    tries=$((tries + 1))
    if [ "$tries" -gt 50 ]; then
        echo "kwin did not relaunch fcitx5 (it gives up on an input method" >&2
        echo "that keeps crashing). Log out and back in to get it back." >&2
        exit 1
    fi
    sleep 0.1
done
echo "kwin relaunched fcitx5 (pid $new)"

[ -n "${LOG_DEBUG:-}" ] || exit 0
# Until the new instance owns the bus name, a call that may auto-start would
# have DBus activation launch a second fcitx5 outside kwin.
tries=0
until busctl --user --auto-start=no call org.fcitx.Fcitx5 /controller \
    org.fcitx.Fcitx.Controller1 SetLogRule s "$log_rule" > /dev/null 2>&1; do
    tries=$((tries + 1))
    if [ "$tries" -gt 50 ]; then
        echo "Could not reach the new fcitx5 over DBus; Debug logging is off." >&2
        exit 1
    fi
    sleep 0.1
done
echo "Debug logging on ($log_rule)"
