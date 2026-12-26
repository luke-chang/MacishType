#!/usr/bin/env python3
"""Manage the external resources pinned in ExternalResources.lock (see
--help for modes). Python-only so every platform runs the same driver.

State dir (.external-resources/ at REPO_ROOT, gitignored):
  downloads/<sha1-of-url>   Persistent raw downloads, one per unique source URL,
                            checked against the lock's sha256 before every use.
  stamp                     "<output-path><TAB><key-hash>" per produced output.
key-hash keys the skip decision on the INPUT SPEC, never on output bytes (some
processors emit machine-dependent output). For a processor entry it folds in
the processor script's own content hash AND, if a sidecar "<proc>.inputs"
lists dependency globs, the content of every matching file — so editing a
processor or any declared input regenerates its outputs. For a verbatim entry
it is just the URL and the sha256 of its content.

Processors live next to this script and run with this same interpreter as
(input, output, url, [section]).
"""

import glob
import hashlib
import http.client
import os
import re
import shutil
import subprocess
import sys
import time
import urllib.error
import urllib.request

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
LOCK = os.environ.get("LOCK") or os.path.join(SCRIPT_DIR, "ExternalResources.lock")
REPO_ROOT = os.environ.get("REPO_ROOT") or os.path.dirname(SCRIPT_DIR)
# Persistent state lives under REPO_ROOT so tests overriding REPO_ROOT get an
# isolated cache + stamp. Gitignored; survives across runs.
RESOURCE_STATE_DIR = os.environ.get("RESOURCE_STATE_DIR") or os.path.join(
    REPO_ROOT, ".external-resources")
DOWNLOADS_DIR = os.path.join(RESOURCE_STATE_DIR, "downloads")
STAMP = os.environ.get("STAMP") or os.path.join(RESOURCE_STATE_DIR, "stamp")

# Seconds to wait before each retry of a download.
RETRY_WAITS = (2, 8)

HELP = f"""Usage: {os.path.basename(sys.argv[0])} <command>

Commands:
  --check       Verify every output listed in lock exists on disk and is
                current per the stamp. Exit 0 if all fresh; exit 1 if any is
                missing or out of date.
                (This is what the Xcode build phase runs.)
  --prepare     Incrementally download every entry; verbatim copy or invoke its
                processor. Skips outputs already produced from the same source
                URL + sha256 + processor + processor-version. Offline once
                prepared.
  --update      For each github.com upstream referenced in lock, query the
                default-branch HEAD, download the new versions and bump the
                pinned SHA and sha256. Then auto-runs --prepare to apply. The
                lock stays as it was if any download fails.
  --clean       Remove every output listed in lock and the state dir.
  -h, --help    Print this help.

Env overrides (testing):
  LOCK=<path>                 Override the lock file path.
  REPO_ROOT=<path>            Override the root that output paths resolve from.
  RESOURCE_STATE_DIR=<path>   Override the cache + stamp directory.
  STAMP=<path>                Override the stamp file path.
"""


def fail(*lines):
    for line in lines:
        print(line, file=sys.stderr)
    sys.exit(1)


def sha1_bytes(data):
    return hashlib.sha1(data).hexdigest()


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def out_path(out):
    # Lock output paths always use forward slashes; resolve them portably.
    return os.path.join(REPO_ROOT, *out.split("/"))


def read_lock():
    """Lock entries as (out, url, sha256, proc, section); comments/blanks
    dropped. Columns are whitespace-delimited, so none may contain whitespace;
    an absent section is empty."""
    entries = []
    pinned = {}
    with open(LOCK, encoding="utf-8") as lock:
        for line in lock:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            fields = line.split()
            if len(fields) < 4 or not re.fullmatch(r"[0-9a-f]{64}", fields[2]):
                fail("✗ Malformed lock line (want: <output> <url> <sha256>"
                     f" <processor|-> [section]): {line}")
            out, url, sha256, proc = fields[:4]
            section = fields[4] if len(fields) > 4 else ""
            if pinned.setdefault(url, sha256) != sha256:
                fail(f"✗ The lock gives more than one sha256 for {url}",
                     f"    {pinned[url]}",
                     f"    {sha256}",
                     "  Every line with the same URL needs the same sha256.")
            entries.append((out, url, sha256, proc, section))
    return entries


