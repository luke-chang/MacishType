import Cocoa
import Combine
import JavaScriptCore
import OSLog
import SwiftUI

/// Abstract base class for `InputEngine`s implemented in JavaScript.
///
/// Subclasses must override `engineID` (system-level identity) and
/// `engineFolderURL` (URL of the engine's folder — bundle resource or
/// external location). The folder must contain a `manifest.json` at its
/// root with an `entry` field naming the JS entry module relative to the
/// folder. Each per-text-field `InputEngineContext` gets its own JS class
/// instance constructed lazily from the entry module's default export.
///
/// The default `importRoot` is the entire engine folder; subclasses
/// override `importRoot` only to narrow the import scope (e.g. limit to
/// `src/`).
///
/// Do not instantiate `JavaScriptEngine` directly — it has no `engineID`
/// of its own and will fatalError on first config read.
///
/// Uses WebKit's private JavaScriptCore module API (declared in
/// `JSCSPI.h` bridging header) to load engine code as ES modules.
class JavaScriptEngine: InputEngine {

    var engineFolderURL: URL? { nil }

    /// File-system root for engine-local `import` resolution (which JS
    /// sees as `engine:///<path>` URLs); module imports resolving outside
    /// it are rejected. Defaults to the whole engine folder so subdir
    /// entries (e.g. `src/index.js`) can import siblings; subclasses
    /// override only to narrow.
    var importRoot: URL? { engineFolderURL }

    /// Root directory for this engine's `localStorage`. nil signals
    /// "no writable location" to bridges, which surface as logged
    /// no-ops rather than writing to a fallback the user can't find.
    var storageURL: URL? {
        guard let bundleID = Bundle.main.bundleIdentifier else { return nil }
        let support = FileManager.default.urls(
            for: .applicationSupportDirectory, in: .userDomainMask)[0]
        return support
            .appendingPathComponent(bundleID)
            .appendingPathComponent(engineID)
    }

    /// `storageURL` is a folder directly inside the engine folder.
    var storageInEngineFolder: Bool { false }

    /// Computed per call so folder swap (JSExternal) picks up the new
    /// location immediately.
    private var storage: JavaScriptStorage? {
        guard let url = storageURL else { return nil }
        return JavaScriptStorage(rootURL: url, isInEngineFolder: storageInEngineFolder)
    }

    /// Author-facing reason from the static manifest/entry checks, written
    /// only by `reloadManifest`; JS-level load failures stay log-only.
    @Published private(set) var lastLoadError: String?

    /// True when a subclass-provided FSEvent watcher already covers
    /// `storageURL`. Bundle-resource engines have no folder watcher
    /// of their own, so they need a lazy dedicated stream — see
    /// `updateStorageWatcher`. `JSExternalEngine` overrides to true.
    var hasExternalStorageWatcher: Bool { false }

    /// Last on-disk state our own setItem/removeItem/clear produced,
    /// keyed by canonical path. An FSEvent whose stat matches the
    /// record is our own echo and is not redispatched; a mismatch
    /// means an external write took over. Records are never consumed
    /// by a match, so any number of coalesced echoes stay silent.
    /// Touched only on main.
    private enum SelfWriteState: Equatable {
        case written(mtime: Date, size: Int, fileNumber: Int)
        case removed
    }
    private var recentSelfWrites: [String: SelfWriteState] = [:]

    /// Any stat failure (missing file, unreadable volume) maps to
    /// `.removed`: a `.written` record then mismatches and the event
    /// dispatches (fail open), while a `.removed` record swallows it.
    nonisolated private static func statState(_ path: String) -> SelfWriteState {
        guard let attributes = try? FileManager.default.attributesOfItem(atPath: path),
              let mtime = attributes[.modificationDate] as? Date,
              let size = attributes[.size] as? Int,
              let fileNumber = attributes[.systemFileNumber] as? Int
        else { return .removed }
        return .written(mtime: mtime, size: size, fileNumber: fileNumber)
    }

    private func recordSelfWrite(_ url: URL) {
        let state = Self.statState(url.path)
        // A failed stat records nothing; that echo may dispatch once.
        guard state != .removed else { return }
        recentSelfWrites[Self.canonicalPath(ofChangedEntry: url.path)] = state
    }

    private func recordSelfRemoval(_ url: URL) {
        recentSelfWrites[Self.canonicalPath(ofChangedEntry: url.path)] = .removed
    }

    nonisolated private static let manifestFileName = "manifest.json"

    // MARK: Manifest state

    /// Last manifest parsed by `reloadManifest()`. Survives load failures
    /// (teardown leaves it in place) so settings UI can distinguish
    /// "manifest parsed OK, entry broken" from "manifest itself broken".
    /// `@Published` drives `objectWillChange` so SwiftUI views holding
    /// `@ObservedObject` on the engine re-render on every manifest swap
    /// (folder pick / clear / FSEvents stale → reload).
    @Published private(set) var manifest: Manifest? {
        // The sanitize skip-guard can't fingerprint the schema (Manifest
        // isn't Equatable); this single assignment point invalidates instead.
        didSet { lastSanitizedInputs = nil }
    }

    /// Snapshot of user-edited settings aligned with the current manifest
    /// schema. Refreshed at every `reloadManifest()` via sanitize against
    /// `manifest`. Reset to `[:]` when `manifest == nil` so the blob in
    /// UserDefaults — which is preserved across that transition — can
    /// restore values on the next successful manifest load.
    ///
    /// No Swift-side consumer yet; UI binds to `ManifestSettingsStore`
    /// straight off the UserDefaults blob.
    private(set) var settings: [String: JSONValue] = [:]

    /// Mutable mirror of `manifest?.candidateWindow` with the active
    /// window's section folded in, re-seeded on every `reloadManifest()`.
    /// Engine JS code writes the top-level fields here via the
    /// `manifest.candidateWindow.x = y` Proxy (see globals.js); reads
    /// return cache values (manifest declarations OR engine writes).
    /// Per-implementation fields stay out of the JS vocabulary — the
    /// host applies them from the cache but never serves them to JS.
    /// Settings UI continues to read `engine.manifest` (immutable static
    /// declarations) for its hide-logic — engine writes are invisible
    /// to the UI by design.
    private var candidateWindowCache = Manifest.CandidateWindowOverrides()

    /// Live values of manifest-declared menu toggles, seeded on every
    /// `reloadManifest()`. Unlike settings (re-read at activate), menu
    /// values act immediately: writes mutate this cache and persist in
    /// the same call.
    private var menuToggleCache: [String: Bool] = [:]

    // MARK: - System fields

    /// A manifest-declared `intendedLanguage` overrides the fixed plist value
    /// (the engine slot's `TISIntendedLanguage` can't change at runtime, but a
    /// loaded engine may target another language). Computed so a manifest
    /// reload is reflected immediately.
    override var intendedLanguage: String? {
        manifest?.intendedLanguage ?? super.intendedLanguage
    }

    /// Maps a system settings-field identifier to the InputEngine subKey
    /// storing its value. When adding a new feature: also update
    /// `JSExternalEngine.clearStoredSettings` to clear on folder swap.
    private static func systemFeatureSubKey(_ feature: String) -> String? {
        switch feature {
        case "enableAssociatedMode": return InputEngine.enableAssociatedModeSubKey
        default: return nil
        }
    }

    /// Whether the host can back a feature for this engine. A settings
    /// system field whose feature is unavailable is treated as undeclared:
    /// hidden in Settings, no default written, not pushed to JS. For
    /// capability toggles it gates the `manifest.toggle` key set.
    func systemFeatureAvailable(_ feature: String) -> Bool {
        switch feature {
        case "enableAssociatedMode":
            return hasAssociatedDictionary
        case InputEngine.outputToSimplifiedSubKey:
            return supportsSimplifiedConversion
        case InputEngine.fullwidthInputSubKey:
            return supportsFullwidthInput
        default:
            return true
        }
    }

    /// `capabilities.outputToSimplified` overrides the base language gate
    /// in both directions: true force-enables, false force-disables,
    /// absent falls back to the gate. Every consumer (menu item, commit
    /// transform, JS access) keys on this one property.
    override var supportsSimplifiedConversion: Bool {
        if let declared = manifest?.capabilities?.outputToSimplified { return declared }
        return super.supportsSimplifiedConversion
    }

    /// First-time default for each `"type": "system"` settings field with
    /// a `"default"` declared. Only writes when the standalone key has no
    /// stored value.
    private func applySystemFieldDefaults(_ manifest: Manifest) {
        for case .system(let sf) in (manifest.settings ?? []).flatMap(\.fields) {
            guard systemFeatureAvailable(sf.key),
                  let defaultValue = sf.defaultValue,
                  let subKey = Self.systemFeatureSubKey(sf.key) else { continue }
            let storageKey = InputEngine.composedKey(engineID: engineID, subKey: subKey)
            if UserDefaults.standard.object(forKey: storageKey) == nil {
                UserDefaults.standard.set(defaultValue, forKey: storageKey)
            }
        }
    }

    /// Effective value of every available, host-mapped system field, read
    /// from its standalone key. Shared by the sanitize pass and the
    /// skip-guard fingerprint so the two can never disagree.
    private func resolvedSystemFieldValues() -> [String: Bool] {
        var resolved: [String: Bool] = [:]
        for case .system(let systemField) in (manifest?.settings ?? []).flatMap(\.fields) {
            guard systemFeatureAvailable(systemField.key),
                  let subKey = Self.systemFeatureSubKey(systemField.key) else { continue }
            resolved[systemField.key] = defaultsValue(
                subKey, fallback: systemField.defaultValue ?? false)
        }
        return resolved
    }

    /// `failure` is the author-facing reason (already logged).
    nonisolated private static func parseManifest(
        in folder: URL
    ) -> (manifest: Manifest?, failure: String?) {
        let manifestURL = folder.appending(path: manifestFileName)
        guard let data = try? Data(contentsOf: manifestURL) else {
            Logger.javaScriptEngine.error(
                "manifest.json missing at \(manifestURL.path, privacy: .public)"
            )
            return (nil, "manifest.json missing or unreadable")
        }
        #if DEBUG
        Logger.javaScriptEngine.debug(
            "loaded manifest: \(manifestURL.path, privacy: .public)"
        )
        #endif
        do {
            return (try JSONDecoder().decode(Manifest.self, from: data), nil)
        } catch {
            let reason = describeDecodingError(error)
            Logger.javaScriptEngine.error(
                "manifest.json malformed at \(manifestURL.path, privacy: .public): \(reason, privacy: .public)"
            )
            return (nil, "manifest.json malformed: \(reason)")
        }
    }

