// Type definitions for JavaScript engines loaded by MacishType.
//
// MacishType hosts bridge to user-supplied engines through an embedded
// JavaScript runtime (JavaScriptCore on macOS, QuickJS on Windows and
// fcitx5). The engine module's default export is duck-typed: the host calls
// each method only if defined, so every member of `InputEngine` is optional.
//
// Usage:
//   // In TypeScript
//   import type { InputEngine, KeyEvent } from "../utils/MacishType";
//
//   // In plain JS with JSDoc
//   /** @typedef {import("../utils/MacishType").InputEngine} InputEngine */
//   /** @implements {InputEngine} */
//   export default class MyEngine { ... }

export type LayoutDirection = "horizontal" | "vertical";

export type NavigationDirection =
  | "up"
  | "down"
  | "left"
  | "right"
  | "home"
  | "end"
  | "pageUp"
  | "pageDown"
  | "pageForward"
  | "pageBackward"
  | "itemForward"
  | "itemBackward";

/**
 * Snapshot of the candidate window at the moment `handleKey` fires.
 * All values are read-only — mutations go through `updateCandidates`.
 * With no candidate window up, the configuration fields hold the values
 * a list opened without overrides would use.
 */
export interface CandidateWindowState {
  /**
   * Whether a candidate list is up, including while its first selection is
   * announced.
   */
  readonly isVisible: boolean;
  /** Characters used as on-screen index labels, e.g. "1234567890". */
  readonly indexLabels: string;
  /** Number of candidates displayed per page. */
  readonly pageSize: number;
  /** Whether candidates are arranged horizontally or vertically. */
  readonly layoutDirection: LayoutDirection;
  /**
   * When true, the host handles standard nav keys (arrows / Tab / Page /
   * Home / End) and Enter while the window is visible — `handleKey` /
   * `handleAssociatedKey` never see them. When false, the engine handles
   * them. One case stays with the engine either way: in associated mode
   * with nothing highlighted, Enter has no candidate to commit, so it
   * dismisses like any other unhandled key.
   */
  readonly handleNavigationKeys: boolean;
  /**
   * When true, the host handles the `indexLabels` keys that address a
   * candidate while the window is visible — `handleKey` /
   * `handleAssociatedKey` never see those. A label with no candidate
   * behind it, on a page shorter than `pageSize`, is left to the engine.
   * When false, the engine handles every label key.
   */
  readonly handleIndexLabelKeys: boolean;
  /**
   * When true (an associated-mode window under the Shift + number keys
   * policy), each digit label is selected with Shift + the physical key
   * that names it — main row `Digit1`…`Digit0` or keypad
   * `Numpad1`…`Numpad0` — independent of keyboard layout. A digit key
   * selects nothing else; other labels keep plain character matching.
   */
  readonly indexLabelDigitsRequireShift: boolean;
  /**
   * Half-open range `[pageStart, pageEnd)` of the full candidate list that
   * the current index labels address, both `0` while no window is visible.
   * `pageStart` plus a page-relative index is the `absoluteIndex` that
   * selecting it reports, and `pageEnd - pageStart` is how many of the
   * page's slots actually hold a candidate.
   */
  readonly pageStart: number;
  readonly pageEnd: number;
  /**
   * Maps a keystroke to its page-relative 0-based label position, or null
   * when it matches no label. It answers where the label sits, not
   * whether that slot holds a candidate — compare against
   * `pageEnd - pageStart` for that. Pair with `commitCandidateAtIndex`
   * to commit by index label. Passing the key event applies the host's
   * full rule — a key with `ctrlKey`, `altKey`, or `metaKey` set never
   * selects, and digit labels require Shift + a physical digit key under
   * `indexLabelDigitsRequireShift`; a bare character matches by produced
   * character, so digit labels never match through the string form while
   * the requirement is on.
   */
  candidateIndex(event: KeyEvent | string): number | null;
  /**
   * Standard nav-key lookup: returns the `direction` / `options` pair
   * to pass straight to `navigateCandidates`, or null if the event
   * isn't a nav key. Same mapping the host uses internally — for
   * engines that opt out of `handleNavigationKeys` and want to emit
   * the action themselves without reimplementing the keyCode table. Nav
   * keys are recognized by `key`, or by `code` when `key` is empty or
   * `"Unidentified"`. A key with `ctrlKey`, `altKey`, or `metaKey` set
   * never navigates. Tab and Shift+Tab answer null on a host whose
   * candidate window gives Tab an action of its own instead of moving the
   * highlight.
   *
   * @example
   *   const intent = event.candidateWindow.navigationIntent(event);
   *   if (intent) event.navigateCandidates(intent.direction, intent.options);
   */
  navigationIntent(event: KeyEvent): {
    direction: NavigationDirection;
    options?: NavigationOptions;
  } | null;
}

/** Candidate emitted by the engine. */
export interface Candidate {
  /** Display text shown in the candidate window. */
  candidate: string;
  /** Optional disambiguator shown beside the candidate (e.g. a text description of a symbol). */
  annotation?: string;
  /**
   * Opaque value that round-trips back to the engine via `candidateConfirmed`
   * and `candidateSelectionChanged`, letting engines attach IDs or metadata
   * without parsing display text.
   */
  payload?: unknown;
}

