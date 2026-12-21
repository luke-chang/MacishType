// Tests for the Array (行列) JS engine, run with Node's built-in test runner:
//
//   node --test engines/array30/index.test.mjs
//
// (Point it at this file, not the folder — folder mode would try to run the
// engine module index.js as a test and crash on the missing host globals.)
//
// No npm dependencies. The engine expects host-injected globals (fetch,
// manifest, navigator, addEventListener, console); we stub them, back fetch
// with the real data files in this folder, then drive the engine with
// synthetic key events whose mutator calls are recorded for assertions.

import { test } from "node:test";
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";

// A frozen lookup view mirroring globals.js's module facade: query(key)
// returns the mapped value, or `miss` when absent.
function makeModule(entries, miss) {
  const inner = new Map(Object.entries(entries));
  return Object.freeze({ query: (key) => (inner.has(key) ? inner.get(key) : miss) });
}

// A frozen coverage view: query(value) is true iff `covered(scalar)` holds for
// every scalar. Mirrors globals.js's fontCoverage facade.
function makeCoverage(covered) {
  return Object.freeze({
    query(value) {
      for (const ch of value) if (!covered(ch.codePointAt(0))) return false;
      return true;
    },
  });
}

// manifest must be set BEFORE the import below: index.js destructures
// manifest.modules at module top-level and reads manifest.settings, so they
// have to exist first. The engine captures the fontCoverage *object* once, so
// scope tests vary coverage through this swappable predicate (and set
// manifest.settings.characterSetScope, which the engine reads live). Defaults —
// "displayable" + everything covered — make the character-set filter a no-op,
// so the existing tests' candidate counts are unchanged.
let coverageOf = () => true;   // codePoint -> renderable?
globalThis.manifest = {
  settings: {
    characterSetScope: "displayable",
    showShortCodePlaceholders: false,
  },
  modules: {
    fontCoverage: makeCoverage((codePoint) => coverageOf(codePoint)),
    symbolNames: makeModule({ "！": "驚嘆號" }, undefined),
    wordFrequency: makeModule({ "的": 100 }, 0),
  },
};
const languageChangeListeners = [];
globalThis.addEventListener = (type, listener) => {
  if (type === "languagechange") languageChangeListeners.push(listener);
};
// Node defines navigator as a getter, so replace the property itself.
const TRADITIONAL_CHINESE = ["zh-TW", "zh", "en-US", "en"];
Object.defineProperty(globalThis, "navigator", {
  value: { languages: TRADITIONAL_CHINESE },
});
function setLanguages(languages) {
  navigator.languages = languages;
  for (const listener of languageChangeListeners) {
    listener({ type: "languagechange" });
  }
}
// Silence the engine's load-progress logs; keep errors visible.
globalThis.console = { ...console, info: () => {}, debug: () => {} };
// fetch is backed by the real data files. Every value in the real Array30 is a
// single code point, so two synthetic rows are appended for tests to prove that
// reverse lookup skips two characters but keeps one with a variation selector.
// The code "zzzzz" is unused and matches no wildcard pattern the tests query,
// so forward-path assertions are unaffected.
async function tableText(path) {
  const text = await readFile(new URL(path, import.meta.url), "utf8");
  return path === "./Array30.txt" ? text + "\nzzzzz\t火火\nzzzzz\t葛\u{E0100}\n" : text;
}
globalThis.fetch = async (path) => ({ text: () => tableText(path) });

const { default: ArrayEngine } = await import("./index.js");

// A synthetic KeyEvent / ConfirmEvent: read-only fields plus mutators that
// record their calls. `last(name)` returns the most recent call by that name.
function makeEvent(props = {}) {
  const calls = [];
  const record = (name) => (...args) => calls.push({ name, args });
  return {
    isComposing: false,
    metaKey: false, ctrlKey: false, altKey: false, shiftKey: false,
    key: "", code: "", keyIgnoringModifiers: "",
    candidate: "", payload: undefined, isAssociating: false,
    candidateWindow: { isVisible: false },
    updateMarkedText: record("updateMarkedText"),
    updateCandidates: record("updateCandidates"),
    commit: record("commit"),
    commitSelectedCandidate: record("commitSelectedCandidate"),
    navigateCandidates: record("navigateCandidates"),
    resetContext: record("resetContext"),
    flushStaged: record("flushStaged"),
    beep: record("beep"),
    calls,
    last(name) {
      for (let i = calls.length - 1; i >= 0; i--) {
        if (calls[i].name === name) return calls[i];
      }
      return undefined;
    },
    ...props,
  };
}

