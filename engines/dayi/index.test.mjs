// Tests for the engine in this folder, run with Node's built-in test runner:
//
//   node --test engines/dayi/index.test.mjs
//
// (Point it at this file, not the folder — folder mode would try to run the
// engine module index.js as a test and crash on the missing host globals.)
//
// No npm dependencies. The host-injected globals are stubbed; `load` imports a
// fresh copy of the engine over a given table, the real one by default. Most
// tests drive a Session: a small host that applies the engine's calls — marked
// text, staging, the candidate window and its paging — so they read as typing.

import { test } from "node:test";
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";

const DEFAULT_SETTINGS = {
  enableAssociatedMode: false,
  previewCandidates: true,
  sortByFrequency: true,
  directKeys: "punctuation",
};
const PAGE_SIZE = 10;
const realTable = await readFile(new URL("./Dayi.cin", import.meta.url), "utf8");

// Characters whose frequencies the tests rely on; the rest have none.
const FREQUENCIES = { 個: 44138, 佪: 1, 片: 900, 車: 800, 是: 500, 最: 90 };
let covered = () => true;
globalThis.manifest = {
  settings: { ...DEFAULT_SETTINGS },
  modules: {
    fontCoverage: { query: (value) => covered(value) },
    symbolNames: { query: (symbol) => (symbol === "「" ? "左引號" : undefined) },
    wordFrequency: { query: (char) => FREQUENCIES[char] ?? 0 },
  },
};
Object.defineProperty(globalThis, "navigator", {
  value: { languages: ["zh-TW", "en"] }, configurable: true,
});
const errors = [];
globalThis.console = {
  ...console, info: () => {}, error: (...args) => errors.push(args.join(" ")),
};

let loads = 0;
// A fresh engine class over `table`: a .cin's text, or an Error to fail with.
async function load(table = realTable) {
  globalThis.fetch = async () => {
    if (table instanceof Error) throw table;
    return { text: async () => table };
  };
  const { default: Engine } = await import(`./index.js?load=${loads++}`);
  await Engine.prepareReverseLookup().catch(() => {});
  return Engine;
}
const cin = (...rows) => ["%gen_inp", "%chardef begin", ...rows, "%chardef end", ""].join("\n");

const RealEngine = await load();

const CODES = {
  ";": "Semicolon", ",": "Comma", ".": "Period", "/": "Slash", "'": "Quote",
  "[": "BracketLeft", "]": "BracketRight", "-": "Minus", "\\": "Backslash",
  "`": "Backquote", "=": "Equal", " ": "Space",
};
const SHIFTED = Object.fromEntries([..."~!@#$%^&*()_+{}|:\"<>?"].map(
  (char, index) => [char, "`1234567890-=[]\\;',./"[index]]));

// The KeyEvent fields a US keyboard gives for a character or a named key.
function keyFields(key) {
  if (key.length > 1) return { key, code: key, shiftKey: false };
  const base = SHIFTED[key] ?? key.toLowerCase();
  return {
    key,
    code: CODES[base] ?? (/[0-9]/.test(base) ? "Digit" + base : "Key" + base.toUpperCase()),
    shiftKey: base !== key,
  };
}

class Session {
  constructor(Engine = RealEngine, settings = {}) {
    Object.assign(manifest.settings, DEFAULT_SETTINGS, settings);
    this.engine = new Engine();
    this.committed = "";
    this.beeps = 0;
    this.clear();
  }

  clear() {
    this.marked = "";
    this.staged = "";
    this.message = null;
    this.list = [];
    this.options = {};
    this.highlight = 0;
  }

  end(text) {
    this.committed += text;
    this.clear();
  }

  get candidates() {
    return this.list.map((item) => item.candidate ?? item).join("");
  }

  get page() {
    const start = this.highlight - this.highlight % PAGE_SIZE;
    return [start, Math.min(start + PAGE_SIZE, this.list.length)];
  }