/** `updateCandidates` and `commit` accept either a plain string or a Candidate. */
export type CandidateInput = string | Candidate;

/**
 * Character-index range. Indices count characters (extended grapheme
 * clusters), NOT UTF-16 code units. Plain `str.length` / `str[i]` is
 * UTF-16-indexed and mis-aligns on surrogate pairs and ZWJ sequences;
 * use `Intl.Segmenter` with `granularity: "grapheme"` to align with
 * the host's character count. Both ends are clamped into
 * `0...text.length` as the host applies them.
 *
 * @example
 *   const seg = new Intl.Segmenter(undefined, { granularity: "grapheme" });
 *   const characterCount = [...seg.segment(markedText)].length;
 */
export interface EmphasisRange {
  /** Index where the range begins (inclusive). */
  start: number;
  /** Index where the range ends (exclusive). */
  end: number;
}

/** Options for `updateMarkedText`. */
export interface MarkedTextOptions {
  /**
   * Caret position within the text. Omitted means "default to end-of-text".
   * `0` is distinct from omission — it explicitly places the caret at the
   * start. Clamped into `0...text.length` as the host applies it.
   */
  cursor?: number;
  /**
   * Number of leading characters that should be committed when the
   * composition ends. Negative values stage the whole text.
   */
  staged?: number;
  /** Sub-range of the text to render with emphasis (e.g. thicker underline). */
  emphasis?: EmphasisRange;
}

/** Options for `updateCandidates`. */
export interface CandidateUpdateOptions {
  /**
   * Cursor position in `markedText` where the candidate window's left
   * edge anchors. Clamped into `0...markedText.length` — `0` = before the
   * first character, `length` = after the last. Grapheme clusters,
   * not UTF-16. Resolved against the marked text as the host applies
   * this update; rewrites that land later leave the anchor in place.
   * Not supported under fcitx5, where window placement is frontend-driven.
   */
  anchorAt?: number;
  /**
   * Initial selection. 0 (default) highlights the first candidate.
   * Positive values highlight that absolute index (clamped to the
   * displayed range). -1 suspends the initial highlight; the first
   * navigation reveals the highlight and resumes normal behavior.
   */
  initialHighlight?: number;
  /** Override the candidate window's layout direction for this update only. */
  layoutDirection?: LayoutDirection;
  /** Override the index-label characters for this update only. */
  indexLabels?: string;
  /** Override the per-page candidate count for this update only. */
  pageSize?: number;
  /** Override host nav-key handling for this update only. */
  handleNavigationKeys?: boolean;
  /** Override host index-label key handling for this update only. */
  handleIndexLabelKeys?: boolean;
  /**
   * Override the digit-label Shift requirement for this update only —
   * same matching the host's associated-mode windows use.
   */
  indexLabelDigitsRequireShift?: boolean;
}

/** Options for `navigateCandidates`. */
export interface NavigationOptions {
  /** Wrap around when navigating past the first/last candidate. */
  wrapping?: boolean;
}

/** Options for `updateMessage`. */
export interface MessageOptions {
  /** Cursor position in `markedText` the message anchors to. Same as `CandidateUpdateOptions`. */
  anchorAt?: number;
  /**
   * Milliseconds the message stays up before the host retires it as an empty
   * `updateMessage` would. Zero or negative keeps it up. Whatever takes the
   * message down first cancels this, and every `updateMessage` starts anew.
   */
  duration?: number;
}

/**
 * Mutator surface attached to every event object. Calls queue actions
 * that the host applies only after the engine method returns; reading
 * `event.markedText` or other context fields after a mutator call still
 * returns the snapshot from method entry, not the queued value. Mutators
 * act only during the method call that received the event, including
 * promise jobs that run before control returns to the host; calls through
 * the event after that have no effect.
 */
