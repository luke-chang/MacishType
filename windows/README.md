# MacishType for Windows

A Windows input method that replicates the system look and feel, extensible
via JavaScript engines.

## Highlights

- Fluent Design throughout — the whole interface looks like Windows 11's own,
  in light, dark and high contrast
- One input method, many engines — MacishType is a single entry in Win+Space;
  its engines are switched from its own switcher or with Ctrl+Shift
- Write engines in JavaScript — engine folders hot-reload on edit, no
  restart needed

## Environment

### Runtime

- Windows 11, x64 or Arm64

### Development

- Visual Studio 2026 (Community is enough) with the **Desktop development
  with C++** workload. Of the workload's optional components, only these are
  needed; the rest can stay unchecked:
  - MSVC Build Tools for x64/x86 (Latest) — also builds the x86 TIP that
    32-bit apps load
  - MSVC Build Tools for ARM64/ARM64EC (Latest) — the Arm64 host and the
    Arm64X TIP
  - Windows 11 SDK (10.0.26100)
  - vcpkg package manager — provides quickjs-ng, pinned in
    [`vcpkg.json`](vcpkg.json) and built from the recipe in
    [`Ports/`](Ports/) while the vcpkg registry lacks that release. Once it
    is installed, run `vcpkg integrate install` from a Developer PowerShell
    for VS
- Python 3, reachable as `python` (`python3` resolves to the App Execution
  Alias stub) — every build runs the data-table pipeline
  ([`scripts/`](../scripts/)) on it, as do the contract tests

## Installation

