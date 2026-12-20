// Array30 (行列) engine on the JavaScript engine path.
//
// Composing: markedText is the radical readout; the window previews short codes
// for 1-2 keys or main-table candidates for 3+ keys. Space resolves the code
// into candidate-selection; `'` resolves it against the phrase table instead.
// Also: `?`/`*` wildcard query, `w`/`hg` symbol groups, Option+key full-width,
// and a static reverse lookup (char → codes) for the host's lookup window.

const SELECTION_KEYS = "1234567890";
// Array codes are at most 5 keys; the 5th is always the "i" disambiguation key.
const MAX_CODE_LENGTH = 5;
const DISAMBIGUATION_KEY = "i";
// Cap on wildcard results so a broad pattern (e.g. "a*") stays cheap.
const WILDCARD_LIMIT = 200;
// Stand-in for a short-code slot nothing fills, shown only when the user asks
// for it. The payload tells it apart from the same glyph in the main table.
const PLACEHOLDER = "□";
const PLACEHOLDER_PAYLOAD = "placeholder";

// Composition key -> radical-code label for the marked text.
const KEYNAME = new Map(Object.entries({
  a: "1-", b: "5v", c: "3v", d: "3-", e: "3^", f: "4-", g: "5-", h: "6-",
  i: "8^", j: "7-", k: "8-", l: "9-", m: "7v", n: "6v", o: "9^", p: "0^",
  q: "1^", r: "4^", s: "2-", t: "5^", u: "7^", v: "4v", w: "2^", x: "2v",
  y: "6^", z: "1v", ".": "9v", "/": "0v", ";": "0-", ",": "8v",
  "?": "？", "*": "＊",
}));
// `event.code` (US-QWERTY physical position) → Array key, so composition is
// keyboard-layout-independent. Letters derive from the name ("KeyA" -> "a").
function arrayKeyForCode(code) {
  switch (code) {
    case "Comma": return ",";
    case "Period": return ".";
    case "Slash": return "/";
    case "Semicolon": return ";";
    default:
      // "KeyA".."KeyZ" → "a".."z"
      return code.length === 4 && code.startsWith("Key")
        && code[3] >= "A" && code[3] <= "Z"
        ? code[3].toLowerCase()
        : null;
  }
}

// Resolves like the manifest's locale maps. Tags drop the script their region
// implies, so the regions CLDR makes Traditional count as Hant.
function prefersTraditionalChinese() {
  for (const tag of navigator.languages) {
    if (/^en\b/i.test(tag)) return false;
    if (/^zh-(hant|au|bn|gb|gf|hk|id|mo|pa|pf|ph|sr|th|tw|vn)\b/i.test(tag)) {
      return true;
    }
  }
  return false;
}

let traditionalChinese = prefersTraditionalChinese();
addEventListener("languagechange", () => {
  traditionalChinese = prefersTraditionalChinese();
});

// Symbol-group names, shown in the group menu at a symbol prefix.
const GROUP_NAMES = {
  w0: "注音符號組", w1: "標點符號組", w2: "括號符號組", w3: "一般符號組",
  w4: "數學符號組", w5: "方向符號組", w6: "單位符號組", w7: "圖表符號組",
  w8: "順序符號組", w9: "希臘字母組",
  hg0: "康熙部首組", hg1: "標誌符號組", hg2: "技術符號組",
  hg8: "表意描述符組", hg9: "筆畫組",
};

// Symbol groups: group code -> [symbol, ...].
let symbolTable = new Map();
// Short codes: code -> [{ label, value }, ...]; label is the fixed selection key.
let shortTable = new Map();

const { fontCoverage, symbolNames, wordFrequency } = manifest.modules;