export interface EventMutators {
  /** Replace the composing (marked) text shown in the active text field. */
  updateMarkedText(text: string, options?: MarkedTextOptions): void;
  /**
   * Replace the candidate list shown in the candidate window. Pass an
   * empty array to hide the window, clearing a message along with it.
   * Keep a short composition alive under the window: it makes the input
   * method the owner of the keyboard and lets a click elsewhere dismiss
   * the window. Candidates declared with no marked text are still shown
   * at the caret, but some clients then withhold or duplicate non-text
   * keys, and only a focus change, a key the engine declines, or the
   * engine itself dismisses the window.
   */
  updateCandidates(items: readonly CandidateInput[], options?: CandidateUpdateOptions): void;
  /**
   * Show a message in place of the candidate list; an empty string
   * retires a message and does nothing when none is up. A message takes
   * no key, cannot be clicked or committed, and leaves
   * `candidateWindow.isVisible` false. Its appearance is the host's
   * decision, hence no layout options.
   * `updateCandidates` replaces it, as does the end of the composition, and
   * a `duration` retires it on its own; shown with no marked text it
   * otherwise stays until a focus change, a key the engine declines, or an
   * empty string from the engine.
   */
  updateMessage(text: string, options?: MessageOptions): void;
  /** Engine-driven commit. Triggers `candidateConfirmed` if defined. */
  commit(candidate: CandidateInput): void;
  /**
   * Commit whichever candidate is currently highlighted. With the window
   * visible but nothing highlighted, reports an empty commit
   * (`candidateConfirmed` fires with `candidate` `""`, `absoluteIndex` -1)
   * for the engine to interpret; with the window not visible it is a no-op
   * (pre-check via `candidateWindow.isVisible`).
   */
  commitSelectedCandidate(): void;
  /**
   * Commit the candidate at the given page-relative index (0-based, within
   * the current `pageSize`). Pair with `candidateWindow.candidateIndex(event)`
   * to commit by index label.
   */
  commitCandidateAtIndex(index: number): void;
  /** Move the candidate-window selection in the given direction. */
  navigateCandidates(direction: NavigationDirection, options?: NavigationOptions): void;
  /** Clear marked text, candidates, staged text, and associated-mode state. */
  resetContext(): void;
  /**
   * Commit the staged prefix and optionally append more text. Use with no
   * argument to flush whatever was staged via `updateMarkedText({ staged })`.
   */
  flushStaged(append?: string): void;
  /**
   * Enter associated mode: `heldChar` (non-empty; it may be more than one
   * character) becomes staged marked text, replacing any previously staged
   * text — fold `event.stagedText` in to carry it forward. `candidates`
   * appear as suggested follow-ups. Picking a candidate commits `heldChar`
   * followed by the chosen candidate; typing anything else commits
   * `heldChar` alone and the new key is processed normally.
   *
   * Omitting `candidates` falls back to the host's `AssociatedDictionary`
   * dictionary keyed by `heldChar`'s last character. That fallback needs the
   * manifest to opt in via a
   * `{ "key": "enableAssociatedMode", "type": "system" }` field with the
   * toggle on.
   *
   * Whenever the resolved list comes out empty — an explicit `[]`, a
   * dictionary miss, or the opt-in absent — the host commits `heldChar` and
   * ends the composition. Chained engines lean on this to finish a chain.
   * An empty `heldChar` takes the same exit: the composition ends with
   * nothing committed and any `candidates` supplied are dropped with a
   * notice — the held text is what keeps the composition, and with it the
   * keyboard, under the follow-ups.
   */
  enterAssociatedMode(heldChar: string, candidates?: readonly string[]): void;
  /**
   * Play the desktop's alert sound — a short cue for rejected input. At
   * most one sound per event, and requests arriving faster than the host
   * can play them may collapse further. The user can turn alert sounds
   * off, so never depend on it being heard.
   */
  beep(): void;
}

/** Context fields shared by every event payload. */
export interface EventContext {
  readonly markedText: string;
  readonly stagedText: string;
  /**
   * Whether marked text is non-empty. Independent of
   * `candidateWindow.isVisible`: a window can be up with no composition.
   */
  readonly isComposing: boolean;
  readonly isAssociating: boolean;
  /** Text of the message currently shown via `updateMessage`, null when none. */
  readonly message: string | null;
  /** Snapshot of the candidate window state at method entry. */
  readonly candidateWindow: CandidateWindowState;
}

/**
 * Payload passed to `handleKey`. Field names and semantics track web
 * `KeyboardEvent` (https://developer.mozilla.org/en-US/docs/Web/API/KeyboardEvent)
 * so existing web-keyboard handling code drops in with minimal rewrites.
 *
 * The host omits `Event` base properties (`type`, `timeStamp`, `target`,
 * `bubbles`, etc.) — KeyEvent is a method parameter, not a dispatched
 * event, so propagation / cancellation machinery doesn't apply. Cancellation
 * is expressed by `handleKey`'s return value, not `preventDefault()`.
 */