// Composition is read by position (event.code), so synthetic events need the
// W3C code; wildcards (?/*) stay key-based.
const SELECTION_DIGITS = "1234567890";
const KEY_TO_CODE = { ",": "Comma", ".": "Period", "/": "Slash", ";": "Semicolon" };
function codeForKey(key) {
  if (KEY_TO_CODE[key]) return KEY_TO_CODE[key];
  return /^[a-z]$/.test(key) ? "Key" + key.toUpperCase() : "";
}

// Type composition keys; the first lands while idle, the rest while composing.
function compose(engine, keys) {
  let event;
  keys.forEach((key, index) => {
    event = makeEvent({ key, code: codeForKey(key), isComposing: index > 0 });
    engine.handleKey(event);
  });
  return event;
}

// Data loads via fetch().then() are async; wait until the main table is
// populated by probing a code that resolves to a single character.
async function settle() {
  for (let attempt = 0; attempt < 200; attempt++) {
    const engine = new ArrayEngine();
    compose(engine, ["t"]);
    const space = makeEvent({ isComposing: true, code: "Space", key: " " });
    engine.handleKey(space);
    if (space.last("commit")) return;
    await new Promise((resolve) => setTimeout(resolve, 25));
  }
  throw new Error("data tables did not load");
}
await settle();

// Reverse-lookup queries require the host's prepare hook; run it once here
// for the reverse-lookup tests below.
await ArrayEngine.prepareReverseLookup();

function freshEngine() {
  return new ArrayEngine();
}

test("composing a key shows its radical readout and a candidate list", () => {
  const engine = freshEngine();
  const event = compose(engine, ["t"]);
  assert.equal(engine.code, "t");
  assert.equal(event.last("updateMarkedText").args[0], "5^");
  assert.ok(Array.isArray(event.last("updateCandidates").args[0]));
});

test("composition follows physical position, not the layout's character", () => {
  // Mismatched layout: physical "A" (code "KeyA") yields key "q"; the radical
  // must follow the position (→ 1-), not the character.
  const engine = freshEngine();
  const event = makeEvent({ key: "q", code: "KeyA" });
  engine.handleKey(event);
  assert.equal(engine.code, "a");
  assert.equal(event.last("updateMarkedText").args[0], "1-");
});

test("Space on a single-candidate code commits it", () => {
  const engine = freshEngine();
  compose(engine, ["t"]);
  const space = makeEvent({ isComposing: true, code: "Space", key: " " });
  engine.handleKey(space);
  assert.equal(space.last("commit").args[0], "的");
});

test("Backspace removes one key, then clears the composition", () => {
  const engine = freshEngine();
  compose(engine, ["a", "b"]);
  assert.equal(engine.code, "ab");

  const back1 = makeEvent({ isComposing: true, code: "Backspace", key: "Backspace" });
  engine.handleKey(back1);
  assert.equal(engine.code, "a");

  const back2 = makeEvent({ isComposing: true, code: "Backspace", key: "Backspace" });
  engine.handleKey(back2);
  assert.equal(engine.code, "");
  assert.ok(back2.last("resetContext"));
});

test("a key remapped to Backspace removes a key like Backspace", () => {
  const engine = freshEngine();
  compose(engine, ["a", "b"]);
  const back = makeEvent({ isComposing: true, code: "CapsLock", key: "Backspace" });
  engine.handleKey(back);
  assert.equal(engine.code, "a");
});

test("Escape clears the composition", () => {
  const engine = freshEngine();
  compose(engine, ["t"]);
  const escape = makeEvent({ isComposing: true, code: "Escape", key: "Escape" });
  engine.handleKey(escape);
  assert.equal(engine.code, "");
  assert.ok(escape.last("resetContext"));
});

test("a key remapped to Escape clears the composition", () => {
  const engine = freshEngine();
  compose(engine, ["t"]);
  const escape = makeEvent({ isComposing: true, code: "CapsLock", key: "Escape" });
  engine.handleKey(escape);
  assert.equal(engine.code, "");
  assert.ok(escape.last("resetContext"));
});

