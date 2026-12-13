#pragma once

#include <bitset>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace MacishType {

// A parsed .cin input table: the code-to-candidate rows of its chardef
// block, the display roots of its keyname block, and the directives a
// generic table engine needs (%selkey, %endkey, %keep_key_case, and the
// names). Directives no real-world table depends on are ignored.
//
// The file stays one byte buffer, with the rows as byte ranges into it
// sorted by code, so even a table of hundreds of thousands of rows loads
// without an allocation per row.
class CinTable {
public:
    // nullopt, with `error` saying why, when the file cannot be read, is
    // larger than 256 MB, is not UTF-8, or has no chardef row.
    static std::optional<CinTable> load(const std::filesystem::path &path,
                                        std::string *error = nullptr);
    // The same over a file's contents, a leading BOM included.
    static std::optional<CinTable> parse(std::string contents,
                                         std::string *error = nullptr);

    // %ename resolved to one name (see resolveCinName), and %cname; empty
    // when absent.
    const std::string &ename() const { return ename_; }
    const std::string &cname() const { return cname_; }
    // %intended_language, a MacishType directive: the table's language in
    // the form a manifest's intendedLanguage takes, trimmed as one is; empty
    // when absent.
    const std::string &intendedLanguage() const { return intendedLanguage_; }
    // The longest code in bytes: how long a typed code can grow.
    size_t maxCodeLength() const { return maxCodeLength_; }
    // Whether no index label can extend a code that has candidates into the
    // prefix of another code: then a label key pressed while candidates show
    // can only mean a selection, and candidates can show as the code is
    // typed.
    bool isPreviewable() const { return previewable_; }
    // The candidate window's labels: the %selkey keys that are valid index
    // labels, as many as a page takes, or "123456789" when there are none.
    // The page holds as many candidates as there are labels.
    const std::string &indexLabels() const { return indexLabels_; }
    int pageSize() const { return static_cast<int>(indexLabels_.size()); }
    // The ASCII characters some code begins with, each once, in byte order.
    const std::string &leadingCodeKeys() const { return leadingCodeKeys_; }

    // `code` as the rows spell it: ASCII letters lowercased unless the table
    // keeps the case of codes (%keep_key_case).
    std::string normalize(std::string_view code) const;
    // The candidates of `code`, in file order.
    std::vector<std::string> lookup(std::string_view code) const;
    // The keyname roots of `code`, a character with no root as itself.
    std::string rootDisplay(std::string_view code) const;
    // Whether `character` is one of %endkey's: typed at the end of a code,
    // it composes the code as Space would.
    bool isEndKey(std::string_view character) const;
    // Whether `character` occurs in some code, so it types code rather than
    // passing through.
    bool isCodeKey(std::string_view character) const;

    // value -> codes, for Find Input Code: the rows ordered by value and
    // searched by bisection, four bytes a row, built on demand.
    void buildValueIndex();
    void releaseValueIndex();
    // The (normalized) codes whose candidate is exactly `value`, in code
    // order; empty while the value index is not built.
    std::vector<std::string> codesFor(std::string_view value) const;

private:
    struct Entry {
        uint32_t codeStart;
        uint32_t codeEnd;
        uint32_t valueStart;
        uint32_t valueEnd;
    };

    CinTable() = default;

    std::string_view codeOf(const Entry &entry) const {
        return {buffer_.data() + entry.codeStart,
                entry.codeEnd - entry.codeStart};
    }
    std::string_view valueOf(const Entry &entry) const {
        return {buffer_.data() + entry.valueStart,
                entry.valueEnd - entry.valueStart};
    }
    // The first row whose code is not less than `code`.
    size_t lowerBound(std::string_view code) const;
    bool computePreviewable() const;

    std::string buffer_;
    // Sorted by code bytes; rows of one code keep their file order.
    std::vector<Entry> entries_;
    // The value index: rows sorted by value.
    std::vector<uint32_t> valueRows_;
    std::string ename_;
    std::string cname_;
    std::string intendedLanguage_;
    std::string indexLabels_;
    std::string leadingCodeKeys_;
    std::set<std::string, std::less<>> endKeys_;
    std::map<std::string, std::string, std::less<>> roots_;
    std::bitset<128> codeKeys_;
    size_t maxCodeLength_ = 0;
    bool keepKeyCase_ = false;
    bool previewable_ = true;
};

// A multi-language %ename value (`Name:en;名:zh;…`, told apart by its ';'
// and language-shaped suffixes) resolved to one name: Traditional Chinese
// first, then Chinese, then English, else the first entry. Any other value
// is the name itself.
std::string resolveCinName(std::string_view value);

} // namespace MacishType