  event(fields) {
    const queue = [];
    const [pageStart, pageEnd] = this.page;
    const event = {
      metaKey: false, ctrlKey: false, altKey: false, shiftKey: false, key: "", code: "",
      getModifierState: () => false,
      isComposing: this.marked !== "", isAssociating: false,
      candidateWindow: {
        isVisible: this.list.length > 0, pageStart, pageEnd,
      },
      ...fields,
    };
    for (const name of ["updateMarkedText", "updateCandidates", "updateMessage", "commit",
      "commitSelectedCandidate", "commitCandidateAtIndex", "navigateCandidates",
      "resetContext", "flushStaged", "beep"]) {
      event[name] = (...args) => queue.push([name, args]);
    }
    return { event, queue };
  }

  callback(name, item) {
    const { event, queue } = this.event({ candidate: item.candidate ?? item });
    const handled = this.engine[name](event);
    this.apply(queue);
    return handled;
  }

  confirm(item) {
    if (this.callback("candidateConfirmed", item)) return;
    this.end(this.staged + (item.candidate ?? item));
  }

  moveTo(index) {
    this.highlight = index;
    this.callback("candidateSelectionChanged", this.list[index]);
  }

  apply(queue) {
    for (const [name, args] of queue) {
      switch (name) {
        case "updateMarkedText":
          this.marked = args[0];
          this.staged = args[1]?.staged ? args[0] : "";
          break;
        case "updateCandidates":
          this.list = args[0];
          this.options = args[1] ?? {};
          this.highlight = 0;
          if (this.list.length) this.moveTo(0);
          break;
        case "updateMessage": this.message = args[0]; break;
        case "commit": this.confirm(args[0]); break;
        case "commitSelectedCandidate":
          if (this.list.length) this.confirm(this.list[this.highlight]);
          break;
        case "commitCandidateAtIndex": {
          const index = this.page[0] + args[0];
          assert.ok(index < this.page[1], "picked past the page");
          this.confirm(this.list[index]);
          break;
        }
        case "navigateCandidates": {
          const pages = Math.ceil(this.list.length / PAGE_SIZE);
          let page = this.page[0] / PAGE_SIZE + (args[0] === "pageForward" ? 1 : -1);
          page = args[1]?.wrapping ? (page + pages) % pages : Math.min(Math.max(page, 0), pages - 1);
          this.moveTo(page * PAGE_SIZE);
          break;
        }
        case "resetContext": this.clear(); break;
        case "flushStaged": this.end(this.staged + (args[0] ?? "")); break;
        case "beep": this.beeps++; break;
      }
    }
  }

  // Sends one key; returns whether the engine consumed it. Enter and the
  // vertical arrows go to a visible window first, as the host sends them.
  press(key, fields = {}) {
    if (this.list.length) {
      if (key === "Enter") { this.apply([["commitSelectedCandidate", []]]); return true; }
      if (key === "ArrowDown") { this.moveTo(this.highlight + 1); return true; }
      if (key === "ArrowUp") { this.moveTo(this.highlight - 1); return true; }
    }
    const { event, queue } = this.event({ ...keyFields(key), ...fields });
    const handled = Boolean(this.engine.handleKey(event));
    this.apply(queue);
    if (!handled && this.marked) this.end(this.staged);
    return handled;
  }

  type(keys) {
    for (const key of keys) this.press(key);
    return this;
  }
}

const typed = (keys, Engine, settings) => new Session(Engine, settings).type(keys).committed;
// With the preview off, Space lists a code's candidates to pick from.
const unpreviewed = (keys, Engine, settings) =>
  new Session(Engine, { previewCandidates: false, ...settings }).type(keys);

// ---- Codes and picking ----

test("Space commits the first candidate", () => {
  assert.equal(typed("10 "), "這"); // a code of digits only
  assert.equal(typed("vg5 "), "我");
  assert.equal(typed("v5 "), "我"); // its shorter form
  assert.equal(typed("a7o "), "個"); // the first of two
  assert.equal(typed("a7o '"), "個，");
});

test("typing shows the roots and the candidates of exactly that code", () => {
  const session = new Session().type("a");
  assert.equal(session.marked, "人");
  assert.equal(session.candidates, "人入");
  assert.equal(session.options.handleIndexLabelKeys, false);
  session.type("7");
  assert.equal(session.marked, "人田");
  session.type("o");
  assert.equal(session.marked, "人田口");
  assert.equal(session.candidates, "個佪");
});

