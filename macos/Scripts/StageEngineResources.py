#!/usr/bin/env python3
"""Stage Engine Resources phase: puts into the app's Resources what Xcode's
own Copy Resources phase does not.

  <Name>Engine/Resources/      -> <Name>/          a native engine's files
  shared/js/globals.js         -> JavaScript/
  LICENSE                      -> the root         as MacishType.LICENSE.txt
  tables/                      -> the root         engine-agnostic tables
  engines/<id>/                -> Engines/<id>/    the BUILT_IN_ENGINES
  InfoPlist.xcstrings + names  -> <language>.lproj/InfoPlist.strings

A native engine's source folder name ends in exactly one "Engine", which its
folder in the app drops. That folder must be excluded from Copy Resources
(Build Rules: Apply Once to Folder), or its files also land in the root, where
nothing here removes them.

The folders without an extension at the root of Resources are this script's:
one it did not stage this time, such as a removed engine's from an earlier
build, is deleted. What Xcode puts there itself carries an extension.

Every *-symbolic.svg in a Resources folder, and each built-in engine's icon,
becomes a TIFF of the same name without "-symbolic" in the same place; the
SVG itself stays out of the app.
"""

import json
import os
import plistlib
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.dont_write_bytecode = True
import BuiltInEngines  # noqa: E402

ICON_SOURCE_SUFFIX = BuiltInEngines.ICON_SOURCE_SUFFIX
# What an engine folder holds for its development only; the same patterns
# fcitx5 and Windows leave out.
ENGINE_DEV_FILES = ["setup.py", "*.test.mjs", "README.md", "_storage", "__pycache__", ".git*"]
SHARED_TABLES = [
    "AssociatedDictionary.zh-Hant.txt", "WordFrequency.zh-Hant.txt",
    "SymbolNames.zh-Hant.txt", "McBopomofo.LICENSE.txt", "CLDR.LICENSE.txt",
]


def run_quietly(*command):
    """Runs a tool that reports its progress, showing the output only if it fails."""
    result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode:
        sys.stderr.buffer.write(result.stdout)
        raise subprocess.CalledProcessError(result.returncode, command)


def convert_icon(svg, tiff):
    """A 16 pt menu bar icon at 1x and 2x, as the system expects it."""
    with tempfile.TemporaryDirectory() as scratch:
        sizes = []
        for pixels in (16, 32):
            sizes.append(os.path.join(scratch, f"{pixels}.tiff"))
            run_quietly("/usr/bin/sips", "-s", "format", "tiff", "-z", str(pixels), str(pixels),
                        svg, "--out", sizes[-1])
        run_quietly("/usr/bin/tiffutil", "-cathidpicheck", *sizes, "-out", tiff)


def icons_in(source, destination):
    """Each icon source under a folder, with the TIFF it becomes."""
    return [
        (svg, os.path.join(destination, str(svg.relative_to(source))[:-len(ICON_SOURCE_SUFFIX)] + ".tiff"))
        for svg in Path(source).rglob("*" + ICON_SOURCE_SUFFIX)]


def sync(source, destination, excludes):
    os.makedirs(destination, exist_ok=True)
    run_quietly("/usr/bin/rsync", "-a", "--delete",
                *(f"--exclude={pattern}" for pattern in excludes),
                f"{source}/", f"{destination}/")


def stage_built_in_engine(engine, destination):
    # The engine's generated tables are gitignored; setup.py copies them out of
    # tables/, which the Check External Resources phase found current.
    if os.path.isfile(os.path.join(engine.source, "setup.py")):
        subprocess.run([sys.executable, "setup.py"], cwd=engine.source, check=True)
    # Anchored: the icon's variants sit beside the manifest.
    icon_files = ["/" + engine.icon + suffix for suffix in (ICON_SOURCE_SUFFIX, ".svg", ".png")]
    sync(engine.source, destination, ENGINE_DEV_FILES + icon_files)


def remove_other_folders(parent, keeping):
    for name in os.listdir(parent):
        path = os.path.join(parent, name)
        if name not in keeping and "." not in name and os.path.isdir(path):
            print(f"Removing {path}, which this build does not stage")
            shutil.rmtree(path)


def write_mode_names(engines, catalog_path, bundle_id, resources):
    """The input modes' localized names: the catalog's, plus each built-in
    engine's own. Written whole, in the form Xcode compiles a catalog to."""
    with open(catalog_path, encoding="utf-8") as file:
        strings = json.load(file)["strings"]
    languages = sorted({language for entry in strings.values()
                        for language in entry.get("localizations", {})})
    for language in languages:
        names = {
            key: entry["localizations"][language]["stringUnit"]["value"]
            for key, entry in strings.items() if language in entry.get("localizations", {})
        }
        for engine in engines:
            names[f"{bundle_id}.{engine.id}"] = engine.localized_name(language)
        folder = os.path.join(resources, language + ".lproj")
        os.makedirs(folder, exist_ok=True)
        xml = plistlib.dumps(names, fmt=plistlib.FMT_XML, sort_keys=True).decode("utf-8")
        with open(os.path.join(folder, "InfoPlist.strings"), "wb") as file:
            file.write(b"\xff\xfe" + xml.encode("utf-16-le"))


def main():
    project = os.environ["SRCROOT"]
    app_source = os.path.join(project, "MacishType")
    repo = os.path.dirname(project)
    resources = os.path.join(
        os.environ["TARGET_BUILD_DIR"], os.environ["UNLOCALIZED_RESOURCES_FOLDER_PATH"])
    engines = BuiltInEngines.resolve()

    icons = icons_in(os.path.join(app_source, "Resources"), resources)
    staged = {"JavaScript"}
    for folder in Path(app_source).rglob("*Engine/Resources"):
        name = folder.parent.name[:-len("Engine")]
        staged.add(name)
        destination = os.path.join(resources, name)
        sync(folder, destination, ["*" + ICON_SOURCE_SUFFIX])
        icons += icons_in(folder, destination)

    os.makedirs(os.path.join(resources, "JavaScript"), exist_ok=True)
    shutil.copy2(os.path.join(repo, "shared", "js", "globals.js"),
                 os.path.join(resources, "JavaScript"))
    shutil.copy2(os.path.join(repo, "LICENSE"),
                 os.path.join(resources, "MacishType.LICENSE.txt"))
    for table in SHARED_TABLES:
        shutil.copy2(os.path.join(repo, "tables", table), resources)

    if engines:
        staged.add(BuiltInEngines.BUNDLE_FOLDER)
        engines_folder = os.path.join(resources, BuiltInEngines.BUNDLE_FOLDER)
        for engine in engines:
            stage_built_in_engine(engine, os.path.join(engines_folder, engine.id))
            icons.append((engine.icon_source, os.path.join(resources, engine.bundle_icon)))
        remove_other_folders(engines_folder, keeping={engine.id for engine in engines})
    remove_other_folders(resources, keeping=staged)

    # After every sync, which would delete the TIFFs again.
    with ThreadPoolExecutor() as pool:
        list(pool.map(lambda icon: convert_icon(*icon), icons))
    write_mode_names(engines, os.path.join(app_source, "InfoPlist.xcstrings"),
                     os.environ["PRODUCT_BUNDLE_IDENTIFIER"], resources)
    print("Built-in engines: " + (", ".join(engine.id for engine in engines) or "none"))


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        command = " ".join(map(str, error.cmd))
        print(f"error: {command} failed with status {error.returncode}", file=sys.stderr)
        sys.exit(1)