export interface KeyEvent extends EventContext, EventMutators {
  /**
   * Layout-aware key value, e.g. `"a"` / `"A"` / `"!"` for character keys
   * (reflecting Shift + Caps Lock + the active keyboard layout), or a named
   * value for non-printable keys (`"Enter"` / `"Tab"` / `"Escape"` /
   * `"ArrowLeft"` / `"Backspace"` / `" "` for Space, etc.). Falls back to
   * `"Unidentified"` for unknown keys with no character output.
   *
   * Use `key` when you want the *character the user actually typed*, and to
   * recognize named keys, so that remapped keys and the keypad's keys with
   * NumLock off count as the keys they name. Use `code` when you want the
   * *physical key position*.
   *
   * The case is the platform's own, and platforms disagree on Caps Lock
   * combined with Shift. An engine that emits a letter directly takes the
   * letter from `key` and derives the case from `shiftKey` and
   * `getModifierState("CapsLock")`.
   */
  readonly key: string;
  /**
   * Layout-independent physical key code. Always reflects the US QWERTY
   * position of the pressed key, so `"KeyA"` means "the key in QWERTY-A's
   * position" regardless of whether the active layout is Dvorak / AZERTY
   * etc. — on AZERTY the same key produces `key: "q"` but
   * `code: "KeyA"` (still the physical A spot). Returns `""` for unknown
   * physical keys.
   *
   * Numpad keys use dedicated `"Numpad*"` codes (e.g. `"Numpad0"` /
   * `"NumpadEnter"` / `"NumpadAdd"`), never `"Digit*"` plus `location`.
   * Mac's physical Clear key on the numpad reports `code: "NumLock"` per
   * the W3C UI Events spec — Clear sits where NumLock lives on PC keyboards.
   *
   * With NumLock off, keypad keys keep their `"Numpad*"` code while `key`
   * names the key they stand for.
   *
   * Recommended handling ("Numeric keypad keys" in the README): keypad
   * character keys (a `"Numpad*"` code with a one-character `key`) never
   * enter the composition — swallow while composing, pass through when
   * idle. NumpadEnter behaves like Return (match `key === "Enter"`, which
   * covers both); Clear behaves like Escape while composing (match
   * `key === "Clear"` — its code is `"NumLock"` or `"Numpad5"`).
   *
   * Format examples: `"KeyA"` / `"Digit1"` / `"Space"` / `"Enter"` /
   * `"ArrowLeft"` / `"Numpad0"` / `"F1"`.
   */
  readonly code: string;
  /** True when Alt is held (Option on macOS). */
  readonly altKey: boolean;
  /** True when Control is held. */
  readonly ctrlKey: boolean;
  /** True when Shift is held. */
  readonly shiftKey: boolean;
  /**
   * True when Meta is held: Command on macOS, the Windows key on Windows,
   * Super on fcitx5.
   */
  readonly metaKey: boolean;
  /**
   * True when this keydown was synthesized by the OS as a result of the user
   * holding the key down past the repeat delay. The first keydown of a press
   * is always `false`; subsequent repeats are `true`.
   */
  readonly repeat: boolean;
  /**
   * Where on the keyboard the key sits:
   * - `0` — standard (default; main keyboard area)
   * - `3` — numpad cluster
   *
   * The web spec's `1` / `2` (the sides of a paired modifier) do not occur:
   * a modifier pressed on its own never reaches `handleKey`.
   *
   * For numpad keys this is redundant with `code` (since `code` already
   * starts with `"Numpad"`); prefer `code` for numpad detection.
   */
  readonly location: number;
  /**
   * Query an individual modifier or lock state.
   *
   * Live states: `"Shift"` / `"Control"` / `"Alt"` / `"Meta"` (same as the
   * boolean `*Key` properties above), `"CapsLock"`, plus `"NumLock"` and
   * `"AltGraph"` — those last two host-dependent, as in browsers: both
   * `false` on macOS; on Windows NumLock is live and AltGraph `false`; both
   * live on fcitx5 (NumLock only where the frontend forwards Mod2).
   *
   * Every other web-spec string returns `false` on every host.
   * See README for the per-host details.
   */
  getModifierState(key: string): boolean;
  /**
   * Host extension (not part of the web KeyboardEvent spec). The layout-aware
   * character with Option / Command / Control stripped; Shift and Caps Lock
   * are preserved, so its case is the one this key would type without Option.
   *
   * Useful on macOS where Option doubles as a dead-key modifier and rewrites
   * `key` (Option+a → `"å"` on US, `"π"` on Dvorak via the layout's Option
   * layer). `keyIgnoringModifiers` gives the original character the active
   * layout would have produced without those modifiers, so it works across
   * Dvorak / AZERTY / etc.:
   *
   * - Option+A on US → `"a"`; Option+(Dvorak p position) → `"p"`
   * - Shift+1 → `"!"` (Shift is preserved)
   * - Tab → `"\t"`, Escape → `"\u{1B}"`, Backspace → `"\u{7F}"` (control
   *   characters for named keys — prefer `code` for those)
   */
  readonly keyIgnoringModifiers: string;
}

/** Payload passed to `candidateConfirmed` and `candidateSelectionChanged`. */
export interface ConfirmEvent extends EventContext, EventMutators {
  /**
   * Confirmed display text. `""` on an empty commit
   * (`commitSelectedCandidate` with nothing highlighted).
   */
  readonly candidate: string;
  /**
   * Absolute index of the candidate within the list emitted by the most
   * recent `updateCandidates`. -1 when no candidate is active (e.g. a
   * commit fired while `initialHighlight: -1` was in effect, or an
   * engine-driven `commit()`).
   *
   * Distinct from the page-relative index taken by `commitCandidateAtIndex(_)`.
   * Example with `pageSize: 5`, user on page 1 confirms the 2nd visible item:
   *   `commitCandidateAtIndex(1)` — page-relative (0..pageSize-1)
   *   `event.absoluteIndex === 6` — into the full list
   */
  readonly absoluteIndex: number;
  /** Annotation propagated from the original Candidate emitted via `updateCandidates`. */
  readonly annotation?: string;
  /** Payload propagated from the original Candidate emitted via `updateCandidates`. */
  readonly payload?: unknown;
}

/**
 * Contract for an engine module's default export. Every method is optional;
 * the host calls only those that exist on the instance. The host keeps one
 * instance per input context across that context's sessions (each one from
 * `activate()` to `deactivate()`), and the platform decides what an input
 * context covers; an engine reload or an engine switch can replace the
 * instance.
 */