test("every root key has its name, by position rather than by character", () => {
  const roots = {
    1: "言", 2: "牛", 3: "目", 4: "四", 5: "王", 6: "門", 7: "田", 8: "米", 9: "足", 0: "金",
    q: "石", w: "山", e: "一", r: "工", t: "糸", y: "火", u: "艸", i: "木", o: "口", p: "耳",
    a: "人", s: "革", d: "日", f: "土", g: "手", h: "鳥", j: "月", k: "立", l: "女", ";": "虫",
    z: "心", x: "水", c: "鹿", v: "禾", b: "馬", n: "魚", m: "雨", ",": "力", ".": "舟", "/": "竹",
  };
  assert.equal(Object.keys(roots).length, 40);
  for (const [key, name] of Object.entries(roots)) {
    const session = new Session();
    session.press(key, { key: "Q" });
    assert.equal(session.marked, name);
  }
});

test("the ten positions take Space and the nine selection keys", async () => {
  const values = [..."甲乙丙丁戊己庚辛壬癸"];
  const Engine = await load(cin(...values.map((value) => `ab ${value}`)));
  const keys = [" ", "'", "[", "]", "-", "\\", '"', "{", "}", "_"];
  keys.forEach((key, index) => {
    assert.equal(typed("ab" + key, Engine), values[index], `live, position ${index + 1}`);
    assert.equal(unpreviewed("ab " + key, Engine).committed, values[index],
      `picking, position ${index + 1}`);
  });
});

test("a selection key with no candidate behind it beeps and keeps the input", () => {
  const live = new Session().type("a7o[");
  assert.deepEqual([live.beeps, live.marked, live.committed], [1, "人田口", ""]);
  const picking = unpreviewed("a7o [");
  assert.deepEqual([picking.beeps, picking.marked, picking.committed], [1, "個", ""]);
  const nothingListed = new Session().type("zzzz'");
  assert.deepEqual([nothingListed.beeps, nothingListed.marked], [1, "心心心心"]);
});

test("a selection key matches by position, so a root typing its character composes", () => {
  // Dvorak: the key at Q types an apostrophe, and the key at Quote a hyphen.
  const session = new Session().type("a7o");
  session.press("q", { key: "'" });
  assert.equal(session.marked, "人田口石");
  const picking = new Session().type("a7o");
  picking.press("'", { key: "-" });
  assert.equal(picking.committed, "佪");
});

test("? and * stay wildcards where a layout puts them on a selection key", () => {
  // Dvorak types ? with Shift at BracketLeft; German types * at BracketRight.
  const session = new Session().type("?a");
  session.press("{", { key: "?" });
  assert.deepEqual([session.marked, session.committed], ["？人？", ""]);
  session.press("}", { key: "*" });
  assert.deepEqual([session.marked, session.beeps], ["？人？＊", 0]);
  const picking = unpreviewed("a7o ");
  picking.press("{", { key: "?" });
  assert.deepEqual([picking.committed, picking.marked], ["個", "？"]);
  // French types a bare * at Backslash.
  const bare = unpreviewed("a7o ");
  bare.press("\\", { key: "*" });
  assert.deepEqual([bare.committed, bare.marked], ["個", "＊"]);
  // A root's position outranks the character: ? bare at Digit1.
  const root = new Session();
  root.press("1", { key: "?" });
  assert.equal(root.marked, "言");
});

test("the next root key, = or wildcard takes the staged candidate with it", () => {
  assert.equal(unpreviewed("a7o 10 ").committed, "個這");
  const symbol = unpreviewed("a7o =");
  assert.deepEqual([symbol.committed, symbol.marked], ["個", "符"]);
  const wildcard = unpreviewed("a7o ?");
  assert.deepEqual([wildcard.committed, wildcard.marked], ["個", "？"]);
});