test("keypad Clear clears the composition like Escape", () => {
  const engine = freshEngine();
  compose(engine, ["t"]);
  const clear = makeEvent({ isComposing: true, code: "NumLock", key: "Clear" });
  engine.handleKey(clear);
  assert.equal(engine.code, "");
  assert.ok(clear.last("resetContext"));
});

test("keypad 5 with NumLock off clears the composition like Escape", () => {
  const engine = freshEngine();
  compose(engine, ["t"]);
  const clear = makeEvent({ isComposing: true, code: "Numpad5", key: "Clear" });
  engine.handleKey(clear);
  assert.equal(engine.code, "");
  assert.ok(clear.last("resetContext"));
});

test("keypad character keys never compose (numeric-keypad rule)", () => {
  const engine = freshEngine();
  // Idle: keypad `*` must not start a wildcard; the key passes to the client.
  assert.equal(engine.handleKey(makeEvent({ code: "NumpadMultiply", key: "*" })), false);
  assert.equal(engine.code, "");
  assert.equal(engine.handleKey(makeEvent({ code: "Numpad5", key: "5" })), false);
  // Composing: keypad keys are swallowed and the composition stays intact.
  compose(engine, ["t"]);
  const before = engine.code;
  const star = makeEvent({ isComposing: true, code: "NumpadMultiply", key: "*" });
  assert.equal(engine.handleKey(star), true);
  assert.equal(engine.code, before);
  assert.equal(star.calls.length, 0);
});

test("a fresh engine starts with cleared fields", () => {
  const engine = new ArrayEngine();
  assert.equal(engine.code, "");
  assert.equal(engine.selecting, false);
  assert.equal(engine.symbolGroup, false);
  assert.equal(engine.groupMenu, false);
});

test("compositionEnded clears in-progress composition state", () => {
  const engine = freshEngine();
  compose(engine, ["a", "b"]);
  assert.equal(engine.code, "ab");
  engine.compositionEnded();
  assert.equal(engine.code, "");
  assert.equal(engine.selecting, false);
  assert.equal(engine.symbolGroup, false);
  assert.equal(engine.groupMenu, false);
});

test("a modified control key is inert while composing (bare-key gate)", () => {
  const engine = freshEngine();
  compose(engine, ["t"]);
  const shiftBack = makeEvent({
    isComposing: true, code: "Backspace", key: "Backspace", shiftKey: true,
  });
  const handled = engine.handleKey(shiftBack);
  assert.equal(handled, true); // eaten, not passed to the OS
  assert.equal(engine.code, "t"); // but no backspace happened
  assert.equal(shiftBack.last("resetContext"), undefined);
});

test("Option + printable is delegated to the host fullwidth capability", () => {
  const engine = freshEngine();
  const event = makeEvent({ key: "!", keyIgnoringModifiers: "!", altKey: true });
  assert.equal(engine.handleKey(event), false);
  assert.equal(event.last("flushStaged"), undefined);
});

test("a symbol prefix shows a vertical group menu", () => {
  const engine = freshEngine();
  const event = compose(engine, ["w"]);
  const update = event.last("updateCandidates");
  assert.equal(update.args[1].layoutDirection, "vertical");
  assert.equal(update.args[1].initialHighlight, -1);
  // Groups are listed in selection-key order (1..9, 0), so w1 leads and w0 is last.
  assert.ok(update.args[0].some((candidate) => candidate.payload === "w0"));
});

test("confirming a group opens its symbols", () => {
  const engine = freshEngine();
  compose(engine, ["w"]);
  const confirm = makeEvent({ payload: "w0", candidate: "注音符號組" });
  engine.candidateConfirmed(confirm);
  assert.equal(engine.symbolGroup, true);
  assert.equal(confirm.last("updateCandidates").args[0][0].candidate, "ㄅ");
  assert.equal(confirm.last("updateMarkedText").args[0], "ㄅ");
});

test("empty confirm flushes the held char only in associated mode", () => {
  const engine = freshEngine();
  // Associated mode, an empty confirm: fall through so the host commits
  // the held char.
  assert.equal(
    engine.candidateConfirmed(makeEvent({ candidate: "", isAssociating: true })),
    false);
  // Otherwise it's a no-op the engine reports as handled.
  assert.equal(
    engine.candidateConfirmed(makeEvent({ candidate: "", isAssociating: false })),
    true);
});