    /// Short author-facing description; surfaces the line/column detail
    /// hidden in JSONDecoder's underlying error.
    nonisolated private static func describeDecodingError(_ error: Error) -> String {
        guard let decodingError = error as? DecodingError else {
            return String(describing: error)
        }
        func path(_ context: DecodingError.Context) -> String {
            context.codingPath.map(\.stringValue).joined(separator: ".")
        }
        switch decodingError {
        case .dataCorrupted(let context):
            if let underlying = context.underlyingError as NSError?,
               let detail = underlying.userInfo[NSDebugDescriptionErrorKey] as? String {
                return detail
            }
            return context.debugDescription
        case .keyNotFound(let key, _):
            return "missing '\(key.stringValue)'"
        case .typeMismatch(_, let context), .valueNotFound(_, let context):
            let at = path(context)
            return at.isEmpty ? context.debugDescription : "\(at): \(context.debugDescription)"
        @unknown default:
            return String(describing: decodingError)
        }
    }

    /// Subclass override point for pre-read setup (e.g. sandbox scope
    /// acquire). `(nil, nil)` reads as "not configured"; `reloadManifest`
    /// owns writing `manifest` and `lastLoadError` from the result.
    func readManifestFromDisk() -> (manifest: Manifest?, failure: String?) {
        guard let folder = engineFolderURL else { return (nil, nil) }
        let (manifest, failure) = Self.parseManifest(in: folder)
        guard let manifest else { return (nil, failure) }
        recordLoadedFile(folder.appending(path: Self.manifestFileName))
        // Entry problems are checked statically so the settings page can
        // surface them without a full load.
        return (manifest, Self.validateEntry(manifest.entry, in: folder))
    }

    /// Author-facing failure reason, nil when the entry is valid. Same
    /// boundary as import and fetch, in real-path space so neither `..` nor a
    /// symlink can point the entry outside the engine folder.
    nonisolated static func validateEntry(
        _ entry: String, in folder: URL
    ) -> String? {
        guard !hasRefusedCharacter(entry) else {
            return "entry '\(entry)' holds a backslash or a colon"
        }
        let entryURL = folder.appending(path: entry)
        guard isContained(url: entryURL, in: canonicalPath(for: folder)) else {
            return "entry '\(entry)' escapes the engine folder"
        }
        // Resolved as the load reads it; a symlinked entry is a regular file.
        guard let values = try? entryURL.resolvingSymlinksInPath().resourceValues(
                  forKeys: [.isRegularFileKey, .isReadableKey]),
              values.isRegularFile == true, values.isReadable == true else {
            return "entry '\(entry)' missing or unreadable"
        }
        return nil
    }

    // MARK: Settings storage

    /// Reloads manifest from disk, then aligns the settings cache and blob
    /// against it.
    final func reloadManifest() {
        let (manifest, failure) = readManifestFromDisk()
        self.manifest = manifest
        if lastLoadError != failure { lastLoadError = failure }
        // Re-seed the engine-side cache from the freshly parsed manifest.
        // Engine writes via `manifest.candidateWindow.x = y` from JS only
        // mutate this cache, not the parsed manifest — so reloading is the
        // single point where cache returns to declared-values state.
        candidateWindowCache = (manifest?.candidateWindow ?? .init())
            .flattened(for: CandidateWindow.activeImplementation)
        // Apply defaults before sanitize so the standalone keys are populated
        // for the first read.
        if let m = manifest { applySystemFieldDefaults(m) }
        seedMenuToggleCache()
        // Re-read the settings now, not at next activate: the defaults just
        // written, and the keys a folder swap cleared.
        reloadConfig()
    }

    /// Per-activate hook: in addition to the base's UserDefaults-backed
    /// ivars, re-check the settings blob so a UI edit between sessions
    /// becomes visible to engine.settings (and to JS via the push inside
    /// `sanitizeBlobAndRefreshCache`).
    override func reloadConfig() {
        super.reloadConfig()
        sanitizeBlobAndRefreshCache()
    }

    /// Inputs the sanitize result depends on besides the manifest schema,
    /// which `manifest.didSet` covers instead. When equal to the previous
    /// pass, decode + sanitize can be skipped.
    private struct SanitizeInputs: Equatable {
        var blob: String?
        var systemValues: [String: Bool]
    }

    private var lastSanitizedInputs: SanitizeInputs?

    private func sanitizeBlobAndRefreshCache() {
        // Push even when skipping: a rebuilt JS context resets
        // lastPushedSettings and relies on this call for its initial injection.
        defer { pushSettingsToJS() }
        guard manifest != nil else {
            settings = [:]
            return
        }
        let key = InputEngine.composedKey(
            engineID: engineID, subKey: InputEngine.manifestSettingsSubKey)
        let inputs = SanitizeInputs(
            blob: UserDefaults.standard.string(forKey: key),
            systemValues: resolvedSystemFieldValues())
        if inputs == lastSanitizedInputs { return }
        let raw = ManifestSettingsStore.decode(from: inputs.blob)
        let sanitized = sanitizedSettings(from: raw, systemValues: inputs.systemValues)
        var stableInputs = inputs
        if sanitized != raw {
            ManifestSettingsStore.encode(sanitized, forKey: key)
            // Fingerprint what the store actually holds, so a failed or
            // non-round-tripping encode doesn't re-heal on every activation.
            stableInputs.blob = UserDefaults.standard.string(forKey: key)
        }
        lastSanitizedInputs = stableInputs
        settings = sanitized
    }

    /// Reshape the raw blob to match the current manifest schema: drop
    /// keys not declared by any field, replace values that do not fit the
    /// field (`SettingsField.sanitized`) with its default, fill
    /// declared-but-missing keys with field default.
    /// Each drop / replace is logged.
    private func sanitizedSettings(
        from raw: [String: JSONValue],
        systemValues: [String: Bool]
    ) -> [String: JSONValue] {
        guard let sections = manifest?.settings else { return [:] }
        // Keys are unique after decode-time dedupe; still prefer keeping
        // the first over trapping if a duplicate ever slips through.
        let declared = Dictionary(
            sections.flatMap { $0.fields }.map { ($0.key, $0) }
        ) { first, _ in first }

        for key in raw.keys where declared[key] == nil {
            Logger.javaScriptEngine.notice(
                "settings: dropped stale key '\(key, privacy: .public)' not in manifest"
            )
        }

        var result: [String: JSONValue] = [:]
        for (key, field) in declared {
            if case .system = field {
                // Absent from the snapshot = feature unavailable or unmapped;
                // treated as undeclared so the key isn't pushed to JS.
                if let current = systemValues[key] { result[key] = .bool(current) }
                continue
            }
            if let stored = raw[key], let kept = field.sanitized(stored) {
                if kept != stored {
                    Logger.javaScriptEngine.notice(
                        "settings: dropped values no option holds from '\(key, privacy: .public)'"
                    )
                }
                result[key] = kept
            } else {
                if raw[key] != nil {
                    Logger.javaScriptEngine.notice(
                        "settings: '\(key, privacy: .public)' does not fit its field — using default"
                    )
                }
                result[key] = field.defaultJSONValue
            }
        }
        return result
    }

    /// Pure file-existence check for picker-flow validators. Localized
    /// error text lives in the picker-owning subclass.
    nonisolated static func hasValidManifest(in folder: URL) -> Bool {
        FileManager.default.fileExists(atPath: folder.appending(path: manifestFileName).path)
    }

    // MARK: Dictionaries → JS

    /// Built with JSC's JSON parser because the ObjC bridge stores keys by
    /// assignment: a `"__proto__"` key would hit the inherited setter and swap
    /// the object's prototype instead of becoming an own property. Keys are
    /// sorted, so an object whose key order engines can observe doesn't follow
    /// Swift's per-process hash seed.
    static func jsObject(_ dictionary: [String: some Encodable], in context: JSContext) -> JSValue {
        jsObject(in: context) {
            let encoder = JSONEncoder()
            encoder.outputFormatting = .sortedKeys
            return try encoder.encode(dictionary)
        }
    }

    /// The same handoff for a table keyed by exact strings. `NSDictionary`
    /// compares its `NSString` keys by code units, where a `[String: _]`
    /// would merge canonically equivalent ones.
    static func jsObject<Value>(_ table: [ExactString: Value], in context: JSContext) -> JSValue {
        jsObject(in: context) {
            let object = NSMutableDictionary(capacity: table.count)
            for (key, value) in table { object[key.string as NSString] = value }
            // JSONSerialization raises, rather than throws, on a value it can't encode.
            guard JSONSerialization.isValidJSONObject(object) else { throw CocoaError(.coderInvalidValue) }
            return try JSONSerialization.data(withJSONObject: object)
        }
    }

    private static func jsObject(in context: JSContext, encode: () throws -> Data) -> JSValue {
        do {
            let json = String(decoding: try encode(), as: UTF8.self)
            let string = json.withCString(JSStringCreateWithUTF8CString)
            defer { JSStringRelease(string) }
            if let ref = JSValueMakeFromJSONString(context.jsGlobalContextRef, string) {
                return JSValue(jsValueRef: ref, in: context)
            }
            Logger.javaScriptEngine.fault("JSC rejected the JSON handoff")
        } catch {
            Logger.javaScriptEngine.fault(
                "JSON handoff encoding failed: \(String(describing: error), privacy: .public)"
            )
        }
        return JSValue(newObjectIn: context)
    }

    /// A globals.js bridge entrypoint. globals.js registers them all before
    /// `jsContext` is set, so a missing one means it failed to evaluate — a
    /// bridge-structural fault.
    private func runtimeHook(_ name: String, in context: JSContext) -> JSValue? {
        guard let hook = context.objectForKeyedSubscript(name), hook.isObject else {
            Logger.javaScriptEngine.fault(
                "\(name, privacy: .public) missing — globals.js not loaded?"
            )
            return nil
        }
        return hook
    }

    // MARK: Settings → JS bridge

    /// No-op when `jsContext` is nil (engine not yet loaded).
    private func pushSettingsToJS() {
        guard let context = jsContext else { return }
        // Dedup against JS-side state, not Swift cache — reloadConfig may
        // populate `settings` while jsContext is nil, leaving a fresh
        // context's JS-side dict empty despite the Swift cache looking up
        // to date.
        guard lastPushedSettings != settings else { return }
        guard let updater = runtimeHook("__MacishType_setSettings", in: context) else { return }
        updater.call(withArguments: [Self.jsObject(settings, in: context)])
        lastPushedSettings = settings
    }

    /// What the current `jsContext` has been told. Reset on teardown
    /// since a fresh JSContext starts with an empty JS-side dict.
    private var lastPushedSettings: [String: JSONValue]?

    // MARK: Modules → JS bridge

    /// The dictionary behind the `associatedWords` module, held for as long as
    /// the engine is loaded whether associated mode is on or not.
    private var associatedWords: AssociatedDictionary.Handle?

