import Foundation

/// A dictionary or set key that compares by exact code points. `String` and
/// `Character` compare by canonical equivalence, which makes, for example,
/// U+FA0C and U+5140 one key; tables keyed by the characters an input method
/// commits keep each code point its own entry.
nonisolated struct ExactString: Hashable, Sendable {
    let string: String

    /// Stored as contiguous UTF-8 so comparing and hashing read the bytes in
    /// place rather than transcoding a bridged string each time.
    init(_ string: String) {
        var contiguous = string
        contiguous.makeContiguousUTF8()
        self.string = contiguous
    }

    init(_ character: Character) {
        self.init(String(character))
    }

    // Whole UTF-8 buffers rather than byte sequences: these run per candidate
    // on the typing path, and the generic sequence forms don't specialize
    // under `-Onone`.
    static func == (lhs: ExactString, rhs: ExactString) -> Bool {
        lhs.withUTF8 { lhsBytes in
            rhs.withUTF8 { rhsBytes in
                lhsBytes.count == rhsBytes.count
                    && (lhsBytes.isEmpty || memcmp(lhsBytes.baseAddress!, rhsBytes.baseAddress!, lhsBytes.count) == 0)
            }
        }
    }

    func hash(into hasher: inout Hasher) {
        withUTF8 { hasher.combine(bytes: UnsafeRawBufferPointer($0)) }
    }

    private func withUTF8<Result>(_ body: (UnsafeBufferPointer<UInt8>) -> Result) -> Result {
        if let result = string.utf8.withContiguousStorageIfAvailable(body) { return result }
        var copy = string
        return copy.withUTF8(body)
    }
}
