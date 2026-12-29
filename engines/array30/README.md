# Array (行列) — JavaScript engine

An Array (行列) input method written against the MacishType JavaScript engine
contract.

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

2. **Load the engine**, as described for
   [macOS](../../macos/README.md#external-javascript-engine),
   [Windows](../../windows/README.md#first-install) or
   [Linux](../../fcitx5/README.md#first-install). Their install commands run
   step 1 for you.

## Features

- **Short codes** for 1–2 key codes (一/二級簡碼), with fixed selection keys. An
  optional setting marks their empty slots with `□`.
- **Paging** through any candidate list with `Shift+→` (forward) and
  `Shift+←` (back); Space pages a list longer than one page, wrapping at the
  end, and commits from a shorter one.
- **Phrases** — end the code with `'` (instead of Space) to look up phrases.
- **Wildcards** with `?` (one radical) and `*` (one or more); a leading `*`
  matches any code containing the given radicals in any order.
- **Symbol groups** via `w` / `hg` + digit, shown as a group menu and then a
  named symbol list.
- **Full-width** input, in the host's full-width mode or, on macOS, also with
  `Option` + key.
- **Character set** picker in the host's engine settings (standard / all
  displayable / full) that filters candidates by installed-font coverage.
- **Reverse lookup** (`capabilities.reverseLookup`) for the host's Find Input
  Code window: main codes as radical readouts, then short codes as
  `readout+selectionKey` annotated Short code.

## Tests

Run the suite with Node's built-in test runner (no dependencies); it stubs the
host globals and drives the engine against the real data tables, so run
`python3 setup.py` first.

```sh
node --test engines/array30/index.test.mjs
```