    /// Inject each enabled module into the JS runtime. Runs once per `load()`,
    /// before the entry module evaluates, so engine code reads
    /// `manifest.modules.<name>` synchronously from construction onward.
    ///
    /// Initial injection only: the language-keyed lookup tables aren't re-pushed
    /// on a live `languagechange`, just on a reload. `fontCoverage` is the
    /// exception — it's updated in place via `dispatchCoverageChange` when font
    /// coverage changes, no reload needed.
    private func pushModulesToJS() {
        guard let context = jsContext, let modules = manifest?.modules else { return }
        // Resolved language may be nil (no manifest field and no plist value);
        // a declared module still gets a view below, just an empty one.
        let language = intendedLanguage
        for module in modules.enabled {
            let name = module.rawValue
            switch module {
            case .fontCoverage:
                // Not a locale-keyed table but the current coverage (touching
                // `shared` builds the union on first use), shipped as the
                // compact CharacterSet bitmap and reconstructed JS-side.
                runtimeHook("__MacishType_setCoverageModule", in: context)?.call(withArguments: [
                    name, FontCoverage.shared.coverageBitmap.base64EncodedString(),
                ])
            case .symbolNames:
                let table = moduleTable(name, language) {
                    SymbolNameDictionary.isAvailable(for: $0)
                        ? SymbolNameDictionary.acquire(for: $0).entries : nil
                }
                runtimeHook("__MacishType_setModuleData", in: context)?.call(withArguments: [
                    name, Self.jsObject(table ?? [:], in: context),
                ])
            case .wordFrequency:
                let table = moduleTable(name, language) {
                    WordFrequencyDictionary.isAvailable(for: $0)
                        ? WordFrequencyDictionary.acquire(for: $0).entries : nil
                }
                // miss = 0: an absent char has frequency 0 (matches
                // WordFrequencyDictionary.frequency's `?? 0`).
                runtimeHook("__MacishType_setModuleData", in: context)?.call(withArguments: [
                    name, Self.jsObject(table ?? [:], in: context), 0,
                ])
            case .associatedWords:
                associatedWords = moduleTable(name, language) {
                    AssociatedDictionary.isAvailable(for: $0)
                        ? AssociatedDictionary.acquire(for: $0) : nil
                }
                let lookup: @convention(block) (String) -> [String] = { [weak self] key in
                    self?.associatedWords?.lookup(key) ?? []
                }
                runtimeHook("__MacishType_setLookupModule", in: context)?.call(withArguments: [
                    name, Self.jsFunction(lookup, in: context),
                ])
            }
        }
    }

    /// One module's table; nil, after logging, when the language is
    /// unresolvable or has no table.
    private func moduleTable<Table>(
        _ name: String, _ language: String?, _ load: (String) -> Table?
    ) -> Table? {
        guard let language else {
            Logger.javaScriptEngine.error(
                "module '\(name, privacy: .public)' enabled but no resolved language — empty view"
            )
            return nil
        }
        guard let table = load(language) else {
            Logger.javaScriptEngine.info(
                "module '\(name, privacy: .public)' has no table for '\(language, privacy: .public)' — empty view"
            )
            return nil
        }
        return table
    }

    // MARK: candidateWindow cache → JS bridge

    /// Unwraps `Optional<T>` to `Any?` without the double-wrap trap that
    /// implicit coercion produces: `return value` where `value` is `Int?`
    /// nil would land as `Any?.some(Optional<Int>.none)`, which breaks
    /// `?? NSNull()` fallback in the bridge closure.
    private static func toAny<T>(_ value: T?) -> Any? {
        if let v = value { return v }
        return nil
    }

    /// The candidateWindow proxy's vocabulary; case order is the JS-side
    /// key order. Per-implementation fields are deliberately absent.
    enum CandidateWindowField: String, CaseIterable {
        case layoutDirection, fontSize, indexLabels, pageSize
        case handleNavigationKeys, handleIndexLabelKeys
        case indexLabelDigitsRequireShift, associatedModeIndexLabels
    }

    private func applyCandidateWindowField(_ field: String, _ jsValue: JSValue) {
        // Unknown field — typo or forward-compat (engine wrote a name the
        // host doesn't recognize, possibly because the field hasn't landed
        // yet or was removed). Same warn-and-ignore policy.
        guard let known = CandidateWindowField(rawValue: field) else {
            Logger.javaScriptEngine.notice(
                "manifest.candidateWindow.\(field, privacy: .public) is not a recognized field — write ignored"
            )
            return
        }
        if let reason = Self.writeCandidateWindowField(known, jsValue, into: &candidateWindowCache) {
            Logger.javaScriptEngine.notice(
                "manifest.candidateWindow.\(field, privacy: .public) write ignored — \(reason, privacy: .public); got \(jsValue.toString() ?? "(unknown)", privacy: .public)"
            )
        }
    }

    /// Stores a valid write in `cache` and returns nil; otherwise leaves
    /// `cache` untouched and returns why the write was rejected.
    static func writeCandidateWindowField(
        _ field: CandidateWindowField, _ jsValue: JSValue,
        into cache: inout Manifest.CandidateWindowOverrides
    ) -> String? {
        switch field {
        case .layoutDirection:
            guard jsValue.isString, let s = jsValue.toString(),
                  let dir = CandidateWindow.LayoutDirection(rawValue: s) else {
                return "must be \"horizontal\" or \"vertical\""
            }
            cache.layoutDirection = dir
        case .fontSize:
            guard let n = Self.wholeNumber(jsValue),
                  CandidateWindowConfiguration.isValidFontSize(n) else {
                return "must be integer in \(CandidateWindowConfiguration.validFontSizeRange)"
            }
            cache.fontSize = n
        case .indexLabels:
            guard jsValue.isString, let s = jsValue.toString(),
                  CandidateWindowConfiguration.isValidIndexLabels(s) else {
                return "must be ASCII printable (0x20-0x7E)"
            }
            cache.indexLabels = s
        case .pageSize:
            guard let n = Self.wholeNumber(jsValue),
                  CandidateWindowConfiguration.isValidPageSize(n) else {
                return "must be integer in \(CandidateWindowConfiguration.validPageSizeRange)"
            }
            cache.pageSize = n
        case .handleNavigationKeys:
            guard jsValue.isBoolean else { return "must be boolean" }
            cache.handleNavigationKeys = jsValue.toBool()
        case .handleIndexLabelKeys:
            guard jsValue.isBoolean else { return "must be boolean" }
            cache.handleIndexLabelKeys = jsValue.toBool()
        case .indexLabelDigitsRequireShift:
            guard jsValue.isBoolean else { return "must be boolean" }
            cache.indexLabelDigitsRequireShift = jsValue.toBool()
        case .associatedModeIndexLabels:
            guard jsValue.isString, let s = jsValue.toString(),
                  let mode = AssociatedModeIndexLabels(rawValue: s) else {
                return "must be \"numbers\", \"shiftNumbers\", or \"inherit\""
            }
            cache.associatedModeIndexLabels = mode
        }
        return nil
    }

    private func readCandidateWindowField(_ field: String) -> Any? {
        guard let known = CandidateWindowField(rawValue: field) else { return nil }
        let c = candidateWindowCache
        switch known {
        case .layoutDirection:           return Self.toAny(c.layoutDirection?.rawValue)
        case .fontSize:                  return Self.toAny(c.fontSize)
        case .indexLabels:               return Self.toAny(c.indexLabels)
        case .pageSize:                  return Self.toAny(c.pageSize)
        case .handleNavigationKeys:      return Self.toAny(c.handleNavigationKeys)
        case .handleIndexLabelKeys:      return Self.toAny(c.handleIndexLabelKeys)
        case .indexLabelDigitsRequireShift:
            return Self.toAny(c.indexLabelDigitsRequireShift)
        case .associatedModeIndexLabels: return Self.toAny(c.associatedModeIndexLabels?.rawValue)
        }
    }

    static let candidateWindowFieldNames = CandidateWindowField.allCases.map(\.rawValue)

    private func listCandidateWindowFields() -> [String] {
        Self.candidateWindowFieldNames.filter { readCandidateWindowField($0) != nil }
    }

    // MARK: Menu items

    private func declaredMenuItem(_ key: String) -> Manifest.MenuItem? {
        manifest?.menu?.first { $0.key == key }
    }

    /// Seeds the cache from blob + declared defaults; drops stale blob keys.
    private func seedMenuToggleCache() {
        guard let items = manifest?.menu else {
            menuToggleCache = [:]
            return
        }
        let storageKey = InputEngine.composedKey(
            engineID: engineID, subKey: InputEngine.manifestMenuSubKey)
        let raw = ManifestSettingsStore.decode(forKey: storageKey)
        var seeded: [String: Bool] = [:]
        for case .toggle(let field) in items {
            if case .bool(let stored)? = raw[field.key] {
                seeded[field.key] = stored
            } else {
                seeded[field.key] = field.default
            }
        }
        let sanitized = seeded.mapValues { JSONValue.bool($0) }
        if sanitized != raw {
            ManifestSettingsStore.encode(sanitized, forKey: storageKey)
        }
        menuToggleCache = seeded
    }

    private func writeMenuToggle(_ itemKey: String, _ value: Bool) {
        menuToggleCache[itemKey] = value
        let storageKey = InputEngine.composedKey(
            engineID: engineID, subKey: InputEngine.manifestMenuSubKey)
        ManifestSettingsStore.encode(
            menuToggleCache.mapValues { JSONValue.bool($0) }, forKey: storageKey)
    }

    /// Lookup dict for menu `disabledWhen` / `hiddenWhen`: bare keys are
    /// the menu's own items, `settings.<key>` reaches the settings snapshot.
    private func menuConditionValues() -> [String: JSONValue] {
        var values: [String: JSONValue] = [:]
        for case .toggle(let field) in manifest?.menu ?? [] {
            values[field.key] = .bool(menuToggleCache[field.key] ?? field.default)
        }
        for (key, value) in settings {
            values["settings.\(key)"] = value
        }
        return values
    }

    /// The manifest-declared custom section; the capability items come
    /// from the base arrangement.
    override func customMenuItems() -> [MenuItemDescriptor] {
        guard let declared = manifest?.menu else { return [] }
        let conditionValues = menuConditionValues()
        var items: [MenuItemDescriptor] = []
        for item in declared {
            if item.hiddenWhen?.evaluate(conditionValues) == true { continue }
            let disabled = item.disabledWhen?.evaluate(conditionValues) == true
            switch item {
            case .divider:
                items.append(.divider)
            case .toggle(let field):
                items.append(.toggle(MenuToggleDescriptor(
                    key: field.key,
                    title: field.label.resolved(),
                    isOn: menuToggleCache[field.key] ?? field.default,
                    isEnabled: !disabled)))
            }
        }
        return items
    }

    /// IME-menu click, or the host's toggle key. Only host-originated
    /// changes dispatch `menuchange` / `togglechange` — JS self-writes
    /// don't, so engines never hear their own echo.
    override func toggleMenuItem(kind: MenuToggleKind, key: String) {
        switch kind {
        case .custom:
            guard case .toggle(let field)? = declaredMenuItem(key) else {
                super.toggleMenuItem(kind: kind, key: key)
                return
            }
            writeMenuToggle(field.key, !(menuToggleCache[field.key] ?? field.default))
            dispatchMenuChange()
        case .capability:
            super.toggleMenuItem(kind: kind, key: key)
            if listToggleKeys().contains(key) { dispatchToggleChange(key: key) }
        }
    }