test("Backspace in a symbol group steps back to the group menu", () => {
  const engine = freshEngine();
  compose(engine, ["w"]);
  engine.candidateConfirmed(makeEvent({ payload: "w0", candidate: "注音符號組" }));

  const back = makeEvent({ isComposing: true, code: "Backspace", key: "Backspace" });
  engine.handleKey(back);
  assert.equal(engine.code, "w");
  assert.equal(engine.selecting, false);
  assert.ok(back.last("updateCandidates").args[0].some((c) => c.payload === "w0"));
});

// The main table's rows as fetched, in file order.
// A table's data rows as [code, value], in file order, parsed the plain way.
function tableRows(text) {
  return text.split("\n")
    .map((line) => line.replace(/\r$/, "").split("\t"))
    .filter(([code, value]) => code && value && !code.startsWith("#"));
}

const mainRows = tableRows(await tableText("./Array30.txt"));

// Wildcard matching spelled out without regexes: a leading "*" alone is
// containment, anything else is positional.
function plainWildcardMatch(pattern, code) {
  const radicals = pattern.slice(1);
  if (pattern.startsWith("*") && !radicals.includes("?") && !radicals.includes("*")) {
    const count = (text, radical) => [...text].filter((key) => key === radical).length;
    return [...radicals].every(
      (radical) => count(code, radical) >= count(radicals, radical));
  }
  const matchFrom = (patternAt, codeAt) => {
    if (patternAt === pattern.length) return codeAt === code.length;
    const key = pattern[patternAt];
    if (key === "*") {
      for (let next = codeAt + 1; next <= code.length; next++) {
        if (matchFrom(patternAt + 1, next)) return true;
      }
      return false;
    }
    return codeAt < code.length && (key === "?" || key === code[codeAt]) &&
      matchFrom(patternAt + 1, codeAt + 1);
  };
  return matchFrom(0, 0);
}

// The expected candidates: matching rows' chars in table order, ranked by
// frequency with ties in table order, filtered to what renders, capped at 200.
function plainWildcard(pattern) {
  const found = new Set();
  for (const [code, char] of mainRows) {
    if (plainWildcardMatch(pattern, code)) found.add(char);
  }
  const { fontCoverage, wordFrequency } = manifest.modules;
  return [...found]
    .sort((left, right) => wordFrequency.query(right) - wordFrequency.query(left))
    .filter((char) => fontCoverage.query(char))
    .slice(0, 200);
}

test("wildcard results match a plain scan of the table", () => {
  // Every other code point unrenderable: the cap must fill with kept chars.
  coverageOf = (codePoint) => codePoint % 2 === 0;
  try {
    for (const keys of [["*", "."], ["*", "t", "t"], ["*", "t"], ["t", "?"],
                        ["t", "*", "."], ["?", "?"]]) {
      const pattern = keys.join("");
      const engine = freshEngine();
      const event = compose(engine, keys);
      assert.equal(engine.code, pattern);
      const expected = plainWildcard(pattern);
      assert.ok(expected.length > 0, pattern);
      const candidates = event.last("updateCandidates").args[0];
      assert.deepEqual(candidates.map(({ candidate }) => candidate), expected, pattern);
    }
  } finally {
    coverageOf = () => true;
  }
});

// code -> values in file order, parsed the plain way.
function plainTable(text) {
  const table = new Map();
  for (const [code, value] of tableRows(text)) {
    const values = table.get(code);
    if (values) values.push(value);
    else table.set(code, [value]);
  }
  return table;
}

// What `engine` offers for `code` after Space (main table) or `'` (phrases).
function lookUp(engine, code, key) {
  compose(engine, [...code]);
  const event = makeEvent({
    isComposing: true, key, code: key === " " ? "Space" : "Quote",
  });
  engine.handleKey(event);
  if (event.last("commit")) return [event.last("commit").args[0]];
  return event.last("updateCandidates")?.args[0] ?? [];
}

// Every `stride`-th typeable code of `table`, and its last. A fifth key can
// only be the disambiguation key, so the synthetic "zzzzz" rows are left out.
function sampleCodes(table, stride) {
  const codes = [...table.keys()].filter((code) => code.length < 5 || code.endsWith("i"));
  return codes.filter((_, index) => index % stride === 0).concat(codes.at(-1));
}

test("main and phrase lookups match a plain scan of the tables", async () => {
  const main = plainTable(await tableText("./Array30.txt"));
  for (const code of sampleCodes(main, 41)) {
    assert.deepEqual(lookUp(freshEngine(), code, " "), main.get(code), code);
  }
  const phrases = plainTable(await tableText("./ArrayPhrase.txt"));
  for (const code of sampleCodes(phrases, 29)) {
    assert.deepEqual(lookUp(freshEngine(), code, "'"), phrases.get(code), code);
  }
});