test("` while picking commits the staged candidate and its own text", () => {
  assert.equal(unpreviewed("a7o `").committed, "個：");
  assert.equal(unpreviewed("a7o `", RealEngine, { directKeys: "address" }).committed, "個巷");
});

test("Backspace while picking returns to the code; Escape and Clear drop it all", () => {
  const session = unpreviewed("a7o ");
  session.press("Backspace");
  assert.deepEqual([session.marked, session.staged, session.candidates], ["人田口", "", ""]);
  for (const key of ["Escape", "Clear"]) {
    const dropped = unpreviewed("a7o ");
    assert.equal(dropped.press(key), true);
    assert.deepEqual([dropped.marked, dropped.committed], ["", ""]);
  }
});

test("leaving the field while picking commits the staged candidate", () => {
  const session = unpreviewed("a7o ");
  session.press("ArrowDown");
  assert.equal(session.staged, "佪");
  session.engine.compositionEnded();
  assert.equal(session.engine.selecting, false);
});

test("a moved highlight is what Space commits, previewed or not", () => {
  for (const session of [new Session().type("a7o"), unpreviewed("a7o ")]) {
    session.press("ArrowDown");
    assert.equal(session.type(" ").committed, "佪");
  }
});

test("Enter commits the highlight, and acts as Space with no window up", () => {
  const session = new Session().type("a7o");
  session.press("Enter");
  assert.equal(session.committed, "個");
  const empty = new Session().type("zzzz");
  empty.press("Enter");
  assert.deepEqual([empty.beeps, empty.marked], [1, ""]);
});

test("Space on a code with no candidate beeps and clears", () => {
  const session = new Session().type("zzzz ");
  assert.deepEqual([session.beeps, session.marked, session.committed], [1, "", ""]);
});

test("a key past the longest code beeps and keeps the code", () => {
  const session = new Session().type("vg5aa");
  assert.deepEqual([session.beeps, session.marked], [1, "禾手王人"]);
});

test("Backspace removes one root, then ends the composition", () => {
  const session = new Session().type("a7");
  session.press("Backspace");
  assert.equal(session.marked, "人");
  session.press("Backspace");
  assert.equal(session.marked, "");
  assert.equal(session.press("Backspace"), false);
});

test("= and ` beep mid-code, and other keys are swallowed", () => {
  const session = new Session().type("a7=`");
  assert.deepEqual([session.beeps, session.marked, session.committed], [2, "人田", ""]);
  assert.equal(session.press("A"), true);
  assert.equal(session.press("c", { ctrlKey: true }), true);
  assert.equal(session.press("Tab"), true);
  assert.deepEqual([session.beeps, session.marked], [2, "人田"]);
});

// ---- Idle keys ----

test("the punctuation keys commit directly while idle", () => {
  const session = new Session().type("'[]-\\`");
  assert.deepEqual([session.committed, session.marked], ["，。？、；：", ""]);
});

test("the punctuation keys can commit address characters instead", () => {
  assert.equal(typed("'[]-\\`", RealEngine, { directKeys: "address" }), "號路街鄉鎮巷");
});

test("keys the engine has no use for reach the application while idle", () => {
  const session = new Session();
  for (const key of ["A", "!", '"', "_", "+", "~", " ", "Enter", "Escape", "Tab", "ArrowLeft"]) {
    assert.equal(session.press(key), false, key);
  }
  for (const modifier of ["ctrlKey", "altKey", "metaKey"]) {
    for (const key of ["a", "1", "'", "=", "?"]) {
      assert.equal(session.press(key, { [modifier]: true }), false, `${modifier} ${key}`);
    }
  }
  assert.equal(session.committed, "");
});

test("AltGr types the layout's character: no root, but a symbol group or a wildcard", () => {
  // German types @ with AltGr at Q, { at 7 and \ at Minus.
  const altGraph = { getModifierState: (key) => key === "AltGraph" };
  const session = new Session();
  assert.equal(session.press("q", { key: "@", ...altGraph }), false);
  assert.equal(session.press("-", { key: "\\", ...altGraph }), false);
  assert.equal(session.committed, "");
  session.type("=");
  session.press("7", { key: "{", ...altGraph });
  assert.equal(session.candidates, "「」『』");
  const wildcard = new Session().type("a");
  wildcard.press("7", { key: "*", ...altGraph });
  assert.equal(wildcard.marked, "人＊");
});