    // MARK: menu values → JS bridge

    private func applyMenuValue(_ key: String, _ jsValue: JSValue) {
        guard let item = declaredMenuItem(key) else {
            Logger.javaScriptEngine.notice(
                "manifest.menu.\(key, privacy: .public) is not a declared menu item — write ignored"
            )
            return
        }
        guard jsValue.isBoolean else {
            Logger.javaScriptEngine.notice(
                "manifest.menu.\(key, privacy: .public) write ignored — must be boolean; got \(jsValue.toString() ?? "(unknown)", privacy: .public)"
            )
            return
        }
        switch item {
        case .toggle:
            writeMenuToggle(key, jsValue.toBool())
        case .divider:
            break  // unreachable: dividers decode with no key
        }
    }

    private func readMenuValue(_ key: String) -> Any? {
        guard let item = declaredMenuItem(key) else { return nil }
        switch item {
        case .toggle(let field):
            return menuToggleCache[field.key] ?? field.default
        case .divider:
            return nil
        }
    }

    private func listMenuKeys() -> [String] {
        (manifest?.menu ?? []).compactMap { $0.key }
    }

    private func dispatchMenuChange() {
        guard let context = jsContext,
              let fn = context.objectForKeyedSubscript("__MacishType_dispatchGlobal"),
              fn.isObject else { return }
        fn.call(withArguments: [["type": "menuchange"]])
    }

    // MARK: capability toggle values → JS bridge

    /// Keys exposed on `manifest.toggle`: the capability-backed toggles
    /// the host can serve for this engine.
    private func listToggleKeys() -> [String] {
        [InputEngine.outputToSimplifiedSubKey, InputEngine.fullwidthInputSubKey]
            .filter(systemFeatureAvailable)
    }

    /// JS write path; never dispatches `togglechange` (no self-echo).
    private func applyToggleValue(_ key: String, _ jsValue: JSValue) {
        guard listToggleKeys().contains(key) else {
            Logger.javaScriptEngine.notice(
                "manifest.toggle.\(key, privacy: .public) is not an available toggle — write ignored"
            )
            return
        }
        guard jsValue.isBoolean else {
            Logger.javaScriptEngine.notice(
                "manifest.toggle.\(key, privacy: .public) write ignored — must be boolean; got \(jsValue.toString() ?? "(unknown)", privacy: .public)"
            )
            return
        }
        setCapabilityToggle(key, jsValue.toBool())
    }

    private func readToggleValue(_ key: String) -> Any? {
        guard listToggleKeys().contains(key) else { return nil }
        return capabilityToggleValue(key)
    }

    private func dispatchToggleChange(key: String) {
        guard let context = jsContext,
              let fn = context.objectForKeyedSubscript("__MacishType_dispatchGlobal"),
              fn.isObject else { return }
        fn.call(withArguments: [["type": "togglechange", "key": key]])
    }

    // MARK: localStorage bridge

    private static func throwJSError(_ message: String) {
        guard let ctx = JSContext.current() else { return }
        ctx.exception = JSValue(newErrorFromMessage: message, in: ctx)
    }

    private static func logStorageUnavailable(_ op: String) {
        Logger.javaScriptEngine.error(
            "localStorage \(op, privacy: .public) failed: storage location unavailable"
        )
    }

    private var storageDropLogged = false

    private func logDroppedStorageWrite(_ key: String) {
        let message = "localStorage: dropped a write to '\(key)', the engine folder is gone"
        if !storageDropLogged {
            storageDropLogged = true
            Logger.javaScriptEngine.info("\(message, privacy: .public)")
        } else {
            #if DEBUG
            Logger.javaScriptEngine.debug("\(message, privacy: .public)")
            #endif
        }
    }

    // MARK: Storage event pipeline

    /// `newValue` is NOT read here — JS reads it lazily only if a
    /// listener accesses `event.newValue`. Files lacking the
    /// `localStorage_` prefix (atomic-write temp files, foreign
    /// files) are skipped via decodeFilename returning nil.
    func handleStorageEvent(path: String) {
        let canonical = Self.canonicalPath(ofChangedEntry: path)
        if let expected = recentSelfWrites[canonical] {
            if Self.statState(path) == expected { return }  // our own echo
            recentSelfWrites[canonical] = nil  // external write took over
        }
        let filename = (path as NSString).lastPathComponent
        guard let key = JavaScriptStorage.decodeFilename(filename) else {
            return
        }
        dispatchStorageEvent(key: key)
    }

    private func dispatchStorageEvent(key: String) {
        guard let context = jsContext,
              let fn = context.objectForKeyedSubscript("__MacishType_dispatchStorageEvent"),
              fn.isObject else { return }
        fn.call(withArguments: [key])
    }

    // MARK: Bundle storage watcher (lazy, listener-driven)

    private var bundleStorageWatcher: FSEventsWatcher?

    /// Toggled by JS `__MacishType_setStorageListening` when the
    /// listener count crosses 0↔1. No-op for engines with their own
    /// folder watcher (JSExternal piggybacks on the engine-folder
    /// stream); for bundle engines this is the lifecycle hook.
    private func updateStorageWatcher(active: Bool) {
        if hasExternalStorageWatcher { return }
        if active {
            if bundleStorageWatcher == nil { startBundleStorageWatcher() }
        } else {
            bundleStorageWatcher = nil
        }
    }

    private func startBundleStorageWatcher() {
        guard let url = storageURL else { return }
        // FSEventStream needs the directory to exist or it watches
        // ancestor changes we don't care about.
        try? FileManager.default.createDirectory(
            at: url, withIntermediateDirectories: true)
        bundleStorageWatcher = FSEventsWatcher(paths: [url.path]) { [weak self] paths in
            guard let self else { return }
            for path in paths { self.handleStorageEvent(path: path) }
        }
        if bundleStorageWatcher == nil {
            Logger.javaScriptEngine.error(
                "bundle storage FSEvents stream creation failed for \(url.path, privacy: .public)"
            )
        }
    }

    // MARK: Locale + user agent (shared across all engine instances)

    private static var sharedLocaleObserver: NSObjectProtocol?
    private static let languageSubscribers = NSHashTable<JavaScriptEngine>.weakObjects()

    /// First subscriber installs the observer; later subscribers
    /// piggyback. Per-engine `dispatchLanguageChange` reaches each
    /// live JSContext.
    private static func subscribeToLanguageChanges(_ engine: JavaScriptEngine) {
        languageSubscribers.add(engine)
        if sharedLocaleObserver != nil { return }
        sharedLocaleObserver = NotificationCenter.default.addObserver(
            forName: NSLocale.currentLocaleDidChangeNotification,
            object: nil,
            queue: .main
        ) { _ in
            for engine in languageSubscribers.allObjects {
                engine.dispatchLanguageChange()
            }
        }
    }

    /// Idempotent — safe to call when subscribe never ran (e.g. load
    /// defer-rollback path). NSHashTable.remove is no-op for absent
    /// entries; the observer-teardown branch checks emptiness first.
    private static func unsubscribeFromLanguageChanges(_ engine: JavaScriptEngine) {
        languageSubscribers.remove(engine)
        if languageSubscribers.count == 0, let token = sharedLocaleObserver {
            NotificationCenter.default.removeObserver(token)
            sharedLocaleObserver = nil
        }
    }

    // MARK: Font coverage (shared across all engine instances)

    private static var sharedCoverageObserver: NSObjectProtocol?
    private static let coverageSubscribers = NSHashTable<JavaScriptEngine>.weakObjects()

    /// Only engines that opted into the `fontCoverage` module subscribe. First
    /// subscriber installs the observer; on a coverage change the new bitmap is
    /// encoded once and pushed into every live subscriber's context, so its
    /// `manifest.modules.fontCoverage` reflects the change without a reload.
    private static func subscribeToCoverageChanges(_ engine: JavaScriptEngine) {
        coverageSubscribers.add(engine)
        if sharedCoverageObserver != nil { return }
        sharedCoverageObserver = NotificationCenter.default.addObserver(
            forName: FontCoverage.coverageDidChange,
            object: nil,
            queue: .main
        ) { _ in
            let base64 = FontCoverage.shared.coverageBitmap.base64EncodedString()
            for engine in coverageSubscribers.allObjects {
                engine.dispatchCoverageChange(base64: base64)
            }
        }
    }

    /// Idempotent — mirrors `unsubscribeFromLanguageChanges`.
    private static func unsubscribeFromCoverageChanges(_ engine: JavaScriptEngine) {
        coverageSubscribers.remove(engine)
        if coverageSubscribers.count == 0, let token = sharedCoverageObserver {
            NotificationCenter.default.removeObserver(token)
            sharedCoverageObserver = nil
        }
    }

    /// Web-style BCP 47: drops the script subtag only when the language and
    /// region imply it. `zh-Hant-TW` → `zh-TW`, but `zh-Hans-HK` and `zh-Hant`
    /// keep theirs: HK implies Hant, and a bare `zh` implies Hans.
    nonisolated static func normalizeBCP47(_ tag: String) -> String {
        let parts = tag.split(separator: "-").map(String.init)
        guard parts.count >= 2, parts[1].count == 4, parts[1].first?.isUppercase == true
        else { return tag }
        let withoutScript = ([parts[0]] + parts.dropFirst(2)).joined(separator: "-")
        let impliedScript = Locale.Language(identifier: withoutScript).script?.identifier
        return impliedScript == parts[1] ? withoutScript : tag
    }

    /// macOS Settings UI tacks the user's region onto secondary
    /// preferred languages — e.g. user picks 繁中(TW) + English while
    /// region is Taiwan, stored list becomes `[zh-Hant-TW, en-TW]`.
    /// `en-TW` is rarely meaningful; strip the region when it matches
    /// the user's region AND it's not the primary entry (which the
    /// user explicitly chose).
    nonisolated private static func stripAutoTaggedRegions(
        _ tags: [String], userRegion: String?
    ) -> [String] {
        guard let userRegion else { return tags }
        return tags.enumerated().map { (i, tag) in
            if i == 0 { return tag }
            let parts = tag.split(separator: "-").map(String.init)
            guard parts.count >= 2, let last = parts.last else { return tag }
            let isRegion = (last.count == 2 && last.allSatisfy { $0.isUppercase })
                        || (last.count == 3 && last.allSatisfy { $0.isNumber })
            guard isRegion, last == userRegion else { return tag }
            return parts.dropLast().joined(separator: "-")
        }
    }

    /// Chrome-style expansion: each tag is followed by its base
    /// (language-only) form, deduped. Engines doing first-match get
    /// a natural fallback chain. `[zh-TW, en]` → `[zh-TW, zh, en]`.
    nonisolated private static func expandWithBases(_ tags: [String]) -> [String] {
        var result: [String] = []
        var seen = Set<String>()
        for tag in tags {
            if seen.insert(tag).inserted { result.append(tag) }
            let base = String(tag.split(separator: "-").first ?? "")
            if !base.isEmpty, seen.insert(base).inserted { result.append(base) }
        }
        return result
    }