// The engine bisects the main and phrase tables, which relies on this.
test("the main and phrase tables come sorted by code", async () => {
  for (const path of ["./Array30.txt", "./ArrayPhrase.txt"]) {
    const codes = tableRows(await tableText(path)).map(([code]) => code);
    const outOfOrder = codes.findIndex((code, index) => index > 0 && codes[index - 1] > code);
    assert.equal(outOfOrder, -1, `${path}: ${codes[outOfOrder - 1]} > ${codes[outOfOrder]}`);
  }
});

test("Shift+arrows page; - = [ ] do not", () => {
  const engine = freshEngine();
  compose(engine, ["t"]);
  const visible = { candidateWindow: { isVisible: true }, isComposing: true };

  const shiftRight = makeEvent({
    ...visible, code: "ArrowRight", key: "ArrowRight", shiftKey: true,
  });
  engine.handleKey(shiftRight);
  assert.equal(shiftRight.last("navigateCandidates").args[0], "pageForward");

  // The keypad's arrows with NumLock off page the same way.
  const keypadLeft = makeEvent({
    ...visible, code: "Numpad4", key: "ArrowLeft", shiftKey: true,
  });
  engine.handleKey(keypadLeft);
  assert.equal(keypadLeft.last("navigateCandidates").args[0], "pageBackward");

  for (const [code, key] of [
    ["Minus", "-"], ["Equal", "="], ["BracketLeft", "["], ["BracketRight", "]"],
  ]) {
    const event = makeEvent({ ...visible, code, key });
    engine.handleKey(event);
    assert.equal(event.last("navigateCandidates"), undefined, key);
  }
});

test("associated mode: Shift+arrows page, other keys go to the host", () => {
  const engine = freshEngine();
  const visible = { candidateWindow: { isVisible: true } };

  const page = makeEvent({
    ...visible, code: "ArrowRight", key: "ArrowRight", shiftKey: true,
  });
  assert.equal(engine.handleAssociatedKey(page), true);
  assert.equal(page.last("navigateCandidates").args[0], "pageForward");

  for (const [code, key] of [["Escape", "Escape"], ["KeyT", "t"]]) {
    const event = makeEvent({ ...visible, code, key });
    assert.equal(engine.handleAssociatedKey(event), false, key);
    assert.equal(event.calls.length, 0, key);
  }
});

// Space decides by whether the page on screen holds the whole list; the
// window snapshot reports that page as [pageStart, pageEnd).
const PAGE_SIZE = SELECTION_DIGITS.length;

function spaceIn(engine, shown) {
  const space = makeEvent({
    isComposing: true, code: "Space", key: " ",
    candidateWindow: { isVisible: shown > 0, pageStart: 0, pageEnd: shown },
  });
  engine.handleKey(space);
  return space;
}

// A main-table code whose character count satisfies `wanted`, as keys.
function codeHolding(wanted) {
  const counts = new Map();
  for (const [code] of mainRows) counts.set(code, (counts.get(code) ?? 0) + 1);
  for (const [code, count] of counts) {
    if (wanted(count)) return [...code];
  }
  throw new Error("no code holds the wanted count");
}

// Composes `keys`, presses Space to reach the list, and returns its length.
function selectingOn(engine, keys) {
  compose(engine, keys);
  spaceIn(engine, 0);
  assert.equal(engine.selecting, true);
  return engine.listLength;
}

test("Space pages a candidate list longer than one page, wrapping", () => {
  const engine = freshEngine();
  selectingOn(engine, codeHolding((count) => count > PAGE_SIZE));
  const space = spaceIn(engine, PAGE_SIZE);
  assert.deepEqual(space.last("navigateCandidates").args,
    ["pageForward", { wrapping: true }]);
  assert.equal(space.last("commitSelectedCandidate"), undefined);
});

test("Space commits from a candidate list the page holds in full", () => {
  const engine = freshEngine();
  const length = selectingOn(
    engine, codeHolding((count) => count > 1 && count <= PAGE_SIZE));
  const space = spaceIn(engine, length);
  assert.ok(space.last("commitSelectedCandidate"));
  assert.equal(space.last("navigateCandidates"), undefined);
});

