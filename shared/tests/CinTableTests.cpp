// Self-test for the .cin table parser: its directives and blocks, lookups,
// preview safety, the value index, and the checks a table must pass to load.

#include <filesystem>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

#include "Checks.h"
#include "ScratchDir.h"
#include "MacishType/CinTable.h"

using MacishType::CinTable;
using MacishType::resolveCinName;

namespace {

// The rows of `chardef` wrapped in a chardef block, after `header` lines.
std::string table(const std::string &header, const std::string &chardef) {
    return header + "%chardef begin\n" + chardef + "%chardef end\n";
}

std::optional<CinTable> parsed(const std::string &contents) {
    return CinTable::parse(contents);
}

std::vector<std::string> list(std::initializer_list<const char *> items) {
    return std::vector<std::string>(items.begin(), items.end());
}

void testDirectivesAndBlocks(Checks &checks) {
    auto alpha = parsed(table("# leading comment\n"
                              "%ename Alpha\n"
                              "%cname 甲表\n"
                              "%selkey asdf\n"
                              "%endkey ;'\n"
                              "%keyname begin\n"
                              "a 日\n"
                              "b 月\n"
                              "%keyname end\n",
                              "a 一\n"
                              "ab 二\n"));
    checks.expect(alpha.has_value(), "a table with a chardef row loads");
    if (alpha) {
        checks.expect(alpha->ename() == "Alpha" && alpha->cname() == "甲表",
                      "%ename and %cname name the table");
        checks.expect(alpha->indexLabels() == "asdf" &&
                          alpha->pageSize() == 4,
                      "%selkey gives the labels and the page size");
        checks.expect(alpha->isEndKey(";") && alpha->isEndKey("'") &&
                          !alpha->isEndKey("a"),
                      "%endkey lists the end keys");
        checks.expect(alpha->rootDisplay("ab") == "日月" &&
                          alpha->rootDisplay("ax") == "日x",
                      "keyname roots display, a key without one as itself");
        checks.expect(alpha->maxCodeLength() == 2,
                      "the longest code bounds a typed code");
        checks.expect(alpha->isCodeKey("a") && alpha->isCodeKey("b") &&
                          !alpha->isCodeKey("z"),
                      "code keys are the characters of the codes");
    }

    auto plain = parsed(table("", "a 一\n"));
    checks.expect(plain && plain->indexLabels() == "123456789" &&
                      plain->pageSize() == 9,
                  "without %selkey the labels are 1 to 9");

    auto leading = parsed(table("", "fan1 分\nfan2 焚\nBa 八\n"));
    checks.expect(leading && leading->leadingCodeKeys() == "bf" &&
                      leading->isCodeKey("1") && leading->isCodeKey("2"),
                  "only the first characters of codes are leading keys");

    auto inside = parsed("%chardef begin\n%selkey asdf\na 一\n%chardef end\n");
    checks.expect(inside && inside->indexLabels() == "123456789" &&
                      inside->lookup("%selkey").empty(),
                  "a directive inside chardef is neither a directive nor a "
                  "row");

    auto unknown = parsed(table("%gen_inp\n%space_style 4\n", "a 一\n"));
    checks.expect(unknown && unknown->lookup("a") == list({"一"}),
                  "unknown directives are ignored");
}

void testCodes(Checks &checks) {
    auto folded = parsed(table("", "AB 一\n"));
    checks.expect(folded && folded->lookup("ab") == list({"一"}) &&
                      folded->lookup("AB") == list({"一"}),
                  "codes fold to lowercase");
    auto kept = parsed(table("%keep_key_case\n", "Ab 一\nab 二\n"));
    checks.expect(kept && kept->lookup("Ab") == list({"一"}) &&
                      kept->lookup("ab") == list({"二"}),
                  "%keep_key_case keeps the case of codes");
    auto keptLate = parsed("%keyname begin\nA 日\n%keyname end\n" +
                           table("", "A 一\n") + "%keep_key_case\n");
    checks.expect(keptLate && keptLate->lookup("A") == list({"一"}) &&
                      keptLate->lookup("a").empty() &&
                      keptLate->rootDisplay("A") == "日",
                  "%keep_key_case after the blocks still keeps their case");

    auto duplicates = parsed(table("", "aa 一\naa 二\nab 三\n"));
    checks.expect(duplicates &&
                      duplicates->lookup("aa") == list({"一", "二"}) &&
                      duplicates->lookup("ac").empty(),
                  "rows of one code keep their file order");

    auto marked = parsed(table("", "aa *一\nx *\ny **\n"));
    checks.expect(marked && marked->lookup("aa") == list({"一"}),
                  "a leading representative marker is stripped");
    checks.expect(marked && marked->lookup("x") == list({"*"}) &&
                      marked->lookup("y") == list({"*"}),
                  "an asterisk with nothing after it is the candidate");

    auto space = parsed(table("", "sp \xE3\x80\x80\n"));
    checks.expect(space && space->lookup("sp") == list({"\xE3\x80\x80"}),
                  "a full-width space survives as a candidate");
}

void testNames(Checks &checks) {
    auto multilingual = parsed(table("%ename Alpha:en;甲:zh;\n", "a 一\n"));
    checks.expect(multilingual && multilingual->ename() == "甲",
                  "a multi-language %ename resolves to Chinese");
    checks.expect(resolveCinName("Alpha:en;甲:zh_TW;乙:zh;") == "甲",
                  "Traditional Chinese wins over Chinese");
    checks.expect(resolveCinName("Alpha:en;Beta:fr;") == "Alpha",
                  "English wins over the rest");
    checks.expect(resolveCinName("Foo: Bar") == "Foo: Bar" &&
                      resolveCinName("http://x") == "http://x",
                  "a name with a colon but no ';' is the name itself");
    checks.expect(resolveCinName("Note: see this;") == "Note: see this;",
                  "a suffix that is no language keeps the whole value");
}

void testIntendedLanguage(Checks &checks) {
    auto header = parsed(table("%intended_language zh-Hant\n", "a 一\n"));
    checks.expect(header && header->intendedLanguage() == "zh-Hant",
                  "%intended_language names the table's language");
    auto trailing = parsed(table("", "a 一\n") +
                           "%intended_language \xE3\x80\x80ja\xE3\x80\x80\n");
    checks.expect(trailing && trailing->intendedLanguage() == "ja",
                  "after %chardef end it still counts, trimmed");
}

void testLoading(Checks &checks) {
    ScratchDir scratch;
    checks.expect(!scratch.path().empty(), "a scratch directory exists");
    checks.expect(!parsed("%ename Alpha\n%keyname begin\na 日\n%keyname end\n"),
                  "a table without chardef rows fails to load");
    std::string error;
    checks.expect(!CinTable::load(scratch.path() / "missing.cin", &error) &&
                      !error.empty(),
                  "a missing file fails to load, saying why");

    std::string lines =
        "%ename Alpha\n%selkey asdf\n%chardef begin\na 一\nab 二\n"
        "%chardef end\n";
    std::string crlf;
    for (char byte : lines) {
        if (byte == '\n') {
            crlf += '\r';
        }
        crlf += byte;
    }
    auto lf = parsed(lines);
    auto cr = parsed(crlf);
    checks.expect(lf && cr && lf->ename() == cr->ename() &&
                      lf->indexLabels() == cr->indexLabels() &&
                      lf->lookup("a") == cr->lookup("a") &&
                      lf->lookup("ab") == cr->lookup("ab") &&
                      lf->maxCodeLength() == cr->maxCodeLength(),
                  "CRLF parses like LF");

    auto bom = parsed("\xEF\xBB\xBF%ename Alpha\n" + table("", "a 一\n"));
    checks.expect(bom && bom->ename() == "Alpha",
                  "a leading BOM leaves the first directive readable");

    error.clear();
    checks.expect(!CinTable::parse(table("", "a \xB1\xE3\n"), &error) &&
                      error.find("UTF-8") != std::string::npos,
                  "a table that is not UTF-8 fails to load, saying so");

    auto path = scratch.path() / "table.cin";
    writeFile(path, table("", "a 一\n"));
    auto loaded = CinTable::load(path);
    checks.expect(loaded && loaded->lookup("a") == list({"一"}),
                  "a table loads from a file");
}

void testPreview(Checks &checks) {
    auto extendsByLetter = parsed(table("", "a 一\nab 二\n"));
    checks.expect(extendsByLetter && extendsByLetter->isPreviewable(),
                  "a code extended by a letter stays previewable");
    auto extendsByLabel = parsed(table("", "a 一\na1 二\n"));
    checks.expect(extendsByLabel && !extendsByLabel->isPreviewable(),
                  "a code a label extends is not previewable");
    auto prefixByLabel = parsed(table("", "a 一\na12 二\n"));
    checks.expect(prefixByLabel && !prefixByLabel->isPreviewable(),
                  "a label leading into a longer code breaks preview");
    auto letterKeys = parsed(table("%selkey xyz\n", "a 一\nax 二\n"));
    auto digitKeys = parsed(table("%selkey 123\n", "a 一\nax 二\n"));
    checks.expect(letterKeys && !letterKeys->isPreviewable() && digitKeys &&
                      digitKeys->isPreviewable(),
                  "previewability follows the selection keys");
    // Full-width digits are no labels, so the window falls back to 1 to 9.
    auto fallbackLabels =
        parsed(table("%selkey \xEF\xBC\x91\xEF\xBC\x92\xEF\xBC\x93\n",
                     "a 一\na1 二\n"));
    checks.expect(fallbackLabels &&
                      fallbackLabels->indexLabels() == "123456789" &&
                      !fallbackLabels->isPreviewable(),
                  "previewability follows the labels the window uses");
    // The window takes a label only as typed: Shift+A selects while a bare a
    // still types the folded code.
    auto foldedLabels = parsed(table("%selkey ASD\n", "x 一\nxa 二\n"));
    auto keptLabels =
        parsed(table("%keep_key_case\n%selkey ASD\n", "x 一\nxA 二\n"));
    checks.expect(foldedLabels && foldedLabels->isPreviewable() &&
                      keptLabels && !keptLabels->isPreviewable(),
                  "an uppercase label blocks only a code that keeps case");
}

void testValueIndex(Checks &checks) {
    auto ordered = parsed(table("", "d 一\na 二\nb 一\nc 三\nd 一\n"));
    checks.expect(ordered.has_value(), "the value index table loads");
    if (ordered) {
        checks.expect(ordered->codesFor("一").empty(),
                      "an unbuilt value index answers nothing");
        ordered->buildValueIndex();
        checks.expect(ordered->codesFor("一") == list({"b", "d", "d"}) &&
                          ordered->codesFor("二") == list({"a"}) &&
                          ordered->codesFor("四").empty(),
                      "the value index gives every code in code order");
        ordered->releaseValueIndex();
        checks.expect(ordered->codesFor("一").empty(),
                      "a released value index answers nothing");
    }
    auto whole = parsed(table("", "a 一二\nb 一\n"));
    checks.expect(whole.has_value(), "the whole-value table loads");
    if (whole) {
        whole->buildValueIndex();
        checks.expect(whole->codesFor("一") == list({"b"}) &&
                          whole->codesFor("一二") == list({"a"}) &&
                          whole->codesFor("二").empty(),
                      "the value index matches whole values only");
    }
    auto pastPrefix =
        parsed(table("", "a 一二三五\nb 一二三四\nc 一二三五\n"));
    checks.expect(pastPrefix.has_value(), "the long-value table loads");
    if (pastPrefix) {
        pastPrefix->buildValueIndex();
        checks.expect(pastPrefix->codesFor("一二三四") == list({"b"}) &&
                          pastPrefix->codesFor("一二三五") ==
                              list({"a", "c"}) &&
                          pastPrefix->codesFor("一二三").empty(),
                      "the value index orders past the eight-byte prefix");
    }
    auto exact = parsed(table("", "a \xE5\x85\x80\nb \xEF\xA8\x8C\n"));
    checks.expect(exact.has_value(), "the code point table loads");
    if (exact) {
        exact->buildValueIndex();
        checks.expect(exact->codesFor("\xE5\x85\x80") == list({"a"}) &&
                          exact->codesFor("\xEF\xA8\x8C") == list({"b"}),
                      "the value index matches exact code points");
    }
    auto normalized = parsed(table("", "AB *一\n"));
    checks.expect(normalized.has_value(), "the normalized table loads");
    if (normalized) {
        normalized->buildValueIndex();
        checks.expect(normalized->codesFor("一") == list({"ab"}),
                      "the value index gives normalized codes");
    }
}

} // namespace

void testCinTables(Checks &checks) {
    testDirectivesAndBlocks(checks);
    testCodes(checks);
    testNames(checks);
    testIntendedLanguage(checks);
    testLoading(checks);
    testPreview(checks);
    testValueIndex(checks);
}