    /// Regions come off before scripts are normalized: stripped the other way
    /// round, a secondary `zh-Hant-TW` would end up as `zh`, which implies Hans.
    nonisolated static func languagesForJS(
        preferred: [String] = Locale.preferredLanguages,
        userRegion: String? = Locale.current.region?.identifier
    ) -> [String] {
        expandWithBases(stripAutoTaggedRegions(preferred, userRegion: userRegion).map(normalizeBCP47))
    }

    private func dispatchLanguageChange() {
        guard let context = jsContext,
              let fn = context.objectForKeyedSubscript("__MacishType_dispatchLanguageChange"),
              fn.isObject else { return }
        fn.call(withArguments: [])
    }

    private func dispatchCoverageChange(base64: String) {
        guard let context = jsContext,
              let fn = context.objectForKeyedSubscript("__MacishType_updateCoverageModule"),
              fn.isObject else { return }
        fn.call(withArguments: ["fontCoverage", base64])
    }

    /// Cached canonical path of `engineFolderURL`. Same realpath-syscall
    /// avoidance as `ModuleLoader.cachedRootPath` but keyed off the full
    /// folder (which fetch uses) rather than `importRoot` (potentially
    /// narrower). Invalidated alongside other JS state in `teardownContext`.
    var cachedEngineFolderRoot: String?

    /// Pending fetch settlements, keyed by token; rejected wholesale at
    /// teardown so in-flight reads never surface post-teardown sandbox
    /// errors. Main-thread only, like all JS settlement.
    private var pendingFetchRejects: [UUID: JSValue] = [:]

    /// nil when the context is already torn down — caller rejects
    /// immediately instead of registering.
    func registerFetchReject(_ reject: JSValue) -> UUID? {
        guard jsContext != nil else { return nil }
        let token = UUID()
        pendingFetchRejects[token] = reject
        return token
    }

    /// True when the settlement is still the caller's to perform; false
    /// when teardown took it over and the result must be dropped.
    func claimFetchReject(_ token: UUID) -> Bool {
        pendingFetchRejects.removeValue(forKey: token) != nil
    }

    private func abortPendingFetches() {
        for reject in pendingFetchRejects.values {
            Self.rejectWith(reject, message: "fetch aborted by engine teardown")
        }
        // Clear after rejecting: a fetch a `.catch` starts in reject()'s
        // microtask drain is then dropped, not settled into the torn-down
        // context, whose bridges would reach the next load's state.
        pendingFetchRejects.removeAll()
    }

    // MARK: JSContext state (set up in load())

    var virtualMachine: JSVirtualMachine!
    var jsContext: JSContext!
    private var engineClass: JSValue?
    // Auto-removes entries on context dealloc; pointer-personality keeps
    // lookup identity-based regardless of future Hashable conformance on
    // `InputEngineContext`.
    private let jsInstances = NSMapTable<InputEngineContext, JSValue>(
        keyOptions: [.weakMemory, .objectPointerPersonality],
        valueOptions: [.strongMemory]
    )
    /// Contexts whose engine constructor threw; retried at their next activate.
    private let failedConstructions = NSHashTable<InputEngineContext>(
        options: [.weakMemory, .objectPointerPersonality]
    )
    /// A constructor the watchdog had to stop would stall every activate,
    /// so it stays failed for every context until the engine reloads.
    private var constructorTimedOut = false
    /// Contexts whose instance has had activate() but not deactivate(); the
    /// hooks pair against this, not `isActivated`, which is already set on a
    /// context whose old instance had its deactivate(). IMKit may activate the
    /// next client before deactivating the previous one, so an unload in
    /// between has to end these sessions itself.
    private let activeSessions = NSHashTable<InputEngineContext>(
        options: [.weakMemory, .objectPointerPersonality]
    )

    static var loadFailedMessage: String { String(localized: "Engine load failed") }

    // Source registry for the module loader: when JSC re-fetches module
    // identifiers (including the entry's own URL), look them up here.
    var moduleSourceByIdentifier: [String: (source: String, url: URL)] = [:]

    /// Canonical absolute paths of files the engine has expressed interest
    /// in — manifest.json, entry script, every imported module, and every
    /// fetched resource that passed the vet, at fetch time or once a failed
    /// fetch target recovered. Cleared on teardown. Consumed by
    /// file-watching subclasses (e.g. `JSExternalEngine`) to scope reloads.
    ///
    /// Import paths are recorded post-read-success (an import failing
    /// reading faults the whole load, leaving no half-watched file).
    /// Fetched paths are recorded post-vet-success, before the body is
    /// (or isn't) consumed — fetch alone is enough to express "I care
    /// about this file" and should drive hot-reload on later edits.
    /// Note: settings-preview `reloadManifest()` may populate the
    /// manifest entry before any `load()`; that's harmless because
    /// watchers only run post-`load`.
    private(set) var loadedFilePaths: Set<String> = []

    /// Fetch targets that failed, rechecked against the same bar the fetch
    /// had (`vetFetchTarget`) rather than by path: one becoming fetchable as a
    /// symlink, inside a moved-in folder, or in other letter case reloads the
    /// engine too, while one that stays unfetchable never does. Each one that
    /// passes moves to `loadedFilePaths`. Cleared on teardown.
    private var failedFetchTargets: Set<URL> = []

    /// The recheck pass out, if any. A target behind an unresponsive network
    /// volume stalls it, and with it this engine's later rechecks, until it
    /// returns or the engine reloads; never the main thread. Cleared on
    /// teardown, so a pass an earlier load started lands on nothing.
    private var fetchRecheckPass: UUID?
    private var fetchRecheckPending = false

    var hasFetchRechecksOutstanding: Bool { fetchRecheckPass != nil || fetchRecheckPending }

    // JSModuleLoaderDelegate is an ObjC protocol requiring NSObjectProtocol
    // conformance; InputEngine isn't NSObject-derived. Use a small NSObject
    // shim that forwards back to weak self.
    private lazy var moduleLoader = ModuleLoader(owner: self)

    // MARK: Lifecycle

    /// Reference-type box for detecting whether the entry module's
    /// Promise settled synchronously inside invokeMethod.
    private final class SyncSettleFlag {
        var settled = false
    }

    /// Wrap a `@convention(block)` closure as a callable JS function before
    /// passing it in `withArguments:` — older JSC (macOS 14) doesn't bridge a
    /// raw block there, so `.then`/`Promise(...)` silently drop it. Mirrors the
    /// conversion `setObject` already does.
    static func jsFunction(_ block: Any, in context: JSContext) -> JSValue {
        JSValue(object: block, in: context)!
    }

    /// Per synchronous JS slice, not wall-clock across awaits.
    /// Generous versus normal work (a full dictionary parse is tens
    /// of ms) so only runaway loops trip it.
    private static let jsExecutionTimeLimit: Double = 3.0

    /// `JSScript` / `evaluateJSScript:` / `moduleLoaderDelegate` are private
    /// SPI (see JSCSPI.h) a future macOS could drop; probe once so `load()`
    /// disables the engine cleanly instead of crashing on their absence.
    private static let moduleSPIAvailable: Bool = {
        let available = NSClassFromString("JSScript") != nil
            && JSContext.instancesRespond(to: NSSelectorFromString("evaluateJSScript:"))
            && JSContext.instancesRespond(to: NSSelectorFromString("setModuleLoaderDelegate:"))
        if !available {
            Logger.javaScriptEngine.fault(
                "JavaScriptCore module SPI unavailable on this macOS — JS engines disabled"
            )
        }
        return available
    }()

    /// Set by the watchdog when it terminates a slice; subclasses read it
    /// after `super.load()` to distinguish a runaway init loop from an
    /// ordinary load failure. Reset at each load start and before each
    /// instance construction.
    private(set) var executionWasTerminated = false

    override func load() {
        guard jsContext == nil else { return }
        guard Self.moduleSPIAvailable else { return }

        Logger.javaScriptEngine.info("load() invoked for engine '\(self.engineID, privacy: .public)'")
        executionWasTerminated = false

        let vm = JSVirtualMachine()!
        let context = JSContext(virtualMachine: vm)!

        // Fires for every uncaught throw, including inside `invokeMethod`;
        // installing it replaces the default store-to-`context.exception`.
        context.exceptionHandler = { _, exception in
            Logger.javaScript.fault(
                "uncaught exception:\n\(Self.describeJSException(exception), privacy: .public)"
            )
        }

        // Rejections that never get a handler (e.g. a data-load fetch chain
        // missing `.catch`) are otherwise swallowed by JSC.
        let rejectionBlock: @convention(block) (JSValue, JSValue) -> Void = { _, reason in
            Logger.javaScript.fault(
                "unhandled promise rejection:\n\(Self.describeJSException(reason), privacy: .public)"
            )
        }
        JSGlobalContextSetUnhandledRejectionCallback(
            context.jsGlobalContextRef,
            Self.jsFunction(rejectionBlock, in: context).jsValueRef,
            nil)

        // Watchdog for runaway loops that would otherwise hang the whole
        // IME process. A @convention(c) callback can't capture Swift state,
        // so the engine is routed in via the timer's void* context to flag
        // the termination on it; the log line stays engine-agnostic.
        let watchdog: JSShouldTerminateCallback = { _, info in
            Logger.javaScript.fault(
                "execution time limit exceeded, terminating current JS execution"
            )
            if let info {
                MainActor.assumeIsolated {
                    Unmanaged<JavaScriptEngine>.fromOpaque(info).takeUnretainedValue()
                        .executionWasTerminated = true
                }
            }
            return true
        }
        JSContextGroupSetExecutionTimeLimit(
            JSContextGetGroup(context.jsGlobalContextRef),
            Self.jsExecutionTimeLimit, watchdog, Unmanaged.passUnretained(self).toOpaque())

        context.moduleLoaderDelegate = moduleLoader

        // Inject __MacishType_log BEFORE evaluating globals.js — its console
        // polyfill builds wrapper closures that call this primitive.
        let logFn: @convention(block) (String, String) -> Void = { level, message in
            switch level {
            case "debug":
                Logger.javaScript.debug("\(message, privacy: .public)")
            case "info":
                Logger.javaScript.info("\(message, privacy: .public)")
            case "notice":
                Logger.javaScript.notice("\(message, privacy: .public)")
            case "error":
                Logger.javaScript.error("\(message, privacy: .public)")
            case "fault":
                Logger.javaScript.fault("\(message, privacy: .public)")
            default:
                Logger.javaScript.notice(
                    "[\(level, privacy: .public)] \(message, privacy: .public)"
                )
            }
        }
        context.setObject(logFn, forKeyedSubscript: "__MacishType_log" as NSString)

        // candidateWindow Proxy bridges — must exist before globals.js eval
        // (which builds the Proxy referencing these) and before the first
        // reloadManifest() below (which seeds candidateWindowCache).
        let setCWField: @convention(block) (String, JSValue) -> Void = { [weak self] field, jsValue in
            self?.applyCandidateWindowField(field, jsValue)
        }
        context.setObject(setCWField, forKeyedSubscript: "__MacishType_setCandidateWindowField" as NSString)

        let getCWField: @convention(block) (String) -> Any = { [weak self] field in
            self?.readCandidateWindowField(field) ?? NSNull()
        }
        context.setObject(getCWField, forKeyedSubscript: "__MacishType_getCandidateWindowField" as NSString)

        let listCWFields: @convention(block) () -> [String] = { [weak self] in
            self?.listCandidateWindowFields() ?? []
        }
        context.setObject(listCWFields, forKeyedSubscript: "__MacishType_candidateWindowFields" as NSString)

        // menu Proxy bridges — same ordering constraint as candidateWindow.
        let setMenuValue: @convention(block) (String, JSValue) -> Void = { [weak self] key, jsValue in
            self?.applyMenuValue(key, jsValue)
        }
        context.setObject(setMenuValue, forKeyedSubscript: "__MacishType_setMenuValue" as NSString)

        let getMenuValue: @convention(block) (String) -> Any = { [weak self] key in
            self?.readMenuValue(key) ?? NSNull()
        }
        context.setObject(getMenuValue, forKeyedSubscript: "__MacishType_getMenuValue" as NSString)

        let listMenuKeysFn: @convention(block) () -> [String] = { [weak self] in
            self?.listMenuKeys() ?? []
        }
        context.setObject(listMenuKeysFn, forKeyedSubscript: "__MacishType_menuKeys" as NSString)

        // capability-toggle Proxy bridges — same ordering constraint.
        let setToggleValue: @convention(block) (String, JSValue) -> Void = { [weak self] key, jsValue in
            self?.applyToggleValue(key, jsValue)
        }
        context.setObject(setToggleValue, forKeyedSubscript: "__MacishType_setToggleValue" as NSString)

        let getToggleValue: @convention(block) (String) -> Any = { [weak self] key in
            self?.readToggleValue(key) ?? NSNull()
        }
        context.setObject(getToggleValue, forKeyedSubscript: "__MacishType_getToggleValue" as NSString)

        let listToggleKeysFn: @convention(block) () -> [String] = { [weak self] in
            self?.listToggleKeys() ?? []
        }
        context.setObject(listToggleKeysFn, forKeyedSubscript: "__MacishType_toggleKeys" as NSString)

        // manifest.name bridge — authored name, or NSNull (→ JS undefined)
        // when `name` is absent. Read lazily by the globals.js getter.
        let manifestName: @convention(block) () -> Any = { [weak self] in
            guard let name = self?.manifest?.name?.resolved() else { return NSNull() }
            return name
        }
        context.setObject(manifestName, forKeyedSubscript: "__MacishType_manifestName" as NSString)

        // localStorage bridges — must register before globals.js eval.
        let storageGetItem: @convention(block) (String) -> Any = { [weak self] key in
            guard let storage = self?.storage else {
                Self.logStorageUnavailable("getItem")
                return NSNull()
            }
            do {
                return try storage.getItem(key) ?? NSNull()
            } catch {
                Self.throwJSError(error.localizedDescription)
                return NSNull()
            }
        }
        context.setObject(storageGetItem, forKeyedSubscript: "__MacishType_storageGetItem" as NSString)

        let storageSetItem: @convention(block) (String, String) -> Void = { [weak self] key, value in
            guard let self, let storage = self.storage else {
                Self.logStorageUnavailable("setItem")
                return
            }
            do {
                switch try storage.setItem(key, value) {
                case .written(let url):
                    self.recordSelfWrite(url)
                case .engineFolderGone:
                    self.logDroppedStorageWrite(key)
                case .failed:
                    break
                }
            } catch {
                Self.throwJSError(error.localizedDescription)
            }
        }
        context.setObject(storageSetItem, forKeyedSubscript: "__MacishType_storageSetItem" as NSString)

        let storageRemoveItem: @convention(block) (String) -> Void = { [weak self] key in
            guard let self, let storage = self.storage else {
                Self.logStorageUnavailable("removeItem")
                return
            }
            do {
                if let url = try storage.removeItem(key) {
                    self.recordSelfRemoval(url)
                }
            } catch {
                Self.throwJSError(error.localizedDescription)
            }
        }
        context.setObject(storageRemoveItem, forKeyedSubscript: "__MacishType_storageRemoveItem" as NSString)

        let storageClear: @convention(block) () -> Void = { [weak self] in
            guard let self, let storage = self.storage else {
                Self.logStorageUnavailable("clear")
                return
            }
            for url in storage.clear() {
                self.recordSelfRemoval(url)
            }
        }
        context.setObject(storageClear, forKeyedSubscript: "__MacishType_storageClear" as NSString)

        let storageKeys: @convention(block) () -> [String] = { [weak self] in
            guard let storage = self?.storage else {
                Self.logStorageUnavailable("keys")
                return []
            }
            return storage.keys()
        }
        context.setObject(storageKeys, forKeyedSubscript: "__MacishType_storageKeys" as NSString)

        let setStorageListening: @convention(block) (Bool) -> Void = { [weak self] active in
            self?.updateStorageWatcher(active: active)
        }
        context.setObject(setStorageListening, forKeyedSubscript: "__MacishType_setStorageListening" as NSString)

        // navigator bridges. Pipeline lives in languagesForJS.
        let getLanguages: @convention(block) () -> [String] = {
            Self.languagesForJS()
        }
        context.setObject(getLanguages, forKeyedSubscript: "__MacishType_getLanguages" as NSString)

        let appVersion = (Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString")
                          as? String) ?? "0.0"
        let osVersion = ProcessInfo.processInfo.operatingSystemVersion
        let osVersionString = "\(osVersion.majorVersion).\(osVersion.minorVersion).\(osVersion.patchVersion)"
        // `Bundle(for:)` returns the framework bundle of a given class —
        // here, JavaScriptCore.framework's Info.plist.
        let jscVersion = (Bundle(for: JSContext.self)
                          .object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String) ?? "?"
        let userAgent = "MacishType/\(appVersion) (macOS \(osVersionString)) JavaScriptCore/\(jscVersion)"
        context.setObject(userAgent, forKeyedSubscript: "__MacishType_userAgent" as NSString)

        let fetchFn: @convention(block) (String, JSValue, JSValue) -> Void = { [weak self] path, resolve, reject in
            self?.handleFetch(path: path, resolve: resolve, reject: reject)
        }
        context.setObject(fetchFn, forKeyedSubscript: "__MacishType_fetch" as NSString)

        // Auto-evaluate globals.js before any engine code runs;
        // must follow bridge registration above.
        guard let runtime = Self.loadJSSource(
            Bundle.main.url(forResource: "globals", withExtension: "js", subdirectory: "JavaScript"),
            label: "globals.js"
        ) else { return }
        context.evaluateScript(runtime.source, withSourceURL: runtime.url)

        self.virtualMachine = vm
        self.jsContext = context

        // Roll back partial state on failure so retries see a clean slate.
        var success = false
        defer { if !success { teardownContext() } }

        guard let folder = self.engineFolderURL else {
            Logger.javaScriptEngine.fault(
                "no engineFolderURL for '\(self.engineID, privacy: .public)'"
            )
            return
        }
        // Unconditional re-read so manifest and entry script come from
        // the same disk snapshot (avoid stale-cache vs new-disk mismatch).
        reloadManifest()
        guard let manifest = self.manifest else { return }
        // The entry was validated along with the manifest.
        if let failure = lastLoadError {
            Logger.javaScriptEngine.fault(
                "cannot load '\(self.engineID, privacy: .public)': \(failure, privacy: .public)"
            )
            return
        }
        // Inject host-provided modules before the entry module evaluates so
        // `manifest.modules.<name>` is ready in engine construction.
        pushModulesToJS()
        // Cached while the load reads the disk anyway, so that no fetch()
        // resolves the folder on the main thread later.
        _ = engineFolderRootPath()
        let entryRealURL = folder.appending(path: manifest.entry)
        guard let entry = Self.loadJSSource(
            entryRealURL, label: "entry script for '\(self.engineID)'"
        ) else { return }
        recordLoadedFile(entryRealURL)
        let entrySource = entry.source

        // Synthetic engine:/// URL is what JS sees as `import.meta.url` and
        // what relative imports resolve against. Disk I/O still uses the
        // real file URL (entryRealURL) — translation happens in ModuleLoader.
        let entrySyntheticURL = Self.syntheticURL(forRelativePath: manifest.entry)

        // Register entry source so module loader can re-resolve its sourceURL.
        // JSC re-fetches the entry via fetchModuleForIdentifier even though we
        // pass the constructed JSScript directly; the loader looks up the URL
        // here keyed by synthetic URL.
        moduleSourceByIdentifier[entrySyntheticURL.absoluteString] = (entrySource, entrySyntheticURL)

        let entryScript: JSScript
        do {
            entryScript = try JSScript(
                of: .module,
                withSource: entrySource,
                andSourceURL: entrySyntheticURL,
                andBytecodeCache: nil,
                in: vm
            )
        } catch {
            Logger.javaScriptEngine.fault(
                "failed to build entry JSScript for '\(self.engineID, privacy: .public)': \(String(describing: error), privacy: .public)"
            )
            return
        }

        guard let promise = context.evaluateJSScript(entryScript) else {
            Logger.javaScriptEngine.fault(
                "evaluateJSScript returned nil (exception during evaluation)"
            )
            return
        }

        // JSC drains microtasks inside invokeMethod, so a sync module's
        // callback fires before the call returns. Unsettled = top-level
        // await with real async I/O — unsupported.
        let settle = SyncSettleFlag()
        let captureBlock: @convention(block) (JSValue) -> Void = { [weak self] namespace in
            settle.settled = true
            guard let self else { return }
            // A missing default export reads back as a non-nil `undefined`
            // JSValue, and constructing it yields `undefined` rather than
            // nil — the engine would report loaded while every hook call
            // silently fails. Require a constructible export up front.
            let defaultExport = namespace.objectForKeyedSubscript("default")
            guard let defaultExport, defaultExport.isObject,
                  JSObjectIsConstructor(namespace.context.jsGlobalContextRef, defaultExport.jsValueRef)
            else {
                Logger.javaScriptEngine.fault(
                    "entry module of '\(self.engineID, privacy: .public)' must `export default` a class — got \(defaultExport?.toString() ?? "nil", privacy: .public)"
                )
                return
            }
            self.engineClass = defaultExport
            Logger.javaScriptEngine.info("module loaded, engineClass captured")
        }
        let rejectBlock: @convention(block) (JSValue) -> Void = { reason in
            settle.settled = true
            Logger.javaScript.fault(
                "module evaluation rejected:\n\(Self.describeJSException(reason), privacy: .public)"
            )
        }
        promise.invokeMethod("then", withArguments: [
            Self.jsFunction(captureBlock, in: context),
            Self.jsFunction(rejectBlock, in: context),
        ])

        guard settle.settled else {
            // A watchdog termination also leaves the promise unsettled, but
            // that's already logged accurately — don't blame top-level await.
            if !executionWasTerminated {
                Logger.javaScriptEngine.fault(
                    "entry module of '\(self.engineID, privacy: .public)' did not settle synchronously — top-level `await` is not supported; use `.then(...)` chains instead"
                )
            }
            return
        }
        guard engineClass != nil else { return }

        success = true
        Self.subscribeToLanguageChanges(self)
        if manifest.modules?.enabled.contains(.fontCoverage) == true {
            Self.subscribeToCoverageChanges(self)
        }
        super.load()
    }

