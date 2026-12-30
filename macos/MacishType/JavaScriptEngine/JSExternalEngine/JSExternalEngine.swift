import Cocoa
import Combine
import CoreServices
import OSLog
import SwiftUI

/// A slot that runs the JS engine in a folder the user picks
/// (security-scoped) and reloads it on edit.
class JSExternalEngine: JavaScriptEngine {
    /// A slot's engine id is this and its number, as in `JSExternal2`.
    nonisolated static let idPrefix = "JSExternal"

    /// The slots Info.plist declares, in its order.
    static var slots: [JSExternalEngine] {
        InputEngine.engineIDs.compactMap { InputEngine.engine(forSuffix: $0) as? JSExternalEngine }
    }

    enum LoadStatus { case notConfigured, failed, loaded, stale }

    private let id: String

    override var engineID: String { id }

    override var slotKindName: String? { "JS" }

    let folderBookmark: SecurityScopedBookmark
    @Published private(set) var loadStatus: LoadStatus = .notConfigured

    private var folderObserver: AnyCancellable?
    private var watchStream: FSEventsWatcher?

    override var engineFolderURL: URL? { folderBookmark.url }

    override var externalSourceURL: URL? { engineFolderURL }

    override var externalDisplayName: String? {
        Self.normalizedDisplayName(manifest?.name?.resolved())
    }

    /// Kept until the manifest is read again or something in the folder
    /// changes: the folder may sit on a volume too slow to read at a switch.
    /// The outer nil is not read yet, the inner one nothing to show.
    private var cachedIcon: NSImage??

    override var externalIcon: NSImage? {
        if let cachedIcon { return cachedIcon }
        guard let manifest, let folder = folderBookmark.acquire() else { return nil }
        defer { folderBookmark.release() }
        let icon = Self.loadIcon(named: manifest.icon, in: folder)
            ?? manifest.label.map { EngineBadge.image(for: $0) }
            ?? super.externalIcon
        cachedIcon = .some(icon)
        return icon
    }

    /// `<engineFolder>/_storage/` — sandbox scope is held for the
    /// loaded lifetime (acquire in load, release in unload), so I/O
    /// here doesn't need bridge-side scope handling.
    override var storageURL: URL? {
        guard let folder = engineFolderURL else { return nil }
        return folder.appendingPathComponent("_storage")
    }

    override var storageInEngineFolder: Bool { true }

    override var hasExternalStorageWatcher: Bool { true }

    /// Canonical path of storageURL + trailing slash, cached so each
    /// FSEvent path can be cheaply prefix-matched. Cleared whenever
    /// the folder changes (clearStoredSettings) or engine unloads.
    private var cachedStoragePathPrefix: String?

    private func storagePathPrefix() -> String? {
        if let cached = cachedStoragePathPrefix { return cached }
        guard let url = storageURL else { return nil }
        let prefix = Self.canonicalPath(for: url) + "/"
        cachedStoragePathPrefix = prefix
        return prefix
    }

    init(engineID: String) {
        id = engineID
        folderBookmark = SecurityScopedBookmark(identifier: "\(id)_engineFolder")
        super.init()
        folderObserver = folderBookmark.$url
            .dropFirst()
            // @Published emits in willSet, so a plain sink runs while
            // `bookmark.url` storage is still the OLD value. Defer to next
            // runloop tick so reloadManifest sees the new value via
            // engineFolderURL.
            .receive(on: DispatchQueue.main)
            .sink { [weak self] _ in
                guard let self else { return }
                #if DEBUG
                Logger.javaScriptEngine.debug(
                    "\(self.engineID, privacy: .public) engine folder: \(self.folderBookmark.url?.path ?? "(cleared)", privacy: .public)"
                )
                #endif
                self.clearStoredSettings()
                if self.isLoaded {
                    // load() does its own reloadManifest — don't duplicate.
                    self.reloadExternalSource()
                } else {
                    // Inactive: just refresh preview for settings UI.
                    self.reloadManifest()
                }
            }
    }