export interface InputEngine {
  /** Per-session setup. Fires when the user focuses a text field. */
  activate?(): void;
  /** Per-session teardown. Fires when focus leaves the text field. */
  deactivate?(): void;
  /**
   * Fires when the composition ends without the engine asking for it, a key
   * it declines included. Clear any composing state held on `this` here. An
   * end the engine asks for (its own mutators, or falling back from
   * `candidateConfirmed` or `handleAssociatedKey`) is the engine's to track
   * in that call. It can fire with nothing composing, so keep it idempotent.
   */
  compositionEnded?(): void;
  /**
   * Called for every keystroke.
   *
   * Return `true` to mark the key consumed. Returning `false` / `undefined`
   * (including omitting the method) lets the host pass the key through to
   * the OS. Queued event mutators apply regardless of the return value.
   * A modifier, lock, level-shift or layout-group key pressed on its own
   * never reaches it. A declined key also ends whatever the engine has up,
   * on top of the queued mutators: a composition still up once they apply
   * ends as an in-app commit ends it (the staged prefix commits, the rest is
   * dropped, `compositionEnded` fires), and a candidate list or message is
   * taken down, even one raised for that key. The key then goes on after the
   * committed text. A key held with Ctrl, Alt or Meta that finds a
   * composition goes on as a shortcut and leaves everything up. The next
   * event's `candidateWindow.isVisible` and `message` show what is still up.
   */
  handleKey?(event: KeyEvent): boolean | void;
  /**
   * Called in associated mode for keys that the candidate window didn't
   * handle (keys outside its scope, in-scope keys when
   * `handleNavigationKeys` / `handleIndexLabelKeys` is off, index labels
   * with no candidate behind them, and Enter while nothing is
   * highlighted).
   *
   * Return `true` to mark the key consumed; queued mutators apply.
   * Returning `false` / `undefined` (including omitting the method) makes
   * the host dismiss associated mode (flush staged) after the queued
   * mutators. Escape and Clear stop there; any other key is then processed
   * fresh via `handleKey`.
   */
  handleAssociatedKey?(event: KeyEvent): boolean | void;
  /**
   * Called after a candidate is committed (engine-driven or by the user),
   * or on an empty commit (`candidate` `""`, `absoluteIndex` -1) from
   * `commitSelectedCandidate` with nothing highlighted.
   *
   * Return `true` to mark as handled. Returning `false` / `undefined`
   * (including omitting the method) makes the host fall back to its
   * default behavior; queued mutators still apply and the fallback layers
   * on top — see README.
   */
  candidateConfirmed?(event: ConfirmEvent): boolean | void;
  /**
   * Called when the highlighted candidate changes (e.g. after
   * navigation), including as a candidate update applies its
   * `initialHighlight`, where the list already counts as up.
   *
   * Return `true` to mark as handled. Returning `false` / `undefined`
   * (including omitting the method) makes the host fall back to its
   * default behavior (currently a no-op); queued mutators still apply
   * — see README.
   */
  candidateSelectionChanged?(event: ConfirmEvent): boolean | void;
}

/**
 * One reverse-lookup result: an input code that produces the queried
 * character, plus an optional short label the host renders dimmed next to
 * the code. Plain strings are accepted wherever a ReverseCode is expected.
 */
export interface ReverseCode {
  code: string;
  annotation?: string;
}

/**
 * Static-side contract for the default-export class, declared separately
 * because `InputEngine` describes instances — the host reads these members
 * off the class itself.
 */
export interface InputEngineConstructor {
  new (): InputEngine;
  /**
   * All input codes that produce `character` in this engine. Called only
   * when the manifest declares `capabilities.reverseLookup: true`.
   *
   * `character` is a single user-perceived character (grapheme cluster),
   * exactly as it appears in the text; its `.length` can exceed 1
   * (surrogate pairs, combining marks), so don't assume `length === 1`.
   * The recommended convention is to match it code point for code point.
   * Return `[]` when it has no codes.
   */
  reverseLookup?(character: string): (string | ReverseCode)[];
  /**
   * Optional. Awaited by the host before reverse lookups — resolve when the
   * lookup data is ready (await the table fetch, build the reverse index
   * here). Idempotency should come from null-checking the built index, not
   * from caching this promise. A rejected promise — or a synchronous throw
   * — marks the engine as failed for this lookup session. Must eventually
   * settle. Absent = ready right after module load.
   */
  prepareReverseLookup?(): void | Promise<void>;
  /**
   * Optional. Release lookup-only state built by `prepareReverseLookup`.
   * May arrive while a prepare promise is still pending — a late prepare
   * may rebuild the index afterward (held until the next end or module
   * unload; the host discards the abandoned query's results). Engines whose
   * reverse data is shared with the typing path must NOT declare this.
   */
  endReverseLookup?(): void;
}

/** Any value representable as JSON. */
export type JSONValue =
  | string | number | boolean | null
  | JSONValue[]
  | { [key: string]: JSONValue };

/** Snapshot of user-edited settings, keyed by manifest field `key`. */
export type Settings = { readonly [key: string]: JSONValue };

export interface SettingsChangeEvent {
  readonly type: "settingschange";
}

/**
 * Fired on `globalThis` when the user flips a menu item from the host's
 * IME menu. Read `manifest.menu` for the new values. The engine's own
 * writes do NOT fire it — engines never hear their own echo.
 */
export interface MenuChangeEvent {
  readonly type: "menuchange";
}

/**
 * Fired on `globalThis` when a capability toggle changes from the host
 * side (the user flipping its IME-menu entry or pressing the host's toggle
 * key). Read `manifest.toggle` for the new value. The engine's own writes do
 * NOT fire it — engines never hear their own echo. A toggle key that first
 * ends a composition fires `compositionEnded()` before it.
 */
export interface ToggleChangeEvent {
  readonly type: "togglechange";
  /** The toggle that changed, e.g. `"outputToSimplified"`. */
  readonly key: string;
}

