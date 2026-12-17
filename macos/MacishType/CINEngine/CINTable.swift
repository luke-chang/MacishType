import Foundation
import OSLog

/// Parsed CIN table: keyname (display roots), chardef (code → candidates),
/// and the directives a generic table-based engine needs. Follows the de facto
/// cin format plus MacishType's own `%intended_language`; directives no
/// real-world table depends on are ignored.
///
/// `nonisolated` (the project defaults to main-actor isolation): this is
/// immutable parsed data with no shared mutable state, so it can be built and
/// queried from any context — e.g. the nonisolated file-picker validator.
nonisolated final class CINTable: Sendable {
    /// Display names (informational; the input-menu name comes from Info.plist).
    /// `ename` is resolved from the possibly multi-language inline `%ename`
    /// value (`Name:en;名:zh;…`) for the app's locale.
    let ename: String?
    let cname: String?

    /// `%intended_language`: the table's language, in the form a manifest's
    /// `intendedLanguage` takes.
    let intendedLanguage: String?

    /// Keys that, once appended, immediately compose (act like Space).
    let endkey: Set<Character>

    /// When true (the bare %keep_key_case directive is present), codes keep
    /// upper/lower distinction; otherwise input is lowercased.
    let keepKeyCase: Bool

    /// Longest valid chardef code length — the input cap. Derived from the
    /// table (cin has no max-length directive), measured after noise lines
    /// are skipped.
    let maxCodeLength: Int

    /// True when live preview is unambiguous: no complete code `c` exists
    /// such that `c` plus an index label is a prefix of some code. When true,
    /// a label key pressed at a candidate-bearing code can only ever mean
    /// selection, never extension.
    let isPreviewable: Bool

    /// Candidate-window selection labels — the %selkey characters that are
    /// valid labels, as many as a page takes, or "123456789" when there are
    /// none.
    let indexLabels: String
    var pageSize: Int { indexLabels.count }

    /// keyname mapping — display only. May not enumerate every input key
    /// (some tables use code chars absent from keyname), so it is never used
    /// to decide what counts as an input key; `codeKeys` does that.
    private let keyToRoot: [Character: String]

    /// Distinct (normalized) ASCII characters used in any chardef code — the
    /// table's input alphabet.
    private let codeKeys: Set<Character>

    /// Distinct (normalized) ASCII characters that begin any chardef code —
    /// the keys that can start a new composition.
    let leadingCodeKeys: Set<Character>

    /// The chardef rows, over the raw file bytes. Codes are lowercased in place
    /// when `keepKeyCase` is false; everything else is untouched.
    let rows: ByteRangeTable

    private static let maxFileSize = 256 * 1024 * 1024

    /// nil, with the reason logged, when the file is not a usable table.
    init?(contentsOf url: URL) {
        func logFailure(_ reason: String) {
            Logger.inputEngine.error(
                "CIN table \(url.lastPathComponent, privacy: .public) failed to load: \(reason, privacy: .public)")
        }

        var buf: [UInt8]
        do {
            buf = try [UInt8](contentsOf: url, maxSize: Self.maxFileSize)
        } catch {
            logFailure(String(describing: error))
            return nil
        }
        guard String(bytes: buf, encoding: .utf8) != nil else {
            logFailure("it is not UTF-8")
            return nil
        }

        enum Section { case none, keyname, chardef }
        var section = Section.none

        var ename: String?
        var cname: String?
        var intendedLanguage: String?
        var selkey = ""
        var endkeyChars = Set<Character>()
        var keepCase = false
        // Normalized once the scan has seen whether %keep_key_case is anywhere
        // in the file, as the codes are.
        var roots: [(key: Character, root: String)] = []
        var entries: [ByteRangeTable.Entry] = []
        entries.reserveCapacity(buf.lineCount)
        var maxLength = 0
        var codeKeyBytes = Set<UInt8>()
        var leadingCodeKeyBytes = Set<UInt8>()

        buf.withUnsafeMutableBufferPointer { p in
            let n = p.count
            var i = p.starts(with: byteOrderMark) ? byteOrderMark.count : 0
            while i < n {
                // Line bounds [lineStart, lineEnd), CR stripped, LF consumed.
                let lineStart = i
                while i < n && p[i] != newline { i += 1 }
                var lineEnd = i
                if lineEnd > lineStart && p[lineEnd - 1] == carriage { lineEnd -= 1 }
                if i < n { i += 1 }

                // Skip leading whitespace; ignore blank and comment lines.
                var cs = lineStart
                while cs < lineEnd && isWhitespace(p[cs]) { cs += 1 }
                if cs >= lineEnd { continue }
                let firstByte = p[cs]
                if firstByte == hash { continue }

                // Section boundaries are whitespace-tokenized: some tables write
                // "%keyname  begin" with two spaces, so a literal " begin" match
                // would miss them. Directives are rare, so decoding the line to a
                // String here costs nothing; the chardef hot path stays byte-only.
                if firstByte == percent {
                    let line = String(decoding: p[cs ..< lineEnd], as: UTF8.self)
                    let parts = line.split(maxSplits: 1, whereSeparator: isWhitespaceChar)
                    let directive = String(parts[0])
                    let value = parts.count > 1 ? parts[1].trimmingCharacters(in: .whitespaces) : ""
                    let firstArg = value.split(whereSeparator: isWhitespaceChar).first.map(String.init) ?? ""
                    switch directive {
                    case "%keyname":
                        section = (firstArg == "begin") ? .keyname : .none
                    case "%chardef":
                        section = (firstArg == "begin") ? .chardef : .none
                    case "%ename" where section == .none:
                        ename = value.isEmpty ? nil : value
                    case "%cname" where section == .none:
                        cname = value.isEmpty ? nil : value
                    case "%intended_language" where section == .none:
                        intendedLanguage = value.isEmpty ? nil : value
                    case "%selkey" where section == .none:
                        selkey = value
                    case "%endkey" where section == .none:
                        endkeyChars.formUnion(value)
                    case "%keep_key_case" where section == .none:
                        keepCase = true
                    default:
                        // %space_style, %dupsel, %gen_inp, and any unknown
                        // directive (incl. chardef-block noise like %O / %0.) are
                        // ignored. Inside a block this is the skip branch that
                        // keeps bogus "codes" out of the table.
                        break
                    }
                    continue
                }

                switch section {
                case .keyname:
                    let line = String(decoding: p[cs ..< lineEnd], as: UTF8.self)
                    let toks = line.split(whereSeparator: isWhitespaceChar)
                    guard toks.count >= 2, toks[0].count == 1, let keyChar = toks[0].first else { continue }
                    roots.append((keyChar, String(toks[1])))
                case .chardef:
                    // Code = first whitespace-delimited token.
                    var tokEnd = cs
                    while tokEnd < lineEnd && !isWhitespace(p[tokEnd]) { tokEnd += 1 }
                    guard tokEnd > cs, tokEnd < lineEnd else { continue }
                    // Value = rest of line after the whole whitespace run, with
                    // trailing ASCII whitespace trimmed. Only ASCII whitespace is
                    // trimmed: a full-width space (U+3000) can be a real candidate.
                    var valStart = tokEnd
                    while valStart < lineEnd && isWhitespace(p[valStart]) { valStart += 1 }
                    var valEnd = lineEnd
                    while valEnd > valStart && isWhitespace(p[valEnd - 1]) { valEnd -= 1 }
                    guard valStart < valEnd else { continue }
                    // Defensive: strip a leading representative-code marker. An
                    // asterisk with nothing after it is the candidate.
                    if p[valStart] == star, valEnd - valStart > 1 { valStart += 1 }
                    entries.append(ByteRangeTable.Entry(code: cs ..< tokEnd, value: valStart ..< valEnd))
                    let len = tokEnd - cs
                    if len > maxLength { maxLength = len }
                case .none:
                    break
                }
            }

            for entry in entries {
                let code = entry.code
                var k = code.lowerBound
                while k < code.upperBound {
                    if !keepCase { p[k] = asciiLower(p[k]) }
                    codeKeyBytes.insert(p[k])
                    k += 1
                }
                leadingCodeKeyBytes.insert(p[code.lowerBound])
            }

            ByteRangeTable.sortByCode(&entries, in: UnsafeBufferPointer(p))
        }

        guard !entries.isEmpty else {
            logFailure("it has no chardef rows")
            return nil
        }

        var keyToRoot: [Character: String] = [:]
        for (key, root) in roots {
            keyToRoot[keepCase ? key : Character(asciiLowered(String(key)))] = root
        }
        func characters(_ bytes: Set<UInt8>) -> Set<Character> {
            Set(bytes.filter { $0 < 0x80 }.map { Character(Unicode.Scalar($0)) })
        }
        let codeKeys = characters(codeKeyBytes)
        let maxPage = CandidateWindowConfiguration.validPageSizeRange.upperBound
        var labels = String(selkey.filter(\.isValidIndexLabel).prefix(maxPage))
        if labels.isEmpty { labels = "123456789" }

        self.ename = Self.resolveName(ename)
        self.cname = cname
        self.intendedLanguage = intendedLanguage
        self.endkey = endkeyChars
        self.keepKeyCase = keepCase
        self.keyToRoot = keyToRoot
        self.codeKeys = codeKeys
        self.leadingCodeKeys = characters(leadingCodeKeyBytes)
        self.rows = ByteRangeTable(buf: buf, entries: entries)
        self.maxCodeLength = max(maxLength, 1)
        self.indexLabels = labels
        // Labels count as typed: where case folds, an uppercase label leaves its
        // key to the code.
        self.isPreviewable = !rows.hasCode(extendedBy: Array(labels.filter(codeKeys.contains).utf8))
    }

    // MARK: - Queries

    func normalize(_ code: String) -> String {
        keepKeyCase ? code : asciiLowered(code)
    }

    func lookup(_ code: String) -> [String] { rows.lookup(normalize(code)) }

    /// Concatenated display roots for the composing buffer; falls back to the
    /// raw character when a key has no keyname entry.
    func rootDisplay(_ code: String) -> String {
        var result = ""
        for char in normalize(code) {
            result += keyToRoot[char] ?? String(char)
        }
        return result
    }

    func isEndKey(_ char: Character) -> Bool {
        endkey.contains(char)
    }

    /// Whether `char` is in the table's input alphabet (may compose, prefix or not).
    func isCodeKey(_ char: Character) -> Bool {
        codeKeys.contains(Character(normalize(String(char))))
    }

    // MARK: - Name resolution

    /// Resolve a name that may be the inline multi-language form
    /// `Name:en;名:zh_CN;名:zh;` to a single name for the app's locale
    /// (Traditional Chinese first, then English, then whatever leads). Any
    /// other value — no ';', or no language-shaped suffix — is the name itself.
    nonisolated private static func resolveName(_ raw: String?) -> String? {
        guard let raw, raw.contains(";") else { return raw }
        let entries: [(lang: String, name: String)] = raw.split(separator: ";").compactMap { entry in
            guard let colon = entry.lastIndex(of: ":") else { return nil }
            let name = entry[..<colon].trimmingCharacters(in: .whitespaces)
            let lang = entry[entry.index(after: colon)...].trimmingCharacters(in: .whitespaces).lowercased()
            // zh, zh_TW, zh-Hant
            let isLanguage = lang.range(of: "^[a-z][a-z0-9_-]{1,11}$", options: .regularExpression) != nil
            return name.isEmpty || !isLanguage ? nil : (lang, name)
        }
        guard !entries.isEmpty else { return raw }
        let preferred = ["zh-hant", "zh_hant", "zh-tw", "zh_tw", "zh", "en"]
        for tag in preferred {
            if let match = entries.first(where: { $0.lang == tag }) { return match.name }
        }
        return entries.first?.name
    }
}

// MARK: - ASCII bytes

nonisolated private let space = UInt8(ascii: " "), tab = UInt8(ascii: "\t")
nonisolated private let newline = UInt8(ascii: "\n"), carriage = UInt8(ascii: "\r")
nonisolated private let byteOrderMark: [UInt8] = [0xEF, 0xBB, 0xBF]
nonisolated private let hash = UInt8(ascii: "#"), percent = UInt8(ascii: "%"), star = UInt8(ascii: "*")
nonisolated private let upperA = UInt8(ascii: "A"), upperZ = UInt8(ascii: "Z")

@inline(__always) nonisolated private func isWhitespace(_ byte: UInt8) -> Bool { byte == space || byte == tab }
@inline(__always) nonisolated private func isWhitespaceChar(_ char: Character) -> Bool { char == " " || char == "\t" }
@inline(__always) nonisolated private func asciiLower(_ byte: UInt8) -> UInt8 {
    byte >= upperA && byte <= upperZ ? byte + 32 : byte
}

/// `text` with A to Z lowered and everything else kept, as codes are stored.
nonisolated private func asciiLowered(_ text: String) -> String {
    String(decoding: text.utf8.map(asciiLower), as: UTF8.self)
}