All `.\make.ps1` commands run from this directory (`windows\`); on its own
it lists them all.

### First install

1. `.\make.ps1 install`
   - Builds Release for this machine and installs it into Program Files for
     every user, asking for administrator rights once.
   - `-BuiltInEngines array30` (comma-separated, or `all` for every folder
     in [`engines/`](../engines/) with a manifest) also installs those
     engines as built-in ones, so step 3 is not needed for them; step 2
     asks which to turn on. Release has no engine of its own: with no engine
     turned on, MacishType types only alphanumeric.
   - It cannot be in place alongside the development install
     (`.\make.ps1 debug`); it says what to remove first.
2. Answer its questions:
   - **Add MacishType to my keyboard list** (yes by default) — Chinese
     (Traditional, Taiwan) is added to your languages too if it is not there
   - **Make it my default input method**
   - **Choose the input methods to enable** — each built-in engine, off by
     default; **Enable this input method** on its page in the settings app
     changes it later

   They apply to your account, and `.\make.ps1 uninstall` puts the default
   input method back. With no console to ask on, it does only what
   `-AddKeyboard`, `-SetDefault` and `-EnableEngines array30`
   (comma-separated, or `all` for every built-in one) say.
3. `.\make.ps1 install-engines`
   - Not needed for the built-in ones from step 1.
   - Installs engine folders from [`engines/`](../engines/) into
     `%LOCALAPPDATA%\MacishType\engines\`, as copies or as junctions — the
     dev workflow, where source edits reach the host as you save. It asks
     which and how; `-Engines array30` (comma-separated, or `all`) names
     them instead and asks nothing, copying unless `-Junction` is given.
   - By hand: copy the engine's folder into
     `%LOCALAPPDATA%\MacishType\engines\`; **Open engines folder** on the
     settings app's **General** page opens it. If the engine ships a
     `setup.py`, run it in the source folder first (`python setup.py`) — it
     puts the generated data tables in place.
   - The host picks the folder up within a moment; nothing needs
     restarting. A new engine starts turned off, so that nothing that puts
     a folder there gets switched to unasked: turn it on with **Enable** on
     the notification that announces it, or later with **Enable this input
     method** on its page in the settings app.
4. Pick MacishType with Win+Space. If it is not listed, add it in Windows:
   **Settings → Time & language → Language & region**, then **…** next to
   Chinese (Traditional, Taiwan) → **Language options** → **Add a
   keyboard** → MacishType.

Once it is active:

- Click the MacishType badge on the taskbar to switch engines. To cycle
  through them with Ctrl+Shift, turn on **Switch engines with Ctrl + Shift**
  in the settings app.
- A tap of Shift, or Ctrl+Space, switches between the engine and
  alphanumeric mode. The key is set under **Alphanumeric mode toggle key**
  in the settings app.
- Right-click the badge for the input method's menu, including
  **Settings…**.

### Upgrade

1. `git pull` (or however you pull latest).
2. `.\make.ps1 install`
   - Pass the same `-BuiltInEngines` as the first install: the built-in
     engines folder ends up holding exactly what it names, so without it
     the built-in engines are removed.
   - It asks which built-in engines to turn on again, each answer starting
     out as you have it now.
   - Apps that already loaded MacishType keep the earlier version until
     they are reopened. The install says when any still do, and offers to
     restart the desktop, which almost always holds it; the taskbar
     disappears for a moment and open folder windows close.
     `-RestartExplorer` answers it when there is no console.
3. The built-in engines come with the new version. Engines in
   `%LOCALAPPDATA%\MacishType\engines\` stay as they are:
   `.\make.ps1 install-engines` marks the ones from
   [`engines/`](../engines/) that are out of date — a copy that no longer
   matches its source, or data tables that changed — and reinstalling one
   updates it.

### Uninstall

`.\make.ps1 uninstall` — removes the install and MacishType from your
keyboard list, puts back the default input method and the system's
Ctrl+Shift if MacishType changed them, and deletes your MacishType settings
(`HKCU\Software\MacishType`).

User data stays behind, and is yours to remove:

- `%LOCALAPPDATA%\MacishType\engines\` — your engine folders, each with
  its own `_storage\`
- `%LOCALAPPDATA%\MacishType\storage\` — what built-in engines stored

To remove engines, use `.\make.ps1 uninstall-engines` or delete their
folders.

## Development

### First-time setup

Instead of installing, run `.\make.ps1 debug`. It builds Debug for this
machine, deploys it to `%LOCALAPPDATA%\MacishType\bin`, registers the text
service (asking for administrator rights only when the registration is out
of date), and restarts the host. It also sets up the two ways Windows
starts the host for this user: at every logon, and through a scheduled task
when an app in a sandbox or run as administrator needs one.

`debug` does not add MacishType to your keyboard list; add it once in
Windows Settings as in step 4 of [First install](#first-install).
`-BuiltInEngines array30,example` (or `all`) fills `bin\engines` with
built-in engines on every `debug`, which start turned off like any other;
without it that folder is left empty.
Debug builds also carry a native example engine, so the input method types
even with no engine folder in place; Release builds leave it out.

To develop an engine in place, link its folder into the engines folder
with a junction, and edits reach the host as you save. For the engines in
[`engines/`](../engines/), `.\make.ps1 install-engines` does it (answer
**j**, or pass `-Junction`); for one elsewhere:

```powershell
New-Item -ItemType Junction -Path "$env:LOCALAPPDATA\MacishType\engines\myengine" -Target C:\path\to\myengine
```

Like any engine new to the engines folder, it starts turned off; turn it
on from its notification or in the settings app.

### Iteration loop

After a code change:

- `.\make.ps1 debug` — rebuild and redeploy in one step. When the TIP DLL
  changed, it says so: reopen the apps you test in to load the new one.
- `.\make.ps1 test-contract` — build `JsHostCli` and run the
  [`jshost/`](../jshost/) contract tests; run it after changing `jshost/`
  or `shared/`.
- `.\make.ps1 test-host` — build and run the host's unit tests.
- `.\make.ps1 log` — follow the live log at every level. It asks for
  administrator rights once, unless you are in Performance Log Users or the
  shell is elevated.
- `.\make.ps1 log-history` — show what the event log kept (notice and
  above), no elevation needed. Event Viewer shows the same under
  **Applications and Services Logs → MacishType → Operational**.
- `.\make.ps1 preview` — build and run the candidate window preview app,
  for iterating on the candidate window without the input method. `build`
  does not build it.

Engine edits need none of this: engine folders hot-reload once no field is
typing with the engine, which usually means as soon as you switch away from
the one you were typing in.

### Other targets

- `.\make.ps1 build` — build Debug for this machine's architecture without
  deploying; `-Platform x64` cross-builds for x64.
- `.\make.ps1 release` — build Release for this machine's architecture.
- `.\make.ps1 debug-register` — `debug`, with the text service unregistered
  and registered again.
- `.\make.ps1 debug-remove` — take MacishType out of your keyboard list,
  unregister it, stop the host, and delete `%LOCALAPPDATA%\MacishType\bin`
  along with the logon start and the scheduled task. Your engines and
  settings stay.
- `.\make.ps1 restart` — restart the host process.
- `.\make.ps1 install-engines` — interactive engine installer, copy or
  junction (see [First install](#first-install)). Out-of-date engines are
  marked in the list; reinstall one to update it. Replacing a copy with a
  junction discards the copy's `_storage\` (the engine's data), so it asks
  first, and with `-Engines` refuses to.
- `.\make.ps1 uninstall-engines` — interactive engine removal from
  `%LOCALAPPDATA%\MacishType\engines\`; it asks before removing, unless
  `-Engines` names them (`all` for every one). A junction leaves its source
  folder, while a copy takes its `_storage\` along. The host forgets the
  settings of an engine whose folder is gone.
- `.\make.ps1 prepare` — sync the pinned data tables (incremental; auto-run
  by builds).
- `.\make.ps1 update-resources` — bump the pinned upstream SHAs to their
  current default-branch HEAD and re-prepare.
- `.\make.ps1 package` — build a distributable Windows Installer package
  for x64 and Arm64, `MacishType-v<version>-<date>-<commit>.msi` beside
  `make.ps1`; the WiX toolset comes from NuGet on the first build. It
  installs what `.\make.ps1 install` does, asks the same questions on its
  pages, adds **MacishType Settings** to the Start menu, and is
  removed from **Settings → Apps**. `-BuiltInEngines` works here too and
  marks the file name with `.with-engines`.
- `.\make.ps1 clean` — clean build artifacts.
- `.\make.ps1 clean-resources` — remove the downloaded data tables and the
  cache/stamp.

## Writing an engine

Engines are cross-platform; everything lives one level up:

- [`engines/README.md`](../engines/README.md) — full engine-writing guide
  (manifest, lifecycle, event mutators, settings schema, runtime globals),
  including per-host support notes
- [`engines/example/`](../engines/example/) — reference engine to copy and
  edit
- [`engines/utils/MacishType.d.ts`](../engines/utils/MacishType.d.ts) —
  TypeScript definitions for IDE autocomplete, type checking, and bundler
  integration

Host notes for this platform:

- Any ordinary folder name works for an engine, but fcitx5 accepts only
  `[A-Za-z0-9_-]`, so keep to those for an engine that travels. Built-in
  engines sit in
  `engines\` beside the executables and keep their `localStorage` under
  `%LOCALAPPDATA%\MacishType\storage\<folder>\`; a folder of yours with
  the same name is a separate engine.
- Only engines for Traditional Chinese are listed for now: `intendedLanguage`
  must be `zh-Hant`, or absent, which counts as `zh-Hant`. Others are
  skipped until support for other languages lands.
- `name` is the engine's row in the switcher and its line in the badge's
  tooltip; `label` is the taskbar badge (one CJK glyph or two Latin
  letters). Windows has no place for `icon`.
- `reverseLookup` lists the engine in **Find Input Code**, a window of its
  own (`MacishTypeLookup.exe`), the engines turned off included. The menu
  opens it on the engine in use, looking up the text selected in the app; the
  package's Start menu shortcut opens it with no text. An engine is loaded
  when the window first looks something up in it, `prepareReverseLookup` runs
  before every lookup, and `endReverseLookup` some time after the window
  closes.
- With `outputToSimplified` available, the menu's **Convert to Simplified
  Chinese** turns the conversion on for the engine, kept across apps. Only
  what the engine commits converts; the composition and the candidate list
  stay as the engine wrote them. The conversion is the system ICU's
  `Hant-Hans`, so its output follows the ICU version Windows ships.
- With `fullwidthInput` declared, Shift+Space and the menu's **Use
  Full-Width Characters** toggle full-width mode for the engine, kept
  across apps; a dot on the badge shows it is on. Shift+Space pressed while
  Shift is still held from typing other keys is an ordinary key.
- The candidate window follows the built-in IME's: candidates run in a
  column, so `layoutDirection` `"horizontal"` draws vertically, and the
  expanded multi-column view is always available. `fontSize` defaults to
  14, and the `candidateWindow.macish` section is dropped.
- Keys arrive as typed on the US layout for now: under MacishType there are
  no dead keys and no AltGr. Choosing a keyboard layout will come later.
- `fontCoverage` is the union of every installed font and follows font
  installs live, firing `fontcoveragechange`. The candidate window can draw
  all of it, but an app relying on the system's font fallback (Notepad, for
  one) may show a character covered only by a font you installed as a box.