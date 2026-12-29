#!/usr/bin/env python3
"""Contract-test runner for the headless jshost CLI.

Reuses the fcitx5 test suite's fixtures and expectations: each fcitx5/test
<name>.sh names a fixture engine and greps marker strings out of the host
log. This runner parses those same check lines out of the .sh files and
asserts them against the CLI's JSON-line output, so both platforms stay
locked to a single expectation table (port-analysis risk R12). Tests whose
assertions need the platform session layer stay with fcitx5/test.

Usage:  python3 jshost/tests/RunContractTests.py [--cli PATH]
"""

import argparse
import concurrent.futures
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path
from typing import NamedTuple

REPO_ROOT = Path(__file__).resolve().parents[2]
# The shared runtime scripts now live beside their owning libraries, so the
# CLI takes a search path rather than one directory.
RUNTIME_DIRS = [REPO_ROOT / "shared" / "js", REPO_ROOT / "jshost" / "js"]
RUNTIME_ARGS = [arg for d in RUNTIME_DIRS for arg in ("--runtime", str(d))]
FIXTURES = REPO_ROOT / "fcitx5" / "test" / "fixtures" / "share" / "fcitx5" / "macishtype"
FIXTURE_ENGINES = FIXTURES / "engines"
FIXTURE_TABLES = FIXTURES / "tables"
SH_DIR = REPO_ROOT / "fcitx5" / "test"
# What a sanitizer build prints for a fault it found (ASan, LSan and TSan,
# then UBSan). It exits nonzero just as a failed load does.
SANITIZER_REPORT = re.compile(
    r"(?:ERROR|WARNING): \w+Sanitizer|: runtime error: ")

# Both shapes used by the .sh suite, for check and for check_absent (which
# asserts the string is missing):
#   check "desc" "$out" \
#       'expected'
#   check "desc" \
#       "expected"
CHECK_RE = re.compile(
    r'^(?P<kind>check|check_absent) "(?P<desc>[^"]+)"(?: "\$out")?\s*\\\s*\n'
    r'\s*(?:\'(?P<single>[^\']*)\'|"(?P<double>[^"]*)")',
    re.M,
)
# Call sites CHECK_RE must account for. Shapes it does not cover (expected on
# the first line, a log variable other than $out, desc alone on the first line)
# would otherwise be skipped or capture the wrong field silently.
CHECK_CALL_RE = re.compile(r'^[ \t]*check[ \t]', re.M)
CHECK_ABSENT_CALL_RE = re.compile(r'^[ \t]*check_absent[ \t]', re.M)
# Suites that keep several logs name the log variable on the second line:
#   check "desc" \
#       "$log" 'expected'
VARIABLE_CHECK_RE = re.compile(
    r'^check "(?P<desc>[^"]+)"\s*\\\s*\n'
    r'\s*"\$(?P<variable>\w+)" \'(?P<expected>[^\']*)\'',
    re.M,
)


def parse_checks(sh_name):
    content = (SH_DIR / f"{sh_name}.sh").read_text(encoding="utf-8")
    checks = []
    for match in CHECK_RE.finditer(content):
        expected = match.group("single")
        if expected is None:
            expected = match.group("double")
        if expected.startswith("$"):
            raise RuntimeError(
                f"{sh_name}.sh: check {match.group('desc')!r} parsed "
                f"{expected!r} as its expected string; the shell variable "
                f"holding the log belongs on the check's first line")
        checks.append((match.group("desc"), expected,
                       match.group("kind") == "check"))
    if not checks:
        raise RuntimeError(f"no check lines parsed from {sh_name}.sh")
    calls = (len(CHECK_CALL_RE.findall(content)) +
             len(CHECK_ABSENT_CALL_RE.findall(content)))
    if len(checks) != calls:
        raise RuntimeError(
            f"{sh_name}.sh has {calls} check call(s) but {len(checks)} "
            f"parsed; CHECK_RE misses a line shape used in this file")
    return checks


def parse_variable_checks(sh_name, variable):
    """The checks in <sh_name>.sh that grep the log held in `variable`."""
    content = (SH_DIR / f"{sh_name}.sh").read_text(encoding="utf-8")
    checks = [(match.group("desc"), match.group("expected"))
              for match in VARIABLE_CHECK_RE.finditer(content)
              if match.group("variable") == variable]
    uses = content.count(f'"${variable}"')
    if not checks or len(checks) != uses:
        raise RuntimeError(
            f"{sh_name}.sh greps ${variable} {uses} time(s) but {len(checks)} "
            f"check(s) parsed; VARIABLE_CHECK_RE misses a line shape")
    return checks


def run_verbs(cli, engine, commands, extra_args=()):
    """Drives the CLI through stdin verbs and returns its raw stdout."""
    result = subprocess.run(
        [str(cli), *RUNTIME_ARGS, *extra_args, str(engine)],
        input="".join(f"{line}\n" for line in commands),
        capture_output=True, text=True, encoding="utf-8", timeout=120)
    if result.returncode != 0:
        raise RuntimeError(
            f"CLI exited {result.returncode} for {engine.name}:\n"
            f"{result.stdout}\n{result.stderr}")
    return result.stdout


def key_verb(code):
    """The stdin verb pressing the letter key `code` (KeyA through KeyZ)."""
    return f'{{"do":"key","key":"{code[-1].lower()}","code":"{code}"}}'


def parse_event(line):
    """The CLI event on one stdout line, or None for a line that is not
    one."""
    try:
        return json.loads(line)
    except json.JSONDecodeError:
        return None