// Iterate the data rows of a tab-separated table, skipping comment and blank
// lines and rows without a non-empty code and value; fn receives the row's
// start and the offsets of its tab and of its value's end. A manual cursor
// walk instead of split(): on an interpreter the per-line allocations (the
// line array, per-line field arrays) dominate table-load time.
function forEachRowRange(text, fn) {
  const length = text.length;
  let i = 0;
  while (i < length) {
    let lineEnd = text.indexOf("\n", i);
    if (lineEnd === -1) lineEnd = length;
    let end = lineEnd;
    if (end > i && text.charCodeAt(end - 1) === 0x0d /* '\r' */) end--;
    if (end > i && text.charCodeAt(i) !== 0x23 /* '#' */) {
      const tab = text.indexOf("\t", i);
      if (tab > i && tab < end) {
        // The value is the second field only, matching split("\t")[1].
        let valueEnd = text.indexOf("\t", tab + 1);
        if (valueEnd === -1 || valueEnd > end) valueEnd = end;
        if (valueEnd > tab + 1) fn(i, tab, valueEnd);
      }
    }
    i = lineEnd + 1;
  }
}

// forEachRowRange with the code and value as strings.
function forEachRow(text, fn) {
  forEachRowRange(text, (start, tab, valueEnd) => {
    fn(text.slice(start, tab), text.slice(tab + 1, valueEnd));
  });
}

// Compares the code of the row starting at `start` with `code`. The tab
// ending a code sorts before every key, so a prefix sorts first.
function compareRowCode(text, start, code) {
  for (let i = 0; i < code.length; i++) {
    const difference = text.charCodeAt(start + i) - code.charCodeAt(i);
    if (difference !== 0) return difference;
  }
  return text.charCodeAt(start + code.length) === 0x09 /* '\t' */ ? 0 : 1;
}

// A code -> values table kept as its own text, with each data row's start in
// `rows`: lookups bisect the text, so the table costs about its size rather
// than one JS object per row. The rows must be in code order, as
// scripts/ExtractCodeTable.py emits them; values keep file order per code.
class CodeTable {
  constructor(text) {
    this.text = text;
    // A row takes at least four characters: a code, a tab, a value, "\n".
    const rows = new Int32Array((text.length >> 2) + 1);
    let count = 0;
    forEachRowRange(text, (start) => {
      rows[count++] = start;
    });
    this.rows = rows.slice(0, count);
    // Laid out on the first forEachCodeMatch: one line per distinct code,
    // padded to codeLineWidth, and each line's first row, the row count
    // closing the list.
    this.codeLines = null;
    this.codeLineWidth = 0;
    this.codeFirstRows = null;
  }

  get size() {
    return this.rows.length;
  }

  // The values for `code`, in file order.
  lookup(code) {
    const { text, rows } = this;
    let low = 0;
    let high = rows.length;
    while (low < high) {
      const middle = (low + high) >>> 1;
      if (compareRowCode(text, rows[middle], code) < 0) low = middle + 1;
      else high = middle;
    }
    const values = [];
    for (let row = low; row < rows.length; row++) {
      if (compareRowCode(text, rows[row], code) !== 0) break;
      values.push(this.valueAt(rows[row] + code.length + 1));
    }
    return values;
  }

  // fn(code, value) for every row, in code order.
  forEach(fn) {
    for (const start of this.rows) {
      const tab = this.text.indexOf("\t", start);
      fn(this.text.slice(start, tab), this.valueAt(tab + 1));
    }
  }

  // fn(code, value) for every row whose whole code `codePattern` (a regex
  // source; a code key is `\S`) matches: one regex pass over the distinct
  // codes, padded to a fixed width so a match's offset gives its line.
  forEachCodeMatch(codePattern, fn) {
    if (this.codeLines === null) this.layOutCodeLines();
    const { rows, codeLines, codeFirstRows, codeLineWidth } = this;
    for (const match of codeLines.matchAll(new RegExp(`^(${codePattern}) *$`, "gm"))) {
      const code = match[1];
      const line = match.index / codeLineWidth;
      for (let row = codeFirstRows[line]; row < codeFirstRows[line + 1]; row++) {
        fn(code, this.valueAt(rows[row] + code.length + 1));
      }
    }
  }

