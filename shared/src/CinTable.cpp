#include "MacishType/CinTable.h"

#include <algorithm>
#include <numeric>
#include <system_error>
#include <utility>

#include "MacishType/IndexLabels.h"
#include "MacishType/TableFile.h"
#include "MacishType/Utf8.h"

namespace MacishType {

namespace {

constexpr std::uintmax_t kMaxFileSize = 256 * 1024 * 1024;
constexpr char kTooLarge[] = "the table is larger than 256 MB";
constexpr std::string_view kDefaultIndexLabels = "123456789";

bool isBlank(char byte) { return byte == ' ' || byte == '\t'; }

bool isAscii(char byte) { return static_cast<unsigned char>(byte) < 0x80; }

char asciiLower(char byte) {
    return byte >= 'A' && byte <= 'Z' ? static_cast<char>(byte + 32) : byte;
}

std::string asciiLowered(std::string_view text) {
    std::string lowered(text);
    for (char &byte : lowered) {
        byte = asciiLower(byte);
    }
    return lowered;
}

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && isBlank(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && isBlank(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

// The first blank-separated token of `text`, which starts with no blank, and
// what follows it past the blanks after it.
std::pair<std::string_view, std::string_view>
splitToken(std::string_view text) {
    size_t end = 0;
    while (end < text.size() && !isBlank(text[end])) {
        end++;
    }
    std::string_view rest = text.substr(end);
    while (!rest.empty() && isBlank(rest.front())) {
        rest.remove_prefix(1);
    }
    return {text.substr(0, end), rest};
}

// Calls `visit` with each code point of `text`, which is valid UTF-8.
template <typename Visit>
void forEachCharacter(std::string_view text, Visit visit) {
    while (!text.empty()) {
        size_t length =
            std::min(utf8SequenceLength(static_cast<uint8_t>(text.front())),
                     text.size());
        visit(text.substr(0, length));
        text.remove_prefix(length);
    }
}

// The labels a %selkey value gives the window.
std::string indexLabelsFor(std::string_view selkey) {
    std::string labels;
    for (char key : selkey) {
        if (isValidIndexLabel(key) &&
            labels.size() < static_cast<size_t>(kMaxPageSize)) {
            labels += key;
        }
    }
    return labels.empty() ? std::string(kDefaultIndexLabels) : labels;
}

// Shaped like the language part of a multi-language name: zh, zh_TW,
// zh-hant.
bool isLanguageTag(std::string_view text) {
    if (text.size() < 2 || text.size() > 12 ||
        !(text[0] >= 'a' && text[0] <= 'z')) {
        return false;
    }
    return std::all_of(text.begin(), text.end(), [](char byte) {
        return (byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9') ||
               byte == '-' || byte == '_';
    });
}

std::optional<CinTable> failed(std::string *error, std::string reason) {
    if (error != nullptr) {
        *error = std::move(reason);
    }
    return std::nullopt;
}

} // namespace

std::optional<CinTable> CinTable::load(const std::filesystem::path &path,
                                       std::string *error) {
    std::error_code errorCode;
    std::uintmax_t size = std::filesystem::file_size(path, errorCode);
    if (errorCode) {
        return failed(error, "the table cannot be read: " +
                                 errorCode.message());
    }
    if (size > kMaxFileSize) {
        return failed(error, kTooLarge);
    }
    auto contents = readFileBytes(path);
    if (!contents) {
        return failed(error, "the table cannot be read");
    }
    return parse(std::move(*contents), error);
}

std::optional<CinTable> CinTable::parse(std::string contents,
                                        std::string *error) {
    if (contents.size() > kMaxFileSize) {
        return failed(error, kTooLarge);
    }
    contents.erase(0, utf8BomLength(contents));
    if (!isStrictUtf8(contents)) {
        return failed(error, "the table is not UTF-8");
    }

    CinTable table;
    table.buffer_ = std::move(contents);
    std::string &buffer = table.buffer_;
    auto offset = [&buffer](const char *position) {
        return static_cast<uint32_t>(position - buffer.data());
    };
    enum class Section { None, Keyname, Chardef };
    Section section = Section::None;
    std::string_view selkey;
    // Keyname rows in file order, normalized once the scan has seen whether
    // %keep_key_case is anywhere in the file.
    std::vector<std::pair<std::string_view, std::string_view>> roots;

    std::string_view rest(buffer);
    while (!rest.empty()) {
        size_t newline = rest.find('\n');
        std::string_view line = rest.substr(0, newline);
        rest.remove_prefix(newline == std::string_view::npos ? rest.size()
                                                             : newline + 1);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        line = trimmed(line);
        if (line.empty() || line.front() == '#') {
            continue;
        }
        auto [first, tail] = splitToken(line);

        // Directives inside a block are noise (%O, %0.), never rows; only
        // the block boundaries count there.
        if (first.front() == '%') {
            bool begins = splitToken(tail).first == "begin";
            if (first == "%keyname") {
                section = begins ? Section::Keyname : Section::None;
            } else if (first == "%chardef") {
                section = begins ? Section::Chardef : Section::None;
            } else if (section != Section::None) {
                continue;
            } else if (first == "%ename") {
                table.ename_ = resolveCinName(tail);
            } else if (first == "%cname") {
                table.cname_ = tail;
            } else if (first == "%selkey") {
                selkey = tail;
            } else if (first == "%endkey") {
                forEachCharacter(tail, [&table](std::string_view character) {
                    table.endKeys_.emplace(character);
                });
            } else if (first == "%keep_key_case") {
                table.keepKeyCase_ = true;
            }
            continue;
        }

        if (section == Section::Keyname) {
            std::string_view root = splitToken(tail).first;
            if (!root.empty()) {
                roots.emplace_back(first, root);
            }
        } else if (section == Section::Chardef && !tail.empty()) {
            // A leading '*' before more text marks a representative code;
            // alone, it is the candidate. Only blanks are trimmed: a
            // full-width space can be a real candidate.
            std::string_view value = tail;
            if (value.front() == '*' && value.size() > 1) {
                value.remove_prefix(1);
            }
            table.entries_.push_back(
                {offset(first.data()), offset(first.data() + first.size()),
                 offset(value.data()), offset(value.data() + value.size())});
            table.maxCodeLength_ = std::max(table.maxCodeLength_, first.size());
        }
    }

    if (table.entries_.empty()) {
        return failed(error, "the table has no chardef rows");
    }
    for (const Entry &entry : table.entries_) {
        for (uint32_t position = entry.codeStart; position < entry.codeEnd;
             position++) {
            if (!table.keepKeyCase_) {
                buffer[position] = asciiLower(buffer[position]);
            }
            if (isAscii(buffer[position])) {
                table.codeKeys_.set(
                    static_cast<unsigned char>(buffer[position]));
            }
        }
    }
    for (const auto &[key, root] : roots) {
        table.roots_[table.normalize(key)] = std::string(root);
    }
    auto byCode = [&table](const Entry &lhs, const Entry &rhs) {
        int order = table.codeOf(lhs).compare(table.codeOf(rhs));
        return order != 0 ? order < 0 : lhs.codeStart < rhs.codeStart;
    };
    // Many tables list their rows in code order already.
    if (!std::is_sorted(table.entries_.begin(), table.entries_.end(),
                        byCode)) {
        std::sort(table.entries_.begin(), table.entries_.end(), byCode);
    }
    for (const Entry &entry : table.entries_) {
        char lead = buffer[entry.codeStart];
        if (isAscii(lead) && (table.leadingCodeKeys_.empty() ||
                              table.leadingCodeKeys_.back() != lead)) {
            table.leadingCodeKeys_ += lead;
        }
    }

    table.indexLabels_ = indexLabelsFor(selkey);
    table.previewable_ = table.computePreviewable();
    return table;
}

std::string CinTable::normalize(std::string_view code) const {
    return keepKeyCase_ ? std::string(code) : asciiLowered(code);
}

std::vector<std::string> CinTable::lookup(std::string_view code) const {
    std::string key = normalize(code);
    std::vector<std::string> candidates;
    for (size_t row = lowerBound(key);
         row < entries_.size() && codeOf(entries_[row]) == key; row++) {
        candidates.emplace_back(valueOf(entries_[row]));
    }
    return candidates;
}

std::string CinTable::rootDisplay(std::string_view code) const {
    std::string display;
    forEachCharacter(normalize(code), [this, &display](
                                          std::string_view character) {
        auto root = roots_.find(character);
        display += root != roots_.end() ? std::string_view(root->second)
                                        : character;
    });
    return display;
}

bool CinTable::isEndKey(std::string_view character) const {
    return endKeys_.contains(character);
}

bool CinTable::isCodeKey(std::string_view character) const {
    if (character.size() != 1 || !isAscii(character[0])) {
        return false;
    }
    char key = keepKeyCase_ ? character[0] : asciiLower(character[0]);
    return codeKeys_.test(static_cast<unsigned char>(key));
}

size_t CinTable::lowerBound(std::string_view code) const {
    auto found = std::lower_bound(
        entries_.begin(), entries_.end(), code,
        [this](const Entry &entry, std::string_view wanted) {
            return codeOf(entry) < wanted;
        });
    return static_cast<size_t>(found - entries_.begin());
}

// Probed with the labels the window selects with, exactly as typed: a label
// the table folds to another key (an uppercase one when case folds) leaves
// that key to the code, and a label in no code can extend none. Only a code
// that is a proper prefix of the next distinct code can be extended into
// another, so only those are probed.
bool CinTable::computePreviewable() const {
    std::string labels;
    for (char label : indexLabels_) {
        if (codeKeys_.test(static_cast<unsigned char>(label))) {
            labels += label;
        }
    }
    if (labels.empty()) {
        return true;
    }
    size_t row = 0;
    while (row < entries_.size()) {
        std::string_view current = codeOf(entries_[row]);
        size_t next = row + 1;
        while (next < entries_.size() && codeOf(entries_[next]) == current) {
            next++;
        }
        if (next < entries_.size() &&
            codeOf(entries_[next]).starts_with(current)) {
            for (char label : labels) {
                std::string probe = std::string(current) + label;
                size_t found = lowerBound(probe);
                if (found < entries_.size() &&
                    codeOf(entries_[found]).starts_with(probe)) {
                    return false;
                }
            }
        }
        row = next;
    }
    return true;
}

void CinTable::buildValueIndex() {
    if (!valueRows_.empty()) {
        return;
    }
    // Each value's first eight bytes as one integer, so most comparisons in
    // the sort touch no buffer.
    std::vector<uint64_t> prefixes(entries_.size());
    for (size_t row = 0; row < entries_.size(); row++) {
        std::string_view value = valueOf(entries_[row]);
        uint64_t prefix = 0;
        for (size_t position = 0; position < 8; position++) {
            prefix <<= 8;
            if (position < value.size()) {
                prefix |= static_cast<unsigned char>(value[position]);
            }
        }
        prefixes[row] = prefix;
    }
    valueRows_.resize(entries_.size());
    std::iota(valueRows_.begin(), valueRows_.end(), 0);
    std::sort(valueRows_.begin(), valueRows_.end(),
              [&](uint32_t lhs, uint32_t rhs) {
                  if (prefixes[lhs] != prefixes[rhs]) {
                      return prefixes[lhs] < prefixes[rhs];
                  }
                  int order = valueOf(entries_[lhs])
                                  .compare(valueOf(entries_[rhs]));
                  return order != 0 ? order < 0 : lhs < rhs;
              });
}

void CinTable::releaseValueIndex() {
    valueRows_.clear();
    valueRows_.shrink_to_fit();
}

std::vector<std::string> CinTable::codesFor(std::string_view value) const {
    auto row = std::lower_bound(
        valueRows_.begin(), valueRows_.end(), value,
        [this](uint32_t candidate, std::string_view wanted) {
            return valueOf(entries_[candidate]) < wanted;
        });
    std::vector<std::string> codes;
    for (; row != valueRows_.end() && valueOf(entries_[*row]) == value;
         ++row) {
        codes.emplace_back(codeOf(entries_[*row]));
    }
    return codes;
}

std::string resolveCinName(std::string_view value) {
    if (value.find(';') == std::string_view::npos) {
        return std::string(value);
    }
    std::vector<std::pair<std::string, std::string_view>> names;
    std::string_view remaining = value;
    while (!remaining.empty()) {
        size_t separator = remaining.find(';');
        std::string_view part = remaining.substr(0, separator);
        remaining.remove_prefix(separator == std::string_view::npos
                                    ? remaining.size()
                                    : separator + 1);
        size_t colon = part.rfind(':');
        if (colon == std::string_view::npos) {
            continue;
        }
        std::string_view name = trimmed(part.substr(0, colon));
        std::string language = asciiLowered(trimmed(part.substr(colon + 1)));
        if (!name.empty() && isLanguageTag(language)) {
            names.emplace_back(std::move(language), name);
        }
    }
    if (names.empty()) {
        return std::string(value);
    }
    for (std::string_view preferred :
         {"zh-hant", "zh_hant", "zh-tw", "zh_tw", "zh", "en"}) {
        for (const auto &[language, name] : names) {
            if (language == preferred) {
                return std::string(name);
            }
        }
    }
    return std::string(names.front().second);
}

} // namespace MacishType
