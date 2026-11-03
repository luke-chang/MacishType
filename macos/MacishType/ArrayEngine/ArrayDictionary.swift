import Foundation
import OSLog

/// Array (行列) data tables and the static lookups they drive. Tables load from
/// the bundle `Array/` subdirectory; per-character frequency and symbol names
/// come from the shared project dictionaries.
final class ArrayDictionary {
    // MARK: - Constants

    static let selectionKeyLabels = "1234567890"
    static let selectionKeys: [Character] = Array(selectionKeyLabels)
    static let maxCodeLength = 5
    static let disambiguationKey: Character = "i"
    static let wildcardLimit = 200

    /// A short code and the selection key its slot keeps.
    typealias ShortCodeEntry = (label: Character, value: String)

    /// Composition key → radical-code label, shown in the marked text (e.g.
    /// `v` → `4⇣`). The data tables ship as plain `code<TAB>char`, so these
    /// labels live here rather than in a cin `%keyname` section.
    static let keyName: [Character: String] = [
        "a": "1-", "b": "5⇣", "c": "3⇣", "d": "3-", "e": "3⇡", "f": "4-",
        "g": "5-", "h": "6-", "i": "8⇡", "j": "7-", "k": "8-", "l": "9-",
        "m": "7⇣", "n": "6⇣", "o": "9⇡", "p": "0⇡", "q": "1⇡", "r": "4⇡",
        "s": "2-", "t": "5⇡", "u": "7⇡", "v": "4⇣", "w": "2⇡", "x": "2⇣",
        "y": "6⇡", "z": "1⇣", ".": "9⇣", "/": "0⇣", ";": "0-", ",": "8⇣",
        "?": "？", "*": "＊",
    ]

    /// Array key character for a W3C `code` (US-QWERTY physical position), so
    /// composition is keyboard-layout-independent. `"KeyA"` → `a`, plus the four
    /// punctuation codes; nil for non-Array keys. The values are exactly
    /// `keyName`'s keys minus `?`/`*` by construction.
    static func arrayKey(forWebCode code: String) -> Character? {
        switch code {
        case "Comma": return ","
        case "Period": return "."
        case "Slash": return "/"
        case "Semicolon": return ";"
        default:
            guard code.count == 4, code.hasPrefix("Key"),
                  let last = code.last, ("A"..."Z").contains(last) else { return nil }
            return Character(last.lowercased())
        }
    }

    /// Names for the symbol groups, shown in the group menu at a symbol prefix.
    static let groupNames: [String: String] = [
        "w0": "注音符號組", "w1": "標點符號組", "w2": "括號符號組", "w3": "一般符號組",
        "w4": "數學符號組", "w5": "方向符號組", "w6": "單位符號組", "w7": "圖表符號組",
        "w8": "順序符號組", "w9": "希臘字母組",
        "hg0": "康熙部首組", "hg1": "標誌符號組", "hg2": "技術符號組",
        "hg8": "表意描述符組", "hg9": "筆畫組",
    ]

    static func hasWildcard(_ code: String) -> Bool {
        code.contains("?") || code.contains("*")
    }

    // MARK: - Tables

    /// `code → candidates`, byte-range backed. Filtered to the current scope at
    /// load and rebuilt on scope/coverage change, so the per-keystroke path —
    /// including the wildcard's whole-table scan — only ever walks displayable
    /// candidates rather than classifying each one per query.
    private var mainTable: ArrayByteTable
    private let phraseTable: ArrayByteTable
    /// Symbol groups (w0…/hg…); small map, filtered to the current scope.
    private var symbolTable: [String: [String]]
    private let shortTable: [String: [ShortCodeEntry]]
    /// Current scope; `reloadTables` rebuilds the filtered tables when it changes.
    private var scope: InputEngine.CharacterSetScope
    /// `character → raw codes` for the lookup window, built on demand over
    /// the unfiltered main table — deliberately scope-independent, so lookup
    /// reports codes even for characters filtered out of typing.
    private var reverseIndex: ArrayByteTable.ValueIndex?
    /// `character → (code, selection key)` inverted from `shortTable`; built
    /// and released together with `reverseIndex`.
    private var reverseShortIndex: [ExactString: [(code: String, label: Character)]]?
    private let frequency: WordFrequencyDictionary.Handle?
    private let symbolNames: SymbolNameDictionary.Handle?

    init(locale: String, scope: InputEngine.CharacterSetScope) {
        frequency = WordFrequencyDictionary.isAvailable(for: locale)
            ? WordFrequencyDictionary.acquire(for: locale) : nil
        symbolNames = SymbolNameDictionary.isAvailable(for: locale)
            ? SymbolNameDictionary.acquire(for: locale) : nil
        self.scope = scope
        mainTable = Self.filteredTable("Array30", scope: scope)
        phraseTable = ArrayByteTable(bytes: Self.bundledTableBytes("ArrayPhrase"))
        symbolTable = Self.loadSymbolTable("ArraySymbol", scope: scope)
        shortTable = Self.loadShortCode()
    }