test("Space pages a short list whose page shows only part of it", () => {
  const engine = freshEngine();
  const length = selectingOn(
    engine, codeHolding((count) => count > 1 && count <= PAGE_SIZE));
  const space = spaceIn(engine, length - 1);
  assert.ok(space.last("navigateCandidates"));
  assert.equal(space.last("commitSelectedCandidate"), undefined);
});

test("Space in a wildcard query pages, commits, or beeps by how many matched", () => {
  const many = freshEngine();
  compose(many, ["a", "*"]);
  assert.ok(spaceIn(many, PAGE_SIZE).last("navigateCandidates"));

  const letters = [..."abcdefghijklmnopqrstuvwxyz"];
  const pattern = letters.flatMap((first) =>
    letters.map((second) => first + second + "?"))
    .find((candidate) => {
      const found = plainWildcard(candidate).length;
      return found > 0 && found <= PAGE_SIZE;
    });
  const few = freshEngine();
  compose(few, [...pattern]);
  assert.ok(spaceIn(few, few.listLength).last("commitSelectedCandidate"));

  // "*" alone matches nothing.
  const none = freshEngine();
  compose(none, ["*"]);
  const space = spaceIn(none, 0);
  assert.ok(space.last("beep"));
  assert.ok(space.last("resetContext"));
});

test("displayable scope drops candidates no installed font can render", () => {
  const engine = freshEngine();
  coverageOf = () => false; // nothing renderable
  try {
    compose(engine, ["t"]); // "t" → 的 in the main table
    const space = makeEvent({ isComposing: true, code: "Space", key: " " });
    engine.handleKey(space);
    // 的 filtered out → empty list → composition resets, nothing committed.
    assert.equal(space.last("commit"), undefined);
    assert.ok(space.last("resetContext"));
  } finally {
    coverageOf = () => true;
  }
});

test("full scope keeps candidates even when no font renders them", () => {
  const engine = freshEngine();
  coverageOf = () => false;
  manifest.settings.characterSetScope = "full";
  try {
    compose(engine, ["t"]);
    const space = makeEvent({ isComposing: true, code: "Space", key: " " });
    engine.handleKey(space);
    assert.equal(space.last("commit").args[0], "的");
  } finally {
    coverageOf = () => true;
    manifest.settings.characterSetScope = "displayable";
  }
});

// The tables are generated from an upstream source, so these probes find a
// code that meets each precondition instead of hard-coding one.
const LETTERS = "abcdefghijklmnopqrstuvwxyz";

function shortCodeViewOf(keys) {
  const update = compose(freshEngine(), keys).last("updateCandidates");
  return update ? update.args : undefined;
}

// A code whose short-code view leaves at least one slot empty. One-key codes
// are all full in practice, so this reaches the two-key ones; symbol prefixes
// are skipped because their group menus carry objects, not plain values.
function findCodeWithEmptySlot() {
  for (const first of LETTERS) {
    for (const second of ["", ...LETTERS]) {
      const keys = second ? [first, second] : [first];
      const args = shortCodeViewOf(keys);
      if (!args) continue;
      const [candidates, options] = args;
      if (!candidates.every((value) => typeof value === "string")) continue;
      const labels = options?.indexLabels ?? "";
      if (labels.length > 0 && labels.length < 10) return { keys, labels };
    }
  }
  throw new Error("no code leaves a short-code slot empty");
}

// A two-key code with no short codes at all.
function findCodeWithoutShortCodes() {
  for (const first of LETTERS) {
    for (const second of LETTERS) {
      const args = shortCodeViewOf([first, second]);
      if (args && args[0].length === 0) return [first, second];
    }
  }
  throw new Error("every two-key code has short codes");
}

// A code that is a valid prefix but spells no character.
function findCodeWithoutCharacters() {
  for (const first of LETTERS) {
    for (const second of LETTERS) {
      const keys = [first, second, "i"];
      const args = shortCodeViewOf(keys);
      if (args && args[0].length === 0) return keys;
    }
  }
  throw new Error("every probed three-key code spells a character");
}

const EMPTY_SLOT = findCodeWithEmptySlot();
const NO_SHORT_CODES = findCodeWithoutShortCodes();
const NO_CHARACTERS = findCodeWithoutCharacters();