    /// Folder swap → previous manifest's storage no longer applies. Clear
    /// the manifest-settings blob and the base candidate-window / typing
    /// sub-keys; the bookmark key is preserved so folder-picker persistence
    /// survives.
    private func clearStoredSettings() {
        let defaults = UserDefaults.standard
        defaults.removeObject(forKey: InputEngine.composedKey(
            engineID: engineID, subKey: InputEngine.manifestSettingsSubKey))
        defaults.removeObject(forKey: InputEngine.composedKey(
            engineID: engineID, subKey: InputEngine.manifestMenuSubKey))
        for subKey in InputEngine.resettableBaseSubKeys {
            defaults.removeObject(forKey: InputEngine.composedKey(
                engineID: engineID, subKey: subKey))
        }
        cachedStoragePathPrefix = nil
    }

    /// User picked a different folder, or a watched file changed. Don't
    /// unload yet — keep current JSContext / scope alive so the active
    /// session isn't disrupted. Next activate() detects stale and swaps.
    private func markStale(reason: String) {
        guard loadStatus == .loaded else { return }
        // .notConfigured / .failed: leave as-is; activate() retries fresh anyway.
        loadStatus = .stale
        Logger.javaScriptEngine.info(
            "engine marked stale (\(reason, privacy: .public))"
        )
    }

    override func refreshExternalDisplayName() async {
        guard manifest == nil else { return }
        let contents = await folderBookmark.readInBackground { Self.readManifest(in: $0) }
        guard let contents, manifest == nil else { return }
        applyManifest(contents)
    }

    /// The stale swap `activate()` makes, for an engine only a lookup loaded:
    /// ending the lookup unloads it, so this prepare loads the new source.
    override func prepareReverseLookup() async -> Bool {
        if loadStatus == .stale, lookupOwnsLoad, InputEngine.autoReloadOnModified {
            endReverseLookup()
        }
        return await super.prepareReverseLookup()
    }

    override func activate(context: InputEngineContext, clientIdentifier: String?) {
        // .stale: folder changed; need fresh load on new folder. Must release
        //   OLD scope before super.activate calls load() with the NEW folder.
        // .failed: JavaScriptEngine.load() self-cleans on failure (defer),
        //   so retry just works — no special handling here.
        // .notConfigured / .loaded: no-op (super.activate's `if !isLoaded` gates).
        if loadStatus == .stale, InputEngine.autoReloadOnModified {
            unload()
        }
        super.activate(context: context, clientIdentifier: clientIdentifier)
    }

    override func load() {
        guard let folder = folderBookmark.acquire() else {
            loadStatus = .notConfigured
            // super.load() (which calls reloadManifest) won't run on this
            // short-circuit. Without an explicit re-read, an unload→load
            // chain after the bookmark is cleared leaves manifest stale —
            // engine.manifest keeps the previous folder's parsed value and
            // SwiftUI views holding it don't refresh.
            reloadManifest()
            return
        }
        super.load()
        if isModuleLoaded {
            loadStatus = .loaded
            watchStream = FSEventsWatcher(paths: [folder.path]) { [weak self] paths in
                self?.handleFSEvents(paths: paths)
            }
            if watchStream == nil {
                Logger.javaScriptEngine.error(
                    "FSEvents stream creation failed for \(folder.path, privacy: .public)"
                )
            }
        } else if executionWasTerminated {
            // Runaway init loop: drop the folder so we don't re-hang on
            // every activate. The author fixes the loop and re-selects it.
            Logger.javaScriptEngine.fault(
                "engine '\(self.engineID, privacy: .public)' load timed out — clearing engine folder; fix the runaway loop and re-select it"
            )
            loadStatus = .notConfigured
            folderBookmark.clear()
        } else {
            loadStatus = .failed
            folderBookmark.release()
        }
    }

