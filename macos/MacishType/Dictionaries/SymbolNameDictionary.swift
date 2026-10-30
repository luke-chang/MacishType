import Foundation

/// Symbol-to-name table shared across the project (e.g. "，" → "逗號"). Engines
/// `acquire(for:)` a `Handle`; first acquire loads `SymbolNames.<locale>.txt`,
/// last release unloads.
final class SymbolNameDictionary {
    private static let store = RefCountedDictionary<[ExactString: String]>(
        resourceBaseName: "SymbolNames", logger: .symbolName,
        parse: SymbolNameDictionary.parse)

    static func isAvailable(for locale: String) -> Bool {
        store.isAvailable(for: locale)
    }

    static func acquire(for locale: String) -> Handle {
        Handle(inner: store.acquire(for: locale))
    }

    private nonisolated static func parse(_ content: String) -> [ExactString: String] {
        var entries: [ExactString: String] = [:]
        for (symbol, name) in content.tableRows where !symbol.isEmpty {
            entries[ExactString(String(symbol))] = String(name)
        }
        return entries
    }

    final class Handle {
        private let inner: RefCountedDictionary<[ExactString: String]>.Handle

        fileprivate init(inner: RefCountedDictionary<[ExactString: String]>.Handle) {
            self.inner = inner
        }

        func name(_ symbol: String) -> String? {
            inner.value[ExactString(symbol)]
        }

        /// The whole table, for callers that marshal it elsewhere in one shot.
        var entries: [ExactString: String] { inner.value }
    }
}
