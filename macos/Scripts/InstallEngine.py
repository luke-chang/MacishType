#!/usr/bin/env python3
"""Interactive loader for the repo's engine folders.

Lists the engines under <repo>/engines/, runs the picked one's setup.py, if it
ships one, so its generated data tables are in place, and opens MacishType's
Settings on a JS page with the folder picker already inside the engine's
folder. The sandbox only grants access to a folder the user picks, so clicking
Open there is what loads the engine.

Nothing is copied: MacishType loads a JS engine straight from its source
folder, into the first of its JS input sources that has none, or into JS 1
once they all have one. Picking an engine already loaded only reruns its
setup.py and opens its page.
"""

import json
import os
import subprocess
import sys
from urllib.parse import quote

# Resolved, because MacishType compares the folder with the one it has loaded
# as a string.
SCRIPT_DIR = os.path.dirname(os.path.realpath(__file__))
REPO_ROOT = os.path.dirname(os.path.dirname(SCRIPT_DIR))
SOURCE_DIR = os.path.join(REPO_ROOT, "engines")


def display_name(manifest_path):
    """The manifest's `name`, which is either a string or a locale map."""
    try:
        with open(manifest_path, encoding="utf-8") as handle:
            name = json.load(handle).get("name")
    except (OSError, ValueError):
        return ""
    if isinstance(name, str):
        return name
    if isinstance(name, dict):
        for locale in ("en", *sorted(name)):
            if isinstance(name.get(locale), str):
                return name[locale]
    return ""


def discover():
    """Engine folders, in the order they are listed."""
    found = []
    for entry in sorted(os.listdir(SOURCE_DIR)):
        source = os.path.join(SOURCE_DIR, entry)
        manifest = os.path.join(source, "manifest.json")
        if os.path.isfile(manifest):
            found.append({"id": entry, "source": source,
                          "name": display_name(manifest)})
    return found


def prompt_selection(engines):
    """The engine picked by number, or None."""
    width = max(len(engine["id"]) for engine in engines)
    print(f"Engines in {SOURCE_DIR}:\n")
    for index, engine in enumerate(engines, 1):
        print(f"  {index}) {engine['id']:<{width}}  {engine['name']}".rstrip())
    print()
    while True:
        answer = input("Install which? (number, empty to cancel): ").strip()
        if not answer:
            return None
        if answer.isdecimal() and 1 <= int(answer) <= len(engines):
            return engines[int(answer) - 1]
        print(f'  "{answer}" is not one of the numbers above.')


def run_setup(engine):
    """Runs the engine's setup.py, if it ships one. Returns whether it
    succeeded."""
    if not os.path.isfile(os.path.join(engine["source"], "setup.py")):
        return True
    print("Running setup.py...", flush=True)
    return subprocess.run([sys.executable, "setup.py"],
                          cwd=engine["source"]).returncode == 0


def main():
    if sys.argv[1:]:
        print("Usage: InstallEngine.py", file=sys.stderr)
        sys.exit(2)
    if not sys.stdin.isatty():
        sys.exit("install-engine needs a terminal to ask what to install.")
    engines = discover()
    if not engines:
        sys.exit(f"No engine folder with a manifest.json in {SOURCE_DIR}")
    engine = prompt_selection(engines)
    if engine is None:
        print("Nothing selected.")
        return
    print()
    if not run_setup(engine):
        sys.exit("✗ setup.py failed; engine not installed")
    url = f"macishtype://settings/JSExternal?folder={quote(engine['source'])}"
    if subprocess.run(["open", url]).returncode:
        sys.exit("✗ Could not open MacishType's Settings. Run `make install`"
                 " first if it is\n  not installed, or is a version without"
                 " macishtype:// links.")
    print(f"✓ Opened MacishType's Settings. Click Open in the folder picker to"
          f" load\n  {engine['source']}\n"
          "  With no picker, the page shown already has that folder"
          " loaded.\n\n"
          "To type with it, add the JS input source that page is for (JS 1,"
          " JS 2 or JS 3)\nfrom the MacishType section in System Settings →"
          " Keyboard → Input Sources → +\nif it is not in your list yet.")


if __name__ == "__main__":
    try:
        main()
    except (EOFError, KeyboardInterrupt):
        sys.exit("\nCancelled.")
