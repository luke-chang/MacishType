import Cocoa
import Combine
import CoreServices
import OSLog
import SwiftUI
import UniformTypeIdentifiers

/// A slot that loads a user-picked `.cin` file (security-scoped) and
/// hot-reloads it on edit.
final class CINExternalEngine: CINEngine {
    /// A slot's engine id is this and its number, as in `CINExternal2`.
    nonisolated static let idPrefix = "CINExternal"

    private let id: String

    override var engineID: String { id }

    override var slotKindName: String? { "CIN" }

    let fileBookmark: SecurityScopedBookmark

    private var fileObserver: AnyCancellable?
    private var coverageObserver: (any NSObjectProtocol)?
    private var watchStream: FSEventsWatcher?
    private var watchedCanonicalPath: String?

    /// Set when the watched file changes mid-session; the reload is deferred
    /// to the next `activate()` so it never swaps the table while the user is
    /// composing.
    @Published private(set) var isStale = false

    override var cinTableURL: URL? { fileBookmark.url }

    override var externalSourceURL: URL? { cinTableURL }

    override var externalSourceKind: ExternalSourceKind { .table }

    /// The table's name as last read. It outlives the table, so the slot is
    /// still called by it while nothing is loaded.
    @Published private var tableName: String?

    override var externalDisplayName: String? { tableName }

    override func replaceTable(_ newTable: CINTable?) {
        super.replaceTable(newTable)
        if let newTable { tableName = Self.displayName(of: newTable) }
    }

    nonisolated private static func displayName(of table: CINTable) -> String? {
        normalizedDisplayName(table.cname ?? table.ename)
    }

    init(engineID: String) {
        id = engineID
        fileBookmark = SecurityScopedBookmark(identifier: "\(id)_tableFile")
        super.init()
        fileObserver = fileBookmark.$url
            .dropFirst()
            .sink { [weak self] _ in
                guard let self else { return }
                // A newly picked table is a fresh input method: reset settings
                // to defaults. Clear synchronously (on the willSet) so Settings
                // never shows the new file with the old table's options; the new
                // URL is stored only after this returns, so defer the parse.
                self.replaceTable(nil)
                self.tableName = nil
                self.clearTableSettings()
                self.reloadConfig()
                DispatchQueue.main.async { [weak self] in
                    guard let self else { return }
                    if self.isLoaded {
                        self.reloadExternalSource()
                    } else {
                        self.refreshTableForSettings()
                    }
                }
            }
        // Font install/removal can change which scopes a table offers; refresh
        // the picker (filtering is at-lookup, so it stays current on its own).
        coverageObserver = NotificationCenter.default.addObserver(
            forName: FontCoverage.coverageDidChange, object: nil, queue: .main
        ) { [weak self] _ in
            guard let self else { return }
            self.invalidateScopeAvailability()
            self.objectWillChange.send()
        }
    }

    /// Reset this engine's persisted settings to defaults — the candidate
    /// window / typing base keys plus the CIN preview-mode key (a newly loaded
    /// table is a fresh slate).
    private func clearTableSettings() {
        let defaults = UserDefaults.standard
        for subKey in InputEngine.resettableBaseSubKeys + [CINEngine.previewCandidatesSubKey] {
            defaults.removeObject(forKey: InputEngine.composedKey(engineID: engineID, subKey: subKey))
        }
    }

    // MARK: - Lifecycle (scope held for the loaded lifetime)

    /// A stale table (watched file edited) is swapped here rather than on the
    /// FSEvent itself, so an in-progress composition is never disrupted.
    override func activate(context: InputEngineContext, clientIdentifier: String?) {
        // unload() clears the flag, and super.activate always loads once unloaded.
        if isStale, InputEngine.autoReloadOnModified {
            unload()
        }
        super.activate(context: context, clientIdentifier: clientIdentifier)
    }

    /// The stale swap `activate()` makes, for an engine only a lookup loaded:
    /// ending the lookup unloads it, so this prepare loads the new table.
    override func prepareReverseLookup() async -> Bool {
        if isStale, lookupOwnsLoad, InputEngine.autoReloadOnModified {
            endReverseLookup()
        }
        return await super.prepareReverseLookup()
    }

    /// Parse with the security scope held (acquired by the caller or here).
    override func refreshTableForSettings() {
        guard table == nil, fileBookmark.acquire() != nil else { return }
        defer { fileBookmark.release() }
        loadTableIfNeeded()
    }

    /// Parses the file once for its name and lets the table go: one kept
    /// outside a load is not watched, and a later load would go on using it
    /// after the file changed.
    override func refreshExternalDisplayName() async {
        guard tableName == nil else { return }
        let name = await fileBookmark.readInBackground { CINTable(contentsOf: $0).flatMap(Self.displayName) }
        guard let name, tableName == nil else { return }
        tableName = name
    }

