// Dayi (大易) engine based on a replaceable .cin table.

const TABLE_FILE = "Dayi.cin";
// A code may be this long even if the table has none as long.
const MIN_CODE_LENGTH = 4;
const WILDCARD_LIMIT = 200;
const MESSAGE_DURATION = 3000;
const SYMBOL_PROMPT = "符";

const ROOT_NAMES = new Map(Object.entries({
  1: "言", 2: "牛", 3: "目", 4: "四", 5: "王",
  6: "門", 7: "田", 8: "米", 9: "足", 0: "金",
  q: "石", w: "山", e: "一", r: "工", t: "糸",
  y: "火", u: "艸", i: "木", o: "口", p: "耳",
  a: "人", s: "革", d: "日", f: "土", g: "手",
  h: "鳥", j: "月", k: "立", l: "女", ";": "虫",
  z: "心", x: "水", c: "鹿", v: "禾", b: "馬",
  n: "魚", m: "雨", ",": "力", ".": "舟", "/": "竹",
  "?": "？", "*": "＊",
}));
const ROOT_CODE = /^[0-9a-z;,./]+$/;

const PUNCTUATION_ROOTS = {
  Semicolon: ";", Comma: ",", Period: ".", Slash: "/",
};

// `slots` are the page positions the key picks, without and with Shift. The
// digits can't pick: they are roots.
const PUNCTUATION_KEYS = {
  Quote: { slots: [1, 6], punctuation: "，", address: "號" },
  BracketLeft: { slots: [2, 7], punctuation: "。", address: "路" },
  BracketRight: { slots: [3, 8], punctuation: "？", address: "街" },
  Minus: { slots: [4, 9], punctuation: "、", address: "鄉" },
  Backslash: { slots: [5], punctuation: "；", address: "鎮" },
  Backquote: { slots: [], punctuation: "：", address: "巷" },
};

function characterRange(first, last) {
  let characters = "";
  for (let codePoint = first; codePoint <= last; codePoint++) {
    characters += String.fromCodePoint(codePoint);
  }
  return characters;
}

const SYMBOLS = new Map(Object.entries({
  " ": "　",
  ",": "，", ";": "；", ":": "：", "?": "？", "=": "＝",
  ".": "。…‥‧．",
  "'": "‘’′",
  '"': "“”〝〞″",
  "{": "「」『』",
  "[": "【】〔〕〈〉《》（）［］｛｝",
  "]": "︵︶︷︸︹︺︻︼︽︾︿﹀﹁﹂﹃﹄",
  "}": "♩♪♫♬♭♮♯✝",
  "<": "＜〈《≦",
  ">": "＞〉》≧",
  "-": "－—–×÷±≠≒≡≦≧",
  "+": "＋─│┌┐└┘├┤┬┴┼═║",
  "_": "＿﹏‾",
  "~": "～∞∑√∫∮∏∂∇∠⊥∥∩∪∈⊂⊃∧∨∵∴",
  "%": "％‰°℃℉½⅓¼¾㎜㎝㎞㎡㎎㎏㏄",
  "$": "＄￥€￡￠₩",
  "#": "＃△▲▽▼◁◀▷▶◢◣◤◥",
  "*": "＊★☆◆◇■□●○✿❀※",
  "^": "＾♂♀☎✈☐☑☒✓✗☺☹♥♨⚠",
  "&": "＆☀☁☂☃☼☽☾☄卍",
  ")": "）◎⊙㊣©®™",
  "`": "｀☯" + characterRange(0x2630, 0x2637),
  "/": "／" + characterRange(0x2648, 0x2653),
  "\\": "＼←↑→↓↖↗↘↙↔↕⇐⇒⇔",
  "|": "｜▏▎▍▌▋▊▉█▁▂▃▄▅▆▇",
  "@": "＠αβγδεζηθικλμνξοπρστυφχψωΑΒΓΔΕΖΗΘΙΚΛΜΝΞΟΠΡΣΤΥΦΧΨΩ",
  "!": "！" + characterRange(0x3041, 0x3093),
  "(": "（" + characterRange(0x30a1, 0x30f6),
  0: "０⑩⑽㈩❿Ⅹⅹ⑪⑫⑳",
}));
for (let i = 0; i < 9; i++) {
  // Full-width, then circled, parenthesized, ideographic, negative and Roman.
  SYMBOLS.set(String(i + 1), String.fromCodePoint(
    0xff11 + i, 0x2460 + i, 0x2474 + i, 0x3220 + i, 0x2776 + i, 0x2160 + i, 0x2170 + i));
}
for (let i = 0; i < 26; i++) {
  SYMBOLS.set(String.fromCodePoint(0x61 + i), String.fromCodePoint(
    0xff21 + i, 0xff41 + i, 0x249c + i, 0x24d0 + i, 0x24b6 + i));
}