  layOutCodeLines() {
    const { text, rows } = this;
    const codes = [];
    const firstRows = new Int32Array(rows.length + 1);
    let longest = 0;
    for (let row = 0; row < rows.length; row++) {
      const previous = codes.at(-1);
      if (previous !== undefined && compareRowCode(text, rows[row], previous) === 0) continue;
      const code = text.slice(rows[row], text.indexOf("\t", rows[row]));
      if (code.length > longest) longest = code.length;
      firstRows[codes.length] = row;
      codes.push(code);
    }
    firstRows[codes.length] = rows.length;
    this.codeLines = codes.map((code) => code.padEnd(longest) + "\n").join("");
    this.codeLineWidth = longest + 1;
    this.codeFirstRows = firstRows.slice(0, codes.length + 1);
  }

  // The value starting at `start`: up to the next tab or the line's end.
  valueAt(start) {
    const { text } = this;
    let end = start;
    while (end < text.length) {
      const char = text.charCodeAt(end);
      if (char === 0x09 /* '\t' */ || char === 0x0a /* '\n' */) break;
      end++;
    }
    if (text.charCodeAt(end - 1) === 0x0d /* '\r' */) end--;
    return text.slice(start, end);
  }
}

// Main table: code -> chars.
let mainTable = new CodeTable("");
// Phrases: code -> phrases, looked up by the "'" key.
let phraseTable = new CodeTable("");

// Fetch an engine-folder file and hand its text to `onText`. Returns the
// chain so `tablesReady` can await it; a load failure is logged and rethrown.
function loadFile(filename, onText) {
  return fetch(filename)
    .then((response) => response.text())
    .then(onText)
    .catch((error) => {
      console.error(filename, "load failed:", error.message);
      throw error;
    });
}

const tablesReady = Promise.all([
  loadFile("./Array30.txt", (text) => {
    mainTable = new CodeTable(text);
    console.info("Array30.txt loaded:", mainTable.size, "rows");
  }),
  loadFile("./ArraySymbol.txt", (text) => {
    const next = new Map();
    forEachRow(text, (code, value) => {
      const list = next.get(code);
      if (list) list.push(value);
      else next.set(code, [value]);
    });
    symbolTable = next;
    console.info("ArraySymbol.txt loaded:", symbolTable.size, "groups");
  }),
  loadFile("./ArrayShortCode.txt", (text) => {
    const next = new Map();
    forEachRow(text, (codeWithSlot, value) => {
      if (codeWithSlot.length < 2) return;
      const label = codeWithSlot[codeWithSlot.length - 1];
      const code = codeWithSlot.slice(0, -1);
      const list = next.get(code);
      if (list) list.push({ label, value });
      else next.set(code, [{ label, value }]);
    });
    shortTable = next;
    console.info("ArrayShortCode.txt loaded:", shortTable.size, "codes");
  }),
  loadFile("./ArrayPhrase.txt", (text) => {
    phraseTable = new CodeTable(text);
    console.info("ArrayPhrase.txt loaded:", phraseTable.size, "rows");
  }),
]);
// Mark load failures as handled so the host's unhandled-rejection logging
// stays quiet during plain typing; prepareReverseLookup's own await still
// observes the rejection.
tablesReady.catch(() => {});

function radicalReadout(code) {
  return [...code].map((char) => KEYNAME.get(char) ?? char).join("");
}

// Reverse lookup: char -> [code] from the main table, char -> [{ code, label }]
// from the short-code table. Built by prepareReverseLookup, dropped by
// endReverseLookup. Inverts the unfiltered table, so lookup deliberately
// reports codes even for characters the character-set scope hides from typing.
let reverseIndex = null;
let reverseShortIndex = null;

// Built on first use: only the reverse-index build counts graphemes, so
// plain typing never pays the segmenter construction.
let graphemeSegmenter = null;

// Single user-perceived character. `.length === 1` alone would wrongly reject
// the table's many non-BMP values (surrogate pairs), so count graphemes.
function isSingleCharacter(value) {
  if (value.length === 1) return true;
  graphemeSegmenter ??= new Intl.Segmenter(undefined, { granularity: "grapheme" });
  return [...graphemeSegmenter.segment(value)].length === 1;
}

