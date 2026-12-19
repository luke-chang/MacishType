# Array (行列) — JavaScript engine

A complete Array (行列) input method written against the MacishType JavaScript
engine contract. It runs unmodified on every MacishType host and exercises the
JS engine API end to end.

## Setup

1. **Sync the data tables.**

   ```sh
   python3 setup.py
   ```

   This copies the processed Array tables out of the repo's shared `tables/`
   into this folder, running the external-resources pipeline first if they're
   missing. The copied `*.txt` files are generated artifacts and are
   gitignored — re-run the script after a `make prepare` or a resource-lock
   bump.

2. **Load the engine.** How the host finds an engine folder differs per
   platform:

   - **macOS** — `make install-engine` in `macos/` runs step 1 for you and
     opens MacishType's folder picker inside this folder; click **Open**. By
     hand, after step 1, open MacishType's **Settings → JS → Engine folder →
     Choose Folder…** and pick this folder.

     Either way, then add **JS** from the MacishType section in **System
     Settings → Keyboard → Input Sources → +** if it is not in your list yet.
   - **Windows** — `.\make.ps1 install-engines` in `windows\` installs it as a
     copy or a junction and runs step 1 for you. By hand, run step 1 with
     `python` instead of `python3`, then copy or link this folder into the
     engines folder:

     ```powershell
     New-Item -ItemType Directory -Force "$env:LOCALAPPDATA\MacishType\engines" | Out-Null
     Copy-Item -Recurse . "$env:LOCALAPPDATA\MacishType\engines\array30"
     # or a junction instead, to edit the engine in place
     New-Item -ItemType Junction -Path "$env:LOCALAPPDATA\MacishType\engines\array30" -Target (Get-Location)
     ```
   - **Linux (fcitx5)** — `make install-engines` in `fcitx5/` installs it as a
     copy or a symlink and runs step 1 for you. By hand, after step 1, put
     this folder in the addon's engine directory, copied or symlinked:

     ```sh
     mkdir -p ~/.local/share/fcitx5/macishtype/engines
     cp -r "$(pwd)" ~/.local/share/fcitx5/macishtype/engines/array30
     # or symlink instead, to edit the engine in place
     ln -s "$(pwd)" ~/.local/share/fcitx5/macishtype/engines/array30
     ```

     Either way, then add **Array (行列)** in `fcitx5-configtool` → **Input
     Method** → **Add**.

   On every platform the host watches the folder and hot-reloads on edit, so
   iterating doesn't require restarting the input method.

## Features

- **Short codes** for 1–2 key codes (一/二級簡碼), with fixed selection keys.
- **Paging** through any candidate list with `Shift+→` (forward) and
  `Shift+←` (back); Space pages a list longer than one page, wrapping at the
  end, and commits from a shorter one.
- **Phrases** — end the code with `'` (instead of Space) to look up phrases.
- **Wildcards** with `?` (one radical) and `*` (one or more); a leading `*`
  matches any code containing the given radicals in any order.
- **Symbol groups** via `w` / `hg` + digit, shown as a group menu and then a
  named symbol list.
- **Full-width** input, triggered per host: on macOS a one-shot `Option` + key
  commits the full-width form; on Windows and fcitx5 it is a mode the host
  owns, toggled with Shift+Space (a configurable key on fcitx5) or from the
  full-width entry in the input method's menu.
- **Character set** picker in the host's engine settings (standard / all
  displayable / full) that filters candidates by installed-font coverage.
- **Error feedback** — input that leads nowhere beeps; a number that selects
  nothing also clears the code. An optional setting marks a short code's empty
  slots with `□`.
- **Reverse lookup** (`capabilities.reverseLookup`) for the host's Find Input
  Code window: main codes as radical readouts, then short codes as
  `readout+selectionKey` annotated Short code. macOS opens it from the IME
  menu; fcitx5 from the input method's status area or the hotkey configured in
  `fcitx5-configtool` (default `Ctrl+Alt+L`).

## Tests

Run the suite with Node's built-in test runner (no dependencies); it stubs the
host globals and drives the engine against the real data tables, so run
`python3 setup.py` first.

```sh
node --test engines/array30/index.test.mjs
```