def proc_version_hash(proc):
    """Content hash of a processor "version": the script itself, plus — if a
    sidecar "<proc>.inputs" lists dependency globs (one per line, relative to
    the scripts dir; blank / #-comment lines ignored) — the sidecar itself and
    the path + content of every matching file, in sorted order for stability.
    So editing the processor OR any declared input changes the hash."""
    hasher = hashlib.sha1()
    with open(os.path.join(SCRIPT_DIR, proc), "rb") as script:
        hasher.update(script.read())
    inputs = os.path.join(SCRIPT_DIR, proc + ".inputs")
    if os.path.isfile(inputs):
        with open(inputs, "rb") as sidecar:
            hasher.update(sidecar.read())
        deps = set()
        with open(inputs, encoding="utf-8") as sidecar:
            for pattern in sidecar:
                pattern = pattern.strip()
                if not pattern or pattern.startswith("#"):
                    continue
                for dep in glob.glob(os.path.join(SCRIPT_DIR, pattern)):
                    if os.path.isfile(dep):
                        deps.add(dep)
        for dep in sorted(deps):
            # Script-dir-relative so the hash is stable across machines.
            rel = os.path.relpath(dep, SCRIPT_DIR).replace(os.sep, "/")
            hasher.update(rel.encode() + b"\n")
            with open(dep, "rb") as content:
                hasher.update(content.read())
    return hasher.hexdigest()


def key_hash(url, sha256, proc, section):
    """Hash of the entry's fields, plus proc_version_hash when it has a
    processor. They are joined with 0x1f, which can't appear in any of them."""
    fields = [url, sha256]
    if proc != "-":
        fields += [proc, section, proc_version_hash(proc)]
    return sha1_bytes("\x1f".join(fields).encode())


def read_stamp():
    recorded = {}
    if os.path.isfile(STAMP):
        with open(STAMP, encoding="utf-8") as stamp:
            for line in stamp:
                path, _, value = line.rstrip("\n").partition("\t")
                if value:
                    recorded[path] = value
    return recorded


def write_stamp(recorded):
    lines = "".join(f"{out}\t{kh}\n" for out, kh in recorded.items())
    write_bytes(STAMP, lines.encode())


def write_atomically(path, write_payload):
    tmp = f"{path}.tmp.{os.getpid()}"
    try:
        write_payload(tmp)
        os.replace(tmp, path)
    finally:
        if os.path.exists(tmp):
            os.remove(tmp)


def write_bytes(path, data):
    def dump(tmp):
        with open(tmp, "wb") as sink:
            sink.write(data)
    write_atomically(path, dump)


def cache_path(url):
    return os.path.join(DOWNLOADS_DIR, sha1_bytes(url.encode()))


def download(url, http_error_hint):
    for wait in (*RETRY_WAITS, None):
        try:
            with urllib.request.urlopen(url, timeout=60) as response:
                # Only a read without a size raises IncompleteRead when the
                # body ends short of its Content-Length.
                return response.read()
        except urllib.error.HTTPError as error:
            problem = f"{error.code} {error.reason}"
            if error.code != 429 and error.code < 500:
                fail(f"✗ Download failed ({problem}): {url}",
                     f"  {http_error_hint}")
            hint = "The server is busy or failing; try again later."
        except (http.client.HTTPException, OSError) as error:
            problem = str(error)
            hint = "Check your network connection and retry."
        if wait is None:
            fail(f"✗ Download failed ({problem}): {url}", f"  {hint}")
        print(f"    {problem}; trying again in {wait} s", flush=True)
        time.sleep(wait)


def fetch(out, url, sha256):
    """Path of the cached download of url, its content matching sha256."""
    cached = cache_path(url)
    if os.path.isfile(cached):
        with open(cached, "rb") as source:
            if sha256_bytes(source.read()) == sha256:
                print(f"  ↺ {out}", flush=True)
                return cached
        print(f"  ! {out}: the cached download does not match the lock's"
              " sha256; downloading it again", flush=True)
    print(f"  ↓ {out}", flush=True)
    data = download(url, "Check the URL in the lock.")
    actual = sha256_bytes(data)
    if actual != sha256:
        fail(f"✗ Downloaded content does not match the lock's sha256: {url}",
             f"    expected {sha256}",
             f"    actual   {actual}",
             "  If you changed this URL in the lock, put the actual value on"
             " every line that has it.",
             "  Otherwise the content was damaged or altered on the way; do"
             " not pin it.")
    write_bytes(cached, data)
    return cached


def prune_downloads(entries):
    """Delete settled cached downloads whose URL is no longer referenced by
    the lock. In-flight *.tmp.<pid> files belong to whichever run created
    them (a concurrent prepare may still be writing one); each run cleans up
    its own, and --clean sweeps any orphan."""
    if not os.path.isdir(DOWNLOADS_DIR):
        return
    valid = {cache_path(url) for _, url, *_ in entries}
    for name in os.listdir(DOWNLOADS_DIR):
        path = os.path.join(DOWNLOADS_DIR, name)
        if ".tmp" not in name and path not in valid:
            os.remove(path)


def mode_check(entries):
    stale = False
    recorded = read_stamp()
    for out, url, sha256, proc, section in entries:
        if not os.path.isfile(out_path(out)):
            reason = "missing"
        elif recorded.get(out) != key_hash(url, sha256, proc, section):
            reason = "out of date"
        else:
            continue
        if not stale:
            print("✗ External resources are missing or out of date:",
                  file=sys.stderr)
            stale = True
        print(f"    {out} ({reason})", file=sys.stderr)
    if stale:
        print("  Run `make prepare` to sync them.", file=sys.stderr)
        sys.exit(1)


def mode_prepare(entries):
    os.makedirs(DOWNLOADS_DIR, exist_ok=True)

    # Early validation: every referenced processor must exist.
    for _, _, _, proc, _ in entries:
        if proc != "-" and not os.path.isfile(os.path.join(SCRIPT_DIR, proc)):
            fail(f"✗ Processor not found: scripts/{proc}")

    recorded = read_stamp()
    for out, url, sha256, proc, section in entries:
        kh = key_hash(url, sha256, proc, section)
        # Skip when the output is present AND was produced from this exact key.
        if os.path.isfile(out_path(out)) and recorded.get(out) == kh:
            print(f"  = {out}", flush=True)
            continue

        os.makedirs(os.path.dirname(out_path(out)), exist_ok=True)
        cached = fetch(out, url, sha256)
        # Forget the old key before replacing the output: if this run stops
        # early and the lock is then reverted, that key would match again and
        # pass the new output off as current.
        recorded.pop(out, None)
        write_stamp(recorded)
        if proc == "-":
            write_atomically(out_path(out),
                             lambda tmp: shutil.copyfile(cached, tmp))
        else:
            # The processor writes to a sibling tempfile; the rename here makes
            # every processor's output atomic without each implementing it.
            def run_processor(tmp):
                argv = [sys.executable, os.path.join(SCRIPT_DIR, proc),
                        cached, tmp, url]
                if section:
                    argv.append(section)
                # Pin child stdio to UTF-8: with piped output, Windows
                # subprocesses default to the locale code page and would
                # die printing the ✗ glyph in error paths.
                env = {**os.environ, "PYTHONIOENCODING": "utf-8"}
                if subprocess.run(argv, env=env).returncode != 0:
                    fail(f"✗ Processor failed: scripts/{proc} (for {out})")
            write_atomically(out_path(out), run_processor)
        recorded[out] = kh

    # Keep only current-lock entries in the stamp, then drop cached downloads
    # no longer referenced by the lock.
    write_stamp({out: recorded[out] for out, *_ in entries})
    prune_downloads(entries)
    print("✓ External resources ready")


def mode_update(entries):
    with open(LOCK, encoding="utf-8") as lock:
        text = lock.read()

    # Pinned SHA of each URL, by <owner>/<repo>. Other forge hosts (gitlab,
    # bitbucket, ...) and URLs that name a branch or tag don't match, so they
    # stay as they are.
    upstreams = {}
    for _, url, *_ in entries:
        match = re.match(r"https://raw\.githubusercontent\.com/([^/]+/[^/]+)/"
                         r"([0-9a-f]{40})/", url)
        if match:
            ownerrepo, old_sha = match.groups()
            upstreams.setdefault(ownerrepo, {})[url] = old_sha
    if not upstreams:
        print("No github.com upstreams found in lock; nothing to update.",
              file=sys.stderr)
        return

    bumped = {}
    for ownerrepo, pinned in sorted(upstreams.items()):
        probe = subprocess.run(
            ["git", "ls-remote", f"https://github.com/{ownerrepo}", "HEAD"],
            capture_output=True, text=True)
        new_sha = probe.stdout.split()[0] if probe.stdout.split() else ""
        if probe.returncode != 0 or not re.fullmatch(r"[0-9a-f]{40}", new_sha):
            fail(f"✗ Failed to resolve HEAD of {ownerrepo}",
                 "  (Network issue, or repo no longer exists?)")
        old_shas = sorted(set(pinned.values()) - {new_sha})
        if not old_shas:
            print(f"  ✓ {ownerrepo}: already at {new_sha}")
            continue
        print(f"  ↑ {ownerrepo}: {', '.join(old_shas)} → {new_sha}")
        for url, old_sha in pinned.items():
            if old_sha != new_sha:
                bumped[url] = url.replace(old_sha, new_sha, 1)

    if not bumped:
        print("✓ Lock already up to date")
        return

    print("\n→ Downloading the new versions; the lock changes only if all of"
          " them arrive...", flush=True)
    os.makedirs(DOWNLOADS_DIR, exist_ok=True)
    for url, new_url in bumped.items():
        print(f"  ↓ {new_url}", flush=True)
        data = download(
            new_url, "If the file was renamed upstream, change its path in the"
            " lock and run update-resources again.")
        write_bytes(cache_path(new_url), data)
        text = re.sub(rf"{re.escape(url)}(\s+)[0-9a-f]{{64}}",
                      rf"{new_url}\g<1>{sha256_bytes(data)}", text)
    write_bytes(LOCK, text.encode())
    print("\n→ Running --prepare to apply updates...")
    mode_prepare(read_lock())


def mode_clean(entries):
    parents = set()
    for out, *_ in entries:
        full = out_path(out)
        if os.path.isfile(full):
            os.remove(full)
        parent = os.path.dirname(full)
        if os.path.abspath(parent) != os.path.abspath(REPO_ROOT):
            parents.add(parent)
    # rmdir each unique parent — succeeds only on empty dirs, so unrelated
    # files (e.g. random.txt a user dropped in there) are preserved.
    for parent in sorted(parents):
        try:
            os.rmdir(parent)
        except OSError:
            pass
    # Wipe the cache + stamp so the next --prepare re-downloads/regenerates.
    if RESOURCE_STATE_DIR:
        shutil.rmtree(RESOURCE_STATE_DIR, ignore_errors=True)
    print("✓ External resources cleaned")


def main():
    # Keep the ✓/✗/arrow output printable on consoles that default to a
    # non-UTF-8 encoding (Windows).
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(errors="replace")

    mode = sys.argv[1] if len(sys.argv) > 1 else ""
    if mode in ("-h", "--help", "help", ""):
        print(HELP, end="")
        return
    if mode not in ("--check", "--prepare", "--update", "--clean"):
        print(f"Unknown command: {mode}\n", file=sys.stderr)
        print(HELP, end="", file=sys.stderr)
        sys.exit(2)

    if not os.path.isfile(LOCK):
        fail(f"✗ Lock file not found: {LOCK}")
    entries = read_lock()
    if mode == "--check":
        mode_check(entries)
    elif mode == "--prepare":
        mode_prepare(entries)
    elif mode == "--update":
        mode_update(entries)
    else:
        mode_clean(entries)


if __name__ == "__main__":
    main()