/**
 * Live values of the manifest-declared `menu` items, keyed by item
 * `key` (dividers carry no value). Engine-global: persisted host-side
 * and shared with the IME menu's checkmarks.
 *
 * Unlike `manifest.candidateWindow`, writes act immediately — the very
 * next commit reflects them. Undeclared keys read `undefined` (inherited
 * `Object.prototype` members aside); writes to them are logged and ignored.
 */
export interface Menu {
  [key: string]: boolean | undefined;
}

/**
 * Live values of the host's capability-backed toggles. The key set is
 * derived from the manifest `capabilities` declarations and the host's
 * availability rules, not from a manifest.json key. Every property is
 * optional — a declared capability does not by itself guarantee the
 * toggle exists on a given host.
 *
 * Writes act immediately and persist host-side, shared with the IME
 * menu's checkmark. Unavailable keys read `undefined` (inherited
 * `Object.prototype` members aside); writes to them are logged and ignored.
 */
export interface Toggle {
  /** Traditional→Simplified commit transform. */
  outputToSimplified?: boolean;
  /** Full-width mode for keys the engine declines. */
  fullwidthInput?: boolean;
}

/**
 * Live candidate-window configuration. Reads return engine writes (if
 * any), else manifest declarations, else `undefined` (inherited
 * `Object.prototype` members aside). Writes apply from the next list the
 * engine sends; the list on screen keeps its configuration until then.
 *
 * Invalid writes — wrong type, out of range, unknown field — are logged
 * and silently ignored; engine execution continues.
 *
 * Holds the top-level `candidateWindow` fields only. Per-implementation
 * fields are applied by the host at load and are not exposed here:
 * reading one yields `undefined`, writing one is logged and ignored.
 *
 * Not the same as `event.candidateWindow` (per-event snapshot of the
 * effective state).
 */
export interface CandidateWindow {
  layoutDirection?: LayoutDirection;
  fontSize?: number;
  indexLabels?: string;
  pageSize?: number;
  /**
   * Host policy: when true (default), standard nav keys (arrows / Tab /
   * Page / Home / End) and Enter are intercepted by the host while the
   * candidate window is visible. Set to false to route them to the
   * engine (`handleKey` in normal mode, `handleAssociatedKey` in
   * associated mode).
   */
  handleNavigationKeys?: boolean;
  /**
   * Host policy: when true (default), the `indexLabels` keys that address
   * a candidate are intercepted by the host while the candidate window is
   * visible; a label with nothing behind it goes to the engine either
   * way. Set to false to route every label key to the engine
   * (`handleKey` in normal mode, `handleAssociatedKey` in associated
   * mode).
   */
  handleIndexLabelKeys?: boolean;
  /**
   * When true, each digit label is selected with Shift + the physical
   * key that names it — main row or keypad — and a digit key selects
   * nothing else; other labels keep plain character matching. How the
   * requirement is presented to the user is host-specific. The same
   * field the host's associated-mode policy sets on its own windows.
   */
  indexLabelDigitsRequireShift?: boolean;
  /**
   * The engine's preference for the associated-mode window's selection
   * keys, honored unless the user forces number keys or Shift + number
   * keys in the host's settings.
   * `numbers` (the default) / `shiftNumbers` request digit selection;
   * `inherit` keeps the engine's own `indexLabels` / `pageSize`.
   *
   * A declaration, not a window field: the host expands it into
   * `indexLabels`, `pageSize`, and `indexLabelDigitsRequireShift` when
   * an associated-mode window opens. It lives only here — the per-event
   * snapshot carries the expanded fields instead.
   */
  associatedModeIndexLabels?: "numbers" | "shiftNumbers" | "inherit";
}

/** A frozen, read-only host-provided table. `query(key)` returns the value
 *  mapped to `key`, matched code point for code point. */
export interface LookupModule<V> {
  query(key: string): V;
}

/**
 * Host-provided data tables enabled via manifest.json `modules`. A module
 * enabled there is always present here — a table with no data for the engine's
 * resolved language is an empty view (every query returns the miss value),
 * never a missing property, so reads need no guarding. Reading a module you
 * didn't enable is `undefined` at runtime.
 */
export interface Modules {
  /** Whether a value is renderable by an installed font, e.g. "的" → true. Absent → false.
   *  Live: query reflects current coverage and updates when fonts change (see
   *  `fontcoveragechange`). */
  readonly fontCoverage: LookupModule<boolean>;
  /** Symbol → human-readable name, e.g. "！" → "驚嘆號". Absent → undefined. */
  readonly symbolNames: LookupModule<string | undefined>;
  /** Character → frequency count, e.g. "的" → 615175; higher is more common. Absent → 0. */
  readonly wordFrequency: LookupModule<number>;
  /** Character → the words that can follow it, in the host's associated-words
   *  order, e.g. "人" → ["員", "類", …]. Absent → an empty array. Each call
   *  returns a new array. */
  readonly associatedWords: LookupModule<string[]>;
}

/**
 * Engine-wide info injected by the host.
 */
export interface Manifest {
  /**
   * Engine display name from manifest.json `name`, resolved for the active
   * locale. `undefined` only when the manifest omits `name`; a present-but-
   * empty value resolves to `""`.
   */
  readonly name?: string;

  /**
   * Candidate-window override cache. See `CandidateWindow` for details.
   */
  readonly candidateWindow: CandidateWindow;

