# Dayi (大易) — JavaScript engine

A Dayi (大易) input method written against the MacishType JavaScript engine
contract. Its code table is a plain `.cin` file, which you can
[replace with your own](#using-your-own-table).

## Setup

1. **Sync the code table.**

   ```sh
   python3 setup.py
   ```

   This copies the code table and its license text out of the repo's shared
   `tables/` into this folder, running the external-resources pipeline first if
   they're missing. The copied files are generated artifacts and are
   gitignored — re-run the script after a `make prepare` or a resource-lock
   bump.

2. **Load the engine**, as described for
   [macOS](../../macos/README.md#external-javascript-engine),
   [Windows](../../windows/README.md#first-install) or
   [Linux](../../fcitx5/README.md#first-install). Their install commands run
   step 1 for you.

## Features

- **Four-key codes**, with three-key codes for the common characters.
- **Candidate preview** while typing; Space commits the highlighted candidate.
  With the preview turned off in the host's engine settings, Space lists the
  candidates first.
- **Paging** through any candidate list with `Shift+→` (forward) and
  `Shift+←` (back); Space also pages a wildcard list longer than one page,
  wrapping at the end.
- **Wildcards** with `?` (one radical) and `*` (any number, including none).
- **Symbol groups** via `=` + a key, shown as a named symbol list.
- **Punctuation** from `'` `[` `]` `-` `\` `` ` `` when no code is being typed:
  ，。？、；：, or the address characters 號路街鄉鎮巷 if chosen in the host's
  engine settings.
- **Full-width** input, in the host's full-width mode or, on macOS, also with
  `Option` + key.
- **Candidate order** by character frequency, or as in the table, chosen in the
  host's engine settings.
- **Reverse lookup** (`capabilities.reverseLookup`) for the host's Find Input
  Code window: every code of a character, shorter ones first.

## Using your own table

Any Dayi `.cin` can take the place of `Dayi.cin`, phrases included:

1. Copy this folder under another name, such as `mydayi`, and replace the
   `Dayi.cin` in the copy. `setup.py` does nothing in a renamed copy.
2. The `credits` in the copy's `manifest.json` are the original table's: change
   or remove them, and `Dayi.LICENSE.txt` with them.
3. Load the copy as in [Setup](#setup). It is listed as an engine of its own.

About the file:

- It must be UTF-8.
- Only the rows between `%chardef begin` and `%chardef end` are used. The
  radical names, selection keys and symbols are the engine's own, so `%keyname`
  and `%selkey` are ignored.
- Codes can be longer than four keys.
- Sorting by frequency puts phrases last. One-key codes always keep the table's
  order, and wildcard lists are always sorted.

## Tests

Run the suite with Node's built-in test runner (no dependencies); it stubs the
host globals and drives the engine against the real code table, so run
`python3 setup.py` first.

```sh
node --test engines/dayi/index.test.mjs
```