// Whether `value` fits the character-set scope:
//   full        keep everything
//   displayable keep what an installed font can render
//   standard    additionally drop characters outside the BMP
function coverageAllows(value, scope) {
  if (scope === "full") return true;
  if (!fontCoverage.query(value)) return false;
  if (scope === "standard") {
    for (const ch of value) if (ch.codePointAt(0) > 0xffff) return false;
  }
  return true;
}

function coverageFilter(values) {
  const scope = manifest.settings.characterSetScope;
  if (scope === "full") return values;
  return values.filter((value) => coverageAllows(value, scope));
}

// Main-table candidates for `code`, filtered to the active character set.
// Short codes and phrases are intentionally left unfiltered.
function mainCandidates(code) {
  return coverageFilter(mainTable.lookup(code));
}

// A digit from the number row or the keypad, matched by character the way the
// host matches index labels — so a layout that needs Shift for digits agrees.
function isSelectionDigit(event) {
  if (event.metaKey || event.ctrlKey || event.altKey) return false;
  return event.key.length === 1 && event.key >= "0" && event.key <= "9";
}

// Escape or keypad Clear, matched by key so that remapped keys count as the
// keys they name.
function isEscapeKey(event) {
  return event.key === "Escape" || event.key === "Clear";
}

function shortCodeView(code) {
  const entries = shortTable.get(code) ?? [];
  if (entries.length === 0 || !manifest.settings.showShortCodePlaceholders) {
    return {
      candidates: entries.map((entry) => entry.value),
      indexLabels: entries.map((entry) => entry.label).join(""),
    };
  }
  // Fill every slot so the numbering reads straight down.
  const bySlot = new Map(entries.map((entry) => [entry.label, entry.value]));
  return {
    candidates: [...SELECTION_KEYS].map((digit) =>
      bySlot.get(digit) ??
      { candidate: PLACEHOLDER, payload: PLACEHOLDER_PAYLOAD }),
    indexLabels: SELECTION_KEYS,
  };
}

function hasWildcard(code) {
  return code.includes("?") || code.includes("*");
}

// A symbol prefix is a code a digit extends into a group (only "w" / "hg").
function isSymbolPrefix(code) {
  if (!code) return false;
  for (const digit of SELECTION_KEYS) {
    if (symbolTable.has(code + digit)) return true;
  }
  return false;
}

const escapeRegExp = (text) => text.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");

// The regex source of the whole codes a wildcard pattern selects. A leading
// "*" with no other wildcard selects codes containing all the given radicals
// (any order, extras allowed); otherwise ? = one key and * = one or more, by
// position.
function wildcardCodePattern(pattern) {
  const key = "\\S";
  let source = "";
  if (pattern.startsWith("*") && !hasWildcard(pattern.slice(1))) {
    const requiredCounts = new Map();
    for (const radical of pattern.slice(1)) {
      requiredCounts.set(radical, (requiredCounts.get(radical) ?? 0) + 1);
    }
    for (const [radical, count] of requiredCounts) {
      source += `(?=(?:${key}*?${escapeRegExp(radical)}){${count}})`;
    }
    source += `${key}+`;
  } else {
    for (const char of pattern) {
      if (char === "?") source += key;
      else if (char === "*") source += `${key}+`;
      else source += escapeRegExp(char);
    }
  }
  return source;
}

