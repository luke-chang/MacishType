# MacishType

A macOS input method that replicates the system look and feel, extensible via
external JavaScript engines.

## Highlights

- Native-looking candidate window — horizontal / vertical / expandable
  layouts, with accent color matching the foreground app
- Write engines in JavaScript — hot-reloaded from a picked folder, with a
  native Settings UI auto-generated from `manifest.json`
- Drop-in `.cin` tables — load any external `.cin` file and type with it
  instantly
- Three input sources for each — up to three JavaScript engines and three
  `.cin` tables side by side
- Built-in input methods — the release package comes with Array (行列) and
  Dayi (大易); a build from source takes any engine in
  [`engines/`](../engines/)

## Environment

### Runtime

- macOS 14.0 or later

### Development

- Xcode 26.3 or later
- Swift 5.0
- macOS 14.0+ SDK

## Installation

Requires Xcode (used by `make install` to build the Release binary). All
`make` commands run from this directory (`macos/`).

### First install

1. `make install`
   - Builds Release, copies the app to `~/Library/Input Methods/`, and kills
     any running input method process. The build first downloads the external
     data files and licenses pinned in
     [`scripts/ExternalResources.lock`](../scripts/ExternalResources.lock);
     this is incremental, so later builds re-download only when the lock
     changes.
   - A Release build has no engine built in, so this installs only the CIN
     and JS input sources, each of which loads a table or an engine you pick.
     To build engines from [`engines/`](../engines/) in as input sources of
     their own, name them: `make install BUILT_IN_ENGINES="array30 dayi"`
     gives Array and Dayi, as the release package has. See
     [Built-in JavaScript engine](#built-in-javascript-engine).
2. **Log out and back in.**
   - On first install, MacishType won't show up in the input source picker
     until you log back in.
3. Open **System Settings → Keyboard → Input Sources → +** and pick the input
   sources you want from the MacishType section.

### Upgrade

1. `git pull` (or however you pull latest).
2. `make install`, with the same `BUILT_IN_ENGINES` as when you installed
   - The Makefile removes the old version, kills the running process, and
     installs the new one. External resources are refreshed automatically as
     part of the build (only re-downloaded if the lock changed).
   - An engine left out of `BUILT_IN_ENGINES` this time is removed, and its
     input source with it.
3. **Log out and back in** *(only if `make install` asks).*
   - It asks when the new version changes the set of input sources, which
     System Settings may not list until you log back in. If just one app stops
     taking input after an upgrade, reopen that app instead.
4. `make install-engine` *(only if you loaded a JavaScript engine from
   [`engines/`](../engines/)).*
   - Pick the same engine to refresh its data tables; its code is already
     current, since MacishType loads it from that folder.

### Uninstall

1. `make uninstall`
   - Removes the app, Application Scripts, and the user container's `Data/`
     directory.
2. **Log out and back in.**
   - Required for MacishType to fully unregister from System Settings.

## Development

### First-time setup

Same as the [Installation](#installation) flow above, but use `make debug`
instead of `make install` to deploy a Debug build. A Debug build has every
engine in [`engines/`](../engines/) built in, so `make debug` takes
`BUILT_IN_ENGINES` only to narrow that down.

A built-in engine is a copy made at build time and does not hot-reload. To
work on an engine, load its source folder into a JS input source instead (see
[External JavaScript engine](#external-javascript-engine)).

### Iteration loop

After a code change:

- `make debug` — rebuild and reinstall in one step.
- `make test` — run the unit tests.
- `make log` — stream live OSLog output from the input method.
- `make log-js` — stream JS-originated logs (engine `console.*`, uncaught
  exceptions, rejections).
- `make log-history` — show recent log history (default 1h; override with
  `LOG_SHOW_LAST=24h`).
- `make preview` — build and run the CandidateWindow preview app, for
  iterating on the candidate window UI without running the full IM.

### Other targets

- `make build` — build Debug without installing.
- `make release` / `make release-universal` — build Release (current
  architecture or universal binary).
- `make install-engine` — load one of the repo's JavaScript engines (see
  [External JavaScript engine](#external-javascript-engine)).
- `make package` — build a distributable universal `.pkg` installer. Like
  every Release build it has no built-in engine unless `BUILT_IN_ENGINES`
  names some (the release package is built with
  `BUILT_IN_ENGINES="array30 dayi"`); the file name then ends in
  `.with-engines.pkg`.
- `make prepare` — sync external resources to the lock state (incremental;
  auto-run by builds).
- `make update-resources` — bump pinned upstream SHAs to their current
  default-branch HEAD and re-prepare.
- `make clean` — clean build artifacts.
- `make clean-resources` — remove downloaded external resources and the
  cache/stamp.
- `make reload` — force restart the input method by killing its process.

## Writing an engine

### External JavaScript engine

A MacishType JavaScript engine is a folder with `manifest.json` and an entry
module (e.g. `index.js`). MacishType has three input sources for such
folders, **JS 1** to **JS 3**, each holding one engine with settings of its
own. Load a folder from MacishType's own **Settings → JS 1 → Engine folder →
Choose Folder…**; the host watches the folder with FSEvents and reloads on
edit, so iterating doesn't require restarting the input method.

For the engines in [`engines/`](../engines/), `make install-engine` asks which
one, runs its `setup.py` if it has one, and opens that picker already inside
its folder; click **Open** to load it. The folder goes to the first JS input
source with no engine; once all three have one, it replaces the engine in
**JS 1** and resets its settings. To type with it, add that input source from
the MacishType section in **System Settings → Keyboard → Input Sources → +**
if it is not in your list yet; its Settings page says so while it is not.

An install script can open that picker already inside the engine folder with
`open "macishtype://settings/JSExternal?folder=<percent-encoded absolute path>"`;
`JSExternal2` in place of `JSExternal` names the input source.

Start here:

- [`engines/README.md`](../engines/README.md) — full engine-writing guide
  (manifest, lifecycle, event mutators, Settings schema, runtime globals)
- [`engines/example/`](../engines/example/) — reference engine to copy and
  edit
- [`engines/utils/MacishType.d.ts`](../engines/utils/MacishType.d.ts) —
  TypeScript definitions for IDE autocomplete, type checking, and bundler
  integration

### Built-in JavaScript engine

Any engine folder in [`engines/`](../engines/) can be built into the app as an
input source of its own. `BUILT_IN_ENGINES` picks them, by folder name,
separated by spaces or commas; `all` takes every folder with a
`manifest.json`:

```sh
make debug                                  # Debug: all of them
make debug BUILT_IN_ENGINES=example         # only this one
make install BUILT_IN_ENGINES="array30 dayi"
make install                                # Release: none
```

The defaults are the `BUILT_IN_ENGINES` build setting of the two
configurations, so a build from Xcode follows them too.

The build takes everything it declares to macOS from the engine's
`manifest.json`:

- The folder name is the engine's ID: letters, digits, `_` and `-` only, and
  different from every other input source's. `general`, `CINExternal…` and
  `JSExternal…` are taken. It is also the prefix of the engine's settings in
  the app's preferences.
- `name` is the input source's name, in each language the app is localized in.
- `intendedLanguage` is the input source's language, `zh-Hant` when omitted.
- `<icon>-symbolic.svg` becomes the menu bar icon and is required.
  [`Scripts/GenerateIcon.swift`](Scripts/GenerateIcon.swift) draws one in the
  style of the system's icons, e.g.
  `./Scripts/GenerateIcon.swift 例 ../engines/example/icon-symbolic.svg`.

The engine's `setup.py`, if it has one, runs as part of the build, and the
folder is copied into the app without its development files (`setup.py`,
tests, `README.md`).

### Bundled Swift engine

Subclass [`InputEngine`](MacishType/InputEngine.swift) and override `engineID`
and `handleKey`. This one composes the letters typed and offers them in two
cases; Space commits the first:

```swift
final class YourEngine: InputEngine {
    override var engineID: String { "YourEngineID" }

    override func handleKey(
        context: InputEngineContext,
        keyEvent: KeyEventInput,
        candidateWindow: CandidateWindowState
    ) -> EngineHandleResult {
        // Shared rules: the numeric keypad, Option full-width, shortcuts, Escape.
        let base = super.handleKey(
            context: context, keyEvent: keyEvent, candidateWindow: candidateWindow)
        if base.isHandled { return base }

        if context.isComposing {
            switch keyEvent.keyCode {
            case KeyCode.space:
                return .handled([.commit(context.markedText.uppercased())])
            case KeyCode.backspace:
                let marked = String(context.markedText.dropLast())
                return .handled(marked.isEmpty ? [.resetContext] : composingActions(for: marked))
            default: break
            }
        }
        // A bare key: a shortcut the app passed on also carries its letter.
        if keyEvent.isBareKey, let text = keyEvent.characters, text.count == 1,
           let character = text.first, ("a"..."z").contains(character) {
            return .handled(composingActions(for: context.markedText + text))
        }
        // Composing eats stray input; idle lets it pass to the app.
        return context.isComposing ? .handled() : .notHandled()
    }

    private func composingActions(for marked: String) -> [EngineAction] {
        [.updateMarkedText(marked), .updateCandidates([marked.uppercased(), marked.capitalized])]
    }
}
```

Return an instance from `InputEngine.makeEngine(id:)` for its `engineID`,
then declare the matching input source in
[`MacishType/Info.plist`](MacishType/Info.plist) under
`ComponentInputModeDict` (replace `YourEngineID` below). Leave the two
`BUILT_IN_…` comments there in place: the build puts the built-in JavaScript
engines' input sources where they are, and fails without them.

```xml
<!-- under tsVisibleInputModeOrderedArrayKey -->
<string>net.lukechang.inputmethod.MacishType.YourEngineID</string>

<!-- under tsInputModeListKey -->
<key>net.lukechang.inputmethod.MacishType.YourEngineID</key>
<dict>
    <key>TISInputSourceID</key>
    <string>net.lukechang.inputmethod.MacishType.YourEngineID</string>
    <key>tsInputModeIsVisibleKey</key>
    <true/>
    <key>tsInputModeMenuIconFileKey</key>
    <string>YourEngineID/MenuIcon.tiff</string>
    <key>TISIconLabels</key>
    <dict>
        <key>Primary</key>
        <string>YourLabel</string>
    </dict>
    <!-- ... see the CIN 1 entry for additional keys -->
</dict>
```

The name macOS shows for the input source — in the menu-bar input menu, System
Settings → Input Sources, and elsewhere — comes from a separate localization
in [`MacishType/InfoPlist.xcstrings`](MacishType/InfoPlist.xcstrings): add an
entry keyed by the input mode ID
(`net.lukechang.inputmethod.MacishType.YourEngineID`) with each locale's
display name. Without it the raw mode ID shows instead. This is distinct from
`TISIconLabels.Primary` above, which only labels the menu-bar / palette icon.
The same build phase writes the catalog into the app, with the built-in
JavaScript engines' names added; Xcode does not compile it.

**Engine resources** (icons, dictionaries, etc.) live in
`MacishType/<engineID>Engine/Resources/` and are staged into
`<bundle>/Resources/<engineID>/` at build time by the **Stage Engine
Resources** run-script phase (the `Engine` suffix is stripped — e.g.
`CINEngine/CINExternalEngine/Resources/` → `CINExternal/`). Because each
engine's resources land in their own subfolder, file names don't need to be
unique across engines.

> [!IMPORTANT]
> The source `Resources/` folder **must** be excluded from the default Copy
> Resources phase, otherwise resources end up in the bundle root and collide
> across engines. In Xcode, select the `Resources/` folder → File Inspector →
> **Build Rules** → switch *Apply to Each File* to **Apply Once to Folder**.

Menu and palette icons are kept as SVG. The same phase turns every
`*-symbolic.svg` in a `Resources/` folder into the TIFF macOS reads, named
without `-symbolic` and in the same place, and leaves the SVG out of the app
— e.g. `CINExternalEngine/Resources/CINMenuIcon1-symbolic.svg` is what
Info.plist refers to as `CINExternal/CINMenuIcon1.tiff`.
[`Scripts/GenerateIcon.swift`](Scripts/GenerateIcon.swift) draws such an SVG,
a system-style rounded square with a character cut out — e.g.
`./Scripts/GenerateIcon.swift C1 MacishType/CINEngine/CINExternalEngine/Resources/CINMenuIcon1-symbolic.svg`.

For a complete engine, see [`MacishType/CINEngine/`](MacishType/CINEngine/):
it adds associated mode, a Settings form, reverse lookup, and the resources
layout.

## Writing your own candidate window

The bundled
[`MacishType/MacishCandidateWindow/`](MacishType/MacishCandidateWindow/) is
one implementation of
[`CandidateWindowImpl`](MacishType/CandidateWindow.swift), the abstract base
that defines the override points (`apply`, `updateCandidates`, `show`, `hide`,
`handleNavigation`, `commitSelectedCandidate`, etc.). To build a different
candidate window, create a parallel folder under `MacishType/` with your own
`CandidateWindowImpl` subclass and any supporting types, then in
[`CandidateWindow.swift`](MacishType/CandidateWindow.swift) add an
`Implementation` case named after the manifest `candidateWindow` section your
window reads, route the styles that should use it in `activeImplementation`,
and add a matching arm in the `activeImpl` switch that constructs your
subclass.

Shared types (`Candidate`, `CandidateWindowConfiguration`,
`CandidateWindowDelegate`) live in `CandidateWindow.swift`.
