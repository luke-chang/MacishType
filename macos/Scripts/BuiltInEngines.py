#!/usr/bin/env python3
"""The JavaScript engines built into the app, chosen by BUILT_IN_ENGINES.

BUILT_IN_ENGINES names folders of <repo>/engines, separated by spaces or
commas; `all` is every folder there with a manifest.json. A folder's name is
the engine's id: the suffix of its input mode's id, and its folder in the app.

Run from the Generate Build Info Header phase, with Xcode's build settings in
the environment, this prints the two macros Info.plist's placeholder comments
expand to: one input mode per engine. StageEngineResources.py imports it for
the same list.
"""

import json
import os
import plistlib
import re
import sys

ENGINE_ID = re.compile(r"[A-Za-z0-9_-]+")
# What the app takes for something else: the General page of Settings, and the
# slots for external engines (InputEngine.makeEngine goes by the prefix).
RESERVED_ID = re.compile(r"general|(CIN|JS)External.*", re.IGNORECASE)
LANGUAGE_TAG = re.compile(r"[A-Za-z]{2,3}(-[A-Za-z0-9]{1,8})*")
DEFAULT_LANGUAGE = "zh-Hant"
ICON_SOURCE_SUFFIX = "-symbolic.svg"
# The engines' folder in the app's Resources.
BUNDLE_FOLDER = "Engines"
# Where the two macros expand, and so what Info.plist has to hold.
PLACEHOLDERS = ("BUILT_IN_MODE_ORDER", "BUILT_IN_MODES")


def fail(message):
    print(f"error: BUILT_IN_ENGINES: {message}", file=sys.stderr)
    sys.exit(1)


class Engine:
    def __init__(self, engine_id, source, manifest):
        self.id = engine_id
        self.source = source
        self.name = manifest.get("name")
        self.icon = non_blank(manifest.get("icon")) or "icon"
        self.language = non_blank(manifest.get("intendedLanguage")) or DEFAULT_LANGUAGE

    @property
    def icon_source(self):
        return os.path.join(self.source, self.icon + ICON_SOURCE_SUFFIX)

    @property
    def bundle_icon(self):
        return f"{BUNDLE_FOLDER}/{self.id}/{self.icon}.tiff"

    def localized_name(self, language):
        return resolve_localizable(self.name, language) or self.id


def non_blank(value):
    return value.strip() if isinstance(value, str) and value.strip() else None


def chinese_script(language):
    """The script a Chinese tag names or implies; None for other languages."""
    subtags = language.split("-")
    if subtags[0].lower() != "zh":
        return None
    for subtag in subtags[1:]:
        if subtag.lower() in ("hant", "hans"):
            return subtag.capitalize()
    regions = {subtag.upper() for subtag in subtags[1:]}
    return "Hant" if regions & {"TW", "HK", "MO"} else "Hans"


def resolve_localizable(value, language):
    """A manifest's Localizable in `language`, by the rules of engines/README.md."""
    if isinstance(value, str):
        return non_blank(value)
    if not isinstance(value, dict):
        return None
    texts = {key: text for key, text in value.items() if isinstance(text, str)}
    keys = [language]
    script = chinese_script(language)
    if script == "Hant":
        keys += ["zh-Hant", "zh-TW"]
    elif script == "Hans":
        keys += ["zh-Hans", "zh-CN"]
    keys += [language.split("-")[0], "en"] + sorted(texts)
    for key in keys:
        if key in texts:
            return non_blank(texts[key])
    return None


def source_info_plist():
    return os.path.join(os.environ["SRCROOT"], os.environ["INFOPLIST_FILE"])


def fixed_mode_ids():
    """The id suffixes of the input modes Info.plist itself declares."""
    with open(source_info_plist(), "rb") as file:
        modes = plistlib.load(file)["ComponentInputModeDict"]["tsInputModeListKey"]
    return [mode.rsplit(".", 1)[-1] for mode in modes]