// Wildcard query against the main table, in one regex pass over its codes.
// Deduped by char, ranked by frequency, filtered to the character-set scope,
// capped, and annotated with the matched code's radical readout.
function wildcardMatches(pattern) {
  // A "*" with no radical matches the whole table — a meaningless flood and a
  // full scan; require at least one radical alongside any "*". A "?"-only
  // pattern (e.g. every single-key code) is bounded and allowed.
  if (pattern.includes("*") && ![...pattern].some((c) => c !== "*" && c !== "?")) {
    return [];
  }
  // Most chars have no frequency: only the others are sorted, and the sort is
  // stable, so every tie keeps table order.
  const ranked = [];
  const unranked = [];
  const seen = new Set();
  mainTable.forEachCodeMatch(wildcardCodePattern(pattern), (code, char) => {
    if (seen.has(char)) return;
    seen.add(char);
    const frequency = wordFrequency.query(char);
    if (frequency > 0) ranked.push({ char, code, frequency });
    else unranked.push({ char, code });
  });
  ranked.sort((left, right) => right.frequency - left.frequency);
  // Filtered after ranking, so only the chars that can reach the cap are
  // checked.
  const scope = manifest.settings.characterSetScope;
  const candidates = [];
  for (const { char, code } of ranked.concat(unranked)) {
    if (!coverageAllows(char, scope)) continue;
    candidates.push({ candidate: char, annotation: radicalReadout(code) });
    if (candidates.length === WILDCARD_LIMIT) break;
  }
  return candidates;
}

/** @typedef {import("../utils/MacishType").InputEngine} InputEngine */
/** @typedef {import("../utils/MacishType").KeyEvent} KeyEvent */
/** @typedef {import("../utils/MacishType").ConfirmEvent} ConfirmEvent */

/** @implements {InputEngine} */
export default class ArrayEngine {
  constructor() {
    this.reset();
  }

  // Host-facing notification: composition ended (in-app commit or deactivate).
  compositionEnded() {
    this.reset();
  }

  // Internal helper, also called throughout handleKey / enterSelecting.
  reset() {
    this.code = "";
    // false = composing, true = candidate-selection (entered by Space).
    this.selecting = false;
    // In a symbol group: Backspace returns to the group menu.
    this.symbolGroup = false;
    // How many candidates the selecting or wildcard list holds, for Space.
    this.listLength = 0;
    // In the symbol-prefix group menu: picking a candidate opens a group.
    this.groupMenu = false;
  }

  /** @param {KeyEvent} event */
  handleKey(event) {
    // Digits select candidates and the host consumed the ones that address
    // one, so a digit reaching here mid-composition is a mistype — start over
    // instead of swallowing it. A layout that puts a digit on a letter
    // position still composes.
    if (event.isComposing && isSelectionDigit(event) &&
        !this.compositionChar(event)) {
      event.beep();
      this.reset();
      event.resetContext();
      return true;
    }
    // Numeric-keypad rule: keypad character keys never compose (keypad `*`
    // must not start a wildcard) — swallow while composing, pass through
    // when idle. Modifier combos and the keypad's named keys (NumpadEnter,
    // and the NumLock-off arrows and Clear) stay on their normal paths.
    if (event.code.startsWith("Numpad") && event.key.length === 1
        && !event.metaKey && !event.ctrlKey && !event.altKey) {
      return event.isComposing;
    }

    if (event.isComposing) {
      if (hasWildcard(this.code)) return this.handleWildcardKey(event);
      return this.selecting
        ? this.handleSelectingKey(event)
        : this.handleComposingKey(event);
    }

    const composed = this.compositionChar(event);
    if (composed) {
      this.code = composed;
      this.render(event);
      return true;
    }
    const wild = this.wildcardChar(event);
    if (wild) {
      this.code = wild;
      this.renderWildcard(event);
      return true;
    }
    return false;
  }

  // Paging: Shift+→ forward, Shift+← back (no wrap), while the window is
  // visible. Arrows by key, so the keypad's count too with NumLock off.
  /** @param {KeyEvent} event */
  pageKey(event) {
    if (!event.candidateWindow.isVisible || !event.shiftKey) return false;
    if (event.metaKey || event.ctrlKey || event.altKey) return false;
    if (event.key === "ArrowRight") {
      event.navigateCandidates("pageForward");
      return true;
    }
    if (event.key === "ArrowLeft") {
      event.navigateCandidates("pageBackward");
      return true;
    }
    return false;
  }

