import AppKit
import Combine
import OSLog
import SwiftUI

/// Persists a user-selected file or folder URL across launches via
/// `URL.bookmarkData(options: .withSecurityScope)`, and manages the
/// security-scoped resource lifecycle.
///
/// Class is intentionally not `@MainActor`-isolated so engines (which run
/// on IMKit's main-thread dispatch but aren't formally main-actor) can
/// hold instances as stored properties. UI methods that mutate the
/// `@Published` state (`pick`, `clear`) are individually `@MainActor`.
final class SecurityScopedBookmark: ObservableObject {
    let identifier: String
    private var bookmarkKey: String { "\(identifier)_bookmarkData" }

    @Published private(set) var url: URL?
    private var activeScopedURL: URL?
    private var refCount: Int = 0

    init(identifier: String) {
        self.identifier = identifier
        url = resolveBookmark()
    }

    @MainActor private static var lastQueuedPick: Task<Void, Never>?

    /// Runs `body`, which may open a picker, after every one queued before it
    /// is done. Until then a bookmark `body` goes by may be about to change.
    @MainActor
    static func queuePick(_ body: @escaping @MainActor () async -> Void) {
        let previous = lastQueuedPick
        lastQueuedPick = Task {
            await previous?.value
            await body()
        }
    }

    /// On accept, `validate` gates the bookmark write —
    /// returning a non-nil `(title, message)` rejects the pick and
    /// surfaces it as a sheet alert on `parent`.
    @MainActor
    func pick(
        parent: NSWindow?,
        configure: (NSOpenPanel) -> Void,
        validate: @MainActor (URL) async -> (title: String, message: String)?
    ) async {
        let panel = NSOpenPanel()
        panel.allowsMultipleSelection = false
        configure(panel)

        let response = await panel.beginSheetSafely(for: parent)
        guard response == .OK, let picked = panel.url else { return }

        if let failure = await validate(picked) {
            await Self.presentValidationAlert(failure: failure, parent: parent)
            return
        }

        do {
            let data = try picked.bookmarkData(
                options: .withSecurityScope,
                includingResourceValuesForKeys: nil,
                relativeTo: nil
            )
            UserDefaults.standard.set(data, forKey: bookmarkKey)
        } catch {
            Logger.securityScopedBookmark.error(
                "bookmark write failed for \(self.identifier, privacy: .public): \(String(describing: error), privacy: .public)"
            )
            return
        }

        // Skip republish if user re-picked the same folder — @Published fires
        // on every assign, which would spuriously trigger downstream observers.
        if url != picked {
            forceResetScope()  // drop old folder's scope before url change
            url = picked
        }
        EngineModifiedNotifier.shared.promptToEnableIfFirstTime(parent: parent)
    }

    @MainActor
    private static func presentValidationAlert(
        failure: (title: String, message: String),
        parent: NSWindow?
    ) async {
        let alert = NSAlert()
        alert.messageText = failure.title
        alert.informativeText = failure.message
        alert.alertStyle = .warning
        if let parent {
            await alert.beginSheetModal(for: parent)
        } else {
            alert.runModal()
        }
    }

    @MainActor
    func clear() {
        UserDefaults.standard.removeObject(forKey: bookmarkKey)
        forceResetScope()
        url = nil
    }

    /// Acquires the security scope for `url` and increments an internal
    /// ref count. Only the first acquire starts the system scope; subsequent
    /// calls on the same target are bookkeeping-only. Caller must pair with
    /// `release()`. URL change (via pick / clear) forcibly resets count;
    /// pending releases from old-URL owners become silent no-ops.
    ///
    /// Returns nil when no bookmark stored OR when
    /// `startAccessingSecurityScopedResource()` returns false (dead bookmark).
    ///
    /// Caller is responsible for serializing access. In practice all
    /// callers run on main: IMKit dispatches engine.load()/unload() on
    /// main thread, FSEvents callback is set to the main DispatchQueue.
    func acquire() -> URL? {
        guard let target = url else { return nil }
        if activeScopedURL == nil {
            guard target.startAccessingSecurityScopedResource() else {
                return nil
            }
            activeScopedURL = target
        }
        refCount += 1
        return activeScopedURL
    }

    func release() {
        // Silent no-op when count is already 0 — expected after
        // `forceResetScope()` invalidated outstanding owners (e.g. user
        // picked a different folder while old engine still held a count).
        guard refCount > 0 else { return }
        refCount -= 1
        if refCount == 0 {
            activeScopedURL?.stopAccessingSecurityScopedResource()
            activeScopedURL = nil
        }
    }

    /// Runs `read` on the picked file or folder off the main thread. nil when
    /// nothing is picked, access is refused, or another pick took its place
    /// meanwhile. The scope is `read`'s own: `acquire`'s count starts over when
    /// `url` changes, so a late `release` would take a scope from its new owner.
    func readInBackground<Value: Sendable>(_ read: @escaping @Sendable (URL) -> Value) async -> Value? {
        guard let target = url else { return nil }
        let value: Value? = await withCheckedContinuation { continuation in
            DispatchQueue.global(qos: .userInitiated).async {
                guard target.startAccessingSecurityScopedResource() else {
                    continuation.resume(returning: nil)
                    return
                }
                defer { target.stopAccessingSecurityScopedResource() }
                continuation.resume(returning: read(target))
            }
        }
        return url == target ? value : nil
    }