    override func load() {
        guard fileBookmark.acquire() != nil else { return }
        loadTableIfNeeded()
        guard table != nil else {
            fileBookmark.release()
            return
        }
        super.load()
        if let url = fileBookmark.url { startWatching(fileURL: url) }
    }

    override func unload() {
        stopWatching()
        isStale = false
        super.unload()
        fileBookmark.release()
    }

    /// Watched file changed or its folder is gone: defer the reload to the next
    /// `activate()` (keeps the running table until the user is between
    /// compositions). Edge-triggered — republishing on every save would churn
    /// the Settings view.
    private func markStale(reason: String) {
        guard isLoaded, !isStale else { return }
        isStale = true
        Logger.inputEngine.info("\(self.engineID, privacy: .public) table marked stale (\(reason, privacy: .public))")
    }

    // MARK: - Key handling (status prompt when no table)

    override func handleKey(
        context: InputEngineContext, keyEvent: KeyEventInput, candidateWindow: CandidateWindowState
    ) -> EngineHandleResult {
        if table != nil {
            return super.handleKey(
                context: context, keyEvent: keyEvent, candidateWindow: candidateWindow)
        }
        // No usable table: show a prompt instead of composing.
        return statusPromptResult(keyEvent: keyEvent, context: context, message: statusMessage)
    }

    private var statusMessage: String {
        cinTableURL == nil
            ? String(localized: "Select a CIN table")
            : String(localized: "CIN table load failed")
    }

    // MARK: - Settings

    override var settingsView: AnyView {
        AnyView(CINExternalSettingsView(engine: self))
    }

    nonisolated fileprivate static func validatePick(_ url: URL) -> (title: String, message: String)? {
        if CINTable(contentsOf: url) != nil { return nil }
        return (
            title: String(localized: "Invalid CIN table"),
            message: String(localized: "The selected file is not a valid .cin table.")
        )
    }

    // MARK: - FSEvents watcher

    private func startWatching(fileURL: URL) {
        let directory = fileURL.deletingLastPathComponent()
        watchedCanonicalPath = Self.canonicalPath(for: fileURL)
        watchStream = FSEventsWatcher(paths: [directory.path]) { [weak self] paths in
            self?.handleFSEvents(paths: paths)
        }
        if watchStream == nil {
            Logger.inputEngine.error("\(self.engineID, privacy: .public) FSEvents creation failed for \(directory.path, privacy: .public)")
        }
    }

    private func stopWatching() {
        watchStream = nil
        watchedCanonicalPath = nil
    }

    private func handleFSEvents(paths: [String]) {
        guard let target = watchedCanonicalPath else { return }
        // Deleting or moving away the watched folder reports the folder alone,
        // with nothing for the table inside it.
        let directory = (target as NSString).deletingLastPathComponent
        if !FileManager.default.fileExists(atPath: directory) {
            markStale(reason: "table folder gone: \(directory)")
            return
        }
        // The watched directory may be as busy as ~/Downloads; changes to the
        // target are reported under its own name.
        let targetName = (target as NSString).lastPathComponent
        for path in paths where (path as NSString).lastPathComponent == targetName
            && Self.canonicalPath(ofChangedEntry: path) == target {
            // Notify on every change, independent of the stale guard, so
            // repeated edits while a reload is pending still surface.
            notifyExternalModified(changedFile: path)
            markStale(reason: "file changed")
            break
        }
    }

}

private struct CINExternalSettingsView: View {
    // Observe the engine so the sections re-derive whenever the table changes
    // (the deferred fileObserver re-parses after a file swap).
    @ObservedObject var engine: CINExternalEngine
    @ObservedObject var bookmark: SecurityScopedBookmark

    init(engine: CINExternalEngine) {
        self.engine = engine
        self.bookmark = engine.fileBookmark
    }

    var body: some View {
        InputEngine.settingsForm {
            BookmarkPickerSection(
                title: "CIN table",
                placeholder: "Not selected",
                buttonTitle: "Choose File…",
                engineID: engine.engineID,
                bookmark: bookmark,
                validatePick: CINExternalEngine.validatePick,
                configurePanel: { panel in
                    panel.canChooseDirectories = false
                    panel.canChooseFiles = true
                    if let cinType = UTType(filenameExtension: "cin") {
                        panel.allowedContentTypes = [cinType]
                    }
                }
            ) {
                if engine.isStale, !InputEngine.autoReloadOnModified {
                    InputEngine.ExternalEngineReloadRow {
                        engine.applyPendingExternalChange()
                    }
                }
            }
            // Other options only make sense once a table is loaded.
            if engine.table != nil {
                InputEngine.CandidateWindowSection(engine: engine)
                CINTypingSection(engine: engine)
            }
        }
        // Catch a stale engine up here; otherwise parse for display when opened
        // inactive (a file swap is handled by the engine's fileObserver).
        .onAppear {
            if engine.isStale, InputEngine.autoReloadOnModified {
                engine.reloadExternalSource()
            } else {
                engine.refreshTableForSettings()
            }
        }
    }
}