    /// Subclasses inspect this after `super.load()` to detect success vs
    /// faulted state.
    var isModuleLoaded: Bool { engineClass != nil }

    // MARK: - Reverse Lookup

    /// Declared via the manifest's `capabilities.reverseLookup`. The manifest
    /// is read from disk on demand (a cold start hasn't parsed it yet); this
    /// never loads the module itself.
    override var supportsReverseLookup: Bool {
        guard engineFolderURL != nil else { return false }
        if manifest == nil { reloadManifest() }
        return manifest?.capabilities?.reverseLookup == true
    }

    /// Bumped by `endReverseLookup` and by every context teardown. A teardown
    /// rejects the pending fetches behind an in-flight static prepare, whose
    /// abandoned continuation resumes only after the lookup state was already
    /// reset — the generation check keeps that late resume from polluting it.
    private var reverseLookupGeneration = 0

    override func prepareReverseLookup() async -> Bool {
        guard !reverseLookupFailed else { return false }
        // The guard is required, not just an optimization: an external engine
        // acquires its folder bookmark before the idempotence check inside
        // load(), so a duplicate call would unbalance the bookmark refcount.
        if !isModuleLoaded {
            load()
            loadedForLookup = isModuleLoaded
        }
        if !isModuleLoaded {
            reverseLookupFailed = true
            return false
        }
        return await awaitStaticPrepare()
    }

    /// Resumes its continuation at most once — a settled promise calls back
    /// synchronously inside `invokeMethod("then")`, before
    /// `withCheckedContinuation`'s body returns.
    private final class PrepareSettleBox {
        var continuation: CheckedContinuation<Bool, Never>?

        func resume(_ fulfilled: Bool) {
            continuation?.resume(returning: fulfilled)
            continuation = nil
        }
    }

    /// Awaits the class's optional static prepare hook. Ready when the hook
    /// is absent or returns a non-thenable; a synchronous throw or a
    /// rejected promise latches the failure.
    private func awaitStaticPrepare() async -> Bool {
        guard let engineClass, let context = jsContext else { return true }

        // A synchronous hook reports failure by throwing, which surfaces only
        // through the context exception handler — capture it around the
        // invoke so `throw` and `reject` are equivalent.
        let (invoked, thrown) = Self.capturingException(in: context) {
            Self.invokeIfDefined(engineClass, "prepareReverseLookup", withArguments: [])
        }
        if let thrown {
            Logger.javaScript.error(
                "static prepareReverseLookup threw:\n\(Self.describeJSException(thrown), privacy: .public)"
            )
            reverseLookupFailed = true
            return false
        }

        guard let result = Self.resolved(invoked),
              let then = result.objectForKeyedSubscript("then"), !then.isUndefined
        else { return true }

        let generation = reverseLookupGeneration
        let fulfilled = await withCheckedContinuation { (continuation: CheckedContinuation<Bool, Never>) in
            let box = PrepareSettleBox()
            box.continuation = continuation
            let onFulfilled: @convention(block) (JSValue) -> Void = { _ in
                box.resume(true)
            }
            let onRejected: @convention(block) (JSValue) -> Void = { reason in
                Logger.javaScript.error(
                    "static prepareReverseLookup rejected:\n\(Self.describeJSException(reason), privacy: .public)"
                )
                box.resume(false)
            }
            result.invokeMethod("then", withArguments: [
                Self.jsFunction(onFulfilled, in: context),
                Self.jsFunction(onRejected, in: context),
            ])
        }
        guard generation == reverseLookupGeneration else { return false }
        if !fulfilled {
            reverseLookupFailed = true
        }
        return fulfilled
    }

    override func endReverseLookup() {
        reverseLookupGeneration += 1
        if let engineClass {
            Self.invokeIfDefined(engineClass, "endReverseLookup", withArguments: [])
        }
        super.endReverseLookup()
    }

    override func reverseLookup(_ character: Character) -> [ReverseCode] {
        guard let engineClass,
              let result = Self.resolved(
                  Self.invokeIfDefined(
                      engineClass, "reverseLookup", withArguments: [String(character)]))
        else { return [] }
        return Self.marshalReverseCodes(result)
    }

    /// Each item may run engine code to stringify, and the display truncates
    /// far below this. Every host applies the same cap.
    private static let maxReverseCodes = 4096

    /// Accepts both shapes the contract allows, `string[]` and
    /// `[{code, annotation?}]`, reading items like candidate text. Unlike a
    /// candidate, a code holds no index in place, so an empty one is dropped.
    static func marshalReverseCodes(_ value: JSValue) -> [ReverseCode] {
        guard value.isArray else { return [] }
        return (0..<min(listCount(of: value), maxReverseCodes)).compactMap { index in
            guard let item = resolved(value.objectAtIndexedSubscript(index)) else { return nil }
            let code: String
            let annotation: String?
            if item.isObject {
                code = resolved(item.objectForKeyedSubscript("code"))?.toString() ?? ""
                annotation = resolved(item.objectForKeyedSubscript("annotation"))?.toString()
            } else {
                code = item.toString() ?? ""
                annotation = nil
            }
            guard !code.isEmpty else { return nil }
            return ReverseCode(code, annotation: annotation?.isEmpty == false ? annotation : nil)
        }
    }

    override var candidateWindowConfiguration: CandidateWindowConfiguration {
        var config = super.candidateWindowConfiguration
        config.apply(candidateWindowCache)
        return config
    }

    // A declaration, not a window field — deliberately absent from apply(_:).
    override var associatedModeIndexLabels: AssociatedModeIndexLabels {
        candidateWindowCache.associatedModeIndexLabels ?? .numbers
    }

    override func unload() {
        teardownContext()
        super.unload()
    }

    private func teardownContext() {
        reverseLookupGeneration += 1
        // First, so whatever these hooks start is torn down with the rest.
        for context in activeSessions.allObjects {
            endSession(of: context)
        }
        abortPendingFetches()
        // Drop watcher and clear self-write tracking before nil'ing
        // context so any in-flight FSEvent callbacks find a clean
        // state on the main runloop.
        bundleStorageWatcher = nil
        Self.unsubscribeFromLanguageChanges(self)
        Self.unsubscribeFromCoverageChanges(self)
        recentSelfWrites.removeAll()
        storageDropLogged = false
        jsContext = nil
        virtualMachine = nil
        engineClass = nil
        jsInstances.removeAllObjects()
        failedConstructions.removeAllObjects()
        constructorTimedOut = false
        moduleSourceByIdentifier.removeAll()
        loadedFilePaths.removeAll()
        failedFetchTargets.removeAll()
        fetchRecheckPass = nil
        fetchRecheckPending = false
        moduleLoader.invalidateRootCache()
        cachedEngineFolderRoot = nil
        // self.manifest intentionally NOT cleared — see its doc comment.
        lastPushedSettings = nil
        associatedWords = nil
    }

    override func activate(context: InputEngineContext, clientIdentifier: String?) {
        super.activate(context: context, clientIdentifier: clientIdentifier)
        failedConstructions.remove(context)
        // A key can reach a context before its activate and construct the
        // instance, which then already had activate().
        guard !activeSessions.contains(context) else { return }
        // deactivate keeps the instance; a new one is activated by jsInstance.
        if let existing = jsInstances.object(forKey: context) {
            beginSession(of: context, instance: existing)
        } else {
            _ = jsInstance(for: context)
        }
    }

    override func deactivate(context: InputEngineContext, clientIdentifier: String?) {
        endSession(of: context)
    }

    private func beginSession(of context: InputEngineContext, instance: JSValue) {
        Self.invokeIfDefined(instance, "activate", withArguments: [])
        activeSessions.add(context)
    }

    private func endSession(of context: InputEngineContext) {
        guard activeSessions.contains(context) else { return }
        activeSessions.remove(context)
        guard let instance = jsInstances.object(forKey: context) else { return }
        // Composition ends with the session: clear buffer before session cleanup.
        Self.invokeIfDefined(instance, "compositionEnded", withArguments: [])
        Self.invokeIfDefined(instance, "deactivate", withArguments: [])
    }

    override func compositionCommitted(context: InputEngineContext) {
        // Don't construct here — only call if instance already exists.
        guard let instance = jsInstances.object(forKey: context) else { return }
        Self.invokeIfDefined(instance, "compositionEnded", withArguments: [])
    }

    // MARK: Event Handling

    /// Declared via `capabilities.fullwidthInput`.
    override var supportsFullwidthInput: Bool { manifest?.capabilities?.fullwidthInput == true }

    override var settingsView: AnyView {
        AnyView(
            InputEngine.settingsForm {
                ManifestSettingsSections(engine: self)
            }
            .onAppear { [self] in
                if manifest == nil { reloadManifest() }
            }
        )
    }

    override func handleKey(
        context: InputEngineContext,
        keyEvent: KeyEventInput,
        candidateWindow: CandidateWindowState
    ) -> EngineHandleResult {
        // No instance: the module failed to load or its constructor threw.
        guard let instance = jsInstance(for: context) else {
            return statusPromptResult(
                keyEvent: keyEvent, context: context, message: Self.loadFailedMessage)
        }

        let sink = ActionSink()
        let event = makeEvent(
            keyEvent: keyEvent,
            context: context, candidateWindow: candidateWindow,
            sink: sink
        )

        let handled = Self.invokeIfDefined(instance, "handleKey", withArguments: [event])?
            .toBool() ?? false
        if handled { return .handled(sink.actions) }

        // Opt-in: when the engine declares `fullwidthInput` and declines an
        // idle key, apply the shared Option+key policy's commit. Gated on
        // `!isComposing` so the engine's composing behavior is untouched.
        if supportsFullwidthInput, !context.isComposing,
           case .handled(let fullwidthActions)? =
               Self.hostOptionFullwidthResult(for: keyEvent, context: context) {
            return .handled(sink.actions + fullwidthActions)
        }
        return .notHandled(sink.actions)
    }

    override func handleAssociatedKey(
        context: InputEngineContext,
        keyEvent: KeyEventInput,
        candidateWindow: CandidateWindowState
    ) -> EngineHandleResult {
        guard let instance = jsInstance(for: context) else { return .notHandled() }
        let sink = ActionSink()
        let event = makeEvent(
            keyEvent: keyEvent,
            context: context, candidateWindow: candidateWindow,
            sink: sink
        )
        let handled = Self.invokeIfDefined(
            instance, "handleAssociatedKey", withArguments: [event])?
            .toBool() ?? false
        return handled ? .handled(sink.actions) : .notHandled(sink.actions)
    }

    override func candidateConfirmed(
        context: InputEngineContext, _ candidate: String, absoluteIndex: Int, raw: Candidate?,
        candidateWindow: CandidateWindowState
    ) -> EngineHandleResult {
        dispatchCandidate(
            "candidateConfirmed", context: context, candidate: candidate,
            absoluteIndex: absoluteIndex, raw: raw, candidateWindow: candidateWindow)
    }

    override func candidateSelectionChanged(
        context: InputEngineContext, _ candidate: String, absoluteIndex: Int, raw: Candidate,
        candidateWindow: CandidateWindowState
    ) -> EngineHandleResult {
        dispatchCandidate(
            "candidateSelectionChanged", context: context, candidate: candidate,
            absoluteIndex: absoluteIndex, raw: raw, candidateWindow: candidateWindow)
    }

    /// Invokes the named JS callback. `.handled` reflects the JS return value
    /// alone, read by ToBoolean (truthy → handled, else fall back); the
    /// mutators queued during the call ride along either way.
    private func dispatchCandidate(
        _ jsMethod: String,
        context: InputEngineContext, candidate: String, absoluteIndex: Int, raw: Candidate?,
        candidateWindow: CandidateWindowState
    ) -> EngineHandleResult {
        guard let instance = jsInstance(for: context) else { return .notHandled() }
        let sink = ActionSink()
        let event = makeConfirmEvent(
            context: context, candidate: candidate, absoluteIndex: absoluteIndex,
            raw: raw, candidateWindow: candidateWindow, sink: sink)
        let handled = Self.invokeIfDefined(instance, jsMethod, withArguments: [event])?
            .toBool() ?? false
        return handled ? .handled(sink.actions) : .notHandled(sink.actions)
    }

    // MARK: Helpers

    /// Calls `instance[method](...args)` only if the JS class actually defines
    /// the method. JSC's `invokeMethod` throws TypeError on undefined, but
    /// the bridge contract is duck-typed: engines may opt out of any of
    /// `activate / deactivate / handleKey / candidateConfirmed /
    /// candidateSelectionChanged / compositionEnded` and the static
    /// reverse-lookup hooks.
    ///
    /// A throw inside `invokeMethod` fires the context `exceptionHandler`,
    /// which logs it with a stack trace — no explicit check needed here.
    @discardableResult
    private static func invokeIfDefined(
        _ instance: JSValue, _ method: String, withArguments args: [Any]
    ) -> JSValue? {
        guard let fn = instance.objectForKeyedSubscript(method), !fn.isUndefined else {
            return nil
        }
        return instance.invokeMethod(method, withArguments: args)
    }

    /// Runs `body` with the context's exception handler swapped for one that
    /// records the exception, so the caller reports it in its own terms.
    private static func capturingException<T>(
        in context: JSContext, _ body: () -> T
    ) -> (result: T, thrown: JSValue?) {
        var thrown: JSValue?
        let defaultHandler = context.exceptionHandler
        context.exceptionHandler = { _, exception in thrown = exception }
        defer { context.exceptionHandler = defaultHandler }
        let result = body()
        return (result, thrown)
    }

    func recordLoadedFile(_ url: URL) {
        recordLoadedFile(canonicalPath: Self.canonicalPath(for: url))
    }

    func recordLoadedFile(canonicalPath: String) {
        loadedFilePaths.insert(canonicalPath)
    }

    func recordFailedFetch(_ url: URL) {
        failedFetchTargets.insert(url)
    }

    /// Rechecks every failed fetch target in one background pass; a request
    /// made while one runs folds into a single rerun. A target that is
    /// fetchable now moves to the loaded files, so while a reload waits, edits
    /// to the file it resolves to count again and unrelated changes don't.
    func recheckFailedFetchTargets() {
        guard !failedFetchTargets.isEmpty else { return }
        guard fetchRecheckPass == nil else {
            fetchRecheckPending = true
            return
        }
        guard let rootPath = engineFolderRootPath() else { return }
        let pass = UUID()
        fetchRecheckPass = pass
        let failures = failedFetchTargets
        DispatchQueue.global(qos: .utility).async { [weak self] in
            let found = failures.compactMap { target in
                (try? JavaScriptEngine.vetFetchTarget(target, inFolder: rootPath))
                    .map { (target: target, canonicalPath: $0) }
            }
            DispatchQueue.main.async {
                self?.landFetchRecheck(found, pass: pass)
            }
        }
    }

    private func landFetchRecheck(
        _ found: [(target: URL, canonicalPath: String)], pass: UUID
    ) {
        guard pass == fetchRecheckPass else {
            fetchRecheckFinished(recovered: [])
            return
        }
        fetchRecheckPass = nil
        var recovered: [URL] = []
        for (target, canonicalPath) in found where failedFetchTargets.remove(target) != nil {
            recordLoadedFile(canonicalPath: canonicalPath)
            recovered.append(target)
        }
        if fetchRecheckPending {
            fetchRecheckPending = false
            recheckFailedFetchTargets()
        }
        fetchRecheckFinished(recovered: recovered.sorted {
            $0.path(percentEncoded: false) < $1.path(percentEncoded: false)
        })
    }

    /// Called on the main thread after each pass, with the targets it
    /// recovered, sorted by path; a pass an earlier load started recovers
    /// nothing.
    func fetchRecheckFinished(recovered: [URL]) {}

    /// Whether an entry, import, or fetch path holds a backslash or a colon.
    /// Windows reads them as a separator and as a drive or stream, so the
    /// contract refuses both on every platform. Takes the path as the disk
    /// would see it, with any percent-encoding undone.
    nonisolated static func hasRefusedCharacter(_ path: String) -> Bool {
        path.unicodeScalars.contains { $0 == "\\" || $0 == ":" }
    }

    /// Trailing-slash prefix match so `/foo` doesn't accept `/foobar`,
    /// plus exact-match for the root itself.
    nonisolated static func isContained(url target: URL, in rootPath: String) -> Bool {
        isContained(canonicalPath: canonicalPath(for: target), in: rootPath)
    }

    nonisolated static func isContained(canonicalPath path: String, in rootPath: String) -> Bool {
        if path == rootPath { return true }
        let prefix = rootPath.hasSuffix("/") ? rootPath : rootPath + "/"
        return path.hasPrefix(prefix)
    }

    private func jsInstance(for context: InputEngineContext) -> JSValue? {
        if let existing = jsInstances.object(forKey: context) { return existing }
        // Nil engineClass means load() already faulted.
        guard let engineClass, let jsContext, !constructionFailed(for: context) else {
            return nil
        }
        // A throwing constructor yields `undefined`, not nil, and reports
        // only through the context exception handler.
        executionWasTerminated = false
        let (constructed, thrown) = Self.capturingException(in: jsContext) {
            engineClass.construct(withArguments: [])
        }
        guard let instance = constructed, thrown == nil else {
            Logger.javaScript.fault(
                "engine constructor of '\(self.engineID, privacy: .public)' threw:\n\(Self.describeJSException(thrown), privacy: .public)"
            )
            failedConstructions.add(context)
            if executionWasTerminated { constructorTimedOut = true }
            return nil
        }
        jsInstances.setObject(instance, forKey: context)
        // An instance first constructed by a hook (the engine reloaded under
        // a focused field, or a key ahead of its context's activate) still
        // starts its session with activate().
        beginSession(of: context, instance: instance)
        return instance
    }

    private func constructionFailed(for context: InputEngineContext) -> Bool {
        constructorTimedOut || failedConstructions.contains(context)
    }

    override func isRunning(in context: InputEngineContext) -> Bool {
        !constructionFailed(for: context)
    }

    // JSC's @convention(block) bridge stringifies JS undefined to "undefined"
    // for String? params (instead of nil). Always take optional JS args as
    // JSValue? and unwrap via this helper, which filters nil / isUndefined /
    // isNull together.
    static func resolved(_ value: JSValue?) -> JSValue? {
        guard let v = value, !v.isUndefined, !v.isNull else { return nil }
        return v
    }

    /// A JS `length` runs to 2^32-1 on a sparse array, and nothing interrupts
    /// a native callback mid-decode. Every host applies the same cap.
    static let maxListItems: UInt32 = 100_000

    /// A JS array's length as a count worth iterating.
    static func listCount(of array: JSValue) -> Int {
        let length = array.objectForKeyedSubscript("length")?.toUInt32() ?? 0
        guard length > maxListItems else { return Int(length) }
        Logger.javaScriptEngine.notice(
            "Truncating a JS list of \(length, privacy: .public) to \(maxListItems, privacy: .public)")
        return Int(maxListItems)
    }

    /// `nil` only for a non-array, so callers can tell "no list given" from an
    /// empty one. Every slot survives, odd elements included.
    static func textArray(_ value: JSValue?) -> [String]? {
        guard let array = resolved(value), array.isArray else { return nil }
        return (0..<listCount(of: array)).map {
            resolved(array.objectAtIndexedSubscript($0))?.toString() ?? ""
        }
    }
}

// MARK: - Manifest overrides apply

extension CandidateWindowConfiguration {
    /// Apply non-nil fields from `overrides` onto self. All fields were
    /// already type- and value-validated at decode time (see
    /// `Manifest.CandidateWindowOverrides.init`); this is pure assignment
    /// on the hot path (called per `.updateCandidates`).
    mutating func apply(_ overrides: JavaScriptEngine.Manifest.CandidateWindowOverrides) {
        if let v = overrides.layoutDirection { layoutDirection = v }
        if let v = overrides.fontSize { fontSize = CGFloat(v) }
        if let v = overrides.indexLabels { indexLabels = v }
        if let v = overrides.pageSize { pageSize = v }
        if let v = overrides.widerExpandedColumns { widerExpandedColumns = v }
        if let v = overrides.moveOnExpand { moveOnExpand = v }
        if let v = overrides.horizontalMaxVisibleRows { horizontalMaxVisibleRows = v }
        if let v = overrides.verticalMinVisibleRows { verticalMinVisibleRows = v }
        if let v = overrides.expandable { expandable = v }
        if let v = overrides.handleNavigationKeys { handleNavigationKeys = v }
        if let v = overrides.handleIndexLabelKeys { handleIndexLabelKeys = v }
        if let v = overrides.indexLabelDigitsRequireShift { indexLabelDigitsRequireShift = v }
        // associatedModeIndexLabels is deliberately absent: it is a policy
        // declaration the associated-mode resolution consumes, not a window
        // field, and never reaches CandidateWindowConfiguration.
    }
}