test("keypad characters pass through while idle and are swallowed otherwise", () => {
  const session = new Session();
  for (const [key, code] of [["1", "Numpad1"], ["-", "NumpadSubtract"], ["*", "NumpadMultiply"]]) {
    assert.equal(session.press(key, { code, shiftKey: false }), false, code);
  }
  session.type("a7o");
  assert.equal(session.press("-", { code: "NumpadSubtract" }), true);
  assert.deepEqual([session.marked, session.beeps, session.committed], ["人田口", 0, ""]);
});

// ---- Settings ----

test("without the preview, candidates wait for Space", () => {
  const session = unpreviewed("a7o");
  assert.deepEqual([session.marked, session.candidates], ["人田口", ""]);
  session.type("'");
  assert.deepEqual([session.beeps, session.marked], [1, "人田口"]);
  session.type(" ");
  assert.deepEqual([session.marked, session.candidates], ["個", "個佪"]);
  assert.equal(unpreviewed("10 ").committed, "這"); // nothing to pick from
  const entered = unpreviewed("a7o");
  entered.press("Enter");
  assert.equal(entered.marked, "個");
  assert.ok(unpreviewed("d?").list.length > 1);
});

test("frequency orders codes of two or more keys, one-key codes keep the table's", () => {
  assert.equal(new Session().type("a7o").candidates, "個佪");
  assert.equal(new Session(RealEngine, { sortByFrequency: false }).type("a7o").candidates, "佪個");
  assert.equal(typed("6 "), "車");
  assert.match(new Session().type("6").candidates, /^車門片/);
});

test("wildcard lists are sorted by frequency whatever the setting", async () => {
  const Engine = await load(cin("ab 佪", "ac 個"));
  assert.equal(new Session(Engine, { sortByFrequency: false }).type("a?").candidates, "個佪");
});

test("phrases follow every single character, frequency or not", async () => {
  const Engine = await load(cin("ab 詞語", "ab 㐀", "ab 個", "ab 詞", "ab 二詞"));
  assert.deepEqual(new Session(Engine).type("ab").list, ["個", "㐀", "詞", "詞語", "二詞"]);
  assert.deepEqual(new Session(Engine).type("a?").candidates, "個㐀詞詞語二詞");
});

// ---- Wildcards ----

test("? is one key and * any number, none included", async () => {
  const Engine = await load(cin("ab 甲", "acb 乙", "acdb 丙", "b 丁", "a 戊"));
  const matches = (pattern) => new Session(Engine).type(pattern).candidates;
  assert.equal(matches("a?b"), "乙");
  assert.equal(matches("a*b"), "甲乙丙");
  assert.equal(matches("*b"), "甲乙丙丁");
  assert.equal(matches("a*"), "甲乙丙戊");
});

test("a run of * is as cheap as one", async () => {
  const Engine = await load(cin("ab 甲", `${"b".repeat(24)} 乙`, "cb 丙"));
  const session = new Session(Engine).type("*".repeat(20) + "a");
  assert.deepEqual([session.candidates, session.marked.length], ["", 21]);
  assert.equal(session.type("b").candidates, "甲");
});

test("a pattern matches . and the other roots literally", async () => {
  const Engine = await load(cin("a.b 甲", "acb 乙", "a/b 丙"));
  assert.equal(new Session(Engine).type("a.*").candidates, "甲");
  assert.equal(new Session(Engine).type("?/b").candidates, "丙");
});

test("wildcard results are deduped, ranked and annotated with their code", () => {
  const session = new Session().type("d?9");
  assert.equal(session.options.layoutDirection, "vertical");
  const [first] = session.list;
  assert.deepEqual(first, { candidate: "是", annotation: "日一足" });
  const values = session.list.map((item) => item.candidate);
  assert.equal(new Set(values).size, values.length);
  assert.equal(new Session().type("a*").list.length, 200);
});

