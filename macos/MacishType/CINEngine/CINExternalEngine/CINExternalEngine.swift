import Cocoa
import Combine
import CoreServices
import OSLog
import SwiftUI
import UniformTypeIdentifiers

/// CIN engine that loads a user-picked `.cin` file (security-scoped) and
/// hot-reloads it on edit.
final class CINExternalEngine: CINEngine {
    static let shared = CINExternalEngine()

    override var engineID: String { "CINExternal" }

    /// The loaded table's display name (`%cname`/`%ename`), published to back
    /// `externalDisplayNamePublisher`. nil when no table is loaded.
    @Published private(set) var displayName: String?

    let fileBookmark = SecurityScopedBookmark(identifier: "CINExternal_tableFile")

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

    override var externalDisplayName: String? {
        Self.normalizedDisplayName(displayName)
    }

    override var externalDisplayNamePublisher: AnyPublisher<String?, Never> {
        $displayName.map(Self.normalizedDisplayName).eraseToAnyPublisher()
    }

    override init() {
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
        // load() clears the flag, and super.activate always loads once unloaded.
        if isStale, isLoaded, InputEngine.autoReloadOnModified {
            unload()
        }
        super.activate(context: context, clientIdentifier: clientIdentifier)
    }

    /// Parse with the security scope held (acquired by the caller or here).
    override func refreshTableForSettings() {
        guard table == nil, fileBookmark.acquire() != nil else { return }
        defer { fileBookmark.release() }
        loadTableIfNeeded()
    }

    override func load() {
        isStale = false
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
        super.unload()
        fileBookmark.release()
    }

    override func replaceTable(_ newTable: CINTable?) {
        // The Settings view reads `table` directly, so notify observers of the
        // change explicitly rather than leaning on the displayName publisher.
        objectWillChange.send()
        super.replaceTable(newTable)
        displayName = newTable.flatMap { $0.cname ?? $0.ename }
    }

    /// Watched file changed or its folder is gone: defer the reload to the next
    /// `activate()` (keeps the running table until the user is between
    /// compositions). Edge-triggered — republishing on every save would churn
    /// the Settings view.
    private func markStale(reason: String) {
        guard isLoaded, !isStale else { return }
        isStale = true
        Logger.inputEngine.info("CINExternal table marked stale (\(reason, privacy: .public))")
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
            Logger.inputEngine.error("CINExternal FSEvents creation failed for \(directory.path, privacy: .public)")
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
    // (replaceTable fires objectWillChange; the deferred fileObserver re-parses
    // after a file swap).
    @ObservedObject var engine: CINExternalEngine
    @ObservedObject var bookmark: SecurityScopedBookmark

    init(engine: CINExternalEngine) {
        self.engine = engine
        self.bookmark = engine.fileBookmark
    }

    var body: some View {
        let table = engine.table
        let availability = engine.scopeAvailability
        InputEngine.settingsForm {
            BookmarkPickerSection(
                title: "CIN table",
                placeholder: "Not selected",
                buttonTitle: "Choose File…",
                bookmark: bookmark,
                validatePick: CINExternalEngine.validatePick,
                configurePanel: { panel in
                    panel.canChooseDirectories = false
                    panel.canChooseFiles = true
                    if let cinType = UTType(filenameExtension: "cin") {
                        panel.allowedContentTypes = [cinType]
                    }
                },
                onPicked: { parent in
                    EngineModifiedNotifier.shared.promptToEnableIfFirstTime(parent: parent)
                }
            ) {
                if engine.isStale, !InputEngine.autoReloadOnModified {
                    InputEngine.ExternalEngineReloadRow {
                        engine.applyPendingExternalChange()
                    }
                }
            }
            // Other options only make sense once a table is loaded.
            if table != nil {
                InputEngine.CandidateWindowSection(engine: engine)
                Section("Typing") {
                    InputEngine.EnableAssociatedModeToggle(engine: engine)
                    if table?.isPreviewable == true {
                        CINPreviewCandidatesToggle(engine: engine)
                    }
                    if availability.showsPicker {
                        InputEngine.CharacterSetScopePicker(engine: engine, availability: availability)
                    }
                }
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