const { fontCoverage, symbolNames, wordFrequency } = manifest.modules;

// The table as one string: "\n", then a "code\tvalue\tvalue…\n" line per code.
// A native search over it is quick enough for a lookup per key, and it costs
// about the file's size where an object per code would cost several times that.
let table = "\n";
let maxCodeLength = MIN_CODE_LENGTH;
let loadFailed = false;

function parseCin(text) {
  const valuesByCode = new Map();
  let rows = 0;
  let skipped = 0;
  let longest = 0;
  // Every %chardef block counts, up to the next marker of either kind.
  const section = text.split(/^(?=[ \t]*%(?:chardef|keyname)\b)/im)
    .filter((block) => /^[ \t]*%chardef[ \t]+begin\b/i.test(block)).join("");
  // A leading * before more text marks a representative code; alone, it is the
  // value. The value ends at its last non-blank; \s would also strip a
  // full-width space, which is a value of its own.
  const row = /^[ \t]*([^%\s]\S*)[ \t]+\*?([^\t\r\n]*[^ \t\r\n])/gm;
  for (const [, typedCode, value] of section.matchAll(row)) {
    const code = typedCode.toLowerCase();
    if (!ROOT_CODE.test(code)) {
      skipped++;
      continue;
    }
    valuesByCode.set(code, (valuesByCode.get(code) ?? "") + "\t" + value);
    rows++;
    if (code.length > longest) longest = code.length;
  }
  let lines = "\n";
  for (const [code, values] of valuesByCode) lines += code + values + "\n";
  return { lines, rows, skipped, longest };
}

const tableReady = fetch("./" + TABLE_FILE)
  .then((response) => response.text())
  .then((text) => {
    const { lines, rows, skipped, longest } = parseCin(text);
    if (rows === 0) throw new Error("no usable rows");
    table = lines;
    maxCodeLength = Math.max(MIN_CODE_LENGTH, longest);
    console.info(TABLE_FILE, "loaded:", rows, "rows,", skipped, "skipped");
  })
  .catch((error) => {
    loadFailed = true;
    console.error(TABLE_FILE, "load failed:", error.message);
    throw error;
  });
// Mark a load failure as handled so the host's unhandled-rejection logging
// stays quiet; prepareReverseLookup's own await still observes it.
tableReady.catch(() => {});

function byFrequency(values) {
  return values
    .map((value) => ({
      value, frequency: isSingleCharacter(value) ? wordFrequency.query(value) : -1,
    }))
    .sort((left, right) => right.frequency - left.frequency)
    .map(({ value }) => value);
}

function candidatesFor(code) {
  const line = table.indexOf("\n" + code + "\t");
  if (line === -1) return [];
  const start = line + code.length + 2;
  const values = table.slice(start, table.indexOf("\n", start)).split("\t");
  const candidates = [...new Set(values)];
  // For a one-key code the table leads with the root's own characters.
  return code.length > 1 && manifest.settings.sortByFrequency
    ? byFrequency(candidates)
    : candidates;
}

function hasWildcard(code) {
  return code.includes("?") || code.includes("*");
}

const CODE_PATTERNS = { "?": "[^\\t\\n]", "*": "[^\\t\\n]*", ".": "\\." };

function wildcardMatches(pattern) {
  // Without a root the pattern would list the table.
  if (!/[^?*]/.test(pattern)) return [];
  // A run of * is one: nested, they would backtrack against each other.
  const codePattern = pattern.replace(/\*+|[?.]/g, (match) => CODE_PATTERNS[match[0]]);
  const codes = new Map();
  for (const [, code, values] of table.matchAll(new RegExp(`^(${codePattern})\\t(.*)$`, "gm"))) {
    for (const value of values.split("\t")) {
      if (!codes.has(value)) codes.set(value, code);
    }
  }
  return byFrequency([...codes.keys()]).slice(0, WILDCARD_LIMIT)
    .map((value) => ({ candidate: value, annotation: readout(codes.get(value)) }));
}

