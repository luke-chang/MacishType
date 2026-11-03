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
        entries = bytes.withUnsafeBufferPointer { buffer in
            var entries: [Entry] = []
            entries.reserveCapacity(Self.lineCount(buffer))
            Self.forEachRowRange(buffer) { code, value in
                entries.append(Entry(code: code, value: value))
            }
            return entries
        }
    }

    /// Keep only the rows whose value passes `keeping`, copied into a buffer of
    /// their own so the rows left out cost no memory.
    init(bytes: [UInt8], keeping: (String) -> Bool) {
        var entries: [Entry] = []
        var kept: [UInt8] = []
        bytes.withUnsafeBufferPointer { buffer in
            entries.reserveCapacity(Self.lineCount(buffer))
            var keptCount = 0
            Self.forEachRowRange(buffer) { code, value in
                guard keeping(String(decoding: buffer[value], as: UTF8.self)) else { return }
                entries.append(Entry(code: code, value: value))
                keptCount += code.count + value.count
            }
            // Copied by memcpy: appending byte slices is slow under -Onone,
            // and this runs on the main thread when the engine loads.
            kept = [UInt8](unsafeUninitializedCapacity: keptCount) { target, initialized in
                guard let source = buffer.baseAddress, let start = target.baseAddress else { return }
                entries.withUnsafeMutableBufferPointer { rows in
                    var i = 0
                    while i < rows.count {
                        let code = rows[i].code, value = rows[i].value
                        let codeStart = initialized
                        memcpy(start + initialized, source + code.lowerBound, code.count)
                        initialized += code.count
                        let valStart = initialized
                        memcpy(start + initialized, source + value.lowerBound, value.count)
                        initialized += value.count
                        rows[i] = Entry(code: codeStart ..< valStart, value: valStart ..< initialized)
                        i += 1
                    }
                }
            }
        }
        buf = kept
        // Reserved for every line; the filter may keep few.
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

    /// An upper bound on the rows, one per line, to reserve the entries from:
    /// they run to megabytes, and storage outgrown and copied leaves its pages
    /// in the footprint.
    private static func lineCount(_ buffer: UnsafeBufferPointer<UInt8>) -> Int {
        guard let base = buffer.baseAddress else { return 0 }
        var lines = 1
        var cursor = UnsafeRawPointer(base)
        let end = cursor + buffer.count
        while cursor < end, let hit = memchr(cursor, Int32(newline), end - cursor) {
            lines += 1
            cursor = UnsafeRawPointer(hit) + 1
        }
        return lines
    }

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
            key.withUnsafeBufferPointer { key in
                let keyRange = 0 ..< key.count
                var index = lowerBound(buffer, key)
                var result = [String]()
                while index < entries.count, Self.equal(buffer, entries[index].code, key, keyRange) {
                    result.append(String(decoding: buffer[entries[index].value], as: UTF8.self))
                    index += 1
                }
                return result
            }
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
                while j < entries.count, Self.equal(buffer, entries[j].code, buffer, first.code) { j += 1 }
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

    private func lowerBound(_ buffer: UnsafeBufferPointer<UInt8>, _ key: UnsafeBufferPointer<UInt8>) -> Int {
        let keyRange = 0 ..< key.count
        var lo = 0, hi = entries.count
        while lo < hi {
            let mid = (lo + hi) / 2
            if Self.compare(buffer, entries[mid].code, key, keyRange) < 0 { lo = mid + 1 } else { hi = mid }
        }
        return lo
    }

    /// Byte order, a range that is a prefix of the other first.
    private static func compare(
        _ lhs: UnsafeBufferPointer<UInt8>, _ lhsRange: Range<Int>,
        _ rhs: UnsafeBufferPointer<UInt8>, _ rhsRange: Range<Int>
    ) -> Int {
        let lhsLen = lhsRange.count, rhsLen = rhsRange.count
        let sharedLen = min(lhsLen, rhsLen)
        var offset = 0
        while offset < sharedLen {
            let lhsByte = lhs[lhsRange.lowerBound + offset], rhsByte = rhs[rhsRange.lowerBound + offset]
            if lhsByte != rhsByte { return lhsByte < rhsByte ? -1 : 1 }
            offset += 1
        }
        return lhsLen == rhsLen ? 0 : (lhsLen < rhsLen ? -1 : 1)
    }

    /// `compare(...) == 0`, settled by the lengths first.
    private static func equal(
        _ lhs: UnsafeBufferPointer<UInt8>, _ lhsRange: Range<Int>,
        _ rhs: UnsafeBufferPointer<UInt8>, _ rhsRange: Range<Int>
    ) -> Bool {
        let len = lhsRange.count
        guard rhsRange.count == len else { return false }
        var offset = 0
        while offset < len {
            if lhs[lhsRange.lowerBound + offset] != rhs[rhsRange.lowerBound + offset] { return false }
            offset += 1
        }
        return true
    }
}

// MARK: - Value lookup

extension ArrayByteTable {
    /// `value → codes` over a table: its row indices ordered by value bytes,
    /// ties in code order, searched by bisection. Four bytes a row on top of
    /// the table it keeps. Values match by their exact bytes.
    nonisolated struct ValueIndex: Sendable {
        private let table: ArrayByteTable
        private let rows: [Int32]

        init(_ table: ArrayByteTable) {
            self.table = table
            let entries = table.entries
            rows = table.buf.withUnsafeBufferPointer { buffer in
                // Each value's first eight bytes as one integer, so most
                // comparisons in the sort touch no buffer.
                var prefixes = [UInt64](repeating: 0, count: entries.count)
                var row = 0
                while row < entries.count {
                    let value = entries[row].value
                    var prefix: UInt64 = 0
                    var offset = 0
                    while offset < 8 {
                        prefix <<= 8
                        if offset < value.count { prefix |= UInt64(buffer[value.lowerBound + offset]) }
                        offset += 1
                    }
                    prefixes[row] = prefix
                    row += 1
                }
                var rows = Array(0 ..< Int32(entries.count))
                rows.sort { lhs, rhs in
                    let left = prefixes[Int(lhs)], right = prefixes[Int(rhs)]
                    if left != right { return left < right }
                    let order = ArrayByteTable.compare(buffer, entries[Int(lhs)].value, buffer, entries[Int(rhs)].value)
                    return order != 0 ? order < 0 : lhs < rhs
                }
                return rows
            }
        }

        /// Codes whose value is exactly `value`, in code order.
        func codes(for value: String) -> [String] {
            let key = Array(value.utf8)
            let entries = table.entries
            return table.buf.withUnsafeBufferPointer { buffer in
                key.withUnsafeBufferPointer { key in
                    let keyRange = 0 ..< key.count
                    var lo = 0, hi = rows.count
                    while lo < hi {
                        let mid = (lo + hi) / 2
                        if ArrayByteTable.compare(buffer, entries[Int(rows[mid])].value, key, keyRange) < 0 {
                            lo = mid + 1
                        } else {
                            hi = mid
                        }
                    }
                    var codes = [String]()
                    while lo < rows.count {
                        let entry = entries[Int(rows[lo])]
                        guard ArrayByteTable.equal(buffer, entry.value, key, keyRange) else { break }
                        codes.append(String(decoding: buffer[entry.code], as: UTF8.self))
                        lo += 1
                    }
                    return codes
                }
            }
        }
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
