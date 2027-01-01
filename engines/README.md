# Writing a MacishType JavaScript engine

A MacishType JavaScript engine is a folder the host loads and watches;
while automatic reloading is on (the default), edits show up without a
relaunch. How the folder reaches the host is per platform: on macOS the
user picks it through **Settings → JS 1 → Engine folder → Choose Folder…**,
or likewise in **JS 2** or **JS 3**, each of the three JS input sources
holding one engine (loaded via a security-scoped bookmark, watched with
FSEvents); on Windows
it sits in — or is linked into with a junction —
`%LOCALAPPDATA%\MacishType\engines\<name>\` (watched with
`ReadDirectoryChangesW`); on fcitx5 it sits in — or is symlinked into —
`~/.local/share/fcitx5/macishtype/engines/<name>/` (watched with inotify).

An install script on macOS can take the user straight to that picker:

```sh
open "macishtype://settings/JSExternal?folder=$HOME/Library/Application%20Support/MyEngine"
```

Settings opens on a JS page with the folder picker already inside `folder`
(an absolute path with symbolic links resolved, as `realpath` prints it,
percent-encoded), and clicking Open loads it. The page is that of the JS input
source that already has the folder, where only the page opens; else of the
first one with no engine; else of **JS 1**, whose engine the folder would
replace. `JSExternal2` in place of `JSExternal` names the input source
instead. A folder is loaded in one JS input source at a time. While another
picker is open, the link waits for it to be answered. Without `?folder=`, only
the page opens.

## Required layout

```
MyEngine/
├── manifest.json     (required)
└── index.js          (or whatever `manifest.entry` points to)
```

Optional files (loaded only if your `index.js` imports them) live wherever
you like inside the folder; `import "./foo.js"` works relative to the
importing file. Static `import` is supported; dynamic `import()` is not.

Recommended convention: keep engine files outside folders whose names start
with `.` (such as `.git/`), so hot reload covers them on every host.

## manifest.json

```jsonc
{
  "entry": "index.js",
  "name": "My Engine",           // optional display name, Localizable
  "label": "例",                 // optional short panel text
  "icon": "icon",                // optional icon base name (this is the default)
  "intendedLanguage": "zh-Hant", // optional language override
  "candidateWindow": { … },      // optional appearance overrides
  "modules": { … },              // optional host-provided data tables
  "capabilities": { … },         // optional host-feature declarations
  "settings": [ … ],             // optional Settings UI sections
  "menu": [ … ],                 // optional IME-menu items
  "credits": [ … ]               // optional third-party credits
}
```

### `entry` (required)

Path (relative to the manifest) to the engine's JavaScript module. Separate
folders with `/`; a backslash or a colon is rejected. The module's
`export default` must be a class — see [The JS module](#the-js-module).

### `name` (optional)

Display name for the engine. On macOS it stands for the engine in the
Settings and Find Input Code windows — e.g. with a `name` of `"行列"` the JS
input source holding it is listed as `"JS (行列)"`; omitting it (or a value
that resolves empty) leaves the input source's own name, such as `"JS 1"`. An
engine built into MacishType takes it as its input source's name. On Windows
it is the engine's row in the engine switcher and its line in the taskbar
badge's tooltip.

Accepts a literal string or a [Localizable](#localizable) locale map:

```jsonc
"name": "Array"
"name": { "en": "Array", "zh-Hant": "行列" }
```

Also readable at runtime as `manifest.name` (already resolved to the active
locale, or `undefined` when undeclared).

### `label` (optional)

Short text identifying the engine in space-constrained host UI (status
areas, panels). A plain string, not a `Localizable` map. Hosts that need a
label and find none fall back to the resolved `name` and shorten it to fit
the surface — e.g. the Windows taskbar badge and fcitx5's status area show
one CJK glyph or two Latin letters, while fcitx5's input-method switch popup
shows the full text. On macOS it is drawn, in full, in place of a missing
`icon`.

### `icon` (optional)

Extensionless base name (relative to the manifest) of the images
identifying the engine. Defaults to `icon`. Hosts append their platform's
suffixes and use the first match, so one engine can ship several variants
side by side. Separate folders with `/`; a backslash or a colon is rejected.
Files must resolve inside the engine folder; hosts reject escaping paths.

macOS and fcitx5-macishtype probe `<icon>-symbolic.svg`, `<icon>.svg`, then
`<icon>.png`. A monochrome `-symbolic.svg` is recolored to suit what it is
drawn on, so one file works on light and dark alike; other files render as-is.

[`utils/GenerateIcon.py`](utils/GenerateIcon.py) draws a `-symbolic.svg` from
one CJK character or up to two Latin letters or digits:

```sh
python3 utils/GenerateIcon.py 例 my-engine/icon-symbolic.svg
```

It needs [fontTools](https://github.com/fonttools/fonttools)
(`python3-fonttools` on Debian/Ubuntu and Fedora, `pip install fonttools`
elsewhere) and the font for the glyph:

| Glyph | Font | Debian/Ubuntu | Fedora |
|---|---|---|---|
| One CJK character | [Noto Sans CJK TC](https://github.com/notofonts/noto-cjk) Medium | `fonts-noto-cjk-extra` | `google-noto-sans-cjk-fonts` |
| One letter or digit | [Inter](https://github.com/rsms/inter) Medium | `fonts-inter` | `rsms-inter-fonts` |
| Two | Inter SemiBold | `fonts-inter` | `rsms-inter-fonts` |

On Windows, download the font and pass its static (not variable) file:

```sh
python utils/GenerateIcon.py --font Inter-SemiBold.otf MT icon-symbolic.svg
```

On macOS the icon appears at the caret for a moment when the user switches to
the engine. Without one, the `label` or the shortened `name` is drawn in its
place.

Not supported on Windows.

### `intendedLanguage` (optional)

BCP 47 language tag declaring the language this engine targets. Each host
falls back to its own default when the field is omitted: on macOS the
`TISIntendedLanguage` declared for the engine slot in Info.plist (fixed at
install time, so declaring the field is how a loaded engine targets a
different language); on Windows the system's display language, in the
language-and-script form described below (`zh-TW` becomes `zh-Hant`); on
fcitx5 the addon's **Default engine language** setting, `zh-Hant` unless the
user changes it. Empty, it leaves the language empty — the engine still types
fine, but the language-keyed features (the `symbolNames` / `wordFrequency`
module tables, the associated-words dictionary behind associated mode and the
`associatedWords` module, the `outputToSimplified` gate) stay off.

Use the **in-bundle localization** convention — the same tags as your
`Localizable` map keys (language + script, e.g. `zh-Hant`, `en`, `ja`). This
is **not** the region style that `navigator.language` reports (`zh-TW`); the
two describe different things (engine target vs. user preference) and the
host matches this value exactly, so `zh-TW` would not resolve. Whitespace
around the value is ignored, and a value that is empty once trimmed counts
as omitted.

Read by the language-keyed features above (see [`system`](#system) for the
associated-mode dictionary lookup), and on Windows and fcitx5 to decide
which language the engine is listed under. Future host features may read it
too.

### `candidateWindow` (optional)

Overrides for the candidate-window appearance. Any field may be omitted.
Invalid values are logged and ignored — the engine still loads.

Fields marked **★** are *user-overridable*: omitting them from the
manifest exposes a corresponding control in the engine's Settings UI, and
the user's choice takes precedence over the host default. Declaring the
field in the manifest removes the control from the Settings UI — the
manifest becomes the source of truth.

The other fields have no Settings UI; omitting them means the host
default below applies.

The top-level fields apply to whichever candidate window the host shows.
Options that exist in only one candidate window implementation live in a
nested object keyed by that implementation's name — today only
[`macish`](#macish-candidate-window-fields). A host applies a section
only while that implementation is its active candidate window, and
ignores sections for implementations it does not provide.

```jsonc
"candidateWindow": {
  "pageSize": 10,
  "macish": { "expandable": false, "horizontalMaxVisibleRows": 4 }
}
```

| Field | Type | Default | Notes |
|---|---|---|---|
| ★ `layoutDirection` | `"horizontal"` \| `"vertical"` | `"horizontal"` | Candidate row vs. column. The Windows host draws a column either way. |
| ★ `fontSize` | integer 8–36 | `16` on macOS, `14` on Windows | Point size for candidate text. fcitx5 accepts it, but the size comes from the fcitx5 theme. |
| `indexLabels` | string | `"1234567890"` | Per-candidate label characters; ASCII-printable only (0x20-0x7E), which includes space (see below). |
| `pageSize` | integer 1–11 | `9` | Candidates per page. |
| `handleNavigationKeys` | boolean | `true` | When true, the host intercepts standard nav keys (arrows / Tab / Page / Home / End) and Enter while the candidate window is visible — `handleKey` / `handleAssociatedKey` never see them. Set false to route those keys to the engine. One case stays with the engine either way: in associated mode with nothing highlighted, Enter has no candidate to commit, so it dismisses like any other unhandled key. |
| `handleIndexLabelKeys` | boolean | `true` | When true, the host intercepts the `indexLabels` keys that address a candidate while the candidate window is visible (see below). Set false to route every label key to the engine. |
| `indexLabelDigitsRequireShift` | boolean | `false` | Digit labels select only with Shift + the physical key that names them (main row or keypad), and a digit key selects nothing else; other labels keep plain character matching. How the requirement is presented to the user is host-specific. The same matching the host's [associated-mode windows](#associated-mode-selection-keys) use — set it directly for engine-driven windows that want it. |
| `associatedModeIndexLabels` | `"numbers"` \| `"shiftNumbers"` \| `"inherit"` | `"numbers"` | The engine's preference for the associated-mode window's selection keys, honored unless the user forces number keys or Shift + number keys in the host's settings. A declaration, not a window field: the host expands it into `indexLabels`, `pageSize`, and `indexLabelDigitsRequireShift` when an associated-mode window opens, and it never appears in the per-event snapshot. See [Associated-mode selection keys](#associated-mode-selection-keys). |

`indexLabels` distinguishes two empty-looking values:

- `""` collapses the index column entirely — candidates render with no
  label slot reserved.
- `" "` (or any string containing only whitespace) keeps the slot
  reserved but renders blank. Use this when you want consistent
  alignment with engines that do show labels, or when only some
  positions should display a character (shorter-than-`pageSize` labels
  pad the tail with blanks while keeping slots reserved).

Whitespace can also appear mid-string — e.g. `" 123"` is valid and
makes position 0 blank while positions 1-3 render `"1"` / `"2"` / `"3"`.
Whitespace characters anywhere in `indexLabels` never match an
index-label key input, so the space key remains available for engine
logic.

A label key only selects while its slot holds a candidate. A page
shorter than `pageSize` — the last page of an odd-sized list, or a list
that never filled one page — leaves its trailing labels addressing
nothing, and the host does not intercept those: they reach `handleKey` /
`handleAssociatedKey` like any other key, for the engine to give them
whatever meaning it wants. Labels past `pageSize` are never displayed
and behave the same way.

#### Macish candidate window fields

The Macish candidate window is the panel the macOS host draws — its only
candidate window, in both the Sequoia and Tahoe looks. These fields shape
its horizontal expandable layout and its vertical layout, and they belong
under `candidateWindow.macish`:

| Field | Type | Default | Notes |
|---|---|---|---|
| `expandable` | boolean | `true` | Pick the horizontal-mode panel style: `true` shows a single row that expands to reveal more, `false` uses paging instead. Horizontal mode only. |
| `horizontalMaxVisibleRows` | integer ≥ 2 | `5` | Cap on visible rows. Requires `expandable: true`. |
| `widerExpandedColumns` | boolean | `true` | Widen columns when the window is expanded. Requires `expandable: true`. |
| `moveOnExpand` | boolean | `false` | When a navigation key expands the collapsed window, also move the highlight onto the newly revealed row. Applies to `down` and `pageForward`; `pageDown` always just expands without moving. Pair with `widerExpandedColumns: false` so columns don't reflow on expand and the landing highlight is predictable. Requires `expandable: true`. |
| `verticalMinVisibleRows` | integer ≥ 1 | `pageSize` | Minimum visible rows. Vertical mode only. |

The same five names are also accepted at the top level of
`candidateWindow`, where honoring one is the active implementation's
call — the Macish window reads them, another window may leave them
alone. Declare them under `macish` to say you mean that window. When a
field appears both at the top level and under `macish`, the `macish`
value wins. Values inside `macish` are validated exactly like their
top-level counterparts: an invalid one is logged and ignored while its
siblings still apply.

Per-implementation fields are manifest-only: the host applies them when
it loads the engine, [`updateCandidates`](#updatecandidatesitems-options)
options never carry them, and
[`manifest.candidateWindow`](#manifestcandidatewindow) treats them as
unknown fields. Changing them means editing `manifest.json`.

#### Associated-mode selection keys

The associated-mode window's selection keys are a host policy, distinct
from the engine's own `indexLabels`. The host's settings let the user
force plain number keys or Shift + number keys; an explicit choice
overrides the engine. Otherwise the host follows the engine's
`associatedModeIndexLabels` declaration — `numbers` when not declared:
`numbers` / `shiftNumbers` request digit selection; `inherit` keeps the
engine's own `indexLabels` / `pageSize`.

Declare a value when the default would fight the engine's own input —
an engine whose codes begin with digit characters declares `shiftNumbers`,
keeping plain digits typeable while completions show. Only a code's first
key contests the labels: associated mode starts on a fresh context and the
first unbound key dismisses it, so digits later in a code are never
contested.

Digit selection uses the fixed labels `"1234567890"` with `pageSize`
capped at 10. Under **Shift + number keys**, each digit label is
selected with Shift + the physical key that names it — main row
(`Digit1`…`Digit0`) or keypad (`Numpad1`…`Numpad0`) — independent of
keyboard layout. A digit key selects nothing else, so under the
requirement the characters Shift types on the digit keys (`!`, `@`, … on
a US layout) never select as labels. Other labels are unaffected by the
requirement and keep plain character matching. Each host signals the
requirement in its own presentation. Engines read the requirement from
the per-event snapshot, whose
[`candidateIndex`](#candidate-window-snapshot) applies the same rule.

The Shift requirement itself is the ordinary
`indexLabelDigitsRequireShift` configuration field: an engine running a
completion-style flow of its own sets it — in the manifest or per
update — and gets the same matching and host presentation on its own
windows.

### `modules` (optional)

Opt-in host-provided data, injected into the runtime at load — before your
entry module evaluates — so you read it synchronously without shipping or
parsing the data yourself. Each field is a boolean; `true` requests that module.

| Field | Type | Provides | `query(key)` returns |
|---|---|---|---|
| `fontCoverage` | boolean | Whether a value is renderable by an installed font (e.g. `"的"` → `true`). | `true` / `false` |
| `symbolNames` | boolean | Symbol → human-readable name (e.g. `"！"` → `"驚嘆號"`). | name, or `undefined` |
| `wordFrequency` | boolean | Character → frequency count (e.g. `"的"` → `615175`), higher is more common. | count, or `0` |
| `associatedWords` | boolean | Character → the words that can follow it (e.g. `"人"` → `["員", "類", …]`), in the order the host lists them. | array of strings, or `[]` |

`symbolNames` / `wordFrequency` / `associatedWords` are static tables picked by
the engine's *resolved* [`intendedLanguage`](#intendedlanguage-optional) — the
manifest field if declared, otherwise the host's default (see that section).
`fontCoverage` is computed live from installed fonts (locale-independent) and
stays current: when fonts are installed/removed `query` reflects the new
coverage with no reload, and a
[`fontcoveragechange`](#event-fontcoveragechange) event fires.

On Windows, coverage is the union of every installed font, and the candidate
window draws all of it. The system's own font fallback is a fixed list,
though: a character that only a font the user installed covers may show as a
box once committed to an app relying on that fallback (Notepad, for one).

```jsonc
"modules": {
  "fontCoverage": true,
  "symbolNames": true,
  "wordFrequency": true,
  "associatedWords": true
}
```

At runtime each enabled module is exposed on `manifest.modules.<name>` as a
**frozen, read-only view exposing `query(key)`**:

```js
const { fontCoverage, symbolNames, wordFrequency, associatedWords } =
  manifest.modules;