test("a digit that selects nothing restarts the composition", () => {
  const { keys, labels } = EMPTY_SLOT;
  const empty = [...SELECTION_DIGITS].find((digit) => !labels.includes(digit));
  const engine = freshEngine();
  compose(engine, keys);
  const dead = makeEvent({
    isComposing: true, key: empty, code: "Digit" + empty,
  });
  assert.equal(engine.handleKey(dead), true);
  assert.ok(dead.last("beep"));
  assert.ok(dead.last("resetContext"));
  assert.equal(engine.code, "");
});

test("a keypad digit that selects nothing restarts it too", () => {
  const { keys, labels } = EMPTY_SLOT;
  const empty = [...SELECTION_DIGITS].find((digit) => !labels.includes(digit));
  const engine = freshEngine();
  compose(engine, keys);
  const dead = makeEvent({
    isComposing: true, key: empty, code: "Numpad" + empty,
  });
  assert.equal(engine.handleKey(dead), true);
  assert.ok(dead.last("beep"));
  assert.equal(engine.code, "");
});

test("a digit while idle still reaches the client", () => {
  const engine = freshEngine();
  const digit = makeEvent({ key: "5", code: "Digit5" });
  assert.equal(engine.handleKey(digit), false);
  assert.equal(digit.calls.length, 0);
});

test("Space with nothing to select beeps and clears", () => {
  const engine = freshEngine();
  compose(engine, NO_CHARACTERS);
  const space = makeEvent({ isComposing: true, code: "Space", key: " " });
  engine.handleKey(space);
  assert.ok(space.last("beep"));
  assert.ok(space.last("resetContext"));
  assert.equal(engine.code, "");
});

test("a phrase lookup that finds nothing beeps", () => {
  const engine = freshEngine();
  compose(engine, NO_CHARACTERS);
  const quote = makeEvent({ isComposing: true, code: "Quote" });
  engine.handleKey(quote);
  assert.ok(quote.last("beep"));
  assert.equal(engine.code, "");
});

test("a fifth key other than the disambiguation key beeps", () => {
  const engine = freshEngine();
  compose(engine, ["a", "a", "a", "a"]);
  const before = engine.code;
  const fifth = makeEvent({ isComposing: true, key: "a", code: "KeyA" });
  engine.handleKey(fifth);
  assert.ok(fifth.last("beep"));
  assert.equal(engine.code, before);
});

test("a symbol group with nothing renderable beeps", () => {
  coverageOf = () => false;
  try {
    const engine = freshEngine();
    compose(engine, ["w"]);
    const confirm = makeEvent({
      isComposing: true, candidate: "注音符號組", payload: "w0",
    });
    engine.candidateConfirmed(confirm);
    assert.ok(confirm.last("beep"));
    assert.ok(confirm.last("resetContext"));
  } finally {
    coverageOf = () => true;
  }
});

test("short codes keep their own slots while placeholders are off", () => {
  const { keys, labels } = EMPTY_SLOT;
  const [candidates, options] = compose(freshEngine(), keys)
    .last("updateCandidates").args;
  assert.equal(options.indexLabels, labels);
  assert.ok(candidates.every((value) => typeof value === "string"));
});

test("placeholders fill the empty short-code slots when enabled", () => {
  const { keys, labels } = EMPTY_SLOT;
  manifest.settings.showShortCodePlaceholders = true;
  try {
    const [candidates, options] = compose(freshEngine(), keys)
      .last("updateCandidates").args;
    assert.equal(candidates.length, 10);
    assert.equal(options.indexLabels, SELECTION_DIGITS);
    const filled = candidates.filter((value) => typeof value === "string");
    assert.equal(filled.length, labels.length);
    const empty = candidates.filter((value) => typeof value !== "string");
    assert.ok(empty.length > 0);
    assert.ok(empty.every((value) =>
      value.candidate === "□" && value.payload === "placeholder"));
  } finally {
    manifest.settings.showShortCodePlaceholders = false;
  }
});

test("a code with no short codes stays empty even with placeholders on", () => {
  const keys = NO_SHORT_CODES;
  manifest.settings.showShortCodePlaceholders = true;
  try {
    const update = compose(freshEngine(), keys).last("updateCandidates");
    assert.equal(update.args[0].length, 0);
  } finally {
    manifest.settings.showShortCodePlaceholders = false;
  }
});

