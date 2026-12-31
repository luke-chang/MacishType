# fcitx5-macishtype

The Linux port of MacishType: a Fcitx5 addon that runs JavaScript input
method engines on an embedded
[quickjs-ng](https://github.com/quickjs-ng/quickjs) runtime. Any engine
written against the MacishType contract ([`engines/`](../engines/)) — the
ones bundled in this repo or one you write yourself — runs unmodified on
this host and on the macOS and Windows ones ([`macos/`](../macos/),
[`windows/`](../windows/)).

## Highlights

- One addon, many input methods — every engine folder becomes its own fcitx5
  input method (`macishtype-<name>`), switchable like any other IM
- Write engines in JavaScript — engine folders hot-reload on edit, no fcitx5
  restart needed
- Drop-in `.cin` tables — an engine folder holding just a `.cin` file
  becomes an input method too
- Native settings — manifest `settings` render per input method in
  `fcitx5-configtool` and reach the live engine immediately
- Panel integration — engine labels and SVG icons show in the status area
  and the input-method switcher

## Environment

### Runtime

- Linux with fcitx5 ≥ 5.1.13 — the release that added the `StandardPaths`
  API the addon builds on; older versions do not compile
- fcitx5 started at login. On Ubuntu 26.04 nothing starts it in a Wayland
  session: the `fcitx5` package ships no autostart entry, and im-config no
  longer acts on Wayland sessions since 0.59. Add the entry once, as the
  [Fcitx 5 setup guide](https://fcitx-im.org/wiki/Setup_Fcitx_5#XDG_Autostart)
  describes:

  ```sh
  mkdir -p ~/.config/autostart && cp /usr/share/applications/org.fcitx.Fcitx5.desktop ~/.config/autostart
  ```
- On GNOME the candidate window is rendered by the kimpanel Shell
  extension: install
  [Input Method Panel](https://extensions.gnome.org/extension/261/kimpanel/)
  (`kimpanel@kde.org`) from extensions.gnome.org. Without it fcitx5 falls
  back to its own classicui window, which works in regular apps but cannot
  appear in GNOME Shell's own text fields (the Overview search, the Alt+F2
  run dialog). On GNOME 47 and earlier, the version extensions.gnome.org
  offers carries a layout bug described in
  [Known issue: kimpanel on GNOME](#known-issue-kimpanel-on-gnome).

### Development

- A C++20 compiler, CMake ≥ 3.25, Ninja, pkg-config
- Fcitx5, fontconfig, ICU, gettext, and Qt 6 (Widgets, DBus) development
  files
- `python3` for the data-table pipeline (`make prepare`)
- `python3-fonttools` for the icon generator (`scripts/GenerateIcon.py`),
  which also needs Noto Sans CJK TC Medium (`fonts-noto-cjk-extra` on
  Debian/Ubuntu, `google-noto-sans-cjk-fonts` on Fedora; a large download,
  left out of the commands below)
- Tests additionally need `python3-gi`, `dbus-run-session`, an installed
  fcitx5 to run against, and an available `zh_TW` locale (the suite asserts
  translated labels)

On Debian/Ubuntu, everything else above is:

```sh
sudo apt install build-essential cmake ninja-build pkgconf git \
    fcitx5 \
    fcitx5-modules-dev libfcitx5core-dev libfontconfig-dev libicu-dev \
    qt6-base-dev gettext python3 python3-gi python3-fonttools dbus locales
sudo sed -i 's/^# *zh_TW.UTF-8 UTF-8/zh_TW.UTF-8 UTF-8/' /etc/locale.gen
sudo locale-gen
```

On Fedora:

```sh
sudo dnf install gcc-c++ cmake ninja-build pkgconf git gettext \
    fcitx5 fcitx5-devel \
    fontconfig-devel libicu-devel qt6-qtbase-devel rpm-build \
    python3 python3-gobject python3-fonttools dbus-daemon glibc-langpack-zh
```

## Installation

All `make` commands run from this directory (`fcitx5/`). The embedded
quickjs-ng runtime is a git submodule at `jshost/external/quickjs-ng`
(repo root): clone with `--recurse-submodules`, or run
`git submodule update --init --recursive` in an existing checkout.

### First install

1. `make install`
   - Syncs the pinned data tables (`make prepare`), builds, installs into
     `/usr` (asks for sudo), and restarts fcitx5.
   - `BUILT_IN_ENGINES="array30 example"` (space- or comma-separated, or
     `all` for every folder with a manifest) also installs those folders
     from [`engines/`](../engines/) into the system layer, which covers
     step 2 for them. That layer ends up holding exactly
     what the variable asked for, so engines an earlier install put there
     are removed when they are not listed again. Same variable as
     [`make package`](#other-targets).
2. `make install-engines`
   - Not needed for the engines step 1 installed.
   - Installs engine folders from [`engines/`](../engines/) as copies, or as
     symlinks — the dev workflow, where source edits reach fcitx5 live.
   - By hand: put the folder in
     `~/.local/share/fcitx5/macishtype/engines/<name>/`. That name is the
     engine's identity and must be `[A-Za-z0-9_-]`, or discovery skips it.
     If the engine ships a `setup.py`, run it in the source folder first —
     it puts the generated data tables in place.
   - A `.cin` table installs by hand only, into a folder of its own there
     (see [CIN tables](#cin-tables)).
3. Open `fcitx5-configtool` → **Input Method** → **Add**, and pick the
   engines from the list — each appears as its own input method. If a newly
   installed folder is not listed, press **Update and Open Settings** on the
   notification that announces it, or **Update** in configtool's "Found
   updates" banner: either re-reads the engine folders, no restart needed.

### Upgrade

1. `git pull` and `git submodule update --init --recursive`.
2. `make install` — replaces the installed addon and restarts fcitx5.
3. `make install-engines` when the pinned data tables changed — `make
   install` refreshes `tables/` in the repo, but an installed engine keeps
   the tables it came with.

### Uninstall

`make uninstall` — removes the production install (every path `make install`
writes, built-in engines and files from older versions included) and
restarts fcitx5. An install from a native package is left to the package
manager.

User data stays behind, and is yours to remove:

- `~/.local/share/fcitx5/macishtype/engines/` — engine folders, each with
  its own `_storage/`
- `~/.config/fcitx5/conf/macishtype.conf` — addon settings
- `~/.config/fcitx5/macishtype/` — per-engine settings and menu values

To remove engines, use `make uninstall-engines` or delete their folders.

## Development

### First-time setup

Same flow as [Installation](#installation), but use `make debug` instead of
`make install`: it dev-installs into `~/.local` (no root) and restarts fcitx5
with `FCITX_ADDON_DIRS` pointing there.

The dev install only works while that variable is set, and fcitx5's
autostart won't have it after a re-login. Make it persistent once:

```sh
make dev-env
```

It writes the same value `make restart` uses to
`~/.config/environment.d/90-fcitx5-macishtype.conf`.

Notes:

- The variable REPLACES fcitx5's default search path, so the value lists
  the system addon directory too (`/usr/lib/<multiarch>/fcitx5` on
  Debian-family, `/usr/lib64/fcitx5` on RPM-family). If you edit the file
  by hand, keep that directory or every other addon breaks.
- `environment.d` is read at login; until then `make restart` passes the
  variable itself — except when kwin launched fcitx5 as its Wayland input
  method (KDE Plasma's virtual keyboard setting). That fcitx5 cannot be
  replaced, so `make restart` kills it and kwin relaunches it with kwin's
  own environment; it refuses when that environment lacks the variable.
  On such a desktop, run `make dev-env` and log in again before the first
  `make debug`.
- **Skipping this bites after the next re-login**: the autostarted fcitx5
  comes up without the variable, fails to load the addon, and prunes its
  input methods from `~/.config/fcitx5/profile` on save. Next to a system
  install it fails quietly instead: fcitx5 loads the system library with
  the dev install's scripts, and when the two versions disagree, engines
  break in ways that are hard to trace (such as every `fetch()` failing). So
  `make dev-install` refuses to run beside a system install until
  `make dev-env` has been run.
- Before a production `make install`, run `make dev-uninstall` — user-dir
  files shadow the system install.

### Iteration loop

After a code change:

- `make debug` — rebuild and dev-install in one step (restarts fcitx5, which
  interrupts typing).
- `make test` — acceptance suite against an isolated fcitx5.
- `make log` — follow the addon's log, scoped to this platform's sources.
- `make log-js` — follow engine `console.*` output only.
- `make log-history` — show recent log history (default 1h;
  `LOG_SHOW_LAST=24h …`).

Engine edits need none of this: engine folders hot-reload once no field is
typing with the engine, which usually means as soon as you switch away from
the one you were typing in.

### Other targets

- `make build` — cmake configure + build without installing
  (`BUILD_TYPE=Debug` for an unoptimized build).
- `make prepare` — sync the pinned data tables (incremental; auto-run by
  debug/install).
- `make update-resources` — bump the pinned upstream SHAs to their current
  default-branch HEAD and re-prepare.
- `make dev-install` — install into `~/.local` without restarting fcitx5,
  the install half of `make debug`.
- `make dev-uninstall` — remove that install; engines and settings stay
  (see [First-time setup](#first-time-setup)).
- `make dev-env` — keep the dev install loaded across logins (run once; see
  [First-time setup](#first-time-setup)).
- `make install-engines` — interactive engine installer, copy or symlink
  (see [First install](#first-install)). Out-of-date engines are marked in
  the list; reinstall one to update it. Replacing a copy with a symlink
  discards the copy's `_storage/` (the engine's data), so it asks first.
- `make uninstall-engines` — interactive engine removal from `~/.local`;
  it asks before removing. A symlink leaves its source folder, while a copy
  takes its `_storage/` along. fcitx5 drops the input method on its next
  restart.
- `make package` — build a native package (`.deb` on Debian-family, `.rpm` on
  RPM-family) with CPack, into `build/`. The version carries a date-and-commit
  stamp (`0.2.0+20260805.93426bb`, `.dirty.<HHMM>` appended for an unclean
  tree so successive local builds stay distinguishable) so an installed
  package points back at the commit it came from; the addon logs the same
  version when it loads. Override `VERSION_STAMP` to change or omit it.
  `BUILT_IN_ENGINES` (including `all`) works here too — see
  [First install](#first-install) — and marks the file name with
  `.with-engines`. The package name and version stay
  the same either way, so two packages built from one commit are
  indistinguishable to the package manager — `apt install ./file.deb` sees
  the same version and does nothing, and graphical installers show it as
  already installed; switching between them means removing the installed one
  first. Without the variable the package carries the addon alone and engines
  are installed separately.
- `make restart` — restart fcitx5; `LOG_DEBUG=1` enables per-key Debug
  logging (including engine `console.debug`). An fcitx5 that kwin launched
  is killed and relaunched by kwin (see [First-time setup](#first-time-setup)).
- `make clean` — remove the build directory.
- `make clean-resources` — remove the downloaded data tables and the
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

- Manifest `settings` render "equivalent or hidden": `toggle`, `textField`,
  integer `number`, and `picker` show in configtool; other field kinds stay
  hidden with their manifest defaults still applied.
- Find Input Code (`capabilities.reverseLookup`) opens a window of its own,
  from the input method's status area or the hotkey set in
  `fcitx5-configtool` (default `Ctrl+Alt+L`), seeded with the selected text
  when the app reports its selection. The window lists every engine with the
  capability and looks characters up in the running addon.
- Custom manifest `menu` toggles appear before the capability entries in the
  input method's status-area menu, set apart by a divider, with checked
  state shown as a checkbox icon pair like fcitx's own toggles. An item
  whose `disabledWhen` holds hides instead of graying out, dividers are not
  drawn under kimpanel, and values persist under
  `~/.config/fcitx5/macishtype/menu/`.
- The candidate window is fcitx5's own themed one: `layoutDirection`,
  `pageSize`, `indexLabels`, `indexLabelDigitsRequireShift`, and the
  navigation/index-label key options are honored, in the manifest and as
  per-update options alike. `fontSize` and `updateCandidates`' `anchorAt`
  are accepted but have no effect: text size belongs to the fcitx5 theme,
  and window placement is frontend-driven. This host draws none of the
  contract's named windows, so the `candidateWindow.macish` section is
  dropped at load, as are those field names declared at the top level — to
  `manifest.candidateWindow` they are unknown fields, as on every host. A
  digit label that needs Shift is drawn with a `⇧` prefix.
- Associated-word selection keys follow **Addons → MacishType → Associated
  word selection keys**: *Follow engine* (the default) honors the engine's
  `associatedModeIndexLabels` declaration and falls back to number keys,
  while *Number keys* / *Shift + number keys* force the choice for every
  engine. The setting applies to the next activation, not mid-composition.
- An engine that declares no `intendedLanguage` takes **Addons →
  MacishType → Default engine language** (see
  [`intendedLanguage`](../engines/README.md#intendedlanguage-optional)). A
  change applies once fcitx5 restarts, which a notification offers.
- `navigator.languages` and the `fontCoverage` module are load-time
  snapshots: `languagechange` and `fontcoveragechange` never fire on this
  host. Changing the system language or installing fonts takes a re-login
  on Linux anyway, which restarts fcitx5 and reloads engines.
- Ship an SVG icon (`icon-symbolic.svg` preferred): SVGs are served to every
  panel through the icon theme, while a PNG only reaches panels that accept
  file paths.
- `Intl` is provided on top of quickjs-ng, backed by the system ICU — a
  common option subset of `Segmenter`, `DateTimeFormat`, `NumberFormat`,
  `PluralRules`, and `Collator`.

## CIN tables

An engine folder can hold an input-method table in the CIN format in place
of a JavaScript engine; the addon types with the table itself. The folder
holds exactly one `.cin` file and no `manifest.json` (a folder with one is a
JavaScript engine), plus an optional icon under the default name
(`icon-symbolic.svg`, `icon.svg` or `icon.png`):

```
mytable/
├── mytable.cin
└── icon.svg   (optional)
```

- **Name**: the table's `%cname`, else its `%ename`, else the folder name.
- **Language**: `%intended_language zh-Hant`, a MacishType directive in a
  manifest's `intendedLanguage` form, else the default engine language (see
  the host notes above). Put it after `%chardef end`: hime and gcin stop
  reading there, and reject it anywhere before.
- **Encoding**: the table is UTF-8, a leading BOM allowed; a table in any
  other encoding fails to load.
- **Typing**: when no `%selkey` key can extend a code that has candidates
  into another code, candidates show as the code is typed and a label key
  picks one; otherwise Space or a `%endkey` key converts the code first.
- **Settings**: the input method's configtool page offers associated words
  when the table's language has a dictionary, live candidates for a table
  that allows them, and the character set to draw candidates from.

Full-width input and Find Input Code work with every CIN table, and
Simplified output with a table whose language is `zh-Hant`.

## Known issue: kimpanel on GNOME

The kimpanel Shell extension ([required on GNOME](#runtime)) had a layout
bug: when an engine flips `layoutDirection` per update, the
frame that switches direction renders broken — the panel sits at the wrong
position with a mis-sized backdrop. Tracked upstream as
[gnome-shell-extension-kimpanel#107](https://github.com/wengxt/gnome-shell-extension-kimpanel/issues/107).
Version 92 of the extension fixes it, but extensions.gnome.org offers older
versions for GNOME 47 and earlier, which still carry it. There, apply the
two-line patch from the issue locally:

1. Edit `~/.local/share/gnome-shell/extensions/kimpanel@kde.org/extension.js`
   as described in the issue.
2. Log out and back in — GNOME Shell only reloads extensions on login.

An extension update from extensions.gnome.org rewrites the file; re-apply
the patch if the broken frame comes back.
