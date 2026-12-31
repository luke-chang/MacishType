# MacishType

A macOS input method that replicates the system look and feel, extensible via external JavaScript engines.

## Highlights

- Native-looking candidate window — horizontal / vertical / expandable layouts, with accent color matching the foreground app
- Write engines in JavaScript — hot-reloaded from a picked folder, with a native Settings UI auto-generated from `manifest.json`
- Drop-in `.cin` tables — load any external `.cin` file and type with it instantly
- Built-in input methods — currently Array (行列)

## Environment

### Runtime

- macOS 14.0 or later

### Development

- Xcode 26.3 or later
- Swift 5.0
- macOS 14.0+ SDK

## Installation

Requires Xcode (used by `make install` to build the Release binary). All `make` commands run from this directory (`macos/`).

### First install

1. `make install`
   - Builds Release, copies the app to `~/Library/Input Methods/`, and kills any running input method process. The build first downloads the external data files and licenses pinned in [`scripts/ExternalResources.lock`](../scripts/ExternalResources.lock); this is incremental, so later builds re-download only when the lock changes.
2. **Log out and back in.**
   - On first install, MacishType won't show up in the input source picker until you log back in.
3. Open **System Settings → Keyboard → Input Sources → +** and pick the input sources you want from the MacishType section.

### Upgrade

1. `git pull` (or however you pull latest).
2. `make install`
   - The Makefile removes the old version, kills the running process, and installs the new one. External resources are refreshed automatically as part of the build (only re-downloaded if the lock changed).
3. **Log out and back in** *(only if needed).*
   - Updates usually take effect immediately. But if a change doesn't seem to apply — or a newly added input source doesn't show up in the picker — logging out and back in is worth trying.

### Uninstall

1. `make uninstall`
   - Removes the app, Application Scripts, and the user container's `Data/` directory.
2. **Log out and back in.**
   - Required for MacishType to fully unregister from System Settings.

## Development

### First-time setup

Same as the [Installation](#installation) flow above, but use `make debug` instead of `make install` to deploy a Debug build.

### Iteration loop

After a code change:

- `make debug` — rebuild and reinstall in one step.
- `make test` — run the unit tests.
- `make log` — stream live OSLog output from the input method.
- `make log-js` — stream JS-originated logs (engine `console.*`, uncaught exceptions, rejections).
- `make log-history` — show recent log history (default 1h; override with `LOG_SHOW_LAST=24h`).
- `make preview` — build and run the CandidateWindow preview app, for iterating on the candidate window UI without running the full IM.

### Other targets

- `make build` — build Debug without installing.
- `make release` / `make release-universal` — build Release (current architecture or universal binary).
- `make package` — build a distributable universal `.pkg` installer.
- `make prepare` — sync external resources to the lock state (incremental; auto-run by builds).
- `make update-resources` — bump pinned upstream SHAs to their current default-branch HEAD and re-prepare.
- `make clean` — clean build artifacts.
- `make clean-resources` — remove downloaded external resources and the cache/stamp.
- `make reload` — force restart the input method by killing its process.

## Writing an engine

### External JavaScript engine

A MacishType JavaScript engine is a folder with `manifest.json` and an entry module (e.g. `index.js`). Load it from MacishType's own **Settings → JS → Engine folder → Choose Folder…**; the host watches the folder with FSEvents and reloads on edit, so iterating doesn't require restarting the input method.

That slot holds one engine and is always named JS. To use several, each under its own name in the input menu, turn on **Settings → JS → Separate input methods** and add their folders there. It is off by default, because of what macOS requires for it:

- Input modes can only come from an app's signed `Info.plist`, so MacishType generates and locally signs a companion app, `~/Library/Input Methods/MacishTypeJS.app`, a copy of itself that declares one mode per engine. Its sandbox reaches only the folders you added. Turning the feature off removes it; your folders are never touched.
- macOS asks you to allow each new input method once. For an engine kept in Documents, Desktop or Downloads it also asks for access to that folder, again each time the companion app is regenerated: when the list or a name changes, or MacishType is updated. Engines kept elsewhere avoid that.
- System Settings keeps its own list of input methods until the next login. MacishType drops that cache, closing System Settings if it is open; when it can't, log out and back in to see the new ones.
- A changed `name` shows up after **Update Names**. The companion app keeps its own settings, General included.

Start here:

- [`engines/README.md`](../engines/README.md) — full engine-writing guide (manifest, lifecycle, event mutators, Settings schema, runtime globals)
- [`engines/example/`](../engines/example/) — reference engine to copy and edit
- [`engines/utils/MacishType.d.ts`](../engines/utils/MacishType.d.ts) — TypeScript definitions for IDE autocomplete, type checking, and bundler integration

### Bundled Swift engine

Subclass [`InputEngine`](MacishType/InputEngine.swift), override `engineID` and `handleKey`, and register the subclass in the static `InputEngine.engines` dictionary keyed by its `engineID`. Then declare the matching input source in [`MacishType/Info.plist`](MacishType/Info.plist) under `ComponentInputModeDict` (replace `YourEngineID` below):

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
    <!-- ... see the Example entry for additional keys -->
</dict>
```

The name macOS shows for the input source — in the menu-bar input menu, System Settings → Input Sources, and elsewhere — comes from a separate localization in [`MacishType/InfoPlist.xcstrings`](MacishType/InfoPlist.xcstrings): add an entry keyed by the input mode ID (`net.lukechang.inputmethod.MacishType.YourEngineID`) with each locale's display name. Without it the raw mode ID shows instead. This is distinct from `TISIconLabels.Primary` above, which only labels the menu-bar / palette icon.

**Engine resources** (icons, dictionaries, etc.) live in `MacishType/<engineID>Engine/Resources/` and are staged into `<bundle>/Resources/<engineID>/` at build time by the **Stage Engine Resources** run-script phase (the `Engine` suffix is stripped — e.g. `ExampleEngine/Resources/ExampleMenuIcon.tiff` → `Example/ExampleMenuIcon.tiff`). Because each engine's resources land in their own subfolder, file names don't need to be unique across engines.

> [!IMPORTANT]
> The source `Resources/` folder **must** be excluded from the default Copy Resources phase, otherwise resources end up in the bundle root and collide across engines. In Xcode, select the `Resources/` folder → File Inspector → **Build Rules** → switch *Apply to Each File* to **Apply Once to Folder**.

For menu and palette icons, [`Scripts/GenerateIcon.swift`](Scripts/GenerateIcon.swift) produces a system-style rounded-square TIFF with a character cut out — e.g. `./Scripts/GenerateIcon.swift 例 ExampleEngine/Resources/ExampleMenuIcon`.

Reference: [`MacishType/ExampleEngine/`](MacishType/ExampleEngine/) — the bundled Swift engine, including associated mode, a Settings form, and the resources layout.

## Writing your own candidate window

The bundled [`MacishType/MacishCandidateWindow/`](MacishType/MacishCandidateWindow/) is one implementation of [`CandidateWindowImpl`](MacishType/CandidateWindow.swift), the abstract base that defines the override points (`apply`, `updateCandidates`, `show`, `hide`, `handleNavigation`, `commitSelectedCandidate`, etc.). To build a different candidate window, create a parallel folder under `MacishType/` with your own `CandidateWindowImpl` subclass and any supporting types, then in [`CandidateWindow.swift`](MacishType/CandidateWindow.swift) add an `Implementation` case named after the manifest `candidateWindow` section your window reads, route the styles that should use it in `activeImplementation`, and add a matching arm in the `activeImpl` switch that constructs your subclass.

Shared types (`Candidate`, `CandidateWindowConfiguration`, `CandidateWindowDelegate`) live in `CandidateWindow.swift`.
