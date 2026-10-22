import Foundation

/// Byte-range storage for a `code<TAB>value` plain-text table: each row is an
/// `Entry` of byte ranges into one immutable UTF-8 blob, so codes and values
/// are materialized as `String` only at query time. This keeps load time and
/// memory flat for large tables.
///
/// `entries` are code-sorted (UTF-8 byte order, stable within a code) by the
/// build step (ExtractCodeTable), which lookup and enumeration rely on. Codes
/// are stored verbatim; Array codes are lowercase by construction, so no case
/// folding happens here.
nonisolated struct ArrayByteTable: Sendable {
    private struct Entry: Sendable {
        var codeStart: Int32
        var codeEnd: Int32
        var valStart: Int32
        var valEnd: Int32

        init(code: Range<Int>, value: Range<Int>) {
            codeStart = Int32(code.lowerBound)
            codeEnd = Int32(code.upperBound)
            valStart = Int32(value.lowerBound)
            valEnd = Int32(value.upperBound)
        }

        var code: Range<Int> { Int(codeStart) ..< Int(codeEnd) }
        var value: Range<Int> { Int(valStart) ..< Int(valEnd) }
    }

    private let buf: [UInt8]
    private let entries: [Entry]

    init(bytes: [UInt8]) {
        buf = bytes
        var entries: [Entry] = []
        entries.reserveCapacity(bytes.count / 8)
        bytes.withUnsafeBufferPointer { buffer in
            Self.forEachRowRange(buffer) { code, value in
                entries.append(Entry(code: code, value: value))
            }
        }
        self.entries = entries.trimmed()
    }

    /// Keep only the rows whose value passes `keeping`, copied into a buffer of
    /// their own so the rows left out cost no memory.
    init(bytes: [UInt8], keeping: (String) -> Bool) {
        var kept: [UInt8] = []
        var entries: [Entry] = []
        kept.reserveCapacity(bytes.count)
        entries.reserveCapacity(bytes.count / 8)
        bytes.withUnsafeBufferPointer { buffer in
            Self.forEachRowRange(buffer) { code, value in
                guard keeping(String(decoding: buffer[value], as: UTF8.self)) else { return }
                let codeStart = kept.count
                kept.append(contentsOf: buffer[code])
                let valStart = kept.count
                kept.append(contentsOf: buffer[value])
                entries.append(Entry(code: codeStart ..< valStart, value: valStart ..< kept.count))
            }
        }
        buf = kept.trimmed()
        self.entries = entries.trimmed()
    }

    /// Rows in file order, read by the table's own row rules, for tables that
    /// are not code-sorted (which lookup and enumeration cannot serve).
    static func forEachRow(in bytes: [UInt8], _ body: (_ code: String, _ value: String) -> Void) {
        bytes.withUnsafeBufferPointer { buffer in
            forEachRowRange(buffer) { code, value in
                body(String(decoding: buffer[code], as: UTF8.self), String(decoding: buffer[value], as: UTF8.self))
            }
        }
    }

    // MARK: - Row scan

    /// Byte ranges of each row's code and value: blank and `#` lines are
    /// skipped, a trailing CR is dropped, the value ends at the next TAB, and a
    /// row with an empty code or value is dropped.
    private static func forEachRowRange(
        _ buffer: UnsafeBufferPointer<UInt8>, _ body: (_ code: Range<Int>, _ value: Range<Int>) -> Void
    ) {
        let end = buffer.count
        var i = 0
        while i < end {
            let lineStart = i
            while i < end && buffer[i] != newline { i += 1 }
            var lineEnd = i
            if lineEnd > lineStart && buffer[lineEnd - 1] == carriage { lineEnd -= 1 }
            if i < end { i += 1 }

            if lineStart >= lineEnd || buffer[lineStart] == hash { continue }

            var firstTab = lineStart
            while firstTab < lineEnd && buffer[firstTab] != tab { firstTab += 1 }
            guard firstTab < lineEnd else { continue }
            var secondTab = firstTab + 1
            while secondTab < lineEnd && buffer[secondTab] != tab { secondTab += 1 }

            guard firstTab > lineStart, secondTab > firstTab + 1 else { continue }
            body(lineStart ..< firstTab, firstTab + 1 ..< secondTab)
        }
    }

    // MARK: - Exact lookup

    /// Candidate values for `code`, in file order, or `[]` if absent.
    func lookup(_ code: String) -> [String] {
        let key = Array(code.utf8)
        return buf.withUnsafeBufferPointer { buffer in
            var index = lowerBound(buffer, key)
            var result = [String]()
            while index < entries.count, isExact(buffer, entries[index], key) {
                result.append(String(decoding: buffer[entries[index].value], as: UTF8.self))
                index += 1
            }
            return result
        }
    }

    // MARK: - Wildcard enumeration

    /// Call `body` with each unique code (and its candidate values, file order)
    /// whose bytes satisfy `matches`. Matching runs on the raw code bytes, so a
    /// non-matching code is skipped without materializing any `String`. Codes
    /// are visited in code order.
    func forEachMatchingCode(
        where matches: (UnsafeBufferPointer<UInt8>, Range<Int>) -> Bool,
        _ body: (_ code: String, _ values: [String]) -> Void
    ) {
        buf.withUnsafeBufferPointer { buffer in
            var k = 0
            while k < entries.count {
                let first = entries[k]
                var j = k + 1
                while j < entries.count, sameCode(buffer, entries[j], first) { j += 1 }
                let codeRange = first.code
                if matches(buffer, codeRange) {
                    var values = [String]()
                    values.reserveCapacity(j - k)
                    for m in k ..< j {
                        values.append(String(decoding: buffer[entries[m].value], as: UTF8.self))
                    }
                    body(String(decoding: buffer[codeRange], as: UTF8.self), values)
                }
                k = j
            }
        }
    }

    // MARK: - Byte-range helpers

    private func lowerBound(_ buffer: UnsafeBufferPointer<UInt8>, _ key: [UInt8]) -> Int {
        var lo = 0, hi = entries.count
        while lo < hi {
            let mid = (lo + hi) / 2
            if compareCode(buffer, entries[mid], key) < 0 { lo = mid + 1 } else { hi = mid }
        }
        return lo
    }

    private func compareCode(_ buffer: UnsafeBufferPointer<UInt8>, _ entry: Entry, _ key: [UInt8]) -> Int {
        let codeLen = Int(entry.codeEnd - entry.codeStart), keyLen = key.count
        let sharedLen = min(codeLen, keyLen)
        let start = Int(entry.codeStart)
        var k = 0
        while k < sharedLen {
            let codeByte = buffer[start + k], keyByte = key[k]
            if codeByte != keyByte { return codeByte < keyByte ? -1 : 1 }
            k += 1
        }
        return codeLen == keyLen ? 0 : (codeLen < keyLen ? -1 : 1)
    }

    private func isExact(_ buffer: UnsafeBufferPointer<UInt8>, _ entry: Entry, _ key: [UInt8]) -> Bool {
        guard Int(entry.codeEnd - entry.codeStart) == key.count else { return false }
        let start = Int(entry.codeStart)
        for k in 0 ..< key.count where buffer[start + k] != key[k] { return false }
        return true
    }

    private func sameCode(_ buffer: UnsafeBufferPointer<UInt8>, _ lhs: Entry, _ rhs: Entry) -> Bool {
        let len = Int(lhs.codeEnd - lhs.codeStart)
        guard Int(rhs.codeEnd - rhs.codeStart) == len else { return false }
        let lhsStart = Int(lhs.codeStart), rhsStart = Int(rhs.codeStart)
        for k in 0 ..< len where buffer[lhsStart + k] != buffer[rhsStart + k] { return false }
        return true
    }
}

extension Array {
    /// A copy sized to its contents. Copied through a buffer pointer:
    /// `Array(self)` would share the storage, slack included.
    nonisolated func trimmed() -> [Element] {
        withUnsafeBufferPointer { Array($0) }
    }
}

nonisolated private let tab = UInt8(ascii: "\t")
nonisolated private let newline = UInt8(ascii: "\n"), carriage = UInt8(ascii: "\r")
nonisolated private let hash = UInt8(ascii: "#")