    /// Rebuild the scope-filtered tables (main + symbols). `force` re-filters
    /// even when the scope is unchanged — used when font coverage changed.
    func reloadTables(scope newScope: InputEngine.CharacterSetScope, force: Bool = false) {
        guard force || newScope != scope else { return }
        scope = newScope
        mainTable = Self.filteredTable("Array30", scope: newScope)
        symbolTable = Self.loadSymbolTable("ArraySymbol", scope: newScope)
    }

    /// Locate a bundled `Array/<base>.txt`, faulting if it isn't staged.
    private static func bundledTableURL(_ base: String) -> URL? {
        guard let url = Bundle.main.url(
                forResource: base, withExtension: "txt", subdirectory: "Array") else {
            Logger.inputEngine.fault(
                "Array/\(base, privacy: .public).txt not bundled (run `make prepare` and rebuild)")
            return nil
        }
        return url
    }

    /// Read a bundled `Array/<base>.txt` as raw UTF-8 bytes for `ArrayByteTable`,
    /// straight into the array so the file's bytes are held once.
    private static func bundledTableBytes(_ base: String) -> [UInt8] {
        guard let url = bundledTableURL(base) else { return [] }
        func unreadable(_ reason: String) -> [UInt8] {
            Logger.inputEngine.fault(
                "Array/\(base, privacy: .public).txt could not be read: \(reason, privacy: .public)")
            return []
        }
        let descriptor = open(url.path, O_RDONLY)
        guard descriptor >= 0 else { return unreadable(String(cString: strerror(errno))) }
        defer { close(descriptor) }
        var info = stat()
        guard fstat(descriptor, &info) == 0 else { return unreadable(String(cString: strerror(errno))) }
        let size = Int(info.st_size)
        var failure = "end of file"
        let bytes = [UInt8](unsafeUninitializedCapacity: size) { buffer, count in
            guard let start = buffer.baseAddress else { return }
            while count < size {
                let bytesRead = read(descriptor, start + count, size - count)
                if bytesRead < 0, errno == EINTR { continue }
                guard bytesRead > 0 else {
                    if bytesRead < 0 { failure = String(cString: strerror(errno)) }
                    break
                }
                count += bytesRead
            }
        }
        guard bytes.count == size else { return unreadable("\(failure) after \(bytes.count) of \(size) bytes") }
        return bytes
    }

    private static func filteredTable(_ base: String, scope: InputEngine.CharacterSetScope) -> ArrayByteTable {
        let bytes = bundledTableBytes(base)
        guard scope != .full else { return ArrayByteTable(bytes: bytes) }
        return ArrayByteTable(bytes: bytes, keeping: { scope.accepts(FontCoverage.shared.classify($0)) })
    }

    private static func loadSymbolTable(_ base: String, scope: InputEngine.CharacterSetScope) -> [String: [String]] {
        var table: [String: [String]] = [:]
        ArrayByteTable.forEachRow(in: bundledTableBytes(base)) { code, value in
            guard scope == .full || scope.accepts(FontCoverage.shared.classify(value)) else { return }
            table[code, default: []].append(value)
        }
        return table
    }

    /// Rows are `code+slotKey<TAB>value`: the trailing digit splits off as the
    /// label, each candidate's fixed selection key.
    private static func loadShortCode() -> [String: [ShortCodeEntry]] {
        var table: [String: [ShortCodeEntry]] = [:]
        ArrayByteTable.forEachRow(in: bundledTableBytes("ArrayShortCode")) { code, value in
            guard code.count >= 2, let label = code.last else { return }
            table[String(code.dropLast()), default: []].append((label, value))
        }
        return table
    }

    // MARK: - Lookups

    func main(_ code: String) -> [String] { mainTable.lookup(code) }
    func phrase(_ code: String) -> [String] { phraseTable.lookup(code) }
    func symbolGroup(_ code: String) -> [String] { symbolTable[code] ?? [] }
    func hasSymbolGroup(_ code: String) -> Bool { symbolTable[code] != nil }
    func symbolName(_ symbol: String) -> String? { symbolNames?.name(symbol) }

    /// Render a typed code as its radical-code labels for the marked text.
    func radicalReadout(_ code: String) -> String {
        code.map { Self.keyName[$0] ?? String($0) }.joined()
    }

    /// A symbol prefix is a code that a digit extends into a symbol group (e.g.
    /// `w` → `w0`…`w9`).
    func isSymbolPrefix(_ code: String) -> Bool {
        guard !code.isEmpty else { return false }
        return Self.selectionKeys.contains { hasSymbolGroup(code + String($0)) }
    }

    func shortCodeEntries(_ code: String) -> [ShortCodeEntry] {
        shortTable[code] ?? []
    }

    // MARK: - Reverse Lookup