fontCoverage.query("的");    // true       (absent → false)
symbolNames.query("！");     // "驚嘆號"   (absent → undefined)
wordFrequency.query("的");   // 615175     (absent → 0)
associatedWords.query("人"); // ["員", "類", …]   (absent → [])
```

The absent-key result is per module (see the table above). The lookup tables
match `key` code point for code point. For `fontCoverage`,
`query` checks that **every** scalar of the argument is renderable (so a
multi-scalar value — phrase, IVS/emoji sequence — is `true` only if all of it
renders). A module you enabled is **always present** — a lookup table with no
data for the resolved language is an empty view (every `query` returns its miss
value) rather than a missing property, so engine code never has to guard for
absence. The view *references* are stable — injected once and never replaced —
so reading or destructuring them at module top level is safe; note that
`fontCoverage`'s `query` *results* still change as fonts change (the object is
the same, its backing data updates).

`associatedWords` reads the dictionary behind
[associated mode](#enterassociatedmodeheldchar-candidates), and answers
whether or not the user has associated words turned on. Follow-ups may be
longer than one character (`"台"` → `"積電"`), and each call returns a new
array.

### `capabilities` (optional)

Declares which optional host features the engine opts into. Unlike `modules`
(data the host injects into JS), these flags tell the host which behaviors to
enable for the engine; they are host-only and **not** exposed on the JS global
`manifest`. Some are pure host behaviors with nothing to implement
(`fullwidthInput`); others require a matching method on the engine's class
(`reverseLookup`).

```jsonc
"capabilities": {
  "reverseLookup": true,
  "fullwidthInput": true,
  "outputToSimplified": true
}
```

#### `reverseLookup`

Declaring `"reverseLookup": true` lists the engine in the host's Find Input
Code window and lets the host call a **static** method on the default-export
class:

```js
export default class MyEngine {
  /**
   * All input codes that produce `character` in this engine.
   * @param {string} character - a single user-perceived character
   *   (grapheme cluster), exactly as it appears in the text. Its `.length`
   *   can exceed 1 (surrogate pairs, combining marks) — don't assume
   *   `length === 1`.
   * @returns {(string | {code: string, annotation?: string})[]}
   *   Plain code strings, or objects carrying an optional short label the
   *   host renders dimmed next to the code. Return `[]` for no codes.
   */
  static reverseLookup(character) {
    return [];
  }
}
```

The method is static because reverse lookup isn't tied to any text-field
session. Declaring the capability without defining the method is harmless —
every query just returns no codes.

Recommended convention: match `character` code point for code point, so
every code returned types exactly the character that was looked up. A `Map`
keyed by the table's values does this:

```js
const codes = reverseIndex.get(character) ?? [];
```

Two further optional statics manage the lookup data's lifecycle:

```js
export default class MyEngine {
  /**
   * Awaited by the host before reverse lookups. Resolve when the data is
   * ready — await the table fetch and build the reverse index here.
   * Idempotency should come from null-checking the built index, not from
   * caching this promise. A rejected promise — or a synchronous throw —
   * marks the engine as failed for this lookup session. Must eventually
   * settle (drive it from fetch promises). Absent = ready right after
   * module load.
   */
  static async prepareReverseLookup() {}