class CliSession:
    """Drives the CLI one command at a time, for tests that change files
    between commands. Each step returns once the CLI has gone quiescent."""

    def __init__(self, cli, engine, extra_args=()):
        # stderr goes to a file, read once the CLI exits: a pipe nobody reads
        # until then would stall a build that writes diagnostics there.
        self.stderr = tempfile.TemporaryFile(mode="w+", encoding="utf-8")
        self.process = subprocess.Popen(
            [str(cli), *RUNTIME_ARGS, *extra_args, str(engine)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=self.stderr, text=True, encoding="utf-8")
        # A hung CLI would otherwise block the reads below for good.
        self.timer = threading.Timer(120, self.process.kill)
        self.timer.daemon = True
        self.timer.start()
        self.events = []
        try:
            self._wait_quiescent()
        except BaseException:
            self.abandon()
            raise

    def _record(self, line):
        event = parse_event(line)
        if event is not None:
            self.events.append(event)
        return event

    def _wait_quiescent(self):
        for line in iter(self.process.stdout.readline, ""):
            event = self._record(line)
            if event is not None and event.get("event") == "quiescent":
                return
        self._finish()
        raise RuntimeError("CLI exited before going quiescent:\n" +
                           log_text_of(self.events))

    def _finish(self):
        """Waits for the CLI to exit, keeping what it printed last; one that
        does not exit cleanly (an assert at teardown) raises, as in
        run_verbs."""
        try:
            self.process.stdin.close()
        except OSError:
            pass  # Already gone; what follows reports how it ended.
        # Through the same buffered reader as _wait_quiescent, so nothing it
        # already pulled in is skipped.
        rest = self.process.stdout.read()
        self.process.wait()
        self.timer.cancel()
        for line in rest.splitlines():
            self._record(line)
        self.stderr.seek(0)
        errors = self.stderr.read()
        self.stderr.close()
        if self.process.returncode != 0:
            raise RuntimeError(
                f"CLI exited {self.process.returncode}:\n"
                f"{log_text_of(self.events)}\n{errors}")

    def send(self, command):
        try:
            self.process.stdin.write(json.dumps(command) + "\n")
            self.process.stdin.write('{"do":"wait-quiescent"}\n')
            self.process.stdin.flush()
        except OSError:
            # The CLI is gone (BrokenPipeError, or EINVAL on Windows);
            # _wait_quiescent reports how it ended.
            pass
        self._wait_quiescent()

    def close(self):
        """Ends the session and returns its log text."""
        self._finish()
        return log_text_of(self.events)

    def abandon(self):
        """Stops a CLI that close() never got to; a no-op after close()."""
        if self.process.poll() is None:
            self.process.kill()
            self.process.wait()
        self.timer.cancel()
        self.stderr.close()


def cli_events(cli, fixture, extra_args=(), allow_failure=False):
    """Runs the CLI against a fixture engine (its name, or the Path of an
    engine folder staged elsewhere) and returns its JSON events."""
    engine = fixture if isinstance(fixture, Path) else FIXTURE_ENGINES / fixture
    cmd = [
        str(cli),
        *RUNTIME_ARGS,
        "--load-only", "--activate",
        *extra_args,
        str(engine),
    ]
    result = subprocess.run(cmd, capture_output=True, text=True,
                            encoding="utf-8", timeout=120)
    if result.returncode != 0 and (not allow_failure or
                                   SANITIZER_REPORT.search(result.stderr)):
        raise RuntimeError(
            f"CLI exited {result.returncode} for {fixture}:\n{result.stdout}"
            f"\n{result.stderr}")
    events = [parse_event(line) for line in result.stdout.splitlines()]
    return [event for event in events if event is not None]


def log_entries_of(events):
    return [event.get("text", "") for event in events
            if event.get("event") == "log"]


def log_text_of(events):
    """The joined text of every log event, one per line, mirroring the daemon
    log the .sh suite greps."""
    return "\n".join(log_entries_of(events))


def load_failure_reasons(events):
    """The reasons load() reported for a failed load."""
    return [event.get("reason", "") for event in events
            if event.get("event") == "load-failed"]


def run_cli(cli, fixture, extra_args=(), allow_failure=False):
    return log_text_of(cli_events(cli, fixture, extra_args, allow_failure))


def links_refused(error):
    """Whether `error` is ERROR_PRIVILEGE_NOT_HELD: Windows lets only some
    accounts make symbolic links."""
    return getattr(error, "winerror", None) == 1314


ENGINE_STUB = "export default class {}\n"


def stage_engine(engine, source, **manifest):
    """Makes the engine folder `engine`, its entry module holding `source`
    and `manifest` added to its manifest, and returns it."""
    engine.mkdir()
    (engine / "manifest.json").write_text(
        json.dumps({"entry": "index.js", **manifest}), encoding="utf-8")
    (engine / "index.js").write_text(source, encoding="utf-8")
    return engine


def create_zero_file(path, length):
    """Creates `path` holding `length` zero bytes, without writing them."""
    with open(path, "wb") as created:
        if os.name != "nt":
            created.truncate(length)
            return
        # truncate() goes through the C runtime there, which writes the
        # zeros out; the file system extends a file without writing them.
        import ctypes
        import msvcrt
        from ctypes import wintypes
        kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel32.SetFilePointerEx.argtypes = (
            wintypes.HANDLE, ctypes.c_longlong,
            ctypes.POINTER(ctypes.c_longlong), wintypes.DWORD)
        kernel32.SetFilePointerEx.restype = wintypes.BOOL
        kernel32.SetEndOfFile.argtypes = (wintypes.HANDLE,)
        kernel32.SetEndOfFile.restype = wintypes.BOOL
        handle = msvcrt.get_osfhandle(created.fileno())
        file_begin = 0
        if not (kernel32.SetFilePointerEx(handle, length, None, file_begin)
                and kernel32.SetEndOfFile(handle)):
            raise ctypes.WinError(ctypes.get_last_error())


def remove_tree(path):
    """shutil.rmtree, waiting out a virus scanner that holds a file just
    written for a moment on Windows."""
    for attempt in range(20):
        try:
            shutil.rmtree(path)
            return
        except OSError:
            if attempt == 19:
                raise
            time.sleep(0.05)


class Failures:
    def __init__(self):
        self.count = 0

    def check(self, test, desc, condition, context):
        if condition:
            print(f"PASS: [{test}] {desc}")
        else:
            self.count += 1
            print(f"FAIL: [{test}] {desc}", file=sys.stderr)
            tail = "\n".join(context.splitlines()[-20:])
            print(tail, file=sys.stderr)


class Runaway(NamedTuple):
    """An engine that runs away on KeyB alone, and what else its log holds: a
    description and a pattern."""
    source: str
    log: tuple[str, str] | None = None


# Ways an engine runs away, by what the checks call each.
RUNAWAY_ENGINES = {
    "a hook that loops": Runaway("""
        export default class {
          handleKey(event) {
            if (event.code === "KeyB") for (;;) {}
            console.log("served " + event.code);
          }
        }""",
        ("the log says where it was",
         r"interrupted\n\s+at handleKey \(engine:///index\.js")),
    "a loop over a getter the host reads": Runaway("""
        const item = { get candidate() { for (;;) {} } };
        export default class {
          handleKey(event) {
            while (event.code === "KeyB") event.updateCandidates([item]);
            console.log("served " + event.code);
          }
        }"""),
    "a loop over a value the host converts": Runaway("""
        const text = { toString() { for (;;) {} } };
        export default class {
          handleKey(event) {
            while (event.code === "KeyB") event.updateMessage(text);
            console.log("served " + event.code);
          }
        }"""),
    "a long list of getters the host reads": Runaway("""
        const item = { get candidate() { for (;;) {} } };
        export default class {
          handleKey(event) {
            if (event.code === "KeyB") {
              event.updateCandidates(new Array(100000).fill(item));
            }
            console.log("served " + event.code);
          }
        }"""),
    "a getter ahead of one that throws": Runaway("""
        const item = {
          get candidate() { for (;;) {} },
          get annotation() { try { null.x; } catch {} return "note"; },
        };
        export default class {
          handleKey(event) {
            if (event.code === "KeyB") event.commit(item);
            console.log("served " + event.code);
          }
        }""",
        ("the log says which call went",
         r"commit ignored, the time limit interrupted its arguments")),
    "a loop over a Promise executor": Runaway("""
        export default class {
          handleKey(event) {
            while (event.code === "KeyB") new Promise(() => { for (;;) {} });
            console.log("served " + event.code);
          }
        }"""),
    "a loop over an async generator": Runaway("""
        async function* spin() { for (;;) {} }
        export default class {
          handleKey(event) {
            while (event.code === "KeyB") spin().next();
            console.log("served " + event.code);
          }
        }"""),
    "a setter that building the event runs": Runaway("""
        let armed = false;
        Object.defineProperty(Object.prototype, "markedText", {
          set() {
            if (!armed) return;
            armed = false;
            for (;;) {}
          },
        });
        export default class {
          handleKey(event) {
            console.log("served " + event.code);
            armed = event.code === "KeyA";
          }
        }"""),
    "the accessor of the hook": Runaway("""
        let reads = 0;
        export default class {
          get handleKey() {
            if (++reads === 2) for (;;) {}
            return (event) => console.log("served " + event.code);
          }
        }""",
        ("the log says where it was",
         r"interrupted\n\s+at get handleKey \(engine:///index\.js")),
    "a job": Runaway("""
        const spin = () => { for (;;) {} };
        export default class {
          handleKey(event) {
            if (event.code === "KeyB") {
              Promise.resolve().then(spin);
              Promise.resolve().then(() => console.log("the job behind it"));
              return;
            }
            console.log("served " + event.code);
          }
        }""",
        ("the job behind it still runs", r"the job behind it.*served KeyC")),
    "an async function on a full heap": Runaway("""
        async function fill() {
          let kept = null;
          try { for (;;) kept = { kept }; } catch {}
          try { for (;;) {} } catch {}
          for (;;) {}
        }
        export default class {
          handleKey(event) {
            if (event.code === "KeyB") fill();
            console.log("served " + event.code);
          }
        }"""),
    "a script that took the room an interruption left": Runaway("""
        let kept;
        async function run() {
          let filler = null;
          new Promise(() => {
            try { for (;;) filler = { filler }; } catch {}
            for (;;) {}
          });
          kept = "x".repeat(30000);
          for (;;) {}
        }
        export default class {
          handleKey(event) {
            kept = null;
            if (event.code === "KeyB") run();
            console.log("served " + event.code);
          }
        }"""),
    "jobs that fill the heap": Runaway("""
        let kept = [];
        const keep = () => { kept.push(new Uint8Array(1 << 20)); };
        export default class {
          handleKey(event) {
            if (event.code === "KeyB") {
              for (let i = 0; i < 520; i++) queueMicrotask(keep);
              for (;;) {}
            }
            kept = [];
            console.log("served " + event.code);
          }
        }"""),
}


def run_runaway(cli, engine):
    """What the CLI printed for KeyA, KeyB and KeyC, or None when it did not
    end."""
    try:
        return run_verbs(cli, engine, [
            '{"do":"activate"}',
            *(key_verb(code) for code in ("KeyA", "KeyB", "KeyC")),
            '{"do":"quit"}',
        ])
    except subprocess.TimeoutExpired:
        return None


def check_runaway(failures, name, log, out):
    """An engine that runs away on KeyB is stopped, once, and serves KeyC."""
    stopped = f"{name} is stopped, and reported once"
    if out is None:
        failures.check("Watchdog", stopped, False, "still running after 120 s")
        return
    events = [event for event in map(parse_event, out.splitlines()) if event]
    log_text = log_text_of(events)
    failures.check("Watchdog", stopped,
                   log_text.count("Watchdog: terminating") == 1, log_text)
    failures.check("Watchdog", f"{name}: the next key is served",
                   "served KeyA" in log_text and "served KeyC" in log_text,
                   log_text)
    failures.check("Watchdog", f"{name}: no action read in part comes out",
                   not any(event.get("event") == "decoded"
                           for event in events), out)
    failures.check("Watchdog", f"{name}: the host reads no further",
                   log_text.count("engine value read threw") <= 3,
                   log_text[:2000])
    if log is not None:
        desc, expected = log
        failures.check("Watchdog", f"{name}: {desc}",
                       re.search(expected, log_text, re.S), log_text)


# The first lookup runs past the time limit; the rest are short.
LOOKUPS_ENGINE = """
    let first = true;
    export default class {
      static async prepareReverseLookup() {}
      static reverseLookup() {
        if (first) {
          first = false;
          for (;;) {}
        }
        for (let i = 0; i < 3000; i++) {}
        return ["code"];
      }
    }"""

PREPARING_ENGINE = """
    export default class {
      static async prepareReverseLookup() { for (;;) {} }
    }"""


def check_watchdog(cli, failures, scratch):
    # Each engine runs for its whole time limit, so the CLIs run side by side;
    # the checks follow, in a fixed order.
    def lookup(rows):
        return [f'{{"do":"prepare-lookup","rows":{rows}}}', '{"do":"quit"}']

    rows = 40
    with concurrent.futures.ThreadPoolExecutor() as pool:
        runaways = [
            pool.submit(run_runaway, cli,
                        stage_engine(scratch / f"runaway{index}",
                                     runaway.source))
            for index, runaway in enumerate(RUNAWAY_ENGINES.values())
        ]
        lookups = pool.submit(
            run_verbs, cli, stage_engine(scratch / "lookups", LOOKUPS_ENGINE),
            lookup(rows))
        preparing = pool.submit(
            run_verbs, cli,
            stage_engine(scratch / "preparing", PREPARING_ENGINE), lookup(0))
    for (name, runaway), out in zip(RUNAWAY_ENGINES.items(), runaways):
        check_runaway(failures, name, runaway.log, out.result())

    # Lookups made as a prepare settles share its time limit. Once that has
    # passed, quickjs still asks only so often, and each ask ends one lookup,
    # not all that follow.
    out = lookups.result()
    found = re.search(r'"event":"lookup-ready","ready":true,"found":(\d+)',
                      out)
    failures.check("Watchdog", "lookups past the time limit still answer",
                   found and rows / 2 <= int(found[1]) < rows, out[-2000:])
    out = preparing.result()
    failures.check("Watchdog", "a prepareReverseLookup that loops is not ready",
                   '{"event":"lookup-ready","ready":false' in out, out)


MANIFEST_MAX_BYTES = 1024 * 1024


def check_manifest_file(cli, failures):
    """What manifest.json may be: a regular file, or a link to one, of up to
    MANIFEST_MAX_BYTES."""
    def check(desc, make_manifest, refusal=None):
        with tempfile.TemporaryDirectory() as scratch:
            engine = stage_engine(Path(scratch) / "manifestfixture",
                                  ENGINE_STUB)
            manifest = engine / "manifest.json"
            content = manifest.read_bytes()
            manifest.unlink()
            try:
                make_manifest(manifest, content)
            except OSError as error:
                if not links_refused(error):
                    raise
                print(f"SKIP: [ManifestFile] {desc}: {error}")
                return
            try:
                events = cli_events(cli, engine, allow_failure=True)
            except subprocess.TimeoutExpired:
                failures.check("ManifestFile", desc, False,
                               "still running after 120 s")
                return
        if refusal is None:
            passed = "Engine loaded: manifestfixture" in log_text_of(events)
        else:
            passed = any(refusal in reason
                         for reason in load_failure_reasons(events))
        failures.check("ManifestFile", desc, passed,
                       json.dumps(events, ensure_ascii=False))

    def padded(length):
        return lambda manifest, content: manifest.write_bytes(
            content.ljust(length))

    def linked(manifest, content):
        target = manifest.with_name("linked.json")
        target.write_bytes(content)
        manifest.symlink_to(target.name)

    not_regular = "Manifest is not a regular file: "
    check("a manifest at the size limit loads", padded(MANIFEST_MAX_BYTES))
    check("one a byte larger is refused", padded(MANIFEST_MAX_BYTES + 1),
          f"Manifest is larger than {MANIFEST_MAX_BYTES} bytes: ")
    check("a link to a regular file loads", linked)
    check("a folder is refused", lambda manifest, _: manifest.mkdir(),
          not_regular)
    if os.name != "nt":
        check("a FIFO is refused without waiting for a writer",
              lambda manifest, _: os.mkfifo(manifest), not_regular)
        check("a link to a device is refused",
              lambda manifest, _: manifest.symlink_to("/dev/zero"),
              not_regular)


def check_credits(cli, failures):
    """Which `credits` entries are dropped, and which lose their link, as the
    notices say; an entry without a notice is taken as it is."""
    def entry(url=None, **changes):
        fields = {"name": {"en": "Table"}, "license": "Terms", **changes}
        if url is not None:
            fields["url"] = url
        return fields

    dropped = "dropped (requires name and license)"
    outside = "path escapes the engine folder: "
    form = "backslashes and colons are not allowed: "
    not_https = "not a valid https URL: "
    not_string = "url must be a string"
    # Each entry with the notice it gets, less the "item N" ahead of it.
    cases = [
        (entry(), None),
        (entry(description="For codes"), None),
        (entry(description=None), None),
        ({**entry(), "url": None}, None),
        (entry("https://example.com/a%20b?c=d#e"), None),
        (entry("TERMS.txt"), None),
        (entry("./sub/../sub/Upper.TXT"), None),
        ("Table", "dropped (not an object)"),
        (None, "dropped (not an object)"),
        ({"license": "Terms"}, dropped),
        ({"name": "Table"}, dropped),
        (entry(name=" \u3000"), dropped),
        (entry(license={}), dropped),
        (entry(name=1), dropped),
        (entry(1), not_string),
        (entry(""), outside),
        (entry("https://"), not_https + "https://"),
        (entry("https://example.com/a b"),
         not_https + "https://example.com/a b"),
        (entry('https://example.com/"'), not_https),
        (entry("http://example.com/"), not_https + "http://example.com/"),
        (entry("file:///C:/Windows/notepad.exe"), not_https),
        (entry("C:/Windows/win.ini"), form),
        (entry("../TERMS.txt"), outside + "../TERMS.txt"),
        (entry("missing.txt"), "file not found: missing.txt"),
        (entry("sub"), "not a regular file: sub"),
        (entry("index.js"), "not a .txt file: index.js"),
        # A name is cut at the NUL once it reaches the system.
        (entry("index.js\0.txt"), "shown without a link ("),
    ]
    with tempfile.TemporaryDirectory() as scratch:
        # The engine sees neither the entries nor that there are any.
        engine = stage_engine(
            Path(scratch) / "creditsfixture",
            "export default class {}\n"
            "console.info('credits', 'credits' in manifest);\n",
            credits=[case for case, _ in cases])
        (engine / "sub").mkdir()
        for name in ("TERMS.txt", "sub/Upper.TXT"):
            (engine / name).write_text("Terms\n", encoding="utf-8")
        entries = log_entries_of(cli_events(cli, engine))
    for index, (case, expected) in enumerate(cases):
        found = [line for line in entries
                 if f"manifest credits item {index} " in line]
        if expected is None:
            passed = not found
        else:
            passed = any(expected in line for line in found)
        failures.check("Credits", f"{json.dumps(case)}: "
                       f"{expected or 'taken as it is'}", passed,
                       "\n".join(found))
    failures.check("Credits", "an engine is not given its credits",
                   any("credits false" in line for line in entries),
                   "\n".join(entries))

    with tempfile.TemporaryDirectory() as scratch:
        engine = stage_engine(Path(scratch) / "creditsfixture", ENGINE_STUB,
                              credits={"name": "Table", "license": "Terms"})
        log = run_cli(cli, engine)
    failures.check("Credits", "credits that are not an array are ignored",
                   "manifest credits ignored (not an array)" in log, log)

    with tempfile.TemporaryDirectory() as scratch:
        engine = stage_engine(Path(scratch) / "creditsfixture", ENGINE_STUB,
                              credits=[entry("out.txt"), entry("code.txt")])
        (Path(scratch) / "outside.txt").write_text("Terms\n", encoding="utf-8")
        try:
            (engine / "out.txt").symlink_to(Path("..") / "outside.txt")
            (engine / "code.txt").symlink_to("index.js")
        except OSError as error:
            if not links_refused(error):
                raise
            print(f"SKIP: [Credits] links: {error}")
            return
        log = run_cli(cli, engine)
    failures.check("Credits", "a link out of the engine folder is refused",
                   outside + "out.txt" in log, log)
    failures.check("Credits", "a link is judged by the file it leads to",
                   "not a .txt file: code.txt" in log, log)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cli", type=Path, default=None,
                        help="path to the macishtype-jshost-cli executable")
    args = parser.parse_args()

    cli = args.cli
    if cli is None:
        build = REPO_ROOT / "jshost" / "build"
        candidates = sorted(build.glob("*/macishtype-jshost-cli*"))
        candidates = [c for c in candidates
                      if c.suffix in ("", ".exe") and c.is_file()]
        if not candidates:
            sys.exit("no built macishtype-jshost-cli found under jshost/build; "
                     "pass --cli")
        # The everyday build; another (a sanitizer build) runs by --cli.
        release = [c for c in candidates if c.parent.name == "linux-release"]
        if len(candidates) > 1 and not release:
            listed = "\n  ".join(str(path.relative_to(REPO_ROOT))
                                 for path in candidates)
            sys.exit("multiple macishtype-jshost-cli builds under jshost/build; "
                     f"pass --cli to choose one:\n  {listed}")
        cli = (release or candidates)[0]

    failures = Failures()

    # Suites whose expectations parse straight out of the fcitx5 .sh files.
    parsed_suites = [
        ("TextCodec", "textcodecfixture", (), False),
        ("Collator", "collatorfixture", (), False),
        ("DateTime", "datetimefixture", (), False),
        ("Number", "numberfixture", (), False),
        ("Plural", "pluralfixture", (), False),
        ("Segmenter", "segmenterfixture", (), False),
        ("Modules", "modulesfixture",
         ("--tables", str(FIXTURE_TABLES)), False),
        ("MenuBad", "menubadfixture", (), False),
        # throwfixture throws at load; the assertions target the failure log.
        ("ErrorStack", "throwfixture", (), True),
        # Contract.sh pins LANGUAGE=zh_TW:en_US; jshost expands the
        # region->base chain itself, so the two tags reproduce it. The
        # settings are what the daemon pushes for the manifest's defaults.
        ("Contract", "contractfixture",
         ("--languages", "zh-TW,en-US",
          "--settings", '{"__proto__":{"evil":1}}'), False),
    ]
    for sh_name, fixture, extra, allow_failure in parsed_suites:
        checks = parse_checks(sh_name)
        entries = log_entries_of(cli_events(cli, fixture, extra,
                                            allow_failure))
        log_text = "\n".join(entries)
        for desc, expected, present in checks:
            failures.check(sh_name, desc, (expected in log_text) == present,
                           log_text)
        # A blank line inside one entry is invisible to the line-wise checks.
        blank = [entry for entry in entries
                 if "\n\n" in entry or entry.endswith("\n")]
        failures.check(sh_name, "no log entry carries a blank line", not blank,
                       json.dumps(blank, ensure_ascii=False))

    # asyncfetch: the discriminating assertions are log ORDER, hand-ported
    # from AsyncFetch.sh (the key-during-load-window assertion needs a
    # session layer the headless CLI does not have; it stays with
    # fcitx5/test).
    log_text = run_cli(cli, "asyncfetchfixture")
    loaded = log_text.find("Engine loaded: asyncfetchfixture")
    parsed = log_text.find("asyncfetch parsed entries=3")
    failures.check("AsyncFetch", "the table parse completes in the background",
                   parsed >= 0, log_text)
    failures.check("AsyncFetch",
                   "the engine finishes loading before the parse "
                   "(deferred fetch)",
                   0 <= loaded < parsed, log_text)
    failures.check("AsyncFetch",
                   "text() rejects invalid UTF-8 after an embedded NUL",
                   "asyncfetch nul-text Error msg=Body is not valid UTF-8"
                   in log_text, log_text)
    failures.check("AsyncFetch", "text() drops a leading BOM",
                   "asyncfetch bom-text length=2" in log_text, log_text)
    failures.check("AsyncFetch", "arrayBuffer() keeps a leading BOM",
                   "asyncfetch bom-bytes length=5" in log_text, log_text)

    events = cli_events(cli, "tlafixture", allow_failure=True)
    reasons = load_failure_reasons(events)
    failures.check("AsyncFetch",
                   "a top-level-await engine fails to load, naming the cause",
                   any("top-level await is not supported" in reason
                       for reason in reasons),
                   json.dumps(events, ensure_ascii=False))

    # A fetched file larger than what the engine's heap has left: building
    # its body fails, and the engine must get a rejection it can catch, with
    # the body unlocked, instead of an out-of-memory error surfacing in
    # whatever JS runs next. The files are generated so the repo does not
    # carry them. With the fixture's 496 MiB ballast oversized.bin
    # overflows kRuntimeMemoryLimit (512 MiB) in jshost/src/EngineHost.cpp,
    # leaving 16 MiB for the engine's own heap, and huge.bin is one byte
    # over the limit itself; resize them when it changes. oversized.bin is
    # also larger than kFetchReadBudget (64 MiB) there, so reads of it asked
    # for together go one at a time.
    memory_limit = 512 * 1024 * 1024
    with tempfile.TemporaryDirectory() as scratch:
        engine = Path(scratch) / "fetchoomfixture"
        shutil.copytree(FIXTURE_ENGINES / "fetchoomfixture", engine)
        size = 72 * 1024 * 1024
        create_zero_file(engine / "oversized.bin", size)
        create_zero_file(engine / "huge.bin", memory_limit + 1)
        log_text = run_cli(cli, engine, allow_failure=True)
    for label, kind, article in (("bytes", "ArrayBuffer", "an"),
                                 ("text", "string", "a")):
        failures.check("FetchMemory",
                       f"{article} {kind} the heap cannot hold rejects, and "
                       f"the engine catches it",
                       f"fetchoom {label} rejected Error msg=Failed to "
                       f"construct {kind} for engine:///oversized.bin: "
                       f"InternalError: out of memory" in log_text, log_text)
        failures.check("FetchMemory",
                       f"the {kind} failure unlocks the body, and a retry "
                       f"succeeds once memory is freed",
                       f"fetchoom {label} loaded length={size}" in log_text,
                       log_text)
    for label, desc in (("huge-bytes", "a file larger than the whole heap "
                                       "rejects without being read"),
                        ("huge-text", "that rejection unlocks the body, and "
                                      "text() rejects the same way")):
        failures.check("FetchMemory", desc,
                       f"fetchoom {label} rejected Error msg=Body read failed: "
                       f"file larger than the engine's memory limit: "
                       f"engine:///huge.bin" in log_text, log_text)
    failures.check("FetchMemory",
                   "reads asked for together, each larger than what the "
                   "host reads ahead, all load, in call order",
                   "fetchoom together loaded order=0,1,2,3" in log_text,
                   log_text)

    # A body is read when a body method asks for it, not at fetch(): the
    # file changes between the two here. Runner-only, since on fcitx5 an
    # edit to a fetched file reloads the engine.
    with tempfile.TemporaryDirectory() as scratch:
        engine = Path(scratch) / "fetchbodyfixture"
        shutil.copytree(FIXTURE_ENGINES / "fetchbodyfixture", engine)
        data = engine / "data.txt"
        data.write_text("old\n", encoding="utf-8")
        session = CliSession(cli, engine, ("--activate",))
        try:
            data.write_text("new\n", encoding="utf-8")
            session.send({"do": "key", "key": "r", "code": "KeyR"})
            data.unlink()
            session.send({"do": "key", "key": "d", "code": "KeyD"})
            data.write_text("back\n", encoding="utf-8")
            session.send({"do": "key", "key": "d", "code": "KeyD"})
            log_text = session.close()
        finally:
            session.abandon()
    failures.check("FetchBody", "both fetches resolve with the file present",
                   "fetchbody ready" in log_text, log_text)
    failures.check("FetchBody",
                   "a body read after an edit reads the new content",
                   "fetchbody replaced text=new" in log_text, log_text)
    failures.check("FetchBody",
                   "a body read after the file is gone rejects",
                   "fetchbody deleted rejected Error msg=Body read failed: "
                   "file not found: engine:///data.txt" in log_text, log_text)
    failures.check("FetchBody",
                   "the failed read unlocks the body for a retry",
                   "fetchbody deleted text=back" in log_text, log_text)

    # A storage write goes through a temp file renamed over the key file, and
    # an engine's first write removes the temp files an interrupted write left
    # behind. The pattern is the name storageTempName() in
    # jshost/src/EngineHost.cpp makes. fixture's activate hook writes
    # own=self.
    temp_name = re.compile(r"^\.localStorage\.[0-9a-f]{16}\.tmp$")
    in_place_log = "localStorage: wrote "
    with tempfile.TemporaryDirectory() as scratch:
        engine = Path(scratch) / "fixture"
        shutil.copytree(FIXTURE_ENGINES / "fixture", engine,
                        ignore=shutil.ignore_patterns("_storage"))
        storage = engine / "_storage"
        storage.mkdir()
        key_file = storage / "localStorage_own"
        key_file.write_bytes(b"an older, longer value")
        old_file_id = key_file.stat().st_ino
        stale = storage / ".localStorage.0123456789abcdef.tmp"
        stale.write_bytes(b"interrupted")
        hour_ago = time.time() - 3600
        os.utime(stale, (hour_ago, hour_ago))
        recent = storage / ".localStorage.fedcba9876543210.tmp"
        recent.write_bytes(b"in flight")
        out = run_verbs(cli, engine, ['{"do":"hook","name":"activate"}',
                                      '{"do":"quit"}'])
        value = key_file.read_bytes()
        new_file_id = key_file.stat().st_ino
        temps = {path.name for path in storage.iterdir()
                 if temp_name.match(path.name)}
    context = f"value={value!r} temps={sorted(temps)}\n{out}"
    failures.check("StorageWrite", "a write replaces the old value whole",
                   value == b"self", context)
    # On Windows a virus scanner still holding a file can send the write in
    # place by design, which keeps the key file's id.
    failures.check("StorageWrite",
                   "the write puts a new file in place rather than rewriting "
                   "the key file",
                   new_file_id != old_file_id or
                   (os.name == "nt" and in_place_log in out), context)
    failures.check("StorageWrite", "the write leaves no temp file of its own",
                   not temps - {stale.name, recent.name}, context)
    failures.check("StorageWrite",
                   "the first write removes a temp file an interrupted write "
                   "left",
                   stale.name not in temps, context)
    failures.check("StorageWrite",
                   "a recent temp file, maybe another process's write in "
                   "flight, stays",
                   recent.name in temps, context)

    # A reader holds the key file open, so on Windows the rename is refused
    # and the value has to land in place instead.
    with tempfile.TemporaryDirectory() as scratch:
        engine = Path(scratch) / "fixture"
        shutil.copytree(FIXTURE_ENGINES / "fixture", engine,
                        ignore=shutil.ignore_patterns("_storage"))
        storage = engine / "_storage"
        storage.mkdir()
        key_file = storage / "localStorage_own"
        key_file.write_bytes(b"an older, longer value")
        with open(key_file, "rb"):
            out = run_verbs(cli, engine, ['{"do":"hook","name":"activate"}',
                                          '{"do":"quit"}'])
        value = key_file.read_bytes()
        temps = {path.name for path in storage.iterdir()
                 if temp_name.match(path.name)}
    context = f"value={value!r} temps={sorted(temps)}\n{out}"
    failures.check("StorageWrite",
                   "a write lands while a reader holds the key file open",
                   value == b"self", context)
    failures.check("StorageWrite",
                   "a write that a reader blocks leaves no temp file",
                   not temps, context)
    if os.name == "nt":
        failures.check("StorageWrite",
                       "the blocked rename falls back to writing in place",
                       in_place_log in out, context)

    # The storage folder inside an engine folder: a write makes it again when
    # only it was deleted, but not once the engine folder itself is gone.
    with tempfile.TemporaryDirectory() as scratch:
        engine = Path(scratch) / "fixture"
        shutil.copytree(FIXTURE_ENGINES / "fixture", engine,
                        ignore=shutil.ignore_patterns("_storage"))
        storage = engine / "_storage"
        session = CliSession(cli, engine)
        try:
            session.send({"do": "hook", "name": "activate"})
            first_write = (storage / "localStorage_own").is_file()
            if storage.exists():
                remove_tree(storage)
            session.send({"do": "hook", "name": "activate"})
            storage_back = (storage / "localStorage_own").is_file()
            remove_tree(engine)
            session.send({"do": "hook", "name": "activate"})
            engine_back = engine.exists()
            log_text = session.close()
        finally:
            session.abandon()
    failures.check("StorageFolder", "the first write makes the storage folder",
                   first_write, log_text)
    failures.check("StorageFolder",
                   "a write after the storage folder was deleted makes it "
                   "again",
                   storage_back, log_text)
    failures.check("StorageFolder",
                   "a write after the engine folder was deleted does not "
                   "bring it back",
                   not engine_back, log_text)
    failures.check("StorageFolder", "the dropped write is logged",
                   "the engine folder is gone" in log_text, log_text)

    # The load failure's reason reaches the caller, not only the log.
    events = cli_events(cli, "throwfixture", allow_failure=True)
    reasons = load_failure_reasons(events)
    failures.check("LoadFailure",
                   "load() reports why the entry module failed",
                   any(reason.startswith("Entry module rejected: Error: boom")
                       for reason in reasons),
                   json.dumps(events, ensure_ascii=False))
    failures.check("LoadFailure",
                   "the reason's stack ends without a blank line",
                   any("at inner (engine:///index.js" in reason and
                       not reason.endswith("\n") for reason in reasons),
                   json.dumps(events, ensure_ascii=False))

    # prepstackfixture's stack repeats the message on its first line.
    events = cli_events(cli, "prepstackfixture", allow_failure=True)
    reasons = load_failure_reasons(events)
    failures.check("LoadFailure",
                   "a stack that repeats the message prints it once",
                   any(reason.count("Error: prepared boom") == 1 and
                       "at inner" in reason for reason in reasons),
                   json.dumps(events, ensure_ascii=False))

    # Paths the host resolves while loading. Runner-only, since each case is
    # an engine of its own that fails to load; Contract.sh covers fetch().
    def check_load_failure(desc, expected, engine):
        events = cli_events(cli, engine, allow_failure=True)
        failures.check("EnginePath", desc,
                       any(expected in reason
                           for reason in load_failure_reasons(events)),
                       json.dumps(events, ensure_ascii=False))

    def check_import_failure(desc, expected, specifier):
        with tempfile.TemporaryDirectory() as scratch:
            # json.dumps escapes a lone surrogate, as an engine would write it.
            source = f"import {json.dumps(specifier)};\n{ENGINE_STUB}"
            check_load_failure(desc, expected, stage_engine(
                Path(scratch) / "importfixture", source))

    check_import_failure("an import holding an unpaired surrogate fails the "
                         "load, read as U+FFFD",
                         "could not load module 'engine:///\ufffd.js': file "
                         "not found", "./\ud800.js")
    refusal = "backslashes and colons are not allowed: "
    for specifier in ("./sub\\module.js", "/sub\\module.js",
                      "engine:///sub\\module.js", "./index.js::$DATA"):
        check_import_failure(f"an import of {specifier} is refused", refusal,
                             specifier)
    with tempfile.TemporaryDirectory() as scratch:
        check_load_failure("a backslash in the manifest entry is refused",
                           f"Entry module: {refusal}",
                           stage_engine(Path(scratch) / "entryfixture",
                                        ENGINE_STUB, entry=".\\index.js"))

    check_manifest_file(cli, failures)

    check_credits(cli, failures)

    # NTFS takes names holding an unpaired surrogate, which no UTF-8 text can
    # spell: a path that leads to one fails.
    if os.name == "nt":
        import _winapi

        with tempfile.TemporaryDirectory() as scratch:
            engine = stage_engine(Path(scratch) / "linkfixture",
                                  f'import "./link/index.js";\n{ENGINE_STUB}')
            unpaired = stage_engine(engine / "\ud800", ENGINE_STUB)
            link = engine / "link"
            _winapi.CreateJunction(str(unpaired), str(link))
            check_load_failure("an import that leads to a name with an "
                               "unpaired surrogate fails the load",
                               "the file's name is not valid Unicode: ", engine)
            check_load_failure("so does an engine folder that leads to one",
                               "The engine folder's path is not valid Unicode",
                               link)

    # Files in the storage folder that no key's encoded name matches: a byte
    # left raw, one escaped for no reason, an escape cut short, bytes that are
    # not UTF-8, and on Windows an unpaired surrogate.
    foreign = ["localStorage_userName", "localStorage_%6Fwn",
               "localStorage_%4", "localStorage_%FF"]
    if os.name == "nt":
        foreign.append("localStorage_\ud800")
    with tempfile.TemporaryDirectory() as scratch:
        engine = stage_engine(
            Path(scratch) / "storagefixture",
            'localStorage.setItem("own", "1");\n'
            "const keys = Array.from({ length: localStorage.length },\n"
            "  (_, index) => localStorage.key(index));\n"
            "console.log(`listed ${JSON.stringify(keys)}`);\n"
            "localStorage.clear();\n"
            "console.log(`cleared ${localStorage.length}`);\n"
            f"{ENGINE_STUB}")
        storage = engine / "_storage"
        storage.mkdir()
        for name in foreign:
            (storage / name).write_bytes(b"foreign")
        log_text = run_cli(cli, engine, allow_failure=True)
        left = sorted(path.name for path in storage.iterdir())
    failures.check("StorageFolder", "only files named as a key encodes are "
                                    "listed",
                   'listed ["own"]' in log_text, log_text)
    failures.check("StorageFolder",
                   "clear() removes the keys and leaves other files",
                   "cleared 0" in log_text and left == sorted(foreign),
                   f"{ascii(left)}\n{log_text}")

    # intendedLanguage as a host reads it. Runner-only, since fcitx5's tests
    # load every shared fixture.
    def language_log(language):
        with tempfile.TemporaryDirectory() as scratch:
            engine = stage_engine(Path(scratch) / "languagefixture",
                                  ENGINE_STUB, intendedLanguage=language,
                                  modules={"symbolNames": True})
            return log_text_of(cli_events(
                cli, engine, ("--tables", str(FIXTURE_TABLES))))

    form_notice = "is not in the language or language-script form"
    log_text = language_log("zh-TW")
    failures.check("IntendedLanguage",
                   "an intendedLanguage in the region form still loads, and "
                   "the log names the form it should take",
                   f'intendedLanguage "zh-TW" {form_notice}' in log_text,
                   log_text)
    log_text = language_log("zh\nforged line\u001b[2J" + "x" * 100)
    notice = next((line for line in log_text.splitlines()
                   if form_notice in line), "")
    failures.check("IntendedLanguage",
                   "the notice shows an author's value escaped and cut short",
                   'intendedLanguage "zh\\nforged line\\u001b[2J' in notice
                   and "x" * 100 not in notice,
                   log_text)
    log_text = language_log(" zz\u3000")
    failures.check("IntendedLanguage",
                   "whitespace around it goes before the tables are read",
                   "SymbolNames.zz: " in log_text and
                   form_notice not in log_text,
                   log_text)
    log_text = language_log(" \u3000 ")
    failures.check("IntendedLanguage",
                   "whitespace alone counts as no language",
                   "SymbolNames" not in log_text and
                   form_notice not in log_text,
                   log_text)

    # menu: the CLI half of the manifest-menu contract, hand-written because
    # its assertions need stdin verbs, counting, and a second run (the
    # daemon half — fcitx actions, TriggerProperty — lives in
    # fcitx5/test/Menu.sh and MenuUi.sh).
    menu_store = Path(tempfile.mkdtemp()) / "menu-store.txt"

    def run_menu_verbs(commands, extra_args=()):
        return run_verbs(cli, FIXTURE_ENGINES / "menufixture", commands,
                         extra_args)

    out = run_menu_verbs([
        '{"do":"activate"}',
        '{"do":"menu"}',
        '{"do":"menu-flip","key":"verboseHints"}',
        '{"do":"key","key":"a","code":"KeyA"}',
        '{"do":"menu-flip","key":"verboseHints"}',
        '{"do":"menu-flip","key":"undeclared"}',
        '{"do":"menu"}',
        '{"do":"quit"}',
    ], ("--menu-store", str(menu_store)))
    failures.check(
        "Menu", "declared keys read their defaults in declaration order",
        'menufx eval keys=[\\"strictMode\\",\\"verboseHints\\",\\"extraPanel\\"]'
        " strict=false verbose=true extra=false undeclared=undefined" in out,
        out)
    failures.check(
        "Menu", "the resolved menu keeps declaration order and dividers",
        '{"event":"menu","items":['
        '{"key":"strictMode","label":"Strict matching","value":false,"disabled":false},'
        '{"divider":true},'
        '{"key":"verboseHints","label":"Verbose hints","value":true,"disabled":false},'
        '{"divider":true},'
        '{"key":"extraPanel","label":"Extra panel","value":false,"disabled":false}]}'
        in out, out)
    failures.check(
        "Menu", "a host flip reports the change",
        '{"event":"menu-flip","changed":true}' in out, out)
    failures.check(
        "Menu", "the host flip dispatches menuchange with no key",
        "menufx menuchange key=undefined strict=false verbose=false"
        " extra=false" in out, out)
    failures.check(
        "Menu", "exactly one menuchange fires (self-write does not echo)",
        out.count("menufx menuchange") == 1, out)
    failures.check(
        "Menu", "a JS self-write acts immediately",
        "menufx self-write strict=true" in out, out)
    failures.check(
        "Menu", "a flip on a disabled item is refused",
        out.count('{"event":"menu-flip","changed":false}') == 2, out)
    failures.check(
        "Menu", "an undeclared-key flip is ignored with a notice",
        "menu flip ignored, undeclared key: undeclared" in out, out)
    failures.check(
        "Menu", "the final resolved menu reflects values and disabling",
        '{"key":"verboseHints","label":"Verbose hints","value":false,"disabled":true}'
        in out, out)

    failures.check(
        "Menu", "the store holds every declared value after the run",
        menu_store.read_text(encoding="utf-8")
        == "strictMode=true\nverboseHints=false\nextraPanel=false\n",
        menu_store.read_text(encoding="utf-8"))
    out = run_menu_verbs(['{"do":"quit"}'],
                         ("--menu-store", str(menu_store), "--activate"))
    failures.check(
        "Menu", "persisted values survive into the next session",
        'menufx eval keys=[\\"strictMode\\",\\"verboseHints\\",\\"extraPanel\\"]'
        " strict=true verbose=false extra=false undeclared=undefined" in out,
        out)

    out = run_menu_verbs([
        '{"do":"activate"}',
        '{"do":"menu"}',
        '{"do":"quit"}',
    ], ("--settings", '{"hideExtras":true}'))
    failures.check(
        "Menu", "hiddenWhen via settings drops the item and its divider",
        '{"event":"menu","items":['
        '{"key":"strictMode","label":"Strict matching","value":false,"disabled":false},'
        '{"divider":true},'
        '{"key":"verboseHints","label":"Verbose hints","value":true,"disabled":false}]}'
        in out, out)
    failures.check(
        "Menu", "hidden items still list among the declared keys",
        'keys=[\\"strictMode\\",\\"verboseHints\\",\\"extraPanel\\"]' in out,
        out)

    # Condition grammar: every operator form decides one conditionfixture
    # item's visibility, so the resolved menu is the whole assertion. Only
    # exercised here — the daemon suites cover the equals leaf.
    out = run_verbs(
        cli, FIXTURE_ENGINES / "conditionfixture",
        ['{"do":"activate"}', '{"do":"menu"}', '{"do":"quit"}'],
        ("--settings", '{"shape":{"a":1,"b":2},"list":[1,2,3]}'))
    visible = []
    disabled = []
    for line in out.splitlines():
        event = parse_event(line)
        if event is not None and event.get("event") == "menu":
            visible = [item["key"] for item in event["items"]]
            disabled = [item["key"] for item in event["items"]
                        if item["disabled"]]
    failures.check(
        "Condition", "every declared item is a key regardless of visibility",
        'condfx eval keys=[\\"base\\",\\"missingNotEquals\\",'
        '\\"missingEqualsNull\\",\\"inList\\",\\"notInList\\",'
        '\\"anyOfHidden\\",\\"allOfShown\\",\\"notShown\\",'
        '\\"implicitAllOf\\",\\"deepObject\\",\\"deepArray\\",'
        '\\"disabledByDeep\\"]' in out, out)
    # notEquals/equals-null against an absent key exercise the missing-key
    # -> null rule; in/notIn, anyOf/allOf/not and the bare-array implicit
    # allOf each gate one item; the deep pair compares an object with its
    # keys in the other order and an array element-wise.
    failures.check(
        "Condition", "each operator form resolves to the expected visibility",
        visible == ["base", "notInList", "allOfShown", "notShown",
                    "disabledByDeep"], f"{visible}\n{out}")
    failures.check(
        "Condition", "disabledWhen marks without hiding",
        disabled == ["disabledByDeep"], f"{disabled}\n{out}")

    # The page range the index labels address. The CLI has no pager, so only
    # the first page is observable here; fcitx5/test/Navigation.sh covers
    # paging onto a short last page.
    out = run_verbs(cli, FIXTURE_ENGINES / "pagerangefixture", [
        '{"do":"activate"}',
        '{"do":"key","key":"a","code":"KeyA"}',
        '{"do":"key","key":"z","code":"KeyZ"}',
        '{"do":"quit"}',
    ])
    failures.check("PageRange", "the snapshot reports the first page's range",
                   "cw-range start=0 end=3 visible=true" in out, out)

    # The staging follows the session's rule for a declined key: it ends
    # whatever the engine has up, a composition it started for that key
    # (KeyJ) and a message it raised for it (KeyH) included, as well as the
    # list (KeyB) and the message (KeyG) the key found. Over a composition
    # (KeyA composes and shows a message) it ends that too, unless the key is
    # held with Control, which goes on as a shortcut and leaves everything up
    # for the next key to end. KeyD is declined and logs what it saw, so the
    # KeyD after a takedown shows it.
    out = run_verbs(cli, FIXTURE_ENGINES / "messagefixture", [
        '{"do":"activate"}',
        *(key_verb(code) for code in ("KeyJ", "KeyD", "KeyH", "KeyD", "KeyB",
                                      "KeyD", "KeyD", "KeyG", "KeyD", "KeyD",
                                      "KeyG")),
        '{"do":"key","key":"CapsLock","code":"CapsLock"}',
        key_verb("KeyD"),
        key_verb("KeyA"),
        '{"do":"key","key":"d","code":"KeyD","ctrl":true}',
        key_verb("KeyD"),
        key_verb("KeyD"),
        '{"do":"quit"}',
    ])
    events = list(filter(None, map(parse_event, out.splitlines())))
    seen = [entry.partition("] ")[2] for entry in log_entries_of(events)
            if "seen KeyD" in entry]
    raised = [(event.get("name"), event.get("args")) for event in events
              if event.get("event") == "action"]
    idle = "message=null visible=false composing=false"
    composing = "message=No match visible=false composing=true"
    failures.check(
        "Message", "a composition started while declining ends",
        ("enterAssociatedMode", ["字", ["典"]]) in raised
        and seen[:1] == [f"seen KeyD {idle}"], out)
    failures.check(
        "Message", "a message raised while declining goes too",
        ("updateMessage", ["Passed", None]) in raised
        and seen[1:2] == [f"seen KeyD {idle}"], out)
    failures.check(
        "Message", "a declined key takes down an idle list",
        seen[2:4] == ["seen KeyD message=null visible=true composing=false",
                      f"seen KeyD {idle}"], out)
    failures.check(
        "Message", "a declined key takes down an idle message",
        seen[4:6] == ["seen KeyD message=Idle visible=false composing=false",
                      f"seen KeyD {idle}"], out)
    failures.check(
        "Message", "a lock key alone never reaches the engine",
        seen[6:7] == ["seen KeyD message=Idle visible=false composing=false"],
        out)
    failures.check(
        "Message", "a Control key over a composition leaves it up",
        seen[7:9] == [f"seen KeyD {composing}", f"seen KeyD {composing}"], out)
    failures.check(
        "Message", "a declined key over a composition ends it",
        seen[8:] == [f"seen KeyD {composing}", f"seen KeyD {idle}"], out)

    # navigationIntent reads its modifiers as booleans, like candidateIndex
    # beside it: a Shift of 1 does not reverse Tab and an Alt of "no" does not
    # veto the arrow, while a true Shift still vetoes one.
    out = run_verbs(cli, FIXTURE_ENGINES / "intentfixture", [
        '{"do":"activate"}',
        '{"do":"key","key":"z","code":"KeyZ"}',
        '{"do":"quit"}',
    ])
    failures.check("Navigation", "navigationIntent ignores non-boolean modifiers",
                   "intentfx loose itemForward up none" in out, out)
    failures.check("Navigation", "Ctrl or Meta disqualifies a navigation key",
                   "intentfx mods none none" in out, out)
    failures.check("Navigation",
                   "a keypad key with NumLock off navigates by its key",
                   "intentfx keypad pageDown none" in out, out)
    failures.check("Navigation", "a remapped key navigates as the key it names",
                   "intentfx remap left none itemForward" in out, out)
    failures.check("Navigation", "a key without a name navigates by its code",
                   "intentfx unnamed down" in out, out)

    # A host that brings its own navigation rule answers navigationIntent by
    # it: here one where Tab, typed or remapped, navigates nowhere.
    out = run_verbs(cli, FIXTURE_ENGINES / "intentfixture", [
        '{"do":"activate"}',
        '{"do":"key","key":"z","code":"KeyZ"}',
        '{"do":"quit"}',
    ], extra_args=["--no-tab-navigation"])
    failures.check("Navigation", "the host's own rule answers navigationIntent",
                   "intentfx loose none up none" in out
                   and "intentfx remap left none none" in out, out)

    # candidateIndex's own rules (AssociatedKeys.sh's other checks need the
    # session layer): KeyQ replays the helper against synthetic events.
    out = run_verbs(cli, FIXTURE_ENGINES / "shiftindexfixture", [
        '{"do":"activate"}',
        '{"do":"key","key":"q","code":"KeyQ"}',
        '{"do":"quit"}',
    ])
    for desc, expected in parse_variable_checks("AssociatedKeys",
                                                "candidate_index"):
        failures.check("AssociatedKeys", desc, expected in out, out)

    # event.beep() reaches the host as a no-arg action, and repeat calls
    # within one event collapse: KeyA beeps once, KeyZ three times, so two
    # actions arrive in total.
    out = run_verbs(cli, FIXTURE_ENGINES / "beepfixture", [
        '{"do":"activate"}',
        '{"do":"key","key":"a","code":"KeyA"}',
        '{"do":"key","key":"z","code":"KeyZ"}',
        '{"do":"quit"}',
    ])
    failures.check("Beep", "beep arrives as an action with no arguments",
                   '{"event":"action","name":"beep","args":[]}' in out, out)
    failures.check("Beep", "repeat calls in one event collapse into one action",
                   out.count('{"event":"action","name":"beep"') == 2, out)

    # An event's mutators act only during the call that received it. KeyA's
    # kept event commits from KeyZ and from each lifecycle hook, all with a
    # handler installed, so jshost itself has to refuse them; only KeyZ's own
    # commit may arrive.
    out = run_verbs(cli, FIXTURE_ENGINES / "staleeventfixture", [
        '{"do":"activate"}',
        '{"do":"key","key":"a","code":"KeyA"}',
        '{"do":"key","key":"z","code":"KeyZ"}',
        '{"do":"hook","name":"activate"}',
        '{"do":"hook","name":"compositionEnded"}',
        '{"do":"hook","name":"deactivate"}',
        '{"do":"quit"}',
    ])
    failures.check("StaleEvent", "the running call's own event still acts",
                   '{"event":"action","name":"commit","args":["fresh"]}'
                   in out, out)
    failures.check("StaleEvent", "a kept event acts in no later call",
                   '"args":["stale-' not in out, out)
    failures.check("StaleEvent", "each ignored call is logged",
                   out.count("called on an event whose hook has returned")
                   == 4, out)

    # Preferred languages as a platform spells them: navigator.languages keeps
    # only the scripts a tag's language and region do not imply, and a bare
    # zh picks the zh-Hans manifest name. Turning glibc locale names into
    # these tags is fcitx5's half, in fcitx5/test/Languages.sh.
    log_text = run_cli(cli, "contractfixture", (
        "--languages", "sr-Cyrl-RS,uz-Latn-UZ,zh-Hant-TW,sr-Latn-RS"))
    failures.check(
        "Languages", "redundant scripts drop and meaningful ones stay",
        'nav-languages ["sr-RS","sr","uz-UZ","uz","zh-TW","zh","sr-Latn-RS"]'
        in log_text, log_text)
    log_text = run_cli(cli, "langfixture", ("--languages", "zh"))
    failures.check("Languages", "a bare zh picks the zh-Hans manifest name",
                   "langfx name 简" in log_text, log_text)

    # ExampleEngine end-to-end smoke: compose -> candidates -> commit
    # (engines/example has no other automated test).
    out = run_verbs(cli, REPO_ROOT / "engines" / "example", [
        '{"do":"activate"}',
        '{"do":"wait-quiescent"}',
        '{"do":"key","key":"h","code":"KeyH"}',
        '{"do":"key","key":"i","code":"KeyI"}',
        '{"do":"key","key":" ","code":"Space"}',
        '{"do":"quit"}',
    ])
    failures.check("example", "the demo table loads through fetch",
                   "demo.txt loaded, entries: 4" in out, out)
    failures.check("example", "typing composes marked text",
                   '{"event":"action","name":"updateMarkedText","args":["HI",null]}'
                   in out, out)
    failures.check("example", "space commits the top candidate",
                   '"name":"commit","args":[{"candidate":"哈囉"' in out, out)

    with tempfile.TemporaryDirectory() as scratch:
        check_watchdog(cli, failures, Path(scratch))

    # The argument-reading rules (docs: jshost/argument-reading-rules.md),
    # pinned on the host's decoded form of each mutator call. One run per
    # fixture; each key's events are the output up to its key-result. The
    # fcitx5 suites of the same names keep the session-level checks (paging,
    # the clamps, what reaches the client).
    def present(expected):
        return lambda events: expected in events

    def absent(expected):
        return lambda events: expected not in events

    def occurrences(expected, times):
        return lambda events: events.count(expected) == times

    decoded_rules = [
        ("CandidateArguments", "candargfixture", [
            ("KeyA", [
                ("a number item, a null item and number fields decode to text",
                 present('"name":"updateCandidates","items":[{"text":"42"},'
                         '{"text":""},{"text":"7","annotation":"8"}]')),
            ]),
            ("KeyB", [
                ("commit(42) decodes to the number's text",
                 present('{"event":"decoded","name":"commit",'
                         '"candidate":{"text":"42"}}')),
            ]),
            ("KeyK", [
                ("a null payload counts as a payload",
                 present('"name":"commit","candidate":{"text":"k",'
                         '"payload":true}}')),
            ]),
            ("KeyL", [
                ("an undefined payload is none",
                 present('"name":"commit","candidate":{"text":"l"}}')),
            ]),
            ("KeyD", [
                ("commitCandidateAtIndex without a number reaches the host",
                 occurrences('"name":"commitCandidateAtIndex","args"', 4)),
                ("and decodes to nothing",
                 absent('{"event":"decoded","name":"commitCandidateAtIndex"')),
            ]),
            ("KeyE", [
                ("commitCandidateAtIndex(1) decodes as 1",
                 present('{"event":"decoded","name":"commitCandidateAtIndex",'
                         '"index":1}')),
            ]),
            ("KeyF", [("a pageSize above 11 is not given",
                       present('"pageSize":null'))]),
            ("KeyG", [("a fractional pageSize is not given",
                       present('"pageSize":null'))]),
            ("KeyH", [("an unknown layoutDirection is not given",
                       present('"layoutDirection":null'))]),
            ("KeyI", [("non-ASCII indexLabels are not given",
                       present('"indexLabels":null'))]),
            ("KeyJ", [
                ("valid overrides decode as given",
                 present('"pageSize":2,"indexLabels":"xyz",'
                         '"layoutDirection":"horizontal"')),
            ]),
            ("KeyM", [
                ("the boolean window options and the anchor decode as given",
                 present('"initialHighlight":0,"anchorAt":3,"pageSize":null,'
                         '"indexLabels":null,"layoutDirection":null,'
                         '"handleNavigationKeys":false,'
                         '"handleIndexLabelKeys":false,'
                         '"indexLabelDigitsRequireShift":true')),
            ]),
            ("KeyN", [
                ("a message's anchor and duration decode as given",
                 present('"name":"updateMessage","text":"m","anchorAt":2,'
                         '"duration":500')),
            ]),
            ("KeyO", [
                ("wrapping decodes from a real boolean",
                 present('"name":"navigateCandidates",'
                         '"direction":"itemForward","wrapping":true')),
                ("and not from a number",
                 present('"name":"navigateCandidates","direction":"down",'
                         '"wrapping":false')),
            ]),
        ]),
        ("IntegerOptions", "intoptfixture", [
            ("KeyA", [("a NaN cursor is not given",
                       present('"name":"updateMarkedText","text":"xyz",'
                               '"cursor":null'))]),
            ("KeyB", [("a cursor of 2 ** 32 saturates instead of wrapping",
                       present('"cursor":2147483647'))]),
            ("KeyC", [
                ("staging Infinity saturates", present('"staged":2147483647')),
                ("and the flush follows it",
                 present('{"event":"decoded","name":"flushStaged",'
                         '"append":""}')),
            ]),
            ("KeyD", [("an emphasis ending at Infinity saturates",
                       present('"emphasis":[0,2147483647]'))]),
            ("KeyE", [("initialHighlight 2 ** 31 saturates",
                       present('"initialHighlight":2147483647'))]),
            ("KeyF", [("initialHighlight -Infinity saturates negative",
                       present('"initialHighlight":-2147483648'))]),
        ]),
        ("TextArguments", "textargfixture", [
            ("KeyB", [("an undefined marked text reads as empty",
                       present('"name":"updateMarkedText","text":""'))]),
            ("KeyD", [("a null message reads as empty",
                       present('"name":"updateMessage","text":""'))]),
            ("KeyE", [
                ("an undefined held text reads as empty, follow-ups kept",
                 present('"name":"enterAssociatedMode","heldText":"",'
                         '"candidates":["甲"]')),
            ]),
            ("KeyF", [("a number message stringifies",
                       present('"name":"updateMessage","text":"42"'))]),
            ("KeyG", [("an undefined follow-up reads as empty",
                       present('"candidates":["","甲"]'))]),
            ("KeyH", [
                ("a staged of -1 is given as is",
                 present('"text":"x","cursor":null,"staged":-1')),
                ("a number flush text stringifies",
                 present('"name":"flushStaged","append":"42"')),
            ]),
        ]),
    ]
    for suite, fixture, keys in decoded_rules:
        out = run_verbs(cli, FIXTURE_ENGINES / fixture, [
            '{"do":"activate"}',
            *(key_verb(code) for code, _ in keys),
            '{"do":"quit"}',
        ])
        segments = out.split('{"event":"key-result"')
        failures.check(suite, "every key reports a result",
                       len(segments) == len(keys) + 1, out)
        for (code, checks), events in zip(keys, segments):
            for desc, check in checks:
                failures.check(suite, f"{code}: {desc}", check(events), events)

    if failures.count:
        sys.exit(f"{failures.count} check(s) failed")
    print("All contract checks passed.")


if __name__ == "__main__":
    main()