  /**
   * Host-provided data tables enabled via manifest.json `modules`.
   * See `Modules`.
   */
  readonly modules: Modules;

  /**
   * User settings keyed by manifest field `key`. Deeply read-only —
   * writes throw `TypeError`. The reference is stable across updates;
   * `const { settings } = manifest` is safe and reads always see the
   * latest values.
   */
  readonly settings: Settings;

  /**
   * Live menu-item values, read/write. See `Menu` for details.
   */
  readonly menu: Menu;

  /**
   * Live capability-toggle values, read/write. See `Toggle` for details.
   */
  readonly toggle: Toggle;
}

/**
 * `console` is provided by the host runtime (bridging to the
 * platform's logging facility). Levels:
 * `log`/`info`/`trace` → info, `debug` → debug, `warn` → notice,
 * `error` → error. `trace` appends a caller stack trace, and so do
 * `warn`/`error` unless an `Error` argument already prints its own frames.
 * Arguments are joined with spaces; see `engines/README.md` for how each
 * kind of value prints.
 */
declare global {
  interface Console {
    log(...args: unknown[]): void;
    info(...args: unknown[]): void;
    debug(...args: unknown[]): void;
    warn(...args: unknown[]): void;
    error(...args: unknown[]): void;
    trace(...args: unknown[]): void;
  }
  var console: Console;
  var manifest: Manifest;

  /** Web Storage `Storage` minus property access. */
  interface Storage {
    readonly length: number;
    key(index: number): string | null;
    getItem(key: string): string | null;
    setItem(key: string, value: string): void;
    removeItem(key: string): void;
    clear(): void;
  }

  /**
   * Per-engine file-backed persistence. Throws on empty key, encoded
   * key > 200 bytes, or value > 10 MB. Filesystem errors log + return
   * safe defaults (null / no-op).
   */
  var localStorage: Storage;

  /**
   * Fired when `_storage/` files are modified outside this engine
   * (e.g. the user editing them in a file manager or the shell). The
   * engine's own setItem/removeItem/clear do NOT fire here.
   *
   * Field types follow the Web Storage spec (matches `lib.dom.d.ts`
   * declaration-merging): `key` and `storageArea` are nullable per
   * spec, though every host dispatches them non-null — engines can
   * null-check defensively or assume non-null.
   * `oldValue` is always `null` (host doesn't cache prior values).
   * `newValue` is lazy — disk is only read when a listener actually
   * accesses it, then frozen for subsequent accesses.
   */
  interface StorageEvent {
    readonly type: "storage";
    readonly key: string | null;
    readonly oldValue: string | null;
    readonly newValue: string | null;
    readonly storageArea: Storage | null;
  }

  /**
   * Web-spec listener form. For the object form, `handleEvent` is read
   * at dispatch time (reassign after registration is honored) and `this`
   * binds to the listener object.
   */
  type EventListenerOrObject<E> =
    | ((event: E) => void)
    | { handleEvent: (event: E) => void };

  function addEventListener(
    type: "storage",
    callback: EventListenerOrObject<StorageEvent>,
    options?: { once?: boolean }
  ): void;
  function addEventListener(
    type: "settingschange",
    callback: EventListenerOrObject<SettingsChangeEvent>,
    options?: { once?: boolean }
  ): void;
  function addEventListener(
    type: "menuchange",
    callback: EventListenerOrObject<MenuChangeEvent>,
    options?: { once?: boolean }
  ): void;
  function addEventListener(
    type: "togglechange",
    callback: EventListenerOrObject<ToggleChangeEvent>,
    options?: { once?: boolean }
  ): void;
  function addEventListener(
    type: "languagechange",
    callback: EventListenerOrObject<LanguageChangeEvent>,
    options?: { once?: boolean }
  ): void;
  function addEventListener(
    type: "fontcoveragechange",
    callback: EventListenerOrObject<FontCoverageChangeEvent>,
    options?: { once?: boolean }
  ): void;
  function removeEventListener(
    type: "storage",
    callback: EventListenerOrObject<StorageEvent>
  ): void;
  function removeEventListener(
    type: "settingschange",
    callback: EventListenerOrObject<SettingsChangeEvent>
  ): void;
  function removeEventListener(
    type: "menuchange",
    callback: EventListenerOrObject<MenuChangeEvent>
  ): void;
  function removeEventListener(
    type: "togglechange",
    callback: EventListenerOrObject<ToggleChangeEvent>
  ): void;
  function removeEventListener(
    type: "languagechange",
    callback: EventListenerOrObject<LanguageChangeEvent>
  ): void;
  function removeEventListener(
    type: "fontcoveragechange",
    callback: EventListenerOrObject<FontCoverageChangeEvent>
  ): void;

  /**
   * Host info and locale preferences, modeled after Web `navigator`.
   */
  interface Navigator {
    /** Most preferred BCP 47 language (e.g. `"zh-TW"`), `""` if none. */
    readonly language: string;
    /** Frozen list of BCP 47 preferences, most preferred first. */
    readonly languages: ReadonlyArray<string>;
    /** Static host identifier. See `engines/README.md` for the full format. */
    readonly userAgent: string;
  }

  /**
   * Fired on `globalThis` when system language preferences change.
   * Read `navigator.languages` for the new list.
   */
  interface LanguageChangeEvent {
    readonly type: "languagechange";
  }

  /**
   * Fired on `globalThis` when the set of font-renderable characters changes
   * (a font installed/removed). `manifest.modules.fontCoverage` already
   * reflects the new coverage; only engines that cache coverage-derived results
   * need to react.
   */
  interface FontCoverageChangeEvent {
    readonly type: "fontcoveragechange";
  }

  var navigator: Navigator;

  /**
   * Response returned by `fetch()`. Named to avoid declaration-merging
   * with `lib.dom.d.ts`'s `Response` interface — only these fields are
   * actually implemented; headers/blob/formData/clone/etc. don't exist.
   *
   * Body methods lock on entry: calling any of `text()` / `json()` /
   * `arrayBuffer()` synchronously marks the body as consumed, so a
   * second body method call rejects immediately with `Error("Body has
   * already been consumed")`. Recoverable failures (UTF-8 decode fail,
   * disk read fail, failure to build the string or ArrayBuffer) un-mark
   * so the engine can fall back or retry.
   */
  interface FetchResponse {
    /** Always `true` — non-2xx is not modeled (a file that cannot be reached rejects `fetch()` or the body method instead). */
    readonly ok: boolean;
    /** Always `200`. Present for web parity, not meaningful here. */
    readonly status: number;
    /** Synthetic `engine:///<path>` URL (e.g. `"engine:///dict.json"`). */
    readonly url: string;
    /** UTF-8 decode of file contents, a leading BOM dropped. Rejects with `Error("Body is not valid UTF-8")` if decode fails, and with an `Error` if the file cannot be read or the string cannot be built. */
    text(): Promise<string>;
    /** Equivalent to `text().then(JSON.parse)`. Rejects with `SyntaxError` on malformed JSON. */
    json(): Promise<unknown>;
    /** Raw file bytes, a leading BOM included. Rejects with an `Error` if the file cannot be read or the `ArrayBuffer` cannot be built. */
    arrayBuffer(): Promise<ArrayBuffer>;
  }

  /**
   * Read a file from the engine folder. Two path forms:
   * - `"./<relative>"` resolves from the engine folder root
   * - `"engine:///<path>"` is an absolute synthetic URL (built from
   *   `import.meta.url` for module-relative paths)
   *
   * Parent-escapes (`../`), bare names, `file://` URLs, query strings,
   * fragments, and a backslash or a colon in the path all reject.
   *
   * `fetch()` itself stat's the file off the main thread and resolves
   * with a `FetchResponse`. The actual read happens lazily inside
   * `text()` / `json()` / `arrayBuffer()`.
   *
   * Rejects (with `Error`) on: invalid path, file not found, non-regular
   * file. Per web fetch convention, the Promise rejects rather than
   * resolving with `ok: false` for these errors.
   *
   * Fetched files are tracked alongside imports — modifying one outside
   * the engine, or a path whose fetch failed coming to resolve to a
   * regular file inside the engine folder, triggers a module reload. Kick
   * off fetches at module top level so they begin on engine load and
   * store the result into a module-scoped variable via `.then(...)`;
   * class methods read via closure. Fetching inside `activate()` re-reads
   * on every focus, and inside the class constructor once per input
   * context.
   *
   * @param init Web-fetch init bag — accepted for signature parity with
   *   the Web fetch API but **completely ignored**. Headers, method,
   *   body, cache, redirect, signal, etc. are not implemented. Passing
   *   any non-undefined value emits a runtime `console.warn`.
   */
  function fetch(input: string, init?: unknown): Promise<FetchResponse>;

  /**
   * A UTF-8-only subset of the WHATWG Encoding Standard's `TextDecoder`.
   * Converts bytes to text — typically a slice of a binary format read via
   * `fetch(...).arrayBuffer()`. For whole-file text prefer `Response.text()`
   * (decoded off the main thread by the host).
   */
  interface TextDecoder {
    readonly encoding: "utf-8";
    readonly fatal: boolean;
    readonly ignoreBOM: boolean;
    /**
     * Decode a buffer source to a string. A view's byte offset and length
     * are honored; omitting `input` decodes nothing. Invalid sequences
     * become U+FFFD unless `fatal` is set (then throws `TypeError`); a
     * leading BOM is stripped unless `ignoreBOM` is set. `stream: true`
     * holds an incomplete trailing sequence for the next call. Non-buffer
     * input throws `TypeError`.
     */
    decode(input?: ArrayBuffer | ArrayBufferView, options?: { stream?: boolean }): string;
  }

  /**
   * `label` accepts only the standard UTF-8 labels (`"utf-8"`, `"utf8"`,
   * `"unicode-1-1-utf-8"`, …); any other label throws `RangeError`, since
   * no other encoding is implemented yet.
   */
  var TextDecoder: {
    prototype: TextDecoder;
    new (label?: string, options?: { fatal?: boolean; ignoreBOM?: boolean }): TextDecoder;
  };

  /** A UTF-8-only subset of the WHATWG Encoding Standard's `TextEncoder`. */
  interface TextEncoder {
    readonly encoding: "utf-8";
    /** Encode a string to UTF-8. Unpaired surrogates become U+FFFD. */
    encode(input?: string): Uint8Array;
  }

  var TextEncoder: {
    prototype: TextEncoder;
    new (): TextEncoder;
  };
}