function readout(code) {
  return [...code].map((char) => ROOT_NAMES.get(char)).join("");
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

/** @typedef {import("../utils/MacishType").InputEngine} InputEngine */
/** @typedef {import("../utils/MacishType").KeyEvent} KeyEvent */
/** @typedef {import("../utils/MacishType").ConfirmEvent} ConfirmEvent */

/** @param {KeyEvent} event */
function hasCommandModifier(event) {
  return event.metaKey || event.ctrlKey || event.altKey;
}

// By physical position except ? and *: a layout may put them on any of these
// keys, and only a root outranks them.
/** @param {KeyEvent} event */
function classifyKey(event) {
  const root = /^(?:Key|Digit)([A-Z0-9])$/.exec(event.code)?.[1].toLowerCase()
    ?? PUNCTUATION_ROOTS[event.code];
  // Like Shift, AltGr makes the key type another of its characters.
  const altGraph = event.getModifierState("AltGraph");
  if (root && !event.shiftKey && !altGraph) return { code: root };
  if (event.key === "?" || event.key === "*") return { code: event.key };
  if (altGraph) return null;
  const key = PUNCTUATION_KEYS[event.code];
  if (event.shiftKey) return key?.slots[1] ? { slot: key.slots[1] } : null;
  if (event.code === "Equal") return { symbol: true };
  return key ? { slot: key.slots[0], text: key[manifest.settings.directKeys] } : null;
}

let reverseIndex = null;
let graphemeSegmenter = null;

// The checks before the segmenter keep a large table of phrases from paying for
// it on every value.
function isSingleCharacter(value) {
  if (value.length === 1) return true;
  if (/^[\u3400-\u9fff]{2}/.test(value)) return false;
  if (value.length === 2 && value.codePointAt(0) > 0xffff) return true;
  graphemeSegmenter ??= new Intl.Segmenter(undefined, { granularity: "grapheme" });
  return [...graphemeSegmenter.segment(value)].length === 1;
}

/** @implements {InputEngine} */
export default class DayiEngine {
  constructor() {
    this.reset();
  }

  compositionEnded() {
    this.reset();
  }

  reset() {
    // Also empty while composing after "=".
    this.code = "";
    this.selecting = false;
    this.listLength = 0;
  }

  /** @param {KeyEvent} event */
  handleKey(event) {
    // The keypad types digits as such, since the number row's are roots.
    if (hasCommandModifier(event)
        || (event.code.startsWith("Numpad") && event.key.length === 1)) {
      return event.isComposing;
    }
    if (!event.isComposing) return this.handleIdleKey(event);
    if (this.pageKey(event)) return true;
    if (!event.shiftKey && (event.key === "Escape" || event.key === "Clear")) {
      this.abandon(event);
    } else if (this.selecting) {
      this.handleSelectingKey(event);
    } else if (this.code) {
      this.handleCodeKey(event);
    } else {
      this.handleSymbolKey(event);
    }
    return true;
  }

  /** @param {KeyEvent} event */
  handleIdleKey(event) {
    const key = classifyKey(event);
    if (!key?.text) return this.beginInput(event, key);
    event.flushStaged(key.text);
    return true;
  }

  /** @param {KeyEvent} event */
  beginInput(event, key) {
    if (key?.symbol) {
      this.promptForSymbol(event);
      return true;
    }
    if (!key?.code) return false;
    if (loadFailed) {
      event.updateMessage(
        prefersTraditionalChinese() ? `無法讀取 ${TABLE_FILE}` : `Couldn't read ${TABLE_FILE}`,
        { duration: MESSAGE_DURATION });
      return true;
    }
    this.code = key.code;
    this.render(event);
    return true;
  }

  /** @param {KeyEvent} event */
  abandon(event) {
    this.reset();
    event.resetContext();
  }

  // Arrows by key, so the keypad's count too with NumLock off.
  /** @param {KeyEvent} event */
  pageKey(event) {
    if (!event.candidateWindow.isVisible || !event.shiftKey) return false;
    if (hasCommandModifier(event)) return false;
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

  /** @param {KeyEvent} event */
  pick(event, slot) {
    const { pageStart, pageEnd } = event.candidateWindow;
    if (slot < pageEnd - pageStart) event.commitCandidateAtIndex(slot);
    else event.beep();
  }

  /** @param {KeyEvent} event */
  handleCodeKey(event) {
    if (!event.shiftKey) {
      if (event.key === "Backspace") {
        this.code = this.code.slice(0, -1);
        if (this.code) this.render(event);
        else this.abandon(event);
        return;
      }
      // Enter gets here only with no window up; otherwise the host takes it.
      if (event.key === " " || event.key === "Enter") {
        this.resolve(event);
        return;
      }
    }
    const key = classifyKey(event);
    if (key?.slot) {
      this.pick(event, key.slot);
    } else if (key?.code && this.code.length < maxCodeLength) {
      this.code += key.code;
      this.render(event);
    } else if (key) {
      event.beep();
    }
  }

  /** @param {KeyEvent} event */
  resolve(event) {
    const { isVisible, pageStart, pageEnd } = event.candidateWindow;
    if (isVisible) {
      if (hasWildcard(this.code) && pageEnd - pageStart < this.listLength) {
        event.navigateCandidates("pageForward", { wrapping: true });
      } else {
        event.commitSelectedCandidate();
      }
      return;
    }
    const candidates = candidatesFor(this.code);
    if (candidates.length === 0) {
      event.beep();
      this.abandon(event);
    } else if (candidates.length === 1) {
      event.commit(candidates[0]);
    } else {
      this.select(event, candidates);
    }
  }

  /** @param {KeyEvent} event */
  select(event, candidates, options) {
    this.selecting = true;
    event.updateMarkedText(candidates[0].candidate ?? candidates[0], { staged: -1 });
    this.showCandidates(event, candidates, options);
  }

  /** @param {KeyEvent} event */
  handleSelectingKey(event) {
    if (!event.shiftKey) {
      if (event.key === "Backspace") {
        this.selecting = false;
        if (this.code) this.render(event);
        else this.promptForSymbol(event);
        return;
      }
      if (event.key === " ") {
        event.commitSelectedCandidate();
        return;
      }
    }
    const key = classifyKey(event);
    if (key?.slot) {
      this.pick(event, key.slot);
    } else if (key) {
      event.flushStaged(key.text);
      this.reset();
      this.beginInput(event, key);
    }
  }

  /** @param {KeyEvent} event */
  promptForSymbol(event) {
    this.code = "";
    event.updateMarkedText(SYMBOL_PROMPT);
    this.showCandidates(event, []);
  }

  /** @param {KeyEvent} event */
  handleSymbolKey(event) {
    if (!event.shiftKey && event.key === "Backspace") {
      this.abandon(event);
      return;
    }
    if (event.key.length !== 1) return;
    const symbols = [...(SYMBOLS.get(event.key.toLowerCase()) ?? "")]
      .filter((symbol) => fontCoverage.query(symbol));
    if (symbols.length === 0) {
      event.beep();
    } else if (symbols.length === 1) {
      event.commit(symbols[0]);
    } else {
      this.select(event, symbols.map((symbol) => ({
        candidate: symbol,
        annotation: symbolNames.query(symbol) ?? "",
      })), { layoutDirection: "vertical" });
    }
  }

  /** @param {KeyEvent} event */
  render(event) {
    event.updateMarkedText(readout(this.code));
    if (hasWildcard(this.code)) {
      this.showCandidates(event, wildcardMatches(this.code), { layoutDirection: "vertical" });
    } else {
      this.showCandidates(
        event, manifest.settings.previewCandidates ? candidatesFor(this.code) : []);
    }
  }

  // The labels name physical keys. The host would match them by character, and
  // on some layouts a root key types one of those characters, so the engine
  // picks by position itself. Set per list: in the manifest it would also turn
  // off the associated-mode window's keys.
  /** @param {KeyEvent} event */
  showCandidates(event, candidates, options) {
    this.listLength = candidates.length;
    event.updateCandidates(candidates, { ...options, handleIndexLabelKeys: false });
  }

  /** @param {KeyEvent} event */
  handleAssociatedKey(event) {
    return this.pageKey(event);
  }

  /** @param {ConfirmEvent} event */
  candidateConfirmed(event) {
    // An empty confirm: in associated mode the host commits the held char
    // (fall through); otherwise it's a no-op.
    if (!event.candidate) return !event.isAssociating;
    // Clear staged so the host commits exactly this candidate, keeping it as
    // the marked text: an empty value ends the composition, which associated
    // mode continues. In associated mode keep it for the follow-up.
    if (!event.isAssociating) event.updateMarkedText(event.candidate, { staged: 0 });
    this.reset();
    return false;
  }

  /** @param {ConfirmEvent} event */
  candidateSelectionChanged(event) {
    if (this.selecting) event.updateMarkedText(event.candidate, { staged: -1 });
    return true;
  }

  // Throws if the table failed to load, so the host can latch the failure.
  static async prepareReverseLookup() {
    await tableReady;
    if (reverseIndex) return;
    const index = new Map();
    for (const line of table.split("\n")) {
      const [code, ...values] = line.split("\t");
      for (const value of new Set(values)) {
        if (!isSingleCharacter(value)) continue;
        const codes = index.get(value);
        if (codes) codes.push(code);
        else index.set(value, [code]);
      }
    }
    reverseIndex = index;
  }

  static endReverseLookup() {
    reverseIndex = null;
  }

  /**
   * @param {string} character
   * @returns {string[]}
   */
  static reverseLookup(character) {
    return (reverseIndex?.get(character) ?? [])
      .toSorted((left, right) => left.length - right.length)
      .map(readout);
  }
}