    /// Build the char → codes indexes: the main table ordered by value, the
    /// short-code table inverted. Idempotent. Lookups take one character, so
    /// only single-character values are ever found.
    func prepareReverseIndex() {
        guard reverseIndex == nil else { return }
        // With the .full scope, mainTable already is the unfiltered table.
        let fullTable = scope == .full
            ? mainTable
            : ArrayByteTable(bytes: Self.bundledTableBytes("Array30"))
        reverseIndex = ArrayByteTable.ValueIndex(fullTable)

        var shortIndex: [ExactString: [(code: String, label: Character)]] = [:]
        for (code, entries) in shortTable.sorted(by: { $0.key < $1.key }) {
            for entry in entries {
                shortIndex[ExactString(entry.value), default: []].append((code, entry.label))
            }
        }
        reverseShortIndex = shortIndex
    }

    func releaseReverseIndex() {
        reverseIndex = nil
        reverseShortIndex = nil
    }

    /// Raw codes for `character` from the prepared index; callers render
    /// them via `radicalReadout`.
    func reverseCodes(for character: Character) -> [String] {
        reverseIndex?.codes(for: String(character)) ?? []
    }

    /// Short codes for `character` from the prepared index: the raw code plus
    /// the fixed selection key that commits it.
    func reverseShortCodes(for character: Character) -> [(code: String, label: Character)] {
        reverseShortIndex?[ExactString(character)] ?? []
    }

    /// Wildcard query against the main table. A leading `*` with no other
    /// wildcard matches any code containing those radicals (any order, extra
    /// radicals allowed); otherwise `?` matches one key and `*` one or more.
    /// Results are deduped by character, ranked by frequency (ties keep file
    /// order), capped at `wildcardLimit`, and annotated with the radical readout.
    func wildcardMatches(_ pattern: String) -> [Candidate] {
        // A `*` with no radical matches the whole table — a meaningless flood
        // and a full-table scan; require at least one radical alongside any `*`.
        // A `?`-only pattern (e.g. every single-key code) is bounded and allowed.
        if pattern.contains("*"), !pattern.contains(where: { $0 != "*" && $0 != "?" }) {
            return []
        }
        let patternBytes = Array(pattern.utf8)
        let matches: (UnsafeBufferPointer<UInt8>, Range<Int>) -> Bool
        if patternBytes.first == star && !Self.hasWildcard(String(pattern.dropFirst())) {
            var requiredCounts: [(byte: UInt8, count: Int)] = []
            for byte in patternBytes.dropFirst() {
                if let existing = requiredCounts.firstIndex(where: { $0.byte == byte }) {
                    requiredCounts[existing].count += 1
                } else {
                    requiredCounts.append((byte, 1))
                }
            }
            matches = { buffer, range in
                // Plain loops, not `allSatisfy`/`contains(where:)`: this runs per
                // code over the whole table, and the closure forms don't inline
                // under `-Onone` (each element pays a closure call).
                for required in requiredCounts {
                    var seen = 0
                    var i = range.lowerBound
                    while i < range.upperBound { if buffer[i] == required.byte { seen += 1 }; i += 1 }
                    if seen < required.count { return false }
                }
                return true
            }
        } else {
            matches = { buffer, range in Self.positionalMatch(patternBytes, buffer, range) }
        }

        // Codes are visited in code order, so equal-frequency ties resolve
        // deterministically by code (where each char first appears).
        var seen = Set<ExactString>()
        var found: [(char: String, code: String, order: Int, freq: Int)] = []
        mainTable.forEachMatchingCode(where: matches) { code, values in
            for char in values where seen.insert(ExactString(char)).inserted {
                found.append((char, code, found.count, frequency?.frequency(char) ?? 0))
            }
        }
        // Rank by frequency desc, ties keep code order. Frequency is looked up
        // once per candidate above, not inside the comparator.
        found.sort { $0.freq != $1.freq ? $0.freq > $1.freq : $0.order < $1.order }
        return found.prefix(Self.wildcardLimit).map {
            Candidate($0.char, annotation: radicalReadout($0.code))
        }
    }

    /// Positional wildcard match over a code's bytes: `?` = one key, `*` = one
    /// or more keys. Codes and patterns are ASCII, so byte comparison suffices.
    private static func positionalMatch(
        _ pattern: [UInt8], _ buffer: UnsafeBufferPointer<UInt8>, _ range: Range<Int>
    ) -> Bool {
        func match(_ pi: Int, _ ci: Int) -> Bool {
            if pi == pattern.count { return ci == range.upperBound }
            switch pattern[pi] {
            case star:
                guard ci < range.upperBound else { return false }  // one or more
                var next = ci + 1
                while next <= range.upperBound { if match(pi + 1, next) { return true }; next += 1 }
                return false
            case question:
                return ci < range.upperBound && match(pi + 1, ci + 1)
            case let expected:
                return ci < range.upperBound && buffer[ci] == expected && match(pi + 1, ci + 1)
            }
        }
        return match(0, range.lowerBound)
    }
}

// MARK: - ASCII wildcard byte constants

nonisolated private let star = UInt8(ascii: "*"), question = UInt8(ascii: "?")
