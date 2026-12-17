import Foundation

/// A `code<TAB>value` plain-text table. The build step (ExtractCodeTable) sorts
/// its rows by code (UTF-8 byte order, stable within a code), as `rows` needs.
/// Codes are stored verbatim; Array codes are lowercase by construction, so no
/// case folding happens here.
nonisolated struct ArrayByteTable: Sendable {
    private typealias Entry = ByteRangeTable.Entry

    let rows: ByteRangeTable

    init(bytes: [UInt8]) {
        var entries: [Entry] = []
        entries.reserveCapacity(bytes.lineCount)
        bytes.withUnsafeBufferPointer { buffer in
            Self.forEachRowRange(buffer) { code, value in
                entries.append(Entry(code: code, value: value))
            }
        }
        rows = ByteRangeTable(buf: bytes, entries: entries)
    }

    /// Keep only the rows whose value passes `keeping`, copied into a buffer of
    /// their own so the rows left out cost no memory.
    init(bytes: [UInt8], keeping: (String) -> Bool) {
        var entries: [Entry] = []
        var kept: [UInt8] = []
        bytes.withUnsafeBufferPointer { buffer in
            entries.reserveCapacity(bytes.lineCount)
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
        // Reserved for every line; the filter may keep few.
        rows = ByteRangeTable(buf: kept, entries: entries.trimmed())
    }

    /// Rows in file order, read by the table's own row rules, for tables that
    /// are not code-sorted, as `rows` needs.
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