  /**
   * Called when the lookup session for this engine ends. Release
   * lookup-only state built by prepare. May arrive while a prepare promise
   * is still pending — a late prepare may then rebuild the index (kept
   * until the next end or module unload; the host discards the abandoned
   * query's results). Engines whose reverse data is shared with the typing
   * path must NOT declare this.
   */
  static endReverseLookup() {}
}
```

The typed contract for the static side is `InputEngineConstructor` in
`utils/MacishType.d.ts`; see the TypeScript hint section for how to check
it with `satisfies`.

#### `fullwidthInput`

Declaring `"fullwidthInput": true` lets the host commit the full-width form of
an Option-modified key — `Option`+`a` → `ａ`, `Option`+`Shift`+`a` → `Ａ`,
`Option`+space → U+3000 — when the engine is **idle** and returns
`false`/`undefined` from `handleKey`. There is **no method to implement**.

- Default is `false`; omitting the flag changes nothing.
- The `Option`+key trigger converts only while the engine is idle, so an
  engine that consumes or ignores Option keys during composition keeps doing
  so. An engine that hand-handles `Option`+key itself and returns `true`
  never reaches the host fallback.
- The one-shot `Option`+key trigger is macOS's, alongside the full-width
  mode below; a host may offer the mode alone.
- A host whose trigger is a full-width mode commits the full-width form of
  any printable key the engine declines, unmodified or with Shift (`a` → `ａ`,
  space → U+3000); keys held with Ctrl, Alt, or Meta stay shortcuts. A declined
  key ends the composition first, so the full-width character follows whatever
  it commits (see `handleKey` under [Lifecycle](#lifecycle)). The mode's toggle
  key (Shift+Space, user-configurable; a host may ship it turned off) is the
  host's and never reaches the engine, except Shift+Space pressed while
  Shift is still held from typing other keys, which is an ordinary key.
  Pressed while composing, or with a candidate window or message showing, it
  first ends them as a focus loss does (the staged prefix commits, the rest
  is dropped, `compositionEnded()` fires), then toggles. Wherever this
  document says a focus change ends something, this key ends it too. The
  mode's on/off value is live on
  [`manifest.toggle.fullwidthInput`](#manifesttoggle), and a change from the
  host side fires [`togglechange`](#event-togglechange).

#### `outputToSimplified`

Controls the Traditional→Simplified commit transform, a stateful host
feature: the host owns the conversion, the persisted on/off value, and one
fixed IME-menu entry (the engine cannot customize its title, shortcut, or
position — another platform's host may surface the toggle elsewhere than a
menu). The flag is tri-state:

- **absent** — available when the engine's resolved language is `zh-Hant`
  (the language gate).
- **`true`** — available regardless of language.
- **`false`** — unavailable even for `zh-Hant`.

A malformed value is treated as undeclared (back to the language gate) and
logged. While available, the live value is readable and writable
from JS via [`manifest.toggle`](#manifesttoggle), and changes from the host
side fire [`togglechange`](#event-togglechange). There is no method to
implement.

A host may also give the toggle a key of its own (Control+Shift+F by default
on fcitx5, user-configurable). While the toggle is available, that key is the
host's and never reaches the engine, with the same Shift+Space exception as
the [full-width toggle key](#fullwidthinput). Unlike the full-width toggle
key it leaves a composition alone: the conversion applies to whatever
commits after the flip.

### `settings` (optional)

Array of sections rendered in the engine's Settings tab. Each section:

> fcitx5-macishtype currently renders `toggle`, `textField`, integer
> `number`, and `picker` fields; `multiSelect`, fractional `number`,
> section grouping, and condition evaluation are not supported there yet
> (unsupported fields keep their defaults, and conditions render as
> tooltip text).

```jsonc
{
  "title": "Section title" | { "en": "…", "zh-Hant": "…" },
  "description": "…",     // optional, shown below the section
  "fields": [ … ]
}
```

Broken sections and fields are dropped + logged: a section without a
`title` or a `fields` array, and a field missing a required property,
carrying a mistyped optional one, or declaring a malformed picker option
or condition.

#### Field types

The standard field types (`toggle`, `textField`, `number`, `picker`,
`multiSelect`) share these properties:

| Field | Type | Required | Notes |
|---|---|---|---|
| `key` | string | yes | Non-empty and unique within the engine; duplicate keys keep the first declaration. |
| `type` | string | yes | One of `toggle`, `textField`, `number`, `picker`, `multiSelect`. |
| `label` | Localizable | yes | Row label. |
| `description` | Localizable | | Caption under the control. |
| `default` | type-specific | varies | See per-type table below. |
| `disabledWhen` | [Condition](#condition) | | Renders the field disabled when the condition holds. |
| `hiddenWhen` | [Condition](#condition) | | Renders the field hidden when the condition holds. A section with all fields hidden collapses entirely. |

There's also a `system` field type, which renders host-provided UI and
has its own minimal schema — see [`system`](#system) below.

##### `toggle`
| Property | Type | Required | Notes |
|---|---|---|---|
| `default` | boolean | yes | Initial state. |

##### `textField`
| Property | Type | Required | Notes |
|---|---|---|---|
| `default` | string | | Initial value. Omit for empty string. |
| `placeholder` | Localizable | | Ghost text shown when empty. |

##### `number`
| Property | Type | Required | Notes |
|---|---|---|---|
| `default` | number | yes | Initial value. |
| `min` / `max` | number | | Bounds (inclusive). |
| `step` | number | | Stepper increment. |

The field shows as many decimals as the longest of `default`, `min`, `max`,
and `step`.

##### `picker`
| Property | Type | Required | Notes |
|---|---|---|---|
| `options` | [PickerOption](#pickeroption)`[]` | yes | Selectable options. |
| `default` | integer \| string | | Index or tag of the chosen option. Omit → first option. |
| `style` | `"auto"` \| `"menu"` \| `"radioGroup"` | | `"auto"` picks `radioGroup` when ≤ 3 options, else `menu`. |

##### `multiSelect`
| Property | Type | Required | Notes |
|---|---|---|---|
| `options` | [PickerOption](#pickeroption)`[]` | yes | Selectable options. |
| `default` | (integer \| string)`[]` | | Indices or tags of pre-selected options. Omit → empty selection. |

##### `system`

Renders a host-provided control (UI, label, and storage all live on the
host side). Use this to expose a system feature in your engine's Settings
without having to model it in your manifest. Reading the field's value from
JS works the same as any other field: `manifest.settings[key]`.

The schema is minimal — only `key`, `type`, and `default` are accepted;
`label`, `description`, `disabledWhen`, `hiddenWhen` etc. do not apply.

| Property | Type | Required | Notes |
|---|---|---|---|
| `key` | string | yes | System feature identifier. Currently the only supported value is `"enableAssociatedMode"`, which requires the host to bundle an associated-mode dictionary for the engine's resolved language (see below). |
| `default` | boolean | | Initial value applied the first time this engine loads, before the user has made a choice. Omit and the host's own default is used. |

```jsonc
{
  "title": { "en": "Typing", "zh-Hant": "輸入行為" },
  "fields": [
    {
      "key": "enableAssociatedMode",
      "type": "system",
      "default": true
    }
  ]
}
```

When `enableAssociatedMode` is on, calling `event.enterAssociatedMode(heldChar)`
without a second argument falls back to the host's `AssociatedDictionary`
dictionary keyed by the engine's resolved language — the manifest
[`intendedLanguage`](#intendedlanguage-optional) if declared, otherwise the
host's default (see that section).

If the host bundles no `AssociatedDictionary.<locale>.txt` for that resolved
language, the system field is treated as if it were never declared: the toggle
doesn't appear in Settings, no default is written, and the value isn't pushed to
`manifest.settings`. (Engines that supply their own `candidates` array to
`enterAssociatedMode` are unaffected — that path never consults the host
dictionary.)

#### Localizable

A field that accepts a localized value can be either a literal string or a
locale map:

```jsonc
"label": "Show associated words"
"label": { "en": "Show associated words", "zh-Hant": "顯示關聯字" }
```

Every host resolves the map the same way, against the user's preferred
languages: a `zh-Hant` or `zh-Hans` key covers the matching Chinese
regions (`zh-TW`, `zh-HK`, `zh-CN`, …), and a base-language key (`ja`)
covers its regional variants (`ja-JP`). Keys are case-sensitive. When
every preference misses, resolution falls back to `"en"`, then to the
lowest-sorted key (deterministic).

#### PickerOption

Three accepted forms:

```jsonc
// 1. Shorthand string — text, value, and tag all equal "pinyin".
"pinyin"

// 2. Object with literal text — value/tag default to the text string.
{ "text": "Bopomofo" }
{ "text": "Bopomofo", "value": "bopo" }    // value explicit, tag = "Bopomofo"

// 3. Object with localized text — value MUST be explicit; tag still optional.
{
  "text": { "en": "Pinyin", "zh-Hant": "拼音" },
  "tag":  "pinyin",
  "value": { "engine": "phonetic", "subtype": "pinyin" }
}
```

| Property | Type | Required | Notes |
|---|---|---|---|
| `text` | Localizable | yes | Display string. |
| `value` | JSON value (string / number / boolean / array / object / null) | conditional | What gets stored when this option is chosen. Required when `text` is localized; otherwise defaults to the text literal. |
| `tag` | string | | Stable identifier for `default` references. Defaults to the text literal when text is a string. |

`default` as a string matches **tags only**, never values — values may be
objects or arrays, so string equality wouldn't generalize. Picker authors
who want to reference by value should add an explicit tag with the same
name.

#### Condition

Used for `disabledWhen` and `hiddenWhen`. Recursive boolean over the
current settings snapshot:

```jsonc
// Leaf — one operator per condition.
{ "key": "filterMode", "equals": "all" }
{ "key": "filterMode", "notEquals": "all" }
{ "key": "filterMode", "in":    ["include", "exclude"] }
{ "key": "filterMode", "notIn": ["include", "exclude"] }

// Composite.
{ "allOf": [ … ] }
{ "anyOf": [ … ] }
{ "not":    { … } }