test("a value several codes match shows the first of them", async () => {
  const Engine = await load(cin("ab 甲", "acb 甲", "ad 乙"));
  assert.deepEqual(new Session(Engine).type("a*").list.map((item) => item.annotation),
    ["人馬", "人日"]);
});

test("a wildcard needs a root, and shares the code's length limit", () => {
  const session = new Session().type("?*");
  assert.deepEqual([session.marked, session.candidates], ["？＊", ""]);
  session.type(" ");
  assert.deepEqual([session.beeps, session.marked], [1, ""]);
  const long = new Session().type("a???b");
  assert.deepEqual([long.beeps, long.marked], [1, "人？？？"]);
});

test("Space turns the pages of a wildcard list, then wraps", () => {
  const session = new Session().type("a?");
  assert.ok(session.list.length > PAGE_SIZE);
  const pages = Math.ceil(session.list.length / PAGE_SIZE);
  session.type(" ");
  assert.equal(session.highlight, PAGE_SIZE);
  for (let page = 1; page < pages; page++) session.type(" ");
  assert.equal(session.highlight, 0);
  assert.equal(session.committed, "");
});

test("a wildcard list of one page commits on Space, and picks by key", async () => {
  const Engine = await load(cin("ab 甲", "ac 乙"));
  assert.equal(typed("a? ", Engine), "甲");
  assert.equal(typed("a?'", Engine), "乙");
});

test("Backspace over the wildcard returns to the plain code", () => {
  const session = new Session().type("a7?");
  session.press("Backspace");
  assert.deepEqual([session.marked, session.options.layoutDirection], ["人田", undefined]);
});

// ---- Symbols ----

test("= prompts, and a group of one commits at once", () => {
  const session = new Session().type("=");
  assert.deepEqual([session.marked, session.candidates], ["符", ""]);
  assert.equal(session.type(",").committed, "，");
  assert.equal(typed("= "), "　");
  assert.equal(typed("=="), "＝");
  assert.equal(typed("=?"), "？");
  assert.equal(typed("=:"), "：");
});

test("= prompts whatever code the engine still holds", () => {
  const session = new Session();
  session.engine.code = "a7o";
  assert.equal(session.type("={").candidates, "「」『』");
});

test("a symbol group lists vertically with names and picks like a code", () => {
  const session = new Session().type("={");
  assert.equal(session.candidates, "「」『』");
  assert.equal(session.options.layoutDirection, "vertical");
  assert.equal(session.options.handleIndexLabelKeys, false);
  assert.deepEqual(session.list[0], { candidate: "「", annotation: "左引號" });
  assert.equal(session.marked, "「");
  assert.equal(session.type("'").committed, "」");
  assert.equal(typed("={10 "), "「這");
});

test("digits and letters list their enclosed forms, whatever the case", () => {
  assert.equal(new Session().type("=1").candidates, "１①⑴㈠❶Ⅰⅰ");
  assert.equal(new Session().type("=9").candidates, "９⑨⑼㈨❾Ⅸⅸ");
  assert.equal(new Session().type("=0").candidates, "０⑩⑽㈩❿Ⅹⅹ⑪⑫⑳");
  assert.equal(new Session().type("=a").candidates, "Ａａ⒜ⓐⒶ");
  assert.equal(new Session().type("=Z").candidates, "Ｚｚ⒵ⓩⓏ");
});

test("every printable key has a group, each free of repeats", () => {
  for (let codePoint = 0x20; codePoint < 0x7f; codePoint++) {
    const key = String.fromCodePoint(codePoint);
    const session = new Session().type("=" + key);
    assert.equal(session.beeps, 0, key);
    const symbols = session.list.map((item) => item.candidate);
    assert.equal(new Set(symbols).size, symbols.length, key);
  }
});

test("symbols no font can show are left out", (context) => {
  context.after(() => { covered = () => true; });
  covered = (symbol) => symbol !== "」";
  assert.equal(new Session().type("={").candidates, "「『』");
  covered = () => false;
  const session = new Session().type("={");
  assert.deepEqual([session.beeps, session.marked], [1, "符"]);
});