  // Space pages a list the page on screen doesn't hold in full, wrapping at
  // the end, commits from one it does, and beeps when there is nothing to
  // pick. A page can hold fewer than pageSize, so it reads the page's range.
  /** @param {KeyEvent} event */
  spaceKey(event) {
    const { pageStart, pageEnd } = event.candidateWindow;
    if (this.listLength === 0) {
      event.beep();
      this.reset();
      event.resetContext();
    } else if (pageEnd - pageStart < this.listLength) {
      event.navigateCandidates("pageForward", { wrapping: true });
    } else {
      event.commitSelectedCandidate();
    }
  }

  // No Cmd/Ctrl/Option/Shift, so a control key may perform its action.
  /** @param {KeyEvent} event */
  isBareKey(event) {
    return !event.metaKey && !event.ctrlKey && !event.altKey && !event.shiftKey;
  }

  /** @param {KeyEvent} event */
  handleComposingKey(event) {
    if (this.pageKey(event)) return true;
    if (this.isBareKey(event)) {
      if (isEscapeKey(event)) {
        this.reset();
        event.resetContext();
        return true;
      }
      switch (event.key) {
        case "Backspace":
          this.code = this.code.slice(0, -1);
          if (this.code) {
            this.render(event);
          } else {
            this.reset();
            event.resetContext();
          }
          return true;
        case " ":
          this.enterSelecting(event, mainCandidates(this.code));
          return true;
      }
      if (event.code === "Quote") {
        // The "'" key resolves against the phrase table instead.
        this.enterSelecting(event, phraseTable.lookup(this.code));
        return true;
      }
    }
    // Wildcard key extends by symbol, composition key by position.
    const wild = this.wildcardChar(event);
    if (wild) {
      if (this.canExtendWildcard()) {
        this.code += wild;
        this.renderWildcard(event);
      } else {
        event.beep();
      }
    } else {
      const composed = this.compositionChar(event);
      if (composed) {
        if (this.canExtend(composed)) {
          this.code += composed;
          this.render(event);
        } else {
          event.beep();
        }
      }
    }
    return true;
  }

  // Vertical menu of a symbol prefix's groups; picking one opens it.
  /** @param {KeyEvent} event */
  showGroupMenu(event) {
    this.groupMenu = true;
    const candidates = [];
    let indexLabels = "";
    for (const digit of SELECTION_KEYS) {
      const groupCode = this.code + digit;
      if (!symbolTable.has(groupCode)) continue;
      candidates.push({
        candidate: GROUP_NAMES[groupCode] ?? "符號組",
        payload: groupCode,
      });
      indexLabels += digit;
    }
    event.updateCandidates(candidates, {
      indexLabels,
      initialHighlight: -1,
      layoutDirection: "vertical",
    });
  }

  // Candidate-selection over a symbol group's symbols, annotated and vertical.
  /** @param {KeyEvent} event */
  enterSymbolGroup(event, symbols) {
    symbols = coverageFilter(symbols);
    if (symbols.length === 0) {
      // Every symbol in this group is rare/unrenderable and hidden.
      event.beep();
      this.reset();
      event.resetContext();
      return;
    }
    this.selecting = true;
    this.symbolGroup = true;
    this.groupMenu = false;
    this.listLength = symbols.length;
    event.updateMarkedText(symbols[0], { staged: -1 });
    event.updateCandidates(
      symbols.map((symbol) => ({
        candidate: symbol,
        annotation: symbolNames.query(symbol) ?? "",
      })),
      { initialHighlight: 0, layoutDirection: "vertical" }
    );
  }

  /** @param {KeyEvent} event */
  handleWildcardKey(event) {
    if (this.pageKey(event)) return true;
    if (this.isBareKey(event)) {
      if (isEscapeKey(event)) {
        this.reset();
        event.resetContext();
        return true;
      }
      switch (event.key) {
        case "Backspace":
          this.code = this.code.slice(0, -1);
          if (!this.code) {
            this.reset();
            event.resetContext();
          } else if (hasWildcard(this.code)) {
            this.renderWildcard(event);
          } else {
            // No wildcard left — back to the normal preview.
            this.render(event);
          }
          return true;
        case " ":
          this.spaceKey(event);
          return true;
      }
    }
    // Composition key appends its position-derived char, wildcard key the typed
    // symbol — distinct sources, don't conflate to event.key.
    const key = this.compositionChar(event) ?? this.wildcardChar(event);
    if (key) {
      if (this.canExtendWildcard()) {
        this.code += key;
        this.renderWildcard(event);
      } else {
        event.beep();
      }
    }
    return true;
  }