    /// Scope-per-call: pair acquire/release so settings-only invocations
    /// don't leak scope when user never enables the IME. acquire() failure
    /// (stale / revoked bookmark) short-circuits to nil so base
    /// reloadManifest sets manifest = nil without logging a misleading
    /// read failure.
    override func readManifestFromDisk() -> ManifestContents {
        cachedIcon = nil
        guard folderBookmark.acquire() != nil else { return (nil, nil) }
        defer { folderBookmark.release() }
        return super.readManifestFromDisk()
    }

    override func unload() {
        watchStream = nil
        super.unload()
        folderBookmark.release()
        cachedStoragePathPrefix = nil
        loadStatus = .notConfigured
    }

    static func configureFolderPanel(_ panel: NSOpenPanel) {
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
    }

    /// The slot a folder suggested from outside the app goes to, out of the
    /// folders the slots hold: the one that already has it, else the first
    /// without a folder, else the first, whose engine it would replace.
    nonisolated static func slotIndex(forSuggestedFolder path: String, among folders: [String?]) -> Int? {
        folders.firstIndex(of: path) ?? folders.firstIndex(of: nil) ?? folders.indices.first
    }

    static func slot(forSuggestedFolder folder: URL) -> JSExternalEngine? {
        let slots = Self.slots
        return slotIndex(
            forSuggestedFolder: folder.path, among: slots.map { $0.folderBookmark.url?.path }
        ).map { slots[$0] }
    }

    /// Opens the folder picker inside `folder`, where Open with nothing
    /// selected picks the folder itself. A suggestion never sets the folder
    /// on its own: the user's pick is the consent to load code that sees
    /// every key typed.
    func suggestFolder(_ folder: URL, parent: NSWindow?) async {
        if folderBookmark.url?.path == folder.path {
            return
        }
        let message = folderBookmark.url == nil
            ? String(localized: "Load the JS engine in this folder?")
            : String(localized: "Load the JS engine in this folder? It replaces the engine in “\(InputEngine.inputModeName(forEngineID: engineID))”.")
        await folderBookmark.pick(
            parent: parent,
            configure: { panel in
                Self.configureFolderPanel(panel)
                panel.directoryURL = folder
                panel.message = message
            },
            validate: pickValidationError
        )
    }

    /// Manifest content errors (malformed JSON, invalid entry) are
    /// intentionally NOT checked here — they surface as `.failed` after
    /// load, where the status string explains the failure in context.
    private func pickValidationError(_ folder: URL) async -> (title: String, message: String)? {
        guard Self.hasValidManifest(in: folder) else {
            return (
                title: String(localized: "Invalid engine folder"),
                message: String(localized: "Selected folder must contain manifest.json")
            )
        }
        // Two engines on one folder would share its `_storage/`, each taking
        // the other's writes for changes made outside the app. A slot that
        // doesn't answer isn't on this folder, whose manifest was just read.
        let path = Self.canonicalPath(for: folder)
        for slot in Self.slots where slot !== self {
            guard await slot.folderBookmark.currentPath() == path else { continue }
            return (
                title: String(localized: "Engine folder already in use"),
                message: String(localized: "“\(InputEngine.inputModeName(forEngineID: slot.engineID))” has this folder loaded. A folder can be loaded in one input source at a time.")
            )
        }
        return nil
    }

    override func handleKey(
        context: InputEngineContext,
        keyEvent: KeyEventInput,
        candidateWindow: CandidateWindowState
    ) -> EngineHandleResult {
        // .stale still runs the old engine until the next activate swaps it;
        // a failed load gets the base's prompt.
        guard loadStatus != .notConfigured else {
            return statusPromptResult(
                keyEvent: keyEvent, context: context,
                message: String(localized: "Choose engine folder"))
        }
        return super.handleKey(
            context: context, keyEvent: keyEvent, candidateWindow: candidateWindow)
    }

    override var settingsView: AnyView {
        AnyView(JSExternalSettingsView(engine: self))
    }

    private struct LoadFailureRow: View {
        let message: String