test("Backspace steps back from a symbol group to the prompt, then out", () => {
  const session = new Session().type("={");
  session.press("Backspace");
  assert.deepEqual([session.marked, session.candidates, session.staged], ["符", "", ""]);
  session.press("Backspace");
  assert.equal(session.marked, "");
  const escaped = new Session().type("=");
  escaped.press("Escape");
  assert.equal(escaped.marked, "");
});

test("the prompt swallows shortcuts and named keys, and beeps for the unknown", () => {
  const session = new Session().type("=");
  assert.equal(session.press("c", { ctrlKey: true }), true);
  assert.equal(session.press("Enter"), true);
  assert.equal(session.beeps, 0);
  session.press("é", { code: "KeyE" });
  assert.deepEqual([session.beeps, session.marked], [1, "符"]);
});

// ---- Longer lists, from a table of the user's own ----

const LONG = [..."甲乙丙丁戊己庚辛壬癸子丑寅"];

test("a list past one page turns with Shift+arrows, and keys pick on that page", async () => {
  const Engine = await load(cin(...LONG.map((value) => `ab ${value}`)));
  for (const session of [new Session(Engine).type("ab"), unpreviewed("ab ", Engine)]) {
    assert.equal(session.press("ArrowRight", { shiftKey: true }), true);
    assert.equal(session.highlight, 10);
    session.press("ArrowLeft", { shiftKey: true });
    assert.equal(session.highlight, 0);
    session.press("ArrowRight", { shiftKey: true });
    session.type("]");
    assert.deepEqual([session.beeps, session.committed], [1, ""]);
    assert.equal(session.type("'").committed, "丑");
  }
  assert.equal(typed("ab ", Engine), "甲"); // Space turns pages for wildcards only
});

// ---- Reading a .cin ----

test("blanks, tabs, letter case, line ends and row order don't matter", async () => {
  const Engine = await load(
    "%cname x\r\n%keyname begin\r\nA 人\r\n%keyname end\r\n%selkey 123\r\n%chardef begin\r\n"
    + "AB   甲 \r\nzz\t乙\r\naB\t \t丙\r\nzz 丁\r\n%chardef end\r\nab 戊\r\n");
  assert.equal(new Session(Engine).type("ab").candidates, "甲丙");
  assert.equal(new Session(Engine).type("zz").candidates, "乙丁");
  assert.equal(new Session(Engine).type("a").candidates, "");
});

test("every %chardef block counts, and rows may be indented", async () => {
  const Engine = await load(
    "%chardef begin\n%chardef end\n  %chardef begin\nab 甲\n  ab 乙\n\tac 丙\n\t%chardef end\n"
    + "ab 外\n%chardef begin\nab 丁\n%chardef end\n");
  assert.equal(new Session(Engine).type("ab").candidates, "甲乙丁");
  assert.equal(new Session(Engine).type("ac").candidates, "丙");
});

test("%keyname ends a %chardef block left open", async () => {
  const Engine = await load("%chardef begin\nab 甲\n%O noise\n%keyname begin\na 人\n%keyname end\nb 乙\n");
  assert.equal(new Session(Engine).type("a").candidates, "");
  assert.equal(new Session(Engine).type("b").candidates, "");
  assert.equal(typed("ab ", Engine), "甲");
});

test("rows holding other keys are skipped", async () => {
  const Engine = await load(cin("# note", "=1 １", "' 號", "a' 甲", "ab 乙"));
  assert.equal(typed("ab ", Engine), "乙");
  assert.equal(typed("'", Engine), "，");
  assert.deepEqual(Engine.reverseLookup("甲"), []);
});

test("a * marking a representative code is no part of the value, and repeats count once", async () => {
  const Engine = await load(cin("ab *個", "ab 佪", "ac *", "ab 個"));
  assert.deepEqual(new Session(Engine).type("ab").list, ["個", "佪"]);
  assert.deepEqual(Engine.reverseLookup("個"), ["人馬"]);
  assert.equal(typed("ac ", Engine), "*");
});