  /** @param {KeyEvent} event */
  renderWildcard(event) {
    event.updateMarkedText(radicalReadout(this.code));
    const matches = wildcardMatches(this.code);
    this.listLength = matches.length;
    // Vertical layout shows each candidate's code annotation more legibly.
    event.updateCandidates(matches, { layoutDirection: "vertical" });
  }

  // Resolve candidates (main or phrase) and enter candidate-selection.
  /** @param {KeyEvent} event */
  enterSelecting(event, candidates) {
    this.groupMenu = false;
    if (candidates.length === 0) {
      // A code prefix with no character: nothing to select.
      event.beep();
      this.reset();
      event.resetContext();
    } else if (candidates.length === 1) {
      // Commit via the host so a single char can enter associated mode.
      event.commit(candidates[0]);
    } else {
      this.selecting = true;
      this.symbolGroup = false;
      this.listLength = candidates.length;
      event.updateMarkedText(candidates[0], { staged: -1 });
      event.updateCandidates(candidates, { initialHighlight: 0 });
    }
  }

  /** @param {KeyEvent} event */
  handleSelectingKey(event) {
    if (this.pageKey(event)) return true;
    if (this.isBareKey(event)) {
      if (isEscapeKey(event)) {
        this.reset();
        event.resetContext();
        return true;
      }
      switch (event.key) {
        case "Backspace":
          // Step back one stage: a symbol group returns to its menu, a
          // candidate list returns to the composing preview.
          if (this.symbolGroup) this.code = this.code.slice(0, -1);
          this.selecting = false;
          this.symbolGroup = false;
          if (this.code) {
            this.render(event);
          } else {
            this.reset();
            event.resetContext();
          }
          return true;
        case " ":
          this.spaceKey(event);
          return true;
      }
    }
    const composed = this.compositionChar(event);
    if (composed) {
      // Flush the staged candidate, then start a fresh composition.
      event.flushStaged();
      this.reset();
      this.code = composed;
      this.render(event);
    }
    return true;
  }

  /** @param {KeyEvent} event */
  handleAssociatedKey(event) {
    return this.pageKey(event);
  }

  /** @param {ConfirmEvent} event */
  candidateConfirmed(event) {
    if (this.groupMenu) {
      // Group menu: open the picked group; no highlight yet is a no-op.
      if (event.payload) {
        this.code = event.payload;
        this.enterSymbolGroup(event, symbolTable.get(event.payload) ?? []);
      }
      return true;
    }
    if (event.payload === PLACEHOLDER_PAYLOAD) {
      // An empty short-code slot selects nothing, same as a digit with no
      // candidate behind it.
      event.beep();
      this.reset();
      event.resetContext();
      return true;
    }
    // An empty confirm (commitSelectedCandidate with nothing highlighted):
    // in associated mode the host commits the held char (fall through);
    // otherwise it's a no-op.
    if (!event.candidate) return !event.isAssociating;
    // Clear staged so the host commits exactly this candidate, keeping it as
    // the marked text: an empty value ends the composition, which associated
    // mode continues. In associated mode keep it for the follow-up.
    if (!event.isAssociating) event.updateMarkedText(event.candidate, { staged: 0 });
    this.reset();
    // Host commits the candidate and may enter associated mode for a single char.
    return false;
  }

  /** @param {ConfirmEvent} event */
  candidateSelectionChanged(event) {
    // The markedText preview follows the highlight during candidate-selection.
    if (this.selecting) {
      event.updateMarkedText(event.candidate, { staged: -1 });
    }
    return true;
  }

