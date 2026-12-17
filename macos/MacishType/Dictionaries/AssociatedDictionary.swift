import Foundation

/// Locale-keyed associated-mode dictionary. Engines `acquire(for:)` a
/// `Handle`; first acquire loads `AssociatedDictionary.<locale>.txt`, last
/// release unloads.
final class AssociatedDictionary {
    private static let store = RefCountedDictionary<[ExactString: [String]]>(
        resourceBaseName: "AssociatedDictionary", logger: .associatedDictionary,
        parse: AssociatedDictionary.parse)

    /// True when `AssociatedDictionary.<locale>.txt` is bundled. Lets callers
    /// gate associated-mode UI / behavior without loading the dictionary.
    static func isAvailable(for locale: String) -> Bool {
        store.isAvailable(for: locale)
    }

    /// Acquire a strong reference; the returned `Handle`'s lifetime governs
    /// the refcount.
    static func acquire(for locale: String) -> Handle {
        Handle(inner: store.acquire(for: locale))
    }

    nonisolated static func parse(_ content: String) -> [ExactString: [String]] {
        var entries: [ExactString: [String]] = [:]
        for (key, value) in content.tableRows {
            guard key.count == 1 else { continue }
            // Spaces and C0 controls separate the phrases.
            let phrases = value.unicodeScalars
                .split(whereSeparator: { $0.value <= 0x20 })
                .map(String.init)
            guard !phrases.isEmpty else { continue }
            entries[ExactString(String(key))] = phrases
        }
        return entries
    }

    /// RAII handle: releasing it (nil-assign or dealloc) decrements the refcount.
    final class Handle {
        private let inner: RefCountedDictionary<[ExactString: [String]]>.Handle

        fileprivate init(inner: RefCountedDictionary<[ExactString: [String]]>.Handle) {
            self.inner = inner
        }

        func lookup(_ char: Character) -> [String] {
            inner.value[ExactString(char)] ?? []
        }
    }
}

extension InputEngine {
    /// Whether a dictionary is bundled for this engine's language.
    var hasAssociatedDictionary: Bool {
        guard let language = intendedLanguage else { return false }
        return AssociatedDictionary.isAvailable(for: language)
    }

    /// Reconcile a `Handle?` ivar against current toggle + locale. Engines call
    /// this from `load()` and `activate()`; idempotent.
    func reconcileAssociatedDictionary(handle: inout AssociatedDictionary.Handle?) {
        guard enableAssociatedMode, hasAssociatedDictionary, let lang = intendedLanguage else {
            handle = nil
            return
        }
        if handle == nil {
            handle = AssociatedDictionary.acquire(for: lang)
        }
    }
}