def resolve():
    """The engines BUILT_IN_ENGINES names, in its order; exits on a bad one."""
    engines_dir = os.path.normpath(os.path.join(os.environ["SRCROOT"], "..", "engines"))
    found = sorted(
        name for name in os.listdir(engines_dir)
        if ENGINE_ID.fullmatch(name)
        and os.path.isfile(os.path.join(engines_dir, name, "manifest.json")))
    names = os.environ.get("BUILT_IN_ENGINES", "").replace(",", " ").split()
    if len(names) == 1 and names[0].lower() == "all":
        names = found

    fixed = fixed_mode_ids()
    folders = set()
    engines = []
    for name in dict.fromkeys(names):
        if not ENGINE_ID.fullmatch(name):
            fail(f'"{name}" is not a valid engine id (want [A-Za-z0-9_-])')
        # Listed rather than probed: a case-insensitive volume would answer for
        # a name in the wrong case, and the name becomes the engine's id.
        if name not in found:
            fail(f"engines/{name}/manifest.json not found")
        if RESERVED_ID.fullmatch(name):
            fail(f'"{name}" is a name MacishType uses itself; rename the engine folder')
        # Case is enough to tell input modes apart, but not the engines' folders.
        if name in fixed or name.lower() in folders:
            fail(f'"{name}" is already the id of another input mode')
        folders.add(name.lower())

        source = os.path.join(engines_dir, name)
        try:
            with open(os.path.join(source, "manifest.json"), encoding="utf-8") as file:
                manifest = json.load(file)
        except (OSError, ValueError) as error:
            fail(f"engines/{name}/manifest.json: {error}")
        if not isinstance(manifest, dict):
            fail(f"engines/{name}/manifest.json is not an object")

        engine = Engine(name, source, manifest)
        if not LANGUAGE_TAG.fullmatch(engine.language):
            fail(f'engines/{name}: "{engine.language}" is not a language tag')
        icon = engine.icon + ICON_SOURCE_SUFFIX
        if re.search(r"[\\:]", icon) or os.path.isabs(icon) or ".." in icon.split("/"):
            fail(f'engines/{name}: icon "{engine.icon}" leaves the engine folder')
        if not os.path.isfile(engine.icon_source):
            fail(f"engines/{name}/{icon} not found; the menu bar icon is made from it")
        engines.append(engine)
    return engines


def text(value):
    """`value` as character references alone, so that nothing in it is a token
    the preprocessor would expand, respace, or read as a comment or a quote."""
    return "".join(f"&#{ord(character)};" for character in value)


def element(tag, value):
    return f"<{tag}>{text(value)}</{tag}>"


def mode_entry(mode_id, engine):
    icon = engine.bundle_icon
    script = next(
        (subtag.capitalize() for subtag in engine.language.split("-")[1:]
         if len(subtag) == 4 and subtag.isalpha()), None)
    repertoire = (
        element("key", "tsInputModeCharacterRepertoireKey")
        + "<array>" + element("string", script) + "</array>") if script else ""
    return "".join([
        element("key", mode_id), "<dict>",
        element("key", "TISInputSourceID"), element("string", mode_id),
        element("key", "TISIntendedLanguage"), element("string", engine.language),
        element("key", "tsInputModeScriptKey"), element("string", "smUnicodeScript"),
        repertoire,
        element("key", "tsInputModeIsVisibleKey"), "<true/>",
        element("key", "tsInputModeMenuIconFileKey"), element("string", icon),
        element("key", "tsInputModePaletteIconFileKey"), element("string", icon),
        element("key", "TISIconLabels"), "<dict>",
        element("key", "Primary"), element("string", engine.localized_name(engine.language)),
        "</dict>", "</dict>",
    ])


def main():
    # The source, not Xcode's processed copy: the macros have nowhere to expand
    # once an editor has dropped the comments, and the build would still pass.
    with open(source_info_plist(), encoding="utf-8") as file:
        info_plist = file.read()
    for placeholder in PLACEHOLDERS:
        if info_plist.count(f"<!-- {placeholder} -->") != 1:
            fail(f"{os.environ['INFOPLIST_FILE']} needs exactly one <!-- {placeholder} --> comment")

    prefix = os.environ["PRODUCT_BUNDLE_IDENTIFIER"] + "."
    engines = resolve()
    order = "".join(element("string", prefix + engine.id) for engine in engines)
    modes = "".join(mode_entry(prefix + engine.id, engine) for engine in engines)
    # Each macro closes the comment that names it and opens another for the
    # comment's own end to close.
    for placeholder, body in zip(PLACEHOLDERS, (order, modes)):
        print(f"#define {placeholder} --> {body} <!--")


if __name__ == "__main__":
    main()