test("a value may hold spaces, or be a full-width space", async () => {
  const Engine = await load(cin("ab World Trade Organization", "ac 　"));
  assert.equal(typed("ab ", Engine), "World Trade Organization");
  assert.equal(typed("ac ", Engine), "　");
});

test("the longest code sets the limit, four at least", async () => {
  const phrases = await load(cin("aejxo 仁愛路"));
  assert.equal(typed("aejxo ", phrases), "仁愛路");
  const short = await load(cin("ab 甲"));
  assert.equal(new Session(short).type("aaaaa").marked, "人人人人");
});

test("a table without %chardef end is read to its end", async () => {
  const Engine = await load("%chardef begin\nab 甲\n");
  assert.equal(typed("ab ", Engine), "甲");
});

test("a table that can't be used says so on a root key", async () => {
  for (const table of [new Error("not found"), "", "%chardef begin\n%chardef end\n", cin("=1 １")]) {
    errors.length = 0;
    const Engine = await load(table);
    assert.match(errors[0], /^Dayi\.cin load failed: /);
    const session = new Session(Engine);
    assert.equal(session.press("a"), true);
    assert.deepEqual([session.message, session.marked], ["無法讀取 Dayi.cin", ""]);
    assert.equal(session.type("'={'").committed, "，」");
    await assert.rejects(Engine.prepareReverseLookup());
  }
  navigator.languages = ["en-US"];
  const session = new Session(await load(new Error("not found"))).type("?");
  assert.equal(session.message, "Couldn't read Dayi.cin");
  navigator.languages = ["zh-TW", "en"];
});

// ---- Reverse lookup ----

test("reverse lookup lists every code as roots, shorter ones first", () => {
  assert.deepEqual(RealEngine.reverseLookup("我"), ["禾王", "禾手王"]);
  assert.deepEqual(RealEngine.reverseLookup("的"), ["竹舟", "竹日舟", "竹日馬舟"]);
  assert.deepEqual(RealEngine.reverseLookup("A"), []);
});

test("reverse lookup skips phrases and is dropped between sessions", async () => {
  const Engine = await load(cin("ab 詞語", "ac 𰟭", "ad 葛\u{E0100}"));
  assert.deepEqual(Engine.reverseLookup("詞語"), []);
  assert.deepEqual(Engine.reverseLookup("𰟭"), ["人鹿"]);
  assert.deepEqual(Engine.reverseLookup("葛\u{E0100}"), ["人日"]);
  Engine.endReverseLookup();
  assert.deepEqual(Engine.reverseLookup("𰟭"), []);
  await Engine.prepareReverseLookup();
  assert.deepEqual(Engine.reverseLookup("𰟭"), ["人鹿"]);
});

// ---- Host callbacks ----

test("a pick stays as marked text for associated mode, unstaged", () => {
  const session = unpreviewed("a7o ");
  const { event, queue } = session.event({ candidate: "個" });
  assert.equal(session.engine.candidateConfirmed(event), false);
  assert.deepEqual(queue, [["updateMarkedText", ["個", { staged: 0 }]]]);
  assert.equal(session.engine.selecting, false);
});

test("an associated pick keeps the held text, and an empty confirm commits it", () => {
  const session = new Session();
  const { event, queue } = session.event({ candidate: "人", isAssociating: true });
  assert.equal(session.engine.candidateConfirmed(event), false);
  assert.deepEqual(queue, []);
  assert.equal(session.engine.candidateConfirmed({ candidate: "", isAssociating: true }), false);
  assert.equal(session.engine.candidateConfirmed({ candidate: "", isAssociating: false }), true);
});

test("in associated mode only the paging keys are the engine's", () => {
  const session = new Session();
  const window = { isVisible: true, pageStart: 0, pageEnd: 10 };
  const paging = session.event({ key: "ArrowRight", shiftKey: true, candidateWindow: window });
  assert.equal(session.engine.handleAssociatedKey(paging.event), true);
  assert.deepEqual(paging.queue, [["navigateCandidates", ["pageForward"]]]);
  const root = session.event({ ...keyFields("a"), candidateWindow: window });
  assert.equal(session.engine.handleAssociatedKey(root.event), false);
});