test("confirming a placeholder beeps instead of committing", () => {
  const engine = freshEngine();
  compose(engine, EMPTY_SLOT.keys);
  const confirm = makeEvent({
    isComposing: true, candidate: "□", payload: "placeholder",
  });
  assert.equal(engine.candidateConfirmed(confirm), true);
  assert.ok(confirm.last("beep"));
  assert.ok(confirm.last("resetContext"));
  assert.equal(engine.code, "");
  assert.equal(confirm.last("updateMarkedText"), undefined);
});

test("reverse lookup renders main codes as radical readouts", () => {
  // 火 is code "," in the main table, plus short code ",2".
  assert.deepEqual(ArrayEngine.reverseLookup("火"), [
    "8v",
    { code: "8v+2", annotation: "簡碼" },
  ]);
});

test("reverse lookup lists short codes last, annotated 簡碼", () => {
  // 的: main codes "lplh" and "t" in file order, then short code "l0" rendered
  // as readout + fixed selection key.
  assert.deepEqual(ArrayEngine.reverseLookup("的"), [
    "9-0^9-6-",
    "5^",
    { code: "9-+0", annotation: "簡碼" },
  ]);
});

test("the short-code annotation follows the preferred languages", (t) => {
  t.after(() => setLanguages(TRADITIONAL_CHINESE));
  const annotations = (languages) => {
    setLanguages(languages);
    return ArrayEngine.reverseLookup("火")
      .filter((code) => typeof code === "object")
      .map((code) => code.annotation);
  };
  assert.deepEqual(annotations(["en-US", "en", "zh-TW", "zh"]), ["Short code"]);
  assert.deepEqual(annotations(["ja-JP", "ja", "zh-HK", "zh"]), ["簡碼"]);
  assert.deepEqual(annotations(["zh-CN", "zh", "zh-TW", "zh"]), ["簡碼"]);
  assert.deepEqual(annotations(["zh-Hans-TW", "zh"]), ["Short code"]);
  assert.deepEqual(annotations(["zh-Hant", "zh"]), ["簡碼"]);
  // Hosts send zh-Hant-AU as zh-AU.
  assert.deepEqual(annotations(["zh-AU", "zh", "en-AU", "en"]), ["簡碼"]);
  assert.deepEqual(annotations([]), ["Short code"]);
});

test("reverse lookup of an unknown character returns no codes", () => {
  assert.deepEqual(ArrayEngine.reverseLookup("A"), []);
});

test("reverse lookup indexes non-BMP values and accepts multi-unit graphemes", () => {
  // 𰟭 (U+307ED, .length === 2) maps from ",,,,i"; a `.length === 1` check
  // would have dropped it from the index.
  assert.deepEqual(ArrayEngine.reverseLookup("𰟭"), ["8v8v8v8v8^"]);
  // One grapheme of two code points, from the fetch stub.
  assert.deepEqual(ArrayEngine.reverseLookup("葛\u{E0100}"), ["1v1v1v1v1v"]);
});

test("a multi-character table value is not reverse-indexed", () => {
  // The fetch stub appends "zzzzz → 火火"; the two-character value must be
  // skipped rather than indexed under the joined string.
  assert.deepEqual(ArrayEngine.reverseLookup("火火"), []);
});

test("reverse lookup ignores the character-set scope", () => {
  // Even with nothing renderable, lookup still reports codes — the reverse
  // index inverts the unfiltered table on purpose.
  coverageOf = () => false;
  try {
    assert.ok(ArrayEngine.reverseLookup("火").length > 0);
  } finally {
    coverageOf = () => true;
  }
});

test("prepareReverseLookup readies queries and is idempotent", async () => {
  // Already prepared at module level; further calls must not disturb the
  // built indexes.
  await ArrayEngine.prepareReverseLookup();
  await ArrayEngine.prepareReverseLookup();
  assert.deepEqual(ArrayEngine.reverseLookup("火"), [
    "8v",
    { code: "8v+2", annotation: "簡碼" },
  ]);
});

test("endReverseLookup drops the indexes until the next prepare", async () => {
  ArrayEngine.endReverseLookup();
  // Unprepared queries report no codes rather than a stale or frozen index.
  assert.deepEqual(ArrayEngine.reverseLookup("火"), []);
  // The next prepare rebuilds the indexes from the loaded tables.
  await ArrayEngine.prepareReverseLookup();
  assert.deepEqual(ArrayEngine.reverseLookup("火"), [
    "8v",
    { code: "8v+2", annotation: "簡碼" },
  ]);
});