// Array at top level → implicit allOf.
[ { … }, { … } ]
```

`equals` / `notEquals` accept any JSON value (matches the option's
`value`, with deep equality for objects and arrays). Missing keys
evaluate to `null`, so `notEquals` / `notIn` against a typo'd key flip
to permanently true — diff-check key references when renaming a field.

### `menu` (optional)

The engine's custom items in the IME menu (the input-source menu in the
menu bar). A flat array of toggles and dividers, rendered in declared
order; absent and `[]` are equivalent (no custom items).

The host composes the full engine section itself: the custom items stay
grouped together in declared order, and the section renders around the
capability-derived entries (the Find Input Code command, the
Traditional→Simplified toggle, and the full-width toggle of a host whose
full-width trigger is a mode, each present only while its capability is
available) following the platform's menu conventions. The capability
entries cannot be repositioned or restyled from the manifest — to remove
the conversion toggle, declare
[`capabilities.outputToSimplified`](#outputtosimplified) `false`. The
host's own entries sit outside the engine section.

```jsonc
"menu": [
  {
    "key": "strictMode",
    "type": "toggle",
    "label": { "en": "Strict matching", "zh-Hant": "嚴格比對" },
    "default": false
  },
  { "type": "divider" },
  {
    "key": "verboseHints",
    "type": "toggle",
    "label": { "en": "Verbose hints", "zh-Hant": "詳細提示" },
    "default": true,
    "disabledWhen": { "key": "strictMode", "equals": true }
  }
]
```

Item values are readable and writable at runtime via
[`manifest.menu`](#manifestmenu); the user flips them from the IME menu.
Broken items are dropped + logged; duplicate keys keep the first
declaration.

#### Item types

##### `toggle`

An engine-defined boolean, rendered as a check-markable menu item. Same
schema as the settings [`toggle`](#toggle) minus `description`
(`default` is required):

| Property | Type | Required | Notes |
|---|---|---|---|
| `key` | string | yes | Value key. Non-empty and unique within `menu`; must not start with `settings.` (reserved for condition references). Custom keys are their own namespace, separate from `settings` keys and from capability-toggle keys — an identical spelling (even `outputToSimplified`) is an unrelated value with separate storage, never an alias of the host entry. |
| `label` | Localizable | yes | Menu item title. |
| `default` | boolean | yes | Initial value. |
| `disabledWhen` / `hiddenWhen` | Condition | | See [conditions](#menu-conditions) below. |

##### `divider`

A separator line. No key, no value. Accepts an optional `hiddenWhen` so
a divider can disappear together with the group it separates. Rendering
is host-dependent; menu surfaces without a separator concept skip it.

#### Menu conditions

`disabledWhen` / `hiddenWhen` use the same [Condition](#condition)
grammar as settings fields, evaluated each time the menu opens. Leaf
`key` references resolve against:

- **bare key** — another `menu` item's current value;
- **`settings.<key>`** — a settings field's current value.

Settings conditions cannot reference menu items — the dependency only
goes one way.

How a disabled item renders is host-dependent (grayed out, or hidden on
surfaces without a disabled state); its value stays readable and
writable via [`manifest.menu`](#manifestmenu) either way.

### `credits` (optional)

The third-party data and software in the engine folder, with the terms each is
under, for the host to show. A flat array, shown in declared order; absent and
`[]` are equivalent. Host-only: it is **not** exposed on the JS global
`manifest`.

```jsonc
"credits": [
  {
    "name": { "en": "Example code table", "zh-Hant": "範例鍵碼表" },
    "description": { "en": "Codes and phrases", "zh-Hant": "鍵碼與詞庫" },
    "license": "CC BY 4.0",
    "url": "Example.LICENSE.txt"
  }
]
```

| Property | Type | Required | Notes |
|---|---|---|---|
| `name` | Localizable | yes | What is credited. |
| `description` | Localizable | | What the engine uses it for. |
| `license` | Localizable | yes | The license's name. For terms without one, a short name for them, or the upstream project's. |
| `url` | string | | Where the terms are, for the user to open from the entry. |

`url` is either of:

- an `https://` URL, percent-encoded where needed, which opens in the browser;
- a `.txt` file in the engine folder, in UTF-8, which the host shows itself or
  opens in the user's text viewer. The path takes the same form as
  [`entry`](#entry-required), and must resolve inside the engine folder.

An entry without a `name` or `license` is dropped + logged. An entry whose
`url` is neither of these, or names a missing file, is logged and shown without
a link.

Recommended convention: credit only what the engine folder ships. The data
behind [`modules`](#modules-optional) is the host's to credit.

Shown for the engines built into MacishType, on Windows on the About page and
on macOS in the Licenses window, which the About window opens. Not shown by
fcitx5-macishtype.

## The JS module

`manifest.entry` resolves to a JavaScript module whose `export default` is
a class. The host constructs **one instance per input context** at the
context's first focus, and keeps it across focus changes: each focus is a
session, opened by `activate()` and closed by `deactivate()`, and one
instance sees many sessions. The platform and the app's toolkit decide what
an input context covers — a single text field, a window, or a wider scope —
and state on `this` is scoped to it. An engine reload, or switching the
context to another engine, can replace the instance with a new one; keep
state that must outlive the instance at module scope or in
[`localStorage`](#localstorage).

```js
/** @typedef {import("../utils/MacishType").InputEngine} InputEngine */
/** @typedef {import("../utils/MacishType").KeyEvent}     KeyEvent     */
/** @typedef {import("../utils/MacishType").ConfirmEvent} ConfirmEvent */

/** @implements {InputEngine} */
export default class MyEngine {
  activate()    { /* per-session setup */ }
  deactivate()  { /* per-session teardown */ }

  /** @param {KeyEvent} event */
  handleKey(event) {
    // return true  → key consumed
    // return false → fall through to OS (see handleKey under Lifecycle)
  }

  /** @param {ConfirmEvent} event */
  candidateConfirmed(event) { /* committed */ }

  /** @param {ConfirmEvent} event */
  candidateSelectionChanged(event) { /* highlight moved */ }

  compositionEnded() { /* composition ended — clear this-state */ }
}
```

Every method is **optional** — the host calls only those defined on the
instance. The full type surface is mirrored in
[`utils/MacishType.d.ts`](utils/MacishType.d.ts); this document is the
source of truth. Highlights:

### Lifecycle

- `activate()` — fires when focus enters a text field.
- `deactivate()` — fires when focus leaves. The host automatically calls
  `resetContext()` on its side (clearing marked text, staged text,
  candidates, associated-mode state), but engine-private state on `this`
  (mode flags, lookup caches per session, etc.) is not touched. Use this
  for session-level teardown; for composition state held on `this`, prefer
  `compositionEnded()` (below), which also fires on this path.
- `handleKey(event)` — return `true` to consume the key. Returning
  `false` / `undefined` (including omitting the method) lets the OS
  see it. Queued `event.xxx(...)` mutators apply regardless of the
  return value. A modifier, lock, level-shift or layout-group key pressed
  on its own never reaches it.

  A key the engine declines also ends whatever the engine has up, on top of
  the mutators queued for that key: a composition still up once they apply,
  whether the key found it or they started it, ends as an in-app commit ends
  it (the staged prefix commits, the rest is dropped, `compositionEnded()`
  fires), and a candidate list or message is taken down, whether it was up
  before the key or raised for it. The key then goes on as usual, after the
  committed text. A key held with Ctrl, Alt or Meta that finds a composition
  goes on as a shortcut and leaves everything up. The next key's
  `event.candidateWindow.isVisible` and `event.message` tell the engine
  whether its list or message is still up.

  Recommended convention: a list meant to stay up until the user picks or
  cancels keeps a short composition under it (see
  [`updateCandidates`](#updatecandidatesitems-options)), so Escape reaches
  the engine in every client, and consumes the keys it has no use for.

  ```js
  if (event.key === "`" && !event.isComposing) {
    event.updateMarkedText("`");   // the palette's composition
    event.updateCandidates(SYMBOLS);
    return true;
  }
  if (event.markedText === "`") {
    if (event.key === "Escape") event.resetContext();
    return true;   // every other key stays with the palette
  }
  ```

  While the candidate window is visible, the host intercepts standard
  nav keys (arrows / Tab / Page / Home / End), Enter, and `indexLabels`
  keys **before** `handleKey` runs — by default the engine
  never sees them. A label with no candidate behind it is the exception:
  nothing there to select, so the key arrives like any other. Turn off
  `handleNavigationKeys` / `handleIndexLabelKeys` (manifest or per-update
  options) to route those keys to the engine instead.

  Opting out does not mean rebuilding the host's keystroke tables:
  [`navigationIntent`](#candidate-window-snapshot) and
  [`candidateIndex`](#candidate-window-snapshot) hand back the same
  answers the host would have used.
- `handleAssociatedKey(event)` — called in associated mode for keys
  the candidate window didn't handle (keys outside its scope, in-scope
  keys when `handleNavigationKeys` / `handleIndexLabelKeys` is off —
  see `handleKey` above — index labels with no candidate behind them,
  and Enter while nothing is highlighted).
  Return `true` to consume the key; queued mutators apply.
  Return `false` / `undefined` (or omit the method) to fall back: after
  the queued mutators, the host dismisses associated mode
  (`flushStaged()`). Escape and Clear stop there; any other key is then
  processed fresh via `handleKey`.
- `candidateConfirmed(event)` — after the host commits a candidate
  (engine-driven or user-picked), or as an empty commit (`candidate` is
  `""`, `absoluteIndex` is -1) when `commitSelectedCandidate` runs with
  nothing highlighted. See [Host fallback](#host-fallback) for the
  return-value contract.
- `candidateSelectionChanged(event)` — after the highlight moves (e.g.
  arrow keys). It also fires while a candidate update is being applied,
  as the highlight lands on `initialHighlight`, and the list already
  counts as up there (`event.candidateWindow.isVisible` is `true` and
  window verbs act on it); with `initialHighlight: -1` it waits for the
  first navigation to reveal the highlight. Same return-value contract as
  `candidateConfirmed`.
- `compositionEnded()` — fires when the composition ends without the engine
  asking for it: an in-app commit (mouse click elsewhere, Cmd+A), session
  `deactivate()` (app switch, focus loss), a key the host keeps for itself (a
  full-width mode's toggle key), or a key the engine declines (see `handleKey`
  above). Clear any composing state held on `this` here. An end the engine
  asks for, through its own mutators or by falling back from
  `candidateConfirmed` or `handleAssociatedKey`, is the engine's to track in
  that call. It can fire with nothing composing (switching apps, or the
  full-width toggle key under a message), so keep it idempotent.

#### Numeric keypad keys

Recommended convention (what macOS input methods do): keypad character
keys — a `code` starting with `"Numpad"` and a one-character `key` —
never enter the composition. Swallow them while composing, pass them
through when idle, before interpreting characters:

```js
if (event.code.startsWith("Numpad") && event.key.length === 1
    && !event.metaKey && !event.ctrlKey && !event.altKey) {
  return event.isComposing;   // swallow while composing, pass through when idle
}
```

With NumLock off, the keypad's keys arrive as the keys they stand for —
`key: "ArrowUp"`, `"Home"`, `"PageDown"`, `"Delete"`, `"Clear"` and so
on, still with their keypad `code` — so the check above leaves them to be
handled like those keys. Match such named keys by `key` (`event.key ===
"ArrowLeft"`) and they work from either place. The host navigates the
candidate window with them as it does with the dedicated keys, and
`navigationIntent` reads them the same way.

While the candidate window is visible, keypad digits matching an index
label are consumed by the host's label dispatch before `handleKey`
reaches the engine (it matches by character, so keypad and main-row
digits select alike). Under an associated-mode window that requires
Shift on digit labels, Shift + a keypad digit selects just like Shift +
a main-row digit, while plain keypad digits stay with the engine (see
[Associated-mode selection keys](#associated-mode-selection-keys)).

Two keypad keys with handling of their own:

- **NumpadEnter** should behave like Return — compare
  `event.key === "Enter"`, which covers both.
- **Clear** has `key: "Clear"`: the Mac keypad's Clear key, whose `code`
  is `"NumLock"` (W3C position semantics), and keypad 5 with NumLock off,
  whose `code` stays `"Numpad5"`. Treat it like Escape while composing
  (match `event.key` against both `"Escape"` and `"Clear"`); when idle
  with no window up, let it pass through for the client to handle.

#### Host fallback

`candidateConfirmed` and `candidateSelectionChanged` share a single
contract for delegating back to the host's built-in behavior.

Return `true` to mark the callback as **handled** — the host applies any
queued mutators and stops there.

Return `false` / `undefined` (or omit the method) to **fall back**. Queued
mutators still apply, but the host then layers its default behavior on
top of them.

**Fallback for `candidateConfirmed`**:

1. If `event.isAssociating` is true → flush the staged prefix together
   with this committed character, then exit associated mode.
2. Else if `event.candidate` is a single character (one grapheme
   cluster — don't assume `length === 1`) AND
   `manifest.settings.enableAssociatedMode` is true AND the host's
   `AssociatedDictionary` dictionary has follow-ups for that character →
   enter associated mode with those follow-ups. The staged prefix is not
   dropped: it folds into the held text (`stagedText + candidate`), so
   dismissing or picking a follow-up commits the full accumulated text.
3. Otherwise → flush staged.

Recommended convention: an engine that stages a preview of the highlighted
candidate (`staged: -1`), so that typing on or leaving the field commits it,
un-stages the preview before falling back. Write the confirmed candidate with
`staged: 0`: the composition stays open for associated mode, while an empty
string would end it.

```js
candidateConfirmed(event) {
  if (event.candidate && !event.isAssociating) {
    event.updateMarkedText(event.candidate, { staged: 0 });
  }
  return false;   // the host commits the candidate or enters associated mode
}
```

**Fallback for `candidateSelectionChanged`**: nothing happens (host emits
no actions). The hook exists so future host defaults can apply
automatically.

To intentionally **suppress** fallback with no side effect, return `true`
from an empty body. A bare `return;` or omitting the method triggers
fallback.

### Event mutators

Every event object carries the same mutator surface. Calls are **queued**
and applied after the engine method returns — reading `event.markedText`
right after `event.updateMarkedText(…)` still returns the snapshot from
method entry.

An event's mutators act only during the method call that received it,
including the promise jobs that run before control returns to the host.
After that — a continuation awaiting `fetch(…)`, or a call through a kept
event — they have no effect. `activate()`, `deactivate()`, and
`compositionEnded()` receive no event.

All character-index parameters (`cursor`, `staged`, `emphasis`, `anchorAt`)
count **extended grapheme clusters**, not UTF-16 code units. See
[Character indices](#character-indices) for the alignment helper.

The positions — `cursor`, `emphasis`, `anchorAt` — are clamped into
`0...markedText.length` as the host applies them. `staged` is a count, not a
position, and keeps its own rule: negative stages the whole text.

#### `updateMarkedText(text, options?)`

Replace the composing (marked) text shown in the active text field.

- `text` *(string, required)* — new composing text. An empty string clears the
  composition.
- `options.cursor` *(integer)* — caret position within `text`. Omit to default
  to end-of-text; `0` explicitly places the caret at the start. **`0` is
  distinct from omission.**
- `options.staged` *(integer)* — number of leading characters that will be
  committed when the composition ends. Negative stages the whole text. Use
  with `flushStaged()` to write the prefix out.
- `options.emphasis` *(`{ start, end }`)* — sub-range to render with emphasis
  (e.g. thicker underline). `start` inclusive, `end` exclusive.

#### `updateCandidates(items, options?)`

Replace the candidate list shown in the candidate window.

- `items` *(array, required)* — each entry is either a plain string or
  `{ candidate, annotation?, payload? }`:
  - `candidate` *(string)* — display text shown in the window.
  - `annotation` *(string)* — optional disambiguator shown beside the
    candidate (e.g. description of a symbol).
  - `payload` *(any)* — opaque value round-tripped back via
    `candidateConfirmed` / `candidateSelectionChanged`, so engines can attach
    IDs without parsing display text.
- Pass an **empty array** to hide the window.
- `options.anchorAt` *(integer, default `0`)* — cursor position in
  `markedText` where the window's left edge anchors. Clamped into
  `0...markedText.length`: `0` = before the first character, `length` = after
  the last. The index resolves against the marked text as the host applies
  this update, which includes an `updateMarkedText` queued ahead of it in the
  same batch; marked-text rewrites that land later — from
  `candidateSelectionChanged`, for instance — leave the anchor where this
  update put it. Not supported under fcitx5, where window placement is
  frontend-driven.
- `options.initialHighlight` *(integer, default `0`)* — initial selection. `0`
  highlights the first candidate; a positive `n` highlights absolute index `n`
  (clamped to the displayed range, independent of `pageSize`); `-1` suspends
  the initial highlight — the first navigation action reveals it and normal
  behavior resumes.
- `options.layoutDirection` *(`"horizontal"` \| `"vertical"`)* — override the
  candidate window's layout direction for this update only.
- `options.indexLabels` *(string)* — override the index-label characters for
  this update only. Same `""`-collapses-vs-`" "`-blank-slot semantics as the
  manifest field.
- `options.pageSize` *(integer)* — override the per-page candidate count for
  this update only.
- `options.handleNavigationKeys` *(boolean)* — override host nav-key handling
  for this update only.
- `options.handleIndexLabelKeys` *(boolean)* — override host index-label key
  handling for this update only.
- `options.indexLabelDigitsRequireShift` *(boolean)* — override the
  digit-label Shift requirement for this update only. Same matching as the
  manifest field — see
  [Associated-mode selection keys](#associated-mode-selection-keys).

**Recommended convention: keep a short composition alive under the window.**
`enterAssociatedMode` works this way, carrying the held text as staged marked
text, and a palette-style list can do the same. The composition is what makes
the input method the owner of the keyboard: with one up, arrows and Escape
reach the engine in every client, and a click elsewhere in the field ends the
composition and dismisses the window with it.

Candidates declared with no marked text are still shown — the window anchors
to the caret, and `anchorAt` resolves to `0` — but without a composition the
host can only do so much:

- Some clients withhold non-text keys (arrows, Escape) from the input method
  while nothing is composing. Digit labels still select; navigation does not.
- Some clients deliver those keys and act on them as well, so a navigation
  key moves the highlight and the document caret together.
- No client reports the click that moves the caret. The window stays until
  a focus change, a key the engine declines (see `handleKey` under
  [Lifecycle](#lifecycle)), or the engine closes it.

In this state `event.candidateWindow.isVisible` is `true` while
`event.isComposing` is `false` — a combination a composition rules out. Keys
go to the engine, and one it declines still reaches the client, Escape
included.

Recommended convention: consume an Escape that should only close the window.

```js
if (event.key === "Escape" && !event.isComposing && event.candidateWindow.isVisible) {
  event.updateCandidates([]);
  return true;   // the window closes and the client never sees the key
}
```

#### `updateMessage(text, options?)`

Show a **message** in place of the candidate list: one line of text the user
reads, rather than something to pick from. A message is not a candidate — it
takes no key, cannot be clicked or committed, and never reaches
`candidateConfirmed` / `candidateSelectionChanged`.

- `text` *(string, required)* — the message. An empty string dismisses it.
- `options.anchorAt` *(integer, default `0`)* — same meaning as in
  [`updateCandidates`](#updatecandidatesitems-options).
- `options.duration` *(integer, milliseconds, default `0`)* — how long the
  message stays up; the host then retires it exactly as `updateMessage("")`
  would. `0` or a negative value keeps it up.

```js
event.updateMarkedText(code);
event.updateMessage("No match");
```

Hosts render it in whatever form fits their platform, and it may look nothing
like the candidate window.

While a message is up:

- **A message takes no key.** The host intercepts nothing on its behalf, so
  `handleKey` sees Enter, arrows and index-label keys as it would with no
  window open.
- **`event.candidateWindow.isVisible` is `false`.** A message is not a
  candidate window, so the window verbs (`commitSelectedCandidate`,
  `navigateCandidates`, …) are no-ops per their usual rule.
- **`event.message`** tells the engine which message is showing.

Messages and candidates are mutually exclusive: `updateCandidates` replaces a
message, and `updateMessage` replaces the candidate list. The host also clears
the message when the composition ends (commit, `flushStaged`, `resetContext`,
focus change), when its `duration` runs out, and when the engine declines a
key, except a Ctrl, Alt or Meta key that finds a composition (see `handleKey`
under [Lifecycle](#lifecycle)).
Anything else leaves it up: a message outlives `updateMarkedText`, so an
engine need not re-emit it as the composition changes. Whatever takes a
message down also stops its countdown, and each `updateMessage` starts a
fresh one, even for the same text.

Recommended convention: emit a message with a `duration` from the event that
raises it, and let `event.message` tell whether it is still up.

```js
// The lookup that finds nothing raises the hint, once.
event.updateMessage("No match", { duration: 1500 });

// A later key asks whether it is still up.
if (event.key === "Escape" && event.message) {
  event.updateMessage("");
  return true;
}
```

A message shown with no marked text needs only the caret position, and none
of the keyboard caveats of an unanchored candidate list apply — it takes no
keys to begin with.

The two dismissals differ: `updateCandidates([])` clears the window whichever
of the two is in it, while `updateMessage("")` retires a message and does
nothing when candidates are showing.

Emit `updateMarkedText` **before** `updateMessage` when both change: like
`updateCandidates`, the message resolves `anchorAt` against the marked text as
the host applies it.

#### `commit(candidate)`

Engine-driven commit; triggers the `candidateConfirmed` callback so the
engine can run its post-commit pipeline (associated mode, etc.).

- `candidate` *(string or `{ candidate, annotation?, payload? }`)* — what to
  commit. Same shape as items in `updateCandidates`.

#### `commitSelectedCandidate()`

Commit whichever candidate is currently highlighted in the window. Used
when the user presses Enter / Space.

With the window visible but nothing highlighted (e.g. `initialHighlight:
-1` before any navigation), this reports an empty commit —
`candidateConfirmed` fires with `candidate` `""` and `absoluteIndex` -1 —
and the engine decides what it means. With the window not visible it is a
no-op, consistent with `commitCandidateAtIndex` and `navigateCandidates`;
check `event.candidateWindow.isVisible` first when in doubt.

#### `commitCandidateAtIndex(index)`

Commit the candidate at a page-relative position.

- `index` *(integer, required)* — 0-based position within the current
  `pageSize`. Pair with [`candidateIndex`](#candidate-window-snapshot)
  to commit by index label. An index past the page's last candidate is a
  no-op.

#### `navigateCandidates(direction, options?)`

Move the candidate-window selection.

- `direction` *(string, required)* — physical-key directions are grouped
  first; the layout-independent ones below are typically used for engine logic
  rather than direct key binding.
  - `"up"` / `"down"` / `"left"` / `"right"` — single-step in that direction.
  - `"home"` / `"end"` — first / last candidate in the current scope. Scope
    varies by panel style: current page in horizontal paging mode, current row
    in horizontal expandable mode, entire list in vertical mode.
  - `"pageUp"` / `"pageDown"` — keyboard PageUp / PageDown semantics.
    Identical to `pageBackward` / `pageForward` in horizontal paging and
    vertical modes. In horizontal expandable mode they page by a full
    `horizontalMaxVisibleRows` rows, keeping the highlight's relative position
    in the viewport and clamping to the first / last row (pageUp on the first
    row collapses the window) — unlike `pageForward` / `pageBackward`, which
    step a single row.
  - `"itemForward"` / `"itemBackward"` — next / previous candidate regardless
    of layout direction.
  - `"pageForward"` / `"pageBackward"` — advance / retreat one candidate page
    regardless of layout direction. In horizontal expandable mode, "one page"
    is one row.
- `options.wrapping` *(boolean, default `false`)* — wrap around when
  navigating past the first / last candidate.

#### `resetContext()`

Clear marked text, candidates, staged text, and associated-mode state in
one call. Use for Esc-like flows that abandon the in-progress composition.

#### `flushStaged(append?)`

Commit the staged prefix (set via `updateMarkedText({ staged: … })`) and
optionally append more text.

- `append` *(string, optional)* — text appended after the staged prefix in the
  same commit. Call with no argument to flush whatever was staged.

#### `enterAssociatedMode(heldChar, candidates?)`

Enter associated mode: `heldChar` becomes staged marked text and
`candidates` appear as suggested follow-ups. Picking a candidate commits
`heldChar + chosen`; a key the engine leaves to the host commits `heldChar`
alone (where the key goes next: `handleAssociatedKey` under
[Lifecycle](#lifecycle)).

Most engines never call this directly. With `enableAssociatedMode` on, the
host enters associated mode automatically during
[`candidateConfirmed` fallback](#host-fallback), using the bundled
`AssociatedDictionary` for the committed character. Reach for this method
only to supply a custom `candidates` list or to enter associated mode from a
non-standard trigger.

- `heldChar` *(string, required, non-empty)* — the text to keep as the staged
  prefix; may be more than one character (e.g. an accumulated prefix plus the
  just-committed candidate). It replaces any previously staged text — fold
  `event.stagedText` in to carry it forward. It is also the marked text the
  follow-ups anchor to, which is why it has to be non-empty.
- `candidates` *(string[], optional)* — follow-up suggestions. Omit to fall
  back to the host's `AssociatedDictionary` dictionary keyed by `heldChar`'s
  last character (grapheme cluster). That fallback needs the manifest to opt
  in via `{ "key": "enableAssociatedMode", "type": "system" }` with the toggle
  on.

Whenever the resolved list comes out empty — an explicit `[]`, a dictionary
miss, or the opt-in absent — the host commits `heldChar` and ends the
composition. Chained engines lean on this: each round re-enters with the
accumulated text, and the round that finds no follow-ups commits the whole
thing. An empty `heldChar` takes the same exit: the composition ends with
nothing committed, and any `candidates` supplied are dropped with a notice —
the held text is what keeps the composition, and with it the keyboard, under
the follow-ups.

The window's selection keys and labels are a host policy — resolved from
the host's selection-keys setting and the engine's
`associatedModeIndexLabels` declaration — rather than taken from the
engine's own `indexLabels`. See
[Associated-mode selection keys](#associated-mode-selection-keys).

#### `beep()`

Play the desktop's alert sound — a short cue for input the engine
rejected. At most one sound per event, and requests arriving faster than
the host can play them may collapse further. The user can turn alert
sounds off and the desktop may be silent anyway, so never depend on it
being heard.

### Event context (read-only)

| Field | Description |
|---|---|
| `markedText` | Current composing text. |
| `stagedText` | Prefix already staged for commit. |
| `isComposing` | Whether marked text is non-empty. Independent of `candidateWindow.isVisible`: a window can be up with no composition (see [`updateCandidates`](#updatecandidatesitems-options)). |
| `isAssociating` | Whether the engine is in associated mode. |
| `message` | Text of the message currently shown (see [`updateMessage`](#updatemessagetext-options)), `null` when none. |
| `candidateWindow` | Snapshot of the candidate window state at method entry — see [Candidate window snapshot](#candidate-window-snapshot). |

`KeyEvent` field names and semantics track web
[`KeyboardEvent`](https://developer.mozilla.org/en-US/docs/Web/API/KeyboardEvent):

- `key` — layout-aware key value: the character produced (`"a"` / `"A"` /
  `"!"`) for printable keys, or a named string (`"Enter"` / `"Tab"` /
  `"ArrowLeft"` / `" "` for Space) for non-printable ones. Use this for
  "what character did the user type", and to recognize named keys
  (`event.key === "Escape"`) so that remapped keys and the keypad's keys
  with NumLock off count as the keys they name. Its case is the
  platform's own, and platforms split on Caps Lock: with Caps Lock on,
  `Shift`+`a` reads `"A"` on macOS and `"a"` on Windows and fcitx5 — the
  same split a browser reports on each.
  Recommended convention for an engine that emits a letter directly: take the
  letter from `key`, then pick the case from `shiftKey` and
  `getModifierState("CapsLock")` under whatever rule the engine wants, rather
  than inheriting whichever case `key` came with. That keeps one engine's
  output identical on every host.
- `code` — layout-independent physical key code keyed by US QWERTY position
  (`"KeyA"` / `"Digit1"` / `"Space"` / `"Enter"` / `"ArrowLeft"` /
  `"Numpad0"` / `"Backspace"`). On Dvorak / AZERTY the same physical
  position still reports `"KeyA"`, while `key` reflects the layout's actual
  output. Use this for "which physical key was pressed".
- `altKey` / `ctrlKey` / `shiftKey` / `metaKey` — modifier booleans. macOS
  Option maps to `altKey`; `metaKey` is Command on macOS, the Windows key on
  Windows, and Super on fcitx5.
- `repeat` — true on auto-repeated keydowns past the OS repeat delay.
- `location` — `0` standard / `3` numpad. The web spec's `1` / `2` mark
  the two sides of a modifier key, which never arrives on its own (see
  `handleKey` under [Lifecycle](#lifecycle)), so they do not occur.
  Redundant with `code` for numpad keys (those already start with
  `"Numpad"`); prefer `code` for detection. See
  [Numeric keypad keys](#numeric-keypad-keys) for the handling contract.
- `isComposing` — same as the read-only context field above.
- `getModifierState(key)` — query individual states (`"Shift"`, `"Control"`,
  `"Alt"`, `"Meta"`, `"CapsLock"`). `"NumLock"` and `"AltGraph"` are
  host-dependent, as in browsers: both read `false` on macOS (the NumLock
  position is Clear there). Windows reports the live NumLock state, while
  AltGraph reads `false` because keys arrive as typed on the US layout.
  fcitx5 reports the live state of both — NumLock from Mod2, AltGraph from
  Mod5. Mod2 does not arrive in a GNOME Wayland session, so NumLock reads
  `false` there too. Every other web-spec string (`"Fn"` / `"ScrollLock"` /
  `"Hyper"` / `"Super"` / `"Symbol"` / `"OS"` / etc.) returns `false` on
  every host; fcitx5 folds Super into `"Meta"` per the Linux convention.
- `keyIgnoringModifiers` *(host extension, not in the web spec)* — the
  layout-aware character with Option / Command / Control stripped (Shift and
  Caps Lock preserved, so its case is the one this key would type without
  Option). Useful on macOS where Option doubles as a dead-key modifier and
  rewrites `key`: Option+(Dvorak p position) gives `keyIgnoringModifiers ===
  "p"` even though `key === "π"`.

`ConfirmEvent` additionally has `candidate`, `absoluteIndex`,
`annotation?`, and `payload?` (the last two round-tripped from the original
`Candidate`).

`event.absoluteIndex` is the index into the full candidate list emitted
by the most recent `updateCandidates`. It is `-1` when no candidate is
active (a commit fired while `initialHighlight: -1` was in effect, or an
engine-driven `commit()`). This is **distinct** from the page-relative
index taken by `commitCandidateAtIndex(_)`. Example with `pageSize: 5`,
user on page 1 confirms the 2nd visible item:

```js
// inside handleKey
event.commitCandidateAtIndex(1);     // page-relative (0..pageSize-1)
// later, inside candidateConfirmed
event.absoluteIndex === 6;           // into the full list
```

#### Candidate window snapshot

`event.candidateWindow` is the window as it stood when the method was
entered. Its configuration fields — `indexLabels`, `pageSize`,
`layoutDirection`, `handleNavigationKeys`, `handleIndexLabelKeys`,
`indexLabelDigitsRequireShift` — hold the effective values for the window
that is up, per-update overrides included (see
[`candidateWindow`](#candidatewindow-optional)). With no candidate window
up, a message included, they hold the values a list opened without
overrides would use. The rest is live state:

| Field | Description |
|---|---|
| `isVisible` | Whether a candidate list is up, including while its first selection is announced (see `candidateSelectionChanged` under [Lifecycle](#lifecycle)). A [message](#updatemessagetext-options) is not one, so this reads `false` while a message shows. |
| `pageStart` / `pageEnd` | Half-open range `[pageStart, pageEnd)` into the full candidate list: the candidates the current index labels address. Both `0` when no window is visible. |

`pageStart` plus a page-relative index is the `absoluteIndex` that
selecting it reports, and `pageEnd - pageStart` is how many of the page's
slots actually hold a candidate — a short last page fills fewer than
`pageSize`, and a window that fits each page to its candidates' widths, as
the Macish horizontal paging window does, can show fewer on any page.
"Page" means the set the index labels address, which is not
always everything on screen: in the Macish horizontal expandable window
it is the current row.

```js
const { pageStart, pageEnd } = event.candidateWindow;
const onScreen = myCandidates.slice(pageStart, pageEnd);
```

Two helpers replay the host's own keystroke rules, so an engine that
opts out of `handleNavigationKeys` / `handleIndexLabelKeys` can act on
those keys without rebuilding the tables:

- `candidateIndex(event | character)` — the keystroke's page-relative
  0-based label position, or `null` when it matches no label. It answers
  where the label sits, not whether that slot holds a candidate: compare
  against `pageEnd - pageStart` to tell "not a selection key" from "a
  selection key with nothing behind it". Passing the key event applies
  the full rule: a key with `ctrlKey`, `altKey`, or `metaKey` set never
  selects, and digit labels require Shift + a physical digit key while
  `indexLabelDigitsRequireShift` is on. A bare character string matches
  by produced character; a character carries no keystroke identity, so
  digit labels never match through the string form while the requirement
  is on.

  ```js
  const idx = event.candidateWindow.candidateIndex(event);
  if (idx !== null) event.commitCandidateAtIndex(idx);
  ```

- `navigationIntent(event)` — the same `{ direction, options }` pair the
  host would use, or `null` for non-nav keys. Nav keys are recognized by
  `key`, or by `code` when `key` is empty or `"Unidentified"`. A key with
  `ctrlKey`, `altKey`, or `metaKey` set never navigates. Tab and
  Shift+Tab answer `null` on a host whose candidate window gives Tab an
  action of its own instead of moving the highlight. Pass it straight
  to `navigateCandidates`:

  ```js
  const intent = event.candidateWindow.navigationIntent(event);
  if (intent) {
    event.navigateCandidates(intent.direction, intent.options);
    return true;
  }
  ```

### Character indices

`EmphasisRange`, `MarkedTextOptions.cursor`, `MarkedTextOptions.staged`,
`CandidateUpdateOptions.anchorAt`, and `MessageOptions.anchorAt` count
**extended grapheme clusters**, not
UTF-16 code units. Use `Intl.Segmenter` to get aligned counts:

```js
const seg = new Intl.Segmenter(undefined, { granularity: "grapheme" });
const characterCount = [...seg.segment(markedText)].length;
```

### Runtime globals

The host injects `console`, `manifest`, `navigator`, `localStorage`,
`fetch`, `TextDecoder`, and `TextEncoder` into the engine's global scope.

No `require`, `process`, `setTimeout`, or network APIs are exposed.
Engines run inside JavaScriptCore on macOS and QuickJS on other platforms
(Windows and fcitx5). `fetch` is a read-only file API for engine-folder
resources, not network access.

`Intl` is available on every platform — native on macOS (JavaScriptCore),
host-provided on QuickJS. Rely on `Intl.Segmenter` (`grapheme`, `word`,
`sentence`), `Intl.DateTimeFormat`, `Intl.NumberFormat`, `Intl.PluralRules`,
and `Intl.Collator`, using their common options; a host may implement only a
subset of each, and output can vary with the platform's ICU version.
`Intl.Locale`, `Intl.getCanonicalLocales`, and `Intl.supportedValuesOf` are
not guaranteed.

Recommended convention for text the user reads: pass `navigator.languages` as
the locales argument, and reuse one `Intl.Collator` for a sort.

```js
const today = new Intl.DateTimeFormat(navigator.languages, { dateStyle: "medium" })
  .format(new Date());
const collator = new Intl.Collator(navigator.languages);
words.sort(collator.compare);
```

#### Global events

Host-emitted events (`storage`, `settingschange`, `menuchange`,
`togglechange`, `languagechange`, `fontcoveragechange`) follow DOM
conventions on `globalThis`:

```js
addEventListener(type, callback, options?);
removeEventListener(type, callback);

// Object form: `this` binds to the listener object on dispatch.
addEventListener('storage', {
  handleEvent(event) { /* ... */ }
});
```

- `callback` may be a function or an object with a `handleEvent(event)`
  method. `handleEvent` is read at dispatch time, so reassigning it
  after registration is honored on the next event.
- `options` accepts `{ once: true }`. Other keys (`capture`, `signal`,
  `passive`, ...) log a warning and are ignored.
- Unknown event types are accepted silently (per DOM spec) — the
  listener simply never fires.
- `removeEventListener` takes the same `callback` reference used to
  register. `once`-registered listeners work the same way.

Per-event payload and dispatch semantics live in each event's own
subsection below.

#### `console`

Levels map to the host's native log levels:

```
console.log   / console.info  → info
console.trace                 → info          (with stack)
console.debug                 → debug
console.warn                  → notice/warn   (with stack)
console.error                 → error         (with stack)
```

Arguments are joined with spaces. A string prints as is; an `Error`
prints as `String(error)` followed by its stack's frames; any other object
prints as JSON, with a nested `Error` as `String(error)`, or as
`String(value)` when it has no JSON form; everything else prints through
`String`. A value that cannot be printed at all prints as a placeholder
instead of making the call throw.

`trace` always appends the caller's stack. `warn` and `error` append it
unless an `Error` argument already prints its own frames.

Uncaught exceptions also appear in the log with a stack trace.

View engine logs on each platform:

- **macOS**: `make log-js` in `macos/`, or directly with the Console.app
  filter `subsystem:net.lukechang.inputmethod.MacishType category:JavaScript`,
  or
  `log stream --predicate 'subsystem == "net.lukechang.inputmethod.MacishType" AND category == "JavaScript"' --level debug --style compact`
- **Windows**: `.\make.ps1 log` in `windows\` shows every level live; `warn`
  and `error` also go to the `MacishType/Operational` event log, which
  `.\make.ps1 log-history` reads. Each line starts with `[js:<folder>]`, or
  `[js:builtin:<folder>]` for a built-in engine. Release builds drop `debug`.
- **fcitx5**: `make log-js` in `fcitx5/`, or directly the user journal,
  `macishtype` log category, each line prefixed with `[<engineId>]`

#### `manifest`

Engine-wide info injected by the host.

##### `manifest.candidateWindow`

Live candidate-window configuration. Reads return what engine code wrote
(if any), else the manifest declaration, else `undefined` (inherited
`Object.prototype` members aside). Writes override individual fields by
direct assignment.

The view holds the top-level `candidateWindow` fields only.
Per-implementation fields — declared at the top level or under
[`macish`](#macish-candidate-window-fields) — are applied by the host
when the engine loads and never appear here: reading one returns
`undefined`, `Object.keys` does not list it, and assigning one (or
`manifest.candidateWindow.macish` itself) is an unknown-field write,
logged and ignored.

**Writes apply from the next list.** Each `updateCandidates` starts
from the values current when the host applies it, and
`event.candidateWindow` reports them while no list is up, so a write
takes effect with the next list the engine sends; the list on screen
keeps its configuration until then. The canonical pattern is to write
during module setup or in a `settingschange` listener. For per-event
tweaks (mid-composition layout changes, etc.), use
`event.updateCandidates(items, { ... })` overrides instead.

```js
function applyConfig() {
  manifest.candidateWindow.indexLabels = manifest.settings.candidateKeys;
}
applyConfig();
addEventListener('settingschange', applyConfig);
```

**Failed writes never throw** — invalid values (wrong type, out of
range, non-ASCII `indexLabels`, etc.) and unknown field names are
logged and silently ignored. This is deliberate for
forward/backward compat: engines written against a newer or older host
run uninterrupted on field/value mismatches. Read back after writing
if you need to confirm:

```js
manifest.candidateWindow.indexLabels = "あいう";  // not ASCII printable
manifest.candidateWindow.indexLabels;              // ← previous value
```

**Reads return cache state**, not the *effective* configuration. If
manifest didn't declare `fontSize` and the user picked 18 via the
Settings UI, the actual candidate window uses 18 but
`manifest.candidateWindow.fontSize` reads `undefined`. For the
effective state during a key event, use `event.candidateWindow`.

**Don't confuse with `event.candidateWindow`** (on `KeyEvent`) — that's
a per-event snapshot of the window's effective configuration (see
[Candidate window snapshot](#candidate-window-snapshot)); this is the
engine's override cache.

`Object.assign(manifest.candidateWindow, { ... })` works — each field
flows through the Proxy independently. Invalid fields warn and skip;
valid ones still commit.

**Overriding user-controllable fields**: writing `layoutDirection` or
`fontSize` here silently wins over the user's Settings UI choice (the
control stays visible but the user's change has no effect). If the
engine intends to manage these itself, declare a placeholder value in
`manifest.json`'s `candidateWindow` to hide the corresponding Settings
UI control, then drive the actual value through this object. The
placeholder must be a valid value for its field (see
[`candidateWindow`](#candidatewindow-optional)); an invalid one is
dropped at load like any other invalid field, and the control stays.

##### `manifest.modules`

Frozen, read-only views (each exposing `query(key)`) for the modules enabled
via the manifest [`modules`](#modules-optional) field — see there for the
available modules, their data, and the runtime API. Injected before module
evaluation (top-level reads and destructuring work).

##### `manifest.settings`

Read-only snapshot of the user's current settings, keyed by the manifest
`key`. Values match the field's declared schema after host sanitize —
a `toggle` field's value is always a boolean, etc.

```js
const showAssoc = manifest.settings.enableAssociatedMode;
```

Populated before engine module evaluation (read at module top level
works). Refreshes at two boundaries: any host-driven manifest reload
(folder change, an imported or fetched file changing) and the start of each
new text-field session (the host re-reads its settings store on activate). UI
edits made between sessions are visible to the engine on the next
session boundary; mid-composition edits aren't pushed in real time.
`settingschange` fires whenever the values actually change.

The reference is stable across updates; destructuring is fine:

```js
const { settings } = manifest;
// keep using `settings` — content stays in sync with host pushes
```

Deeply read-only — writes throw `TypeError`.

##### Event: `settingschange`

Fired when `manifest.settings` content changes (deep-equal dirty check;
no spurious events). The callback receives `{ type: 'settingschange' }`
— read `manifest.settings` for the current values.

Attach at module scope, not on an instance — settings are engine-wide
and the listener registry only resets on engine reload (folder change,
an imported or fetched file changing), so per-instance attach both
confuses ownership and keeps every instance the host has since replaced
alive through its listener.

Most code should just read `manifest.settings` at the point of use:

```js
export default class MyEngine {
  handleKey(event) {
    if (manifest.settings.enableAssociatedMode) { ... }
  }
}
```

Attach a listener only when a settings change should trigger expensive
work — reloading a dictionary, rebuilding a trie, recompiling a regex:

```js
let dictionary = loadDictionary(manifest.settings.dictionaryPath);
addEventListener('settingschange', () => {
  dictionary = loadDictionary(manifest.settings.dictionaryPath);
});
```

##### `manifest.menu`

Live values of the manifest-declared [`menu`](#menu-optional) items,
keyed by item key (dividers carry no value). Read/write:

```js
manifest.menu.strictMode;         // current value
manifest.menu.strictMode = true;  // flip it
```

**Writes act immediately** — the very next commit reflects them — and
persist across sessions: menu values are engine-global state shared with
the IME menu's checkmarks.

Keys are the declared items only. Reads of anything else return
`undefined` (inherited `Object.prototype` members aside); writes to them
(or non-boolean writes) are logged and silently ignored, same policy as
`manifest.candidateWindow`.

##### Event: `menuchange`

Fired when the **user** flips a menu item from the IME menu. Read
`manifest.menu` for the new values. The engine's own writes to
`manifest.menu` do not fire it — engines never hear their own echo.

```js
addEventListener('menuchange', () => {
  applyMode(manifest.menu.strictMode);
});
```

##### `manifest.toggle`

Live values of the host's capability-backed toggles. Unlike `menu` /
`settings` / `candidateWindow` there is no `manifest.json` key named
`toggle` — the key set is derived from the [`capabilities`
declarations](#capabilities-optional) and the host's availability rules.
Every key is optional: a declared capability does not by itself
guarantee the key exists — availability is host-dependent. The keys:

- `outputToSimplified` — present while [its
  capability](#outputtosimplified) resolves to available.
- `fullwidthInput` — the full-width mode's on/off value, present while the
  engine declares [`fullwidthInput`](#fullwidthinput) on a host whose
  full-width trigger is a mode. A write ends nothing the engine has up: the
  mode applies to the keys declined after it.

Read/write:

```js
manifest.toggle.outputToSimplified;         // current value
manifest.toggle.outputToSimplified = true;  // flip it
```

**Writes act immediately** and persist across sessions, same as
`manifest.menu` — the value is engine-global state shared with the IME
menu's checkmark. Reads of unavailable keys return `undefined` (inherited
`Object.prototype` members aside); writes to them (or non-boolean writes)
are logged and silently ignored.

##### Event: `togglechange`

Fired when a capability toggle changes from the host side — the user
flipping the IME-menu entry or pressing the host's toggle key. The callback
receives `{ type: "togglechange", key }` where `key` names the toggle that
changed; read `manifest.toggle` for the new value. The engine's own
writes to `manifest.toggle` do not fire it — engines never hear their
own echo. A toggle key that first ends a composition (the full-width
one does) fires `compositionEnded()` before `togglechange`.

```js
addEventListener('togglechange', (event) => {
  if (event.key === 'outputToSimplified') {
    updateIndicator(manifest.toggle.outputToSimplified);
  }
});
```

#### `navigator`

Web-aligned host info and locale preferences.

| Property | Value |
|---|---|
| `navigator.language` | Most preferred language, BCP 47 (e.g. `"zh-TW"`). `""` if no preference. |
| `navigator.languages` | Frozen `ReadonlyArray<string>` of BCP 47 preferences, most preferred first. |
| `navigator.userAgent` | Static host identifier, e.g. `"MacishType/0.1.0 (macOS 26.5.0) JavaScriptCore/21624"`. See [`navigator.userAgent`](#navigatoruseragent) below for the cross-platform format. |

Tags are web-style BCP 47 (lowercase language, uppercase region,
script dropped when redundant). Each region-tagged entry is followed
by its base form so first-match lookups get a natural fallback chain
— `[zh-TW, zh, en-US, en]`.

This reflects the user's preference, which may differ from the
language MacishType itself displays. Pick from your engine's own
translation table; don't assume MacishType ships matching translations.

Use `languages` to pick from your engine's own translation table:

```js
function applyL10n() {
  for (const lang of navigator.languages) {
    if (translations.has(lang)) { current = lang; return; }
  }
  current = 'en';
}
applyL10n();
addEventListener('languagechange', applyL10n);
```

##### Event: `languagechange`

Fired when the user's system language preferences change. The callback
receives `{ type: 'languagechange' }`; read `navigator.languages` for
the new list.

Deduplicated — unrelated locale changes (calendar / currency /
numbering system) don't fire this event.

##### Event: `fontcoveragechange`

Fired when the set of font-renderable characters changes (a font
installed or removed), if the engine enabled the `fontCoverage`
[module](#modules-optional). The callback receives
`{ type: 'fontcoveragechange' }`. `manifest.modules.fontCoverage`
already reflects the new coverage, so most engines (which query it live
per render) need not listen — attach only to invalidate caches derived
from coverage. Deduplicated: a font change that leaves coverage
identical doesn't fire.

##### `navigator.userAgent`

Static host identifier, resolved once at load. Space-separated segments —
product, platform, optional host framework, JS engine:

```
MacishType/0.1.0 (macOS 26.5.0) JavaScriptCore/21624
MacishType/0.1.0 (Windows 10.0.26100; x64) quickjs-ng/0.15.1
MacishType/0.1.0 (Wayland; Linux x86_64; Ubuntu 26.04) fcitx5/5.1.19 quickjs-ng/0.15.1
```

- **Product** (`MacishType/{ver}`) — stable across ports. `{ver}` is the
  host build's version.
- **Platform** (`(…)`) — OS and environment, `; `-separated. macOS emits
  `macOS {osVer}`; Windows emits `Windows {osVer}; {arch}`, where `osVer`
  (`major.minor.build`) and `arch` (`x64`/`ARM64`/`x86`) may be absent but
  the literal `Windows` is always present; fcitx5-macishtype emits
  `{displayServer}; Linux {arch}; {distro}`, where `displayServer`
  (`Wayland`/`X11`) and `distro` may be absent but the literal `Linux` is
  always present.
- **Host framework** (`{name}/{ver}`) — present only when the host is an
  add-on to a separate framework (e.g. `fcitx5/5.1.19`); omitted on macOS
  and Windows, where the host app itself is the product.
- **JS engine** (`{name}/{ver}`) — `JavaScriptCore` on macOS,
  `quickjs-ng` on Windows and under fcitx5-macishtype.

#### `fetch(path)`

Reads a file from the engine folder. Web-aligned subset — read-only,
no network access.

```js
const dict = await fetch('./dict.json').then(r => r.json());
const text = await fetch('./templates/welcome.txt').then(r => r.text());
const blob = await fetch('./model.bin').then(r => r.arrayBuffer());
```

| Constraint | |
|---|---|
| Path | Either `./<relative>` (resolved from the engine folder root) or an absolute `engine:///<path>` URL string. Bare names, `file://` URLs, parent-escapes (`../`), query strings, fragments, and a backslash or a colon in the path all reject. |
| Body | `text()` / `json()` / `arrayBuffer()` — calling any one synchronously locks the body; a second body method call (including a second call to the same method) rejects immediately with `Error("Body has already been consumed")`. Recoverable failures (UTF-8 decode fail / read fail / failure to build the string or ArrayBuffer) un-lock so engines can fall back or retry. `text()` and `json()` drop a leading UTF-8 BOM; `arrayBuffer()` returns the bytes as stored. |
| Init arg | Declared `init?: unknown` for signature parity with the Web fetch API. Completely ignored at runtime; passing a non-undefined value emits `console.warn`. No headers / method / body / streams / abort. |
| Threading | `fetch()` resolves once a background stat confirms a regular file inside the engine folder — disk reads run inside the body methods, off the main thread. |
| Hot-reload | Fetched files are watched alongside imports — modifying one outside the engine triggers a full module reload, and so does a path whose fetch failed coming to resolve to a regular file inside the engine folder. See example below for the recommended pattern. |
| Errors | `fetch()` rejects on invalid path / missing file / non-regular file. `text()` / `json()` reject on read failure, non-UTF-8 body, string construction failure, or malformed JSON. `arrayBuffer()` rejects on read failure or ArrayBuffer construction failure. |

The TypeScript return type is named `FetchResponse` (not `Response`)
to avoid colliding with the full DOM `Response` interface in
`lib.dom.d.ts`, which has many fields this host doesn't implement.

```js
// Module top-level — kicks off at engine load. Editing dict.json
// from outside triggers a module reload, so this fetch re-runs and
// `dict` is repopulated with the new file content automatically.
let dict = {};
fetch('./dict.json')
  .then(r => r.json())
  .then(d => { dict = d; })
  .catch(err => console.error('dict load failed:', err.message));

export default class MyEngine {
  handleKey(event) {
    // `dict` is shared by every instance via closure.
    // Until the fetch resolves it stays empty; handle as best-effort.
  }
}
```

Top-level `await` is not supported — module load faults. Use `.then(...)` as
shown.

##### Module-relative paths

`./<relative>` resolves from the **engine folder root** — the same regardless
of which module calls `fetch()`. If a module nested in a subfolder wants to
fetch a sibling file, derive the absolute URL from `import.meta.url`:

```js
// In foo/B.js (import.meta.url = "engine:///foo/B.js")
const baseURL = import.meta.url.slice(0, import.meta.url.lastIndexOf('/') + 1);
const sibling = await fetch(baseURL + 'sibling.txt').then(r => r.text());
// Fetches engine:///foo/sibling.txt
```

`import.meta.url` is a synthetic `engine:///<path>` URL — it doesn't leak the
user's filesystem location, and `Response.url` follows the same scheme.

#### TextDecoder / TextEncoder

A **UTF-8-only** subset of the [WHATWG Encoding
Standard](https://encoding.spec.whatwg.org/). Use them to convert between
bytes and text — most often on a slice of a binary format read via
[`fetch(...).arrayBuffer()`](#fetchpath):

```js
const buffer = await fetch('./table.bin').then((r) => r.arrayBuffer());
const view = new Uint8Array(buffer);
const label = new TextDecoder().decode(view.subarray(4, 12));
```

For whole-file text, prefer `Response.text()` — the host decodes it off the
main thread. `TextDecoder` is for the embedded-string case where you already
hold the bytes.

**`TextDecoder`**

- `new TextDecoder(label = "utf-8", options = {})`. `label` accepts the
  standard UTF-8 labels (`"utf-8"`, `"utf8"`, `"unicode-1-1-utf-8"`,
  `"unicode11utf8"`, `"unicode20utf8"`, `"x-unicode20utf8"`; case- and
  surrounding-whitespace-insensitive). **Any other label throws
  `RangeError`** — other encodings are not implemented yet.
- `options`: `fatal` (default `false`) and `ignoreBOM` (default `false`).
- Properties: `encoding` (always `"utf-8"`), `fatal`, `ignoreBOM`.
- `decode(input?, options?)` → string. `input` is an `ArrayBuffer` or any
  view (`Uint8Array`, `DataView`, …); a view's byte offset and length are
  honored. Omitting it decodes nothing. A non-buffer input throws
  `TypeError`.
  - Invalid sequences become U+FFFD (replacement) unless `fatal: true`, which
    throws `TypeError`. A leading byte-order mark is stripped unless
    `ignoreBOM: true`.
  - `decode(chunk, { stream: true })` holds an incomplete trailing sequence
    until the next call; a final `decode()` (no `stream`) flushes it. Without
    `stream`, an incomplete trailing sequence is flushed immediately (U+FFFD,
    or `TypeError` under `fatal`).

**`TextEncoder`**

- `new TextEncoder()` (arguments ignored); `encoding` is always `"utf-8"`.
- `encode(input = "")` → `Uint8Array`. Unpaired surrogates in `input`
  serialize to U+FFFD. There is no `encodeInto()`.

#### Module import resolution

`import` statements resolve relative to the importing module's URL (standard
ES module semantics):

| In `foo/B.js`, `import` of... | Resolves to |
|---|---|
| `'./sibling.js'` | `engine:///foo/sibling.js` |
| `'../shared.js'` | `engine:///shared.js` |
| `'/util.js'` | `engine:///util.js` (engine folder root) |
| `'util'` (bare specifier) | Rejected — no import map support |

`import 'X.js'` without `./` / `../` / `/` is a bare specifier — not supported.
Separate folders with `/`; a specifier that resolves to a path holding a
backslash or a colon is rejected.

#### `localStorage`

Per-engine, file-backed persistence with the Web Storage `Storage`
interface. Data survives engine reload and app restart.

```js
localStorage.setItem('lastUsed', JSON.stringify({ ts: Date.now() }));
const last = JSON.parse(localStorage.getItem('lastUsed') ?? 'null');
```

Data lives in `<engineFolder>/_storage/`, one file per key. A file is
named `localStorage_` (the prefix leaves room for future storage kinds)
followed by the key, percent-encoded: lowercase ASCII letters, digits,
`_` and `-` stay as they are, and every other UTF-8 byte becomes `%XX`
in uppercase hex, so `cache.v1` → `localStorage_cache%2Ev1`. A file whose
name differs from that, even only in letter case, is not listed by `key()`,
not removed by `clear()`, and raises no `storage` event.

The `_storage/` folder is the engine's private data area: file changes
inside it never trigger engine reload. **Don't put engine source code
there** — edits won't hot-reload.

**API** (subset of Web Storage `Storage`):

| Member | Behavior |
|---|---|
| `localStorage.getItem(key)` | Returns the stored string, or `null` if missing. |
| `localStorage.setItem(key, value)` | Stores value. Both args coerced to string. |
| `localStorage.removeItem(key)` | Removes if present; no-op otherwise. |
| `localStorage.clear()` | Removes every key in this engine's storage. |
| `localStorage.length` | Current key count. |
| `localStorage.key(index)` | The i-th key, sorted alphabetically. `null` if out of range. |

The following are **programmer errors** and throw:

- Empty key (`""`).
- Encoded filename exceeds 200 bytes (raw key + UTF-8 expansion).
- Value exceeds 10 MB.

```js
try {
  localStorage.setItem('', 'x');  // throws: empty key
} catch (e) { console.error(e); }
```

**Filesystem errors** (permission denied, disk full, etc.) are logged and
**silently swallowed**:

- `getItem` returns `null` on read failure.
- `setItem` / `removeItem` / `clear` drop the operation.

Engine code can call localStorage freely without try/catch around
environmental failures; only argument errors need handling.

**Property access is not supported.** Use the methods:

```js
localStorage.foo = 'bar';   // does NOT persist (frozen object)
const x = localStorage.foo; // undefined
```

**Lifecycle**: data persists until `removeItem` / `clear`, or until
the storage folder is deleted out-of-band. If the user re-picks the
same engine folder later, the previous `_storage/` is reused — values
written before survive folder re-pick. Picking a different folder
naturally points to that folder's own `_storage/` (empty unless
previously written into).

##### Event: `storage`

Fired when `_storage/` files are modified **outside** this engine —
typically the user editing them in a file manager or the shell. The
engine's own `setItem` / `removeItem` / `clear` do **not** trigger
it (matches the Web Storage spec: storage events fire in *other*
contexts).

```js
addEventListener('storage', (event) => {
  if (event.key === 'config') {
    reloadConfig(event.newValue);
  }
});
```

**Event shape**:

| Field | Value |
|---|---|
| `type` | `'storage'` |
| `key` | The localStorage key whose value changed. |
| `oldValue` | Always `null` (host doesn't cache prior values). |
| `newValue` | Current value, or `null` if the file was deleted. **Lazy** — disk is only read when a listener actually accesses `event.newValue`, then frozen for further reads. |
| `storageArea` | The `localStorage` object. |

**External `clear` not modeled.** When the user deletes the whole
`_storage/` folder, the host's file watcher reports per-file deletions
and a separate event fires for each key — not a single Web-style
`key === null` clear event.

**Lazy `newValue` edge case**: all listeners on one dispatch share
the same `event` object. If a listener mutates storage (e.g.
`localStorage.setItem(key, "X")`) before `event.newValue` has been
read for the first time, the eventual first read sees the
post-mutation value rather than the value that originally triggered
the event. Read `newValue` early if precise "value-at-event-time"
matters.

## TypeScript hint

`utils/MacishType.d.ts` ships with the project. Plain JS engines can pull
type hints in via JSDoc:

```js
/** @typedef {import("../utils/MacishType").InputEngine} InputEngine */
/** @typedef {import("../utils/MacishType").KeyEvent}     KeyEvent     */
```

TypeScript engines can `import type` directly:

```ts
import type { InputEngine, KeyEvent } from "../utils/MacishType";
```

Interfaces only describe the **instance** side of a class. Static members
(like `reverseLookup`, see the `capabilities` section) live on the class
object itself, typed separately by `InputEngineConstructor`. TypeScript
engines check both sides with `implements` + `satisfies`:

```ts
import type { InputEngine, InputEngineConstructor, KeyEvent } from "../utils/MacishType";

class MyEngine implements InputEngine {
  handleKey(event: KeyEvent): boolean | void { /* … */ }

  static reverseLookup(character: string): string[] { /* … */ }
}

export default MyEngine satisfies InputEngineConstructor;
```

`satisfies` validates the exported class value against the constructor
interface (statics included) without widening its inferred type; a plain
`implements` alone never checks statics.

The JSDoc equivalent for plain JS engines (editors running TypeScript 5.0+
with `// @ts-check` or `checkJs`):

```js
/** @typedef {import("../utils/MacishType").InputEngine} InputEngine */
/** @typedef {import("../utils/MacishType").InputEngineConstructor} InputEngineConstructor */

/** @implements {InputEngine} */
class MyEngine {
  /**
   * @param {string} character
   * @returns {(string | {code: string, annotation?: string})[]}
   */
  static reverseLookup(character) { /* … */ }
}

export default /** @satisfies {InputEngineConstructor} */ (MyEngine);
```

