import Foundation

/// Per-character frequency table shared across the project. Engines
/// `acquire(for:)` a `Handle`; first acquire loads `WordFrequency.<locale>.txt`,
/// last release unloads. Higher counts mean more frequent characters.
final class WordFrequencyDictionary {
    private static let store = RefCountedDictionary<[ExactString: Int]>(
        resourceBaseName: "WordFrequency", logger: .wordFrequency,
        parse: WordFrequencyDictionary.parse)

    static func isAvailable(for locale: String) -> Bool {
        store.isAvailable(for: locale)
    }

    static func acquire(for locale: String) -> Handle {
        Handle(inner: store.acquire(for: locale))
    }

    private nonisolated static func parse(_ content: String) -> [ExactString: Int] {
        var entries: [ExactString: Int] = [:]
        for (char, value) in content.tableRows {
            guard !char.isEmpty, let count = Int(value) else { continue }
            entries[ExactString(String(char))] = count
        }
        return entries
    }

    final class Handle {
        private let inner: RefCountedDictionary<[ExactString: Int]>.Handle

        fileprivate init(inner: RefCountedDictionary<[ExactString: Int]>.Handle) {
            self.inner = inner
        }

        /// Frequency count for `char`, or 0 when absent.
        func frequency(_ char: String) -> Int {
            inner.value[ExactString(char)] ?? 0
        }

        /// The whole table, for callers that marshal it elsewhere in one shot.
        var entries: [ExactString: Int] { inner.value }
    }
}