    /// Canonical path of what was picked, where it is now: `url` still has the
    /// old one after a move. nil when nothing is picked, or its volume doesn't
    /// answer in time.
    func currentPath() async -> String? {
        guard let data = UserDefaults.standard.data(forKey: bookmarkKey) else { return nil }
        return await Self.answer(within: 2) {
            var isStale = false
            let resolved = try? URL(
                resolvingBookmarkData: data,
                options: [.withSecurityScope, .withoutUI, .withoutMounting],
                bookmarkDataIsStale: &isStale)
            return resolved.map(InputEngine.canonicalPath(for:))
        }
    }

    /// What `read` returns, off the main thread, or nil after `seconds`: on a
    /// volume that doesn't answer, `read` can block for minutes.
    nonisolated static func answer<Value: Sendable>(
        within seconds: TimeInterval, _ read: @escaping @Sendable () -> Value?
    ) async -> Value? {
        let (answers, continuation) = AsyncStream<Value?>.makeStream()
        DispatchQueue.global(qos: .userInitiated).async { continuation.yield(read()) }
        DispatchQueue.global().asyncAfter(deadline: .now() + seconds) { continuation.finish() }
        for await answer in answers { return answer }
        return nil
    }

    private func forceResetScope() {
        activeScopedURL?.stopAccessingSecurityScopedResource()
        activeScopedURL = nil
        refCount = 0
    }

    private func resolveBookmark() -> URL? {
        guard let data = UserDefaults.standard.data(forKey: bookmarkKey) else { return nil }
        var isStale = false
        guard let resolved = try? URL(
            resolvingBookmarkData: data,
            options: .withSecurityScope,
            bookmarkDataIsStale: &isStale
        ) else {
            // Corrupt / unresolvable — drop it so we stop retrying every launch;
            // the engine falls back to not-configured until the user re-picks.
            dropBookmark(reason: "unresolvable")
            return nil
        }
        guard isStale else { return resolved }
        return refreshStaleBookmark(resolved)
    }

    /// Re-create a stale bookmark. Creating a security-scoped bookmark needs
    /// the URL under an active scope, so access it across `bookmarkData`. If
    /// the target is gone/inaccessible, drop the stored bookmark and return
    /// nil so the engine falls back to not-configured rather than log-erroring
    /// every launch. Trade-off: a bookmark to a temporarily-unmounted volume
    /// is also dropped, requiring a re-pick.
    private func refreshStaleBookmark(_ resolved: URL) -> URL? {
        let accessed = resolved.startAccessingSecurityScopedResource()
        defer { if accessed { resolved.stopAccessingSecurityScopedResource() } }
        guard accessed, FileManager.default.fileExists(atPath: resolved.path) else {
            dropBookmark(reason: "target unavailable")
            return nil
        }
        if let fresh = try? resolved.bookmarkData(
            options: .withSecurityScope,
            includingResourceValuesForKeys: nil,
            relativeTo: nil
        ) {
            UserDefaults.standard.set(fresh, forKey: bookmarkKey)
        }
        return resolved
    }

    private func dropBookmark(reason: String) {
        UserDefaults.standard.removeObject(forKey: bookmarkKey)
        Logger.securityScopedBookmark.notice(
            "cleared bookmark for \(self.identifier, privacy: .public): \(reason, privacy: .public)"
        )
    }
}

extension NSOpenPanel {
    @MainActor
    fileprivate func beginSheetSafely(for parent: NSWindow?) async -> NSApplication.ModalResponse {
        await withCheckedContinuation { continuation in
            if let parent {
                self.beginSheetModal(for: parent) { response in
                    continuation.resume(returning: response)
                }
            } else {
                self.begin { response in
                    continuation.resume(returning: response)
                }
            }
        }
    }
}

// MARK: - Settings UI

struct BookmarkPickerSection<StatusRow: View>: View {
    let title: LocalizedStringKey
    let placeholder: LocalizedStringKey
    let buttonTitle: LocalizedStringKey
    let engineID: String
    @ObservedObject var bookmark: SecurityScopedBookmark
    let validatePick: @MainActor (URL) async -> (title: String, message: String)?
    let configurePanel: (NSOpenPanel) -> Void
    /// Extra rows in the same section, below the picker (e.g. a status row).
    @ViewBuilder let statusRow: () -> StatusRow

    var body: some View {
        Section(title) {
            VStack(alignment: .leading, spacing: 8) {
                // Two branches: Text(verbatim:) for runtime-resolved paths,
                // Text(_:LocalizedStringKey) for the placeholder so .xcstrings
                // lookup runs. String(localized:) doesn't accept LocalizedStringKey.
                if let path = bookmark.url?.path {
                    Text(verbatim: path)
                        .lineLimit(2)
                        .truncationMode(.middle)
                        .foregroundStyle(.primary)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .help(path)
                        .textSelection(.enabled)
                } else {
                    Text(placeholder)
                        .foregroundStyle(.secondary)
                        .frame(maxWidth: .infinity, alignment: .leading)
                }
                HStack {
                    Spacer()
                    if bookmark.url != nil {
                        Button("Clear") { bookmark.clear() }
                    }
                    Button(buttonTitle) {
                        let parent = NSApp.keyWindow
                        SecurityScopedBookmark.queuePick {
                            await bookmark.pick(
                                parent: parent, configure: configurePanel, validate: validatePick)
                        }
                    }
                }
            }
            statusRow()
            if bookmark.url != nil {
                InputEngine.InputSourceNotice(engineID: engineID)
            }
        }
    }
}
