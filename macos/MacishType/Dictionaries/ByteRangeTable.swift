/// The rows of a `code → value` table as byte ranges into one UTF-8 buffer.
/// Codes and values become `String`s only at query time, so a loaded table is
/// one buffer and one entry array however many rows it has.
nonisolated struct ByteRangeTable: Sendable {
    /// `Int32` offsets: half the footprint of `Int`, for buffers under 2 GB.
    struct Entry: Sendable {
        fileprivate let codeStart: Int32
        fileprivate let codeEnd: Int32
        fileprivate let valueStart: Int32
        fileprivate let valueEnd: Int32

        init(code: Range<Int>, value: Range<Int>) {
            codeStart = Int32(code.lowerBound)
            codeEnd = Int32(code.upperBound)
            valueStart = Int32(value.lowerBound)
            valueEnd = Int32(value.upperBound)
        }

        var code: Range<Int> { Int(codeStart) ..< Int(codeEnd) }
        var value: Range<Int> { Int(valueStart) ..< Int(valueEnd) }
    }

    private let buf: [UInt8]
    private let entries: [Entry]

    /// `entries` in code order, which every query relies on (`sortByCode`).
    init(buf: [UInt8], entries: [Entry]) {
        self.buf = buf
        self.entries = entries
    }

    /// Sort by code (UTF-8 bytes), rows of one code staying in file order.
    static func sortByCode(_ entries: inout [Entry], in buffer: UnsafeBufferPointer<UInt8>) {
        // On the raw offsets: a `Range` per comparison is slow under `-Onone`.
        entries.sort { lhs, rhs in
            let lhsLen = Int(lhs.codeEnd - lhs.codeStart), rhsLen = Int(rhs.codeEnd - rhs.codeStart)
            let sharedLen = min(lhsLen, rhsLen)
            var offset = 0
            while offset < sharedLen {
                let lhsByte = buffer[Int(lhs.codeStart) + offset], rhsByte = buffer[Int(rhs.codeStart) + offset]
                if lhsByte != rhsByte { return lhsByte < rhsByte }
                offset += 1
            }
            return lhsLen != rhsLen ? lhsLen < rhsLen : lhs.codeStart < rhs.codeStart
        }
    }

    // MARK: - Queries

    /// Values of `code`, in file order, or `[]` if absent.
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

    /// Every row's value, decoded one at a time as the closure consumes it.
    func forEachValue(_ body: (String) -> Void) {
        buf.withUnsafeBufferPointer { buffer in
            for entry in entries { body(String(decoding: buffer[entry.value], as: UTF8.self)) }
        }
    }

    /// Whether some code followed by one of `bytes` begins another code.
    func hasCode(extendedBy bytes: [UInt8]) -> Bool {
        guard !bytes.isEmpty else { return false }
        return buf.withUnsafeBufferPointer { buffer in
            var k = 0
            while k < entries.count {
                let code = entries[k].code
                let next = nextCode(buffer, after: k)
                // A code's extensions sort right after it, so one that does not
                // begin the next code has none.
                if next < entries.count, Self.hasPrefix(buffer, entries[next].code, buffer, code) {
                    let codeBytes = Array(buffer[code])
                    for byte in bytes where hasCode(withPrefix: codeBytes + [byte]) { return true }
                }
                k = next
            }
            return false
        }
    }

    private func hasCode(withPrefix prefix: [UInt8]) -> Bool {
        buf.withUnsafeBufferPointer { buffer in
            prefix.withUnsafeBufferPointer { prefix in
                let index = lowerBound(buffer, prefix)
                return index < entries.count
                    && Self.hasPrefix(buffer, entries[index].code, prefix, 0 ..< prefix.count)
            }
        }
    }

    /// Call `body` with each unique code (and its values, file order) whose
    /// bytes satisfy `matches`. Matching runs on the raw code bytes, so a
    /// non-matching code is skipped without materializing any `String`. Codes
    /// are visited in code order.
    func forEachMatchingCode(
        where matches: (UnsafeBufferPointer<UInt8>, Range<Int>) -> Bool,
        _ body: (_ code: String, _ values: [String]) -> Void
    ) {
        buf.withUnsafeBufferPointer { buffer in
            var k = 0
            while k < entries.count {
                let codeRange = entries[k].code
                let next = nextCode(buffer, after: k)
                if matches(buffer, codeRange) {
                    var values = [String]()
                    values.reserveCapacity(next - k)
                    for m in k ..< next {
                        values.append(String(decoding: buffer[entries[m].value], as: UTF8.self))
                    }
                    body(String(decoding: buffer[codeRange], as: UTF8.self), values)
                }
                k = next
            }
        }
    }

    // MARK: - Byte-range helpers
    //
    // Plain index loops: these run per row, and closures don't inline under
    // `-Onone`.

    /// The first row past those sharing the code of row `index`.
    private func nextCode(_ buffer: UnsafeBufferPointer<UInt8>, after index: Int) -> Int {
        let code = entries[index].code
        var next = index + 1
        while next < entries.count, Self.equal(buffer, entries[next].code, buffer, code) { next += 1 }
        return next
    }

    /// The first row whose code is not less than `key`.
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

    private static func hasPrefix(
        _ lhs: UnsafeBufferPointer<UInt8>, _ lhsRange: Range<Int>,
        _ prefix: UnsafeBufferPointer<UInt8>, _ prefixRange: Range<Int>
    ) -> Bool {
        let len = prefixRange.count
        guard lhsRange.count >= len else { return false }
        var offset = 0
        while offset < len {
            if lhs[lhsRange.lowerBound + offset] != prefix[prefixRange.lowerBound + offset] { return false }
            offset += 1
        }
        return true
    }
}

// MARK: - Value lookup

extension ByteRangeTable {
    /// `value → codes` over a table: its row indices ordered by value bytes,
    /// ties in code order, searched by bisection. Four bytes a row on top of
    /// the table it keeps. Values match by their exact bytes.
    nonisolated struct ValueIndex: Sendable {
        private let table: ByteRangeTable
        private let rows: [Int32]

        init(_ table: ByteRangeTable) {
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
                    let order = compare(buffer, entries[Int(lhs)].value, buffer, entries[Int(rhs)].value)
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
                        if compare(buffer, entries[Int(rows[mid])].value, key, keyRange) < 0 {
                            lo = mid + 1
                        } else {
                            hi = mid
                        }
                    }
                    var codes = [String]()
                    while lo < rows.count {
                        let entry = entries[Int(rows[lo])]
                        guard equal(buffer, entry.value, key, keyRange) else { break }
                        codes.append(String(decoding: buffer[entry.code], as: UTF8.self))
                        lo += 1
                    }
                    return codes
                }
            }
        }
    }
}