  // Cap at MAX_CODE_LENGTH; the 5th key may only be the disambiguation key.
  canExtend(key) {
    if (this.code.length >= MAX_CODE_LENGTH) return false;
    if (this.code.length === MAX_CODE_LENGTH - 1 && key !== DISAMBIGUATION_KEY) {
      return false;
    }
    return true;
  }

  // Same length cap; the 5th-key rule doesn't apply to ? / *.
  canExtendWildcard() {
    return this.code.length < MAX_CODE_LENGTH;
  }

  // The Array key at `event`'s physical position; layout-independent.
  /** @param {KeyEvent} event */
  compositionChar(event) {
    if (!this.isBareKey(event)) return null;
    return arrayKeyForCode(event.code);
  }

  // The typed wildcard symbol ? / *. Char-based on purpose — a symbol, not a
  // position.
  /** @param {KeyEvent} event */
  wildcardChar(event) {
    if (event.metaKey || event.ctrlKey || event.altKey) return null;
    return event.key === "?" || event.key === "*" ? event.key : null;
  }

  /** @param {KeyEvent} event */
  render(event) {
    this.groupMenu = false;
    event.updateMarkedText(radicalReadout(this.code));
    if (this.code.length <= 2) {
      if (isSymbolPrefix(this.code)) {
        // A symbol prefix shows its group menu instead of short codes.
        this.showGroupMenu(event);
        return;
      }
      // Short codes; highlight the Space target's slot (-1 suspends if absent —
      // including when the scope filter drops the target).
      const { candidates, indexLabels } = shortCodeView(this.code);
      const spaceTarget = mainCandidates(this.code)[0];
      event.updateCandidates(candidates, {
        indexLabels,
        initialHighlight: candidates.indexOf(spaceTarget),
      });
    } else {
      // Main candidates; an empty list (prefix en route) hides the window.
      event.updateCandidates(mainCandidates(this.code));
    }
  }

  /**
   * Host hook before reverse-lookup queries: waits for the table loads, then
   * inverts the tables into the reverse indexes; only single-character values
   * are indexed. A prior build survives (the null-check) until endReverseLookup
   * drops it. Throws if the tables failed to load or loaded empty, so the host
   * can latch the failure.
   */
  static async prepareReverseLookup() {
    await tablesReady;
    if (mainTable.size === 0 || shortTable.size === 0) {
      throw new Error("reverse-lookup tables loaded empty");
    }
    if (reverseIndex) return;
    const index = new Map();
    mainTable.forEach((code, value) => {
      if (!isSingleCharacter(value)) return;
      const codes = index.get(value);
      if (codes) codes.push(code);
      else index.set(value, [code]);
    });
    const shortIndex = new Map();
    for (const [code, entries] of shortTable) {
      for (const entry of entries) {
        if (!isSingleCharacter(entry.value)) continue;
        const list = shortIndex.get(entry.value);
        if (list) list.push({ code, label: entry.label });
        else shortIndex.set(entry.value, [{ code, label: entry.label }]);
      }
    }
    reverseIndex = index;
    reverseShortIndex = shortIndex;
  }

  // Host hook after the lookup session ends: drop the lookup-only indexes;
  // the next prepare rebuilds them.
  static endReverseLookup() {
    reverseIndex = null;
    reverseShortIndex = null;
  }

  /**
   * All input codes producing `character`, rendered as radical readouts:
   * main codes first, then short codes as "readout+selectionKey" (type the
   * code, press the fixed selection key) annotated Short code.
   * @param {string} character - one grapheme cluster; `.length` may exceed 1
   * @returns {(string | { code: string, annotation: string })[]}
   */
  static reverseLookup(character) {
    // The host prepares before querying; an unprepared query still reports
    // no codes instead of crashing.
    if (!reverseIndex) return [];
    const main = (reverseIndex.get(character) ?? [])
      .map((code) => radicalReadout(code));
    const annotation = traditionalChinese ? "簡碼" : "Short code";
    const short = (reverseShortIndex.get(character) ?? [])
      .map((entry) => ({
        code: radicalReadout(entry.code) + "+" + entry.label,
        annotation,
      }));
    return [...main, ...short];
  }
}