        var body: some View {
            VStack(alignment: .leading, spacing: 4) {
                Label {
                    Text("Engine load failed")
                } icon: {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .foregroundStyle(.red)
                }
                Text(verbatim: message)
                    .font(.callout.monospaced())
                    .foregroundStyle(.secondary)
                    .textSelection(.enabled)
                    .padding(.leading, 24)
            }
        }
    }

    private struct JSExternalSettingsView: View {
        @ObservedObject var engine: JSExternalEngine

        var body: some View {
            InputEngine.settingsForm {
                BookmarkPickerSection(
                    title: "Engine folder",
                    placeholder: "Not selected",
                    buttonTitle: "Choose Folder…",
                    engineID: engine.engineID,
                    bookmark: engine.folderBookmark,
                    validatePick: engine.pickValidationError,
                    configurePanel: { JSExternalEngine.configureFolderPanel($0) }
                ) {
                    if let error = engine.lastLoadError {
                        LoadFailureRow(message: error)
                    }
                    if engine.loadStatus == .stale, !InputEngine.autoReloadOnModified {
                        InputEngine.ExternalEngineReloadRow {
                            engine.applyPendingExternalChange()
                        }
                    }
                }
                if engine.lastLoadError == nil {
                    JavaScriptEngine.ManifestSettingsSections(engine: engine)
                }
            }
            .onAppear {
                // Inactive engine: re-read disk on every tab entry (FSEvents
                // only watches once .loaded, so no markStale path applies
                // here). Stale engine: force swap so it catches up.
                if !engine.isLoaded {
                    engine.reloadManifest()
                } else if engine.loadStatus == .stale, InputEngine.autoReloadOnModified {
                    engine.reloadExternalSource()
                }
            }
        }
    }

    /// `_storage/` paths route to the storage-event pipeline; other
    /// import-graph hits, or the folder itself disappearing, trigger
    /// reload via markStale.
    private func handleFSEvents(paths: [String]) {
        // Deleting or moving away the folder reports the folder alone, with
        // nothing for the files inside it.
        if let folder = engineFolderURL, !FileManager.default.fileExists(atPath: folder.path) {
            markStale(reason: "engine folder gone: \(folder.path)")
            return
        }
        let storagePrefix = storagePathPrefix()
        // FSEvents reports a tracked file under its canonical name, so other
        // names skip the canonicalPath syscalls.
        let trackedNames = Set(loadedFilePaths.map { ($0 as NSString).lastPathComponent })
        var trackedHit: String?
        var sawNonStorage = false
        for path in paths {
            let maybeStorage = path.contains("/_storage/")
            if !maybeStorage, !trackedNames.contains((path as NSString).lastPathComponent) {
                sawNonStorage = true
                continue
            }
            let canonical = Self.canonicalPath(ofChangedEntry: path)
            if maybeStorage, let storagePrefix,
               canonical.hasPrefix(storagePrefix) {
                handleStorageEvent(path: path)
                continue
            }
            // Only the engine's own `_storage/` is storage; a nested folder of
            // that name is ordinary engine content.
            sawNonStorage = true
            // Keep scanning — the batch may still carry storage events.
            if trackedHit == nil, loadedFilePaths.contains(canonical) {
                trackedHit = path
            }
        }
        // Storage writes, the most frequent batches, can't make a failed fetch
        // target fetchable.
        if sawNonStorage {
            cachedIcon = nil
            recheckFailedFetchTargets()
        }
        if let trackedHit {
            // Notify on every change, independent of the loaded→stale guard, so
            // repeated edits while a reload is pending still surface.
            notifyExternalModified(changedFile: trackedHit)
            markStale(reason: "tracked file changed: \(trackedHit)")
        }
    }

    override func fetchRecheckFinished(recovered: [URL]) {
        guard let path = recovered.first?.path(percentEncoded: false) else { return }
        notifyExternalModified(changedFile: path)
        markStale(reason: "failed fetch target resolves now: \(path)")
    }
}
