import Carbon
import Cocoa
import Combine
import OSLog
import SwiftUI

// MARK: - Per-Client State

class InputEngineContext {
    // Controller mirrors emitted .updateMarkedText into this field, so engines
    // that don't keep their own composing buffer can read marked text here.
    // Engines must mutate this only via the action stream.
    var markedText: String = ""

    var isComposing: Bool { !markedText.isEmpty }

    // Prefix of marked text that the engine has declared as "confirmed, pending
    // commit" via .updateMarkedText(staged:). Flushed on deactivate / .flushStaged.
    var stagedText: String = ""

    // True between paired engine.activate/deactivate hooks (not derivable).
    var isActivated: Bool = false

    // Controller-driven associated mode. Engines opt-in by emitting
    // .enterAssociatedMode; Controller manages the key flow while this is true.
    // Engines wanting full customization should NOT set this and implement
    // their own state machine.
    var isAssociating: Bool = false

    func reset() {
        markedText = ""
        stagedText = ""
        isAssociating = false
    }
}

// MARK: - Candidate Window State (read-only snapshot)

/// Read-only snapshot passed into `handleKey` so engines decide without
/// mutating the window.
struct CandidateWindowState {
    let isVisible: Bool
    let configuration: CandidateWindowConfiguration
    /// Message shown in place of candidates. A message is not a candidate
    /// window: `isVisible` stays false while one is up.
    let message: String?
    /// Absolute range of the candidate list the current index labels address,
    /// empty while no window is visible. Its count is how many of the page's
    /// slots hold a candidate — a short last page fills fewer than `pageSize`.
    let pageRange: Range<Int>
}

// MARK: - Engine Action

enum EngineAction {
    // staged: leading chars confirmed for commit on session end (negative = whole text).
    case updateMarkedText(String, cursor: Int? = nil, emphasis: Range<Int>? = nil, staged: Int = 0)
    // `anchorAt`: cursor position in markedText (0...markedText.count)
    // where the window's left edge anchors, resolved as this action is
    // applied — a later marked-text rewrite leaves it in place.
    // `initialHighlight`: 0 = first candidate; n > 0 = absolute index
    // (clamped); negative = no selection. `configure` overrides engine
    // default per-update; nil keeps the engine default.
    case updateCandidates([Candidate], anchorAt: Int = 0, initialHighlight: Int = 0,
                          configure: ((inout CandidateWindowConfiguration) -> Void)? = nil)
    // A message shown in place of candidates: takes no key, cannot be clicked
    // or committed. Rendering is the host's call, hence no `configure` hook.
    // `duration`: milliseconds until the host retires it; 0 or negative
    // keeps it up.
    case updateMessage(String, anchorAt: Int = 0, duration: Int = 0)
    // Engine-confirmed candidate: routes through engine.candidateConfirmed.
    case commit(Candidate)
    case commitSelectedCandidate
    case commitCandidateAtIndex(Int)
    case navigateCandidates(NavigationDirection, wrapping: Bool = false)
    // Discard-all intent: clear marked text, hide candidate window, reset context.
    case resetContext
    // Keep-confirmed intent: commit stagedText concatenated with the given
    // append string (both may be empty) via a single insertText call, then
    // hide window and reset context.
    case flushStaged(String = "")
    // Enter associated mode: the held text (one or more characters) becomes
    // staged marked text, candidates are anchored past its end with
    // initialHighlight=-1. Payload carries pre-looked-up candidates so
    // Controller doesn't re-query; an empty payload commits the held text,
    // and an empty held text ends the composition with the payload dropped.
    case enterAssociatedMode(String, [String])
    // Play the desktop's alert sound, subject to the user's opt-out.
    case beep
}

enum EngineHandleResult {
    case handled([EngineAction] = [])
    case notHandled([EngineAction] = [])

    /// Both cases carry actions the caller must apply; only the fall-through
    /// decision differs, so most call sites want these instead of a switch.
    var actions: [EngineAction] {
        switch self {
        case .handled(let actions), .notHandled(let actions): actions
        }
    }

    var isHandled: Bool {
        if case .handled = self { return true }
        return false
    }
}

extension EngineAction {
    /// Convenience for engines that emit candidates as bare strings — wraps
    /// each into `Candidate(_:)` with no annotation. Existing call sites
    /// dispatch here via parameter type inference; sites that want
    /// annotations construct `[Candidate]` directly and hit the case above.
    static func updateCandidates(
        _ texts: [String],
        anchorAt: Int = 0,
        initialHighlight: Int = 0,
        configure: ((inout CandidateWindowConfiguration) -> Void)? = nil
    ) -> EngineAction {
        .updateCandidates(
            texts.map { Candidate($0) },
            anchorAt: anchorAt,
            initialHighlight: initialHighlight,
            configure: configure
        )
    }

    /// Empty candidates payload — controller hides the candidate window
    /// when this is processed. Use when an engine wants to clear pending
    /// candidates while keeping marked text active.
    static let clearCandidates: EngineAction = .updateCandidates([] as [Candidate])

    static func commit(_ text: String) -> EngineAction {
        .commit(Candidate(text))
    }
}

// MARK: - Reverse Lookup Result

/// One input code that produces a given character, plus an optional
/// engine-provided label rendered dimmed next to the code (already localized).
struct ReverseCode {
    let code: String
    let annotation: String?

    init(_ code: String, annotation: String? = nil) {
        self.code = code
        self.annotation = annotation
    }
}

// MARK: - Base Engine

/// Raw keyboard event payload threaded from InputController into the engine
/// protocol. Bundled so `handleKey` and its helpers can grow new fields
/// without rippling parameter lists across every override.
struct KeyEventInput {
    let keyCode: UInt16
    let characters: String?
    let charactersIgnoringModifiers: String?
    let modifiers: NSEvent.ModifierFlags
    let isRepeat: Bool

    /// Modifier flags with device-dependent bits stripped.
    var pureModifiers: NSEvent.ModifierFlags { modifiers.intersection(.deviceIndependentFlagsMask) }

    /// No Cmd/Ctrl/Option/Shift held — nothing that changes the key's meaning,
    /// so a control key may perform its action. (CapsLock / Fn are ignored.)
    var isBareKey: Bool { pureModifiers.isDisjoint(with: [.command, .control, .option, .shift]) }

    /// Cmd, Ctrl or Option held: the contract's shortcut modifiers.
    var hasShortcutModifier: Bool { !pureModifiers.isDisjoint(with: [.command, .control, .option]) }

    /// True for keys that produce visible text — anything outside control
    /// chars, space, DEL, and AppKit's function-key private-use range
    /// (arrows, F-keys, PageUp/Down, Home/End, etc.).
    var isPrintingCharacter: Bool {
        guard let scalar = characters?.unicodeScalars.first else { return false }
        switch scalar.value {
        case ..<0x21, 0x7F, 0xF700...0xF8FF: return false
        default: return true
        }
    }

    /// Return or keypad Enter — the two keys that confirm.
    var isReturnKey: Bool { keyCode == KeyCode.return || keyCode == KeyCode.keypadEnter }

    /// Escape or keypad Clear. Clear's native meaning is "clear the current
    /// entry", so it follows the engine's Escape semantics; with neither a
    /// composition nor a window up, both pass through to the client.
    var isEscapeKey: Bool { keyCode == KeyCode.escape || keyCode == KeyCode.keypadClear }

    /// Keypad key that would type a character (digit / operator / decimal).
    var isNumericPadCharacterKey: Bool {
        KeyboardEventMapping.numericPadCharacterKeys.contains(keyCode)
    }
}

class InputEngine: ObservableObject {

    // MARK: Engine Registry (static)

    /// The engine an input mode's id suffix names: a slot for an external
    /// source, else one of the JS engines the build copied into the bundle.
    private static func makeEngine(id: String) -> InputEngine {
        if id.hasPrefix(CINExternalEngine.idPrefix) { return CINExternalEngine(engineID: id) }
        if id.hasPrefix(JSExternalEngine.idPrefix) { return JSExternalEngine(engineID: id) }
        return BuiltInJavaScriptEngine(engineID: id)
    }

    private static let inputModes = Bundle.main.infoDictionary?["ComponentInputModeDict"] as? [String: Any]

    /// Id suffix of every input mode Info.plist declares, in its order.
    static let engineIDs = (inputModes?["tsVisibleInputModeOrderedArrayKey"] as? [String] ?? [])
        .compactMap(engineID(ofInputModeID:))

    /// The ones `makeEngine` takes for JS engines in the bundle, told apart
    /// without creating any: an external slot's engine resolves its bookmark,
    /// which drops one whose target is unavailable.
    static let builtInEngineIDs = engineIDs.filter {
        !$0.hasPrefix(CINExternalEngine.idPrefix) && !$0.hasPrefix(JSExternalEngine.idPrefix)
    }

    /// Info.plist's entry for an engine's input mode.
    static func inputModeEntry(forEngineID engineID: String) -> [String: Any]? {
        let entries = inputModes?["tsInputModeListKey"] as? [String: [String: Any]]
        return entries?[inputModeID(forEngineID: engineID)]
    }

    nonisolated private static let inputModeIDPrefix = (Bundle.main.bundleIdentifier ?? "") + "."

    private static func inputModeID(forEngineID engineID: String) -> String {
        inputModeIDPrefix + engineID
    }

    /// nil for an input source that is not one of our modes.
    nonisolated private static func engineID(ofInputModeID id: String) -> String? {
        id.hasPrefix(inputModeIDPrefix) ? String(id.dropFirst(inputModeIDPrefix.count)) : nil
    }

    private static var instances: [String: InputEngine] = [:]

    static func engine(for inputModeID: String) -> InputEngine? {
        guard let id = engineID(ofInputModeID: inputModeID) else { return nil }
        return engine(forSuffix: id)
    }

    static func engine(forSuffix suffix: String) -> InputEngine? {
        if let engine = instances[suffix] { return engine }
        guard engineIDs.contains(suffix) else { return nil }
        let engine = makeEngine(id: suffix)
        instances[suffix] = engine
        return engine
    }

    /// Localized input-mode name for an engineID (IMK InfoPlist channel),
    /// falling back to the raw id.
    static func inputModeName(forEngineID engineID: String) -> String {
        Bundle.main.localizedString(
            forKey: inputModeID(forEngineID: engineID), value: engineID, table: "InfoPlist")
    }

    /// UserDefaults key: `{engineID}_{subKey}`.
    static func composedKey(engineID: String, subKey: String) -> String {
        "\(engineID)_\(subKey)"
    }

    nonisolated static let directionSubKey = "candidateWindowDirection"
    nonisolated static let fontSizeSubKey = "candidateWindowFontSize"
    nonisolated static let enableAssociatedModeSubKey = "enableAssociatedMode"
    nonisolated static let outputToSimplifiedSubKey = "outputToSimplified"
    nonisolated static let fullwidthInputSubKey = "fullwidthInput"
    nonisolated static let manifestSettingsSubKey = "manifestSettings"
    nonisolated static let manifestMenuSubKey = "manifestMenu"
    nonisolated static let characterSetScopeSubKey = "characterSetScope"

    /// Base per-engine setting sub-keys. Engines that reset on a context swap
    /// (e.g. folder change) clear these — extend this list when adding a base
    /// setting instead of keeping a separate copy.
    nonisolated static let resettableBaseSubKeys = [
        directionSubKey, fontSizeSubKey, enableAssociatedModeSubKey, outputToSimplifiedSubKey,
        fullwidthInputSubKey, characterSetScopeSubKey,
    ]

    /// Host-level (cross-engine) UserDefaults key for the associated-mode
    /// selection-key policy — deliberately not a per-engine `composedKey`.
    nonisolated static let associatedModeSelectionKeysKey = "associatedModeSelectionKeys"

    /// Host-level (cross-engine) UserDefaults key: whether Shift+Space turns
    /// the full-width mode on and off for engines that support it.
    nonisolated static let shiftSpaceTogglesFullwidthKey = "shiftSpaceTogglesFullwidth"
    nonisolated static let defaultShiftSpaceTogglesFullwidth = false

    static var shiftSpaceTogglesFullwidth: Bool {
        UserDefaults.standard.object(forKey: shiftSpaceTogglesFullwidthKey) as? Bool
            ?? defaultShiftSpaceTogglesFullwidth
    }

    /// Per-instance: same class may have multiple instances with distinct
    /// IDs (e.g. multi-slot subclasses). Subclass override required;
    /// `InputEngine` is abstract.
    var engineID: String { fatalError("Subclasses must override") }

    /// BCP47 language tag from Info.plist's `ComponentInputModeDict` entry
    /// for this engine. nil if the entry or `TISIntendedLanguage` key is
    /// missing (a misconfiguration; logged as .fault). Cached.
    private lazy var plistIntendedLanguage: String? = {
        guard let lang = Self.inputModeEntry(forEngineID: engineID)?["TISIntendedLanguage"] as? String else {
            Logger.inputEngine.fault("No TISIntendedLanguage for engine \"\(self.engineID, privacy: .public)\" — check Info.plist ComponentInputModeDict")
            return nil
        }
        return lang
    }()

    /// Resolved BCP47 language tag for this engine. Base resolves from
    /// Info.plist's `ComponentInputModeDict`; subclasses may override to
    /// layer their own source (e.g. a manifest declaration) on top.
    var intendedLanguage: String? { plistIntendedLanguage }

    // Defaults below are per-class — same value across all instances of a
    // given subclass, hence `class var`.
    class var defaultDirection: CandidateWindow.LayoutDirection { .horizontal }
    class var defaultFontSize: Int { 16 }
    class var defaultEnableAssociatedMode: Bool { false }
    class var defaultOutputToSimplified: Bool { false }
    class var defaultFullwidthInput: Bool { false }
    class var defaultCharacterSetScope: CharacterSetScope { .displayable }

    /// How much of a coverage-filtered table to keep: standard (BMP only),
    /// displayable (everything this Mac can render), or full (everything,
    /// including characters needing a font that isn't installed). The policy
    /// that maps a `FontCoverage.CoverageClass` to keep/drop; engines that
    /// filter by font coverage store this via `CharacterSetScopePicker`.
    enum CharacterSetScope: String {
        case standard
        case displayable
        case full

        func accepts(_ coverage: FontCoverage.CoverageClass) -> Bool {
            switch self {
            case .full: return true
            case .displayable: return coverage != .none
            case .standard: return coverage == .basic
            }
        }
    }

    /// Which optional scopes a table meaningfully offers, by classifying its
    /// candidates against the current coverage. Standard is always available;
    /// `displayable` differs from it only with supplementary characters, `full`
    /// only with characters no installed font can render.
    struct ScopeAvailability {
        var displayable: Bool
        var full: Bool

        var showsPicker: Bool { displayable || full }

        static let standardOnly = ScopeAvailability(displayable: false, full: false)
    }

    // MARK: Associated-Mode Selection Keys

    /// User policy for the associated-mode selection keys: an explicit
    /// choice applies as-is; `followEngine` resolves through
    /// `resolveAssociatedCandidateWindowConfiguration`.
    enum AssociatedModeSelectionKeys: String {
        case followEngine
        case numbers
        case shiftNumbers
    }

    /// Engine-declared preference, honored only while the user policy is
    /// `followEngine`. The contract default is `numbers`; `inherit` keeps
    /// the engine's own indexLabels / pageSize.
    enum AssociatedModeIndexLabels: String, Decodable {
        case numbers
        case shiftNumbers
        case inherit
    }

    nonisolated static let digitIndexLabels = "1234567890"
    nonisolated private static let digitConflictKeys = Set(digitIndexLabels)

    // MARK: Input Source Monitoring

    /// Publishes `enabledEngines` to the views that follow it.
    final class EnabledEnginesModel: NSObject, ObservableObject {
        @Published fileprivate(set) var engines: Set<String> = []

        @objc fileprivate func enabledSourcesChanged(_ notification: Notification) {
            InputEngine.pendingWorkItem?.cancel()
            let item = DispatchWorkItem { InputEngine.updateEnabledEngines() }
            InputEngine.pendingWorkItem = item
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.5, execute: item)
        }
    }

    static let enabledEnginesModel = EnabledEnginesModel()

    /// The engines whose input source is enabled in macOS.
    static var enabledEngines: Set<String> { enabledEnginesModel.engines }
    private static var pendingWorkItem: DispatchWorkItem?

    static func observeEnabledEngines() {
        enabledEnginesModel.engines = queryEnabledEngines()
        #if DEBUG
        Logger.inputEngine.debug("Initial enabled engines: \(enabledEngines.sorted(), privacy: .public)")
        #endif

        // The default behavior holds notifications back while the app is
        // inactive, as it is while the user edits the list in System Settings.
        DistributedNotificationCenter.default().addObserver(
            enabledEnginesModel, selector: #selector(EnabledEnginesModel.enabledSourcesChanged(_:)),
            name: .init(kTISNotifyEnabledKeyboardInputSourcesChanged as String),
            object: nil, suspensionBehavior: .deliverImmediately)
    }

    private static func queryEnabledEngines() -> Set<String> {
        let bundleID = Bundle.main.bundleIdentifier!
        let conditions = [
            kTISPropertyBundleID as String: bundleID,
            kTISPropertyInputSourceIsEnabled as String: true,
        ] as CFDictionary
        guard let sources = TISCreateInputSourceList(conditions, false)?
            .takeRetainedValue() as? [TISInputSource] else { return [] }
        let ids = sources.compactMap { $0.string(kTISPropertyInputSourceID) }
        guard ids.contains(bundleID) else { return [] }
        return Set(ids.compactMap(engineID(ofInputModeID:)))
    }

    private static func updateEnabledEngines() {
        let newEngines = queryEnabledEngines()
        guard newEngines != enabledEngines else { return }
        let removed = enabledEngines.subtracting(newEngines)
        enabledEnginesModel.engines = newEngines
        #if DEBUG
        Logger.inputEngine.debug("Enabled engines: \(newEngines.sorted(), privacy: .public)")
        #endif
        for key in removed {
            if let engine = instances[key], engine.isLoaded {
                #if DEBUG
                Logger.inputEngine.debug("Unloading engine: \("\(type(of: engine))", privacy: .public)")
                #endif
                engine.unload()
            }
        }
    }

    // MARK: Engine Instance

    // Stored property initializers can't use `Self`, so they reference the
    // base class default. `init()` then calls `reloadConfig()` which picks
    // up `Self.defaultX` overrides and any persisted UserDefaults value.
    var candidateWindowDirection: CandidateWindow.LayoutDirection = InputEngine.defaultDirection
    var candidateWindowFontSize: Int = InputEngine.defaultFontSize
    var enableAssociatedMode: Bool = InputEngine.defaultEnableAssociatedMode
    var outputToSimplified: Bool = InputEngine.defaultOutputToSimplified
    var fullwidthInput: Bool = InputEngine.defaultFullwidthInput

    private var associatedDictionaryHandle: AssociatedDictionary.Handle?

    init() {
        reloadConfig()
    }

    /// Subclasses override to also reload their own keys; call `super` first.
    func reloadConfig() {
        candidateWindowDirection = defaultsValue(Self.directionSubKey, fallback: Self.defaultDirection)
        candidateWindowFontSize = defaultsValue(
            Self.fontSizeSubKey, fallback: Self.defaultFontSize,
            where: CandidateWindowConfiguration.isValidFontSize)
        enableAssociatedMode = defaultsValue(Self.enableAssociatedModeSubKey, fallback: Self.defaultEnableAssociatedMode)
        outputToSimplified = defaultsValue(Self.outputToSimplifiedSubKey, fallback: Self.defaultOutputToSimplified)
        fullwidthInput = defaultsValue(Self.fullwidthInputSubKey, fallback: Self.defaultFullwidthInput)
    }

    func defaultsValue<T>(_ subKey: String, fallback: T) -> T {
        let key = Self.composedKey(engineID: self.engineID, subKey: subKey)
        return (UserDefaults.standard.object(forKey: key) as? T) ?? fallback
    }

    func defaultsValue<T>(_ subKey: String, fallback: T, where isValid: (T) -> Bool) -> T {
        let value = defaultsValue(subKey, fallback: fallback)
        return isValid(value) ? value : fallback
    }

    func defaultsValue<T: RawRepresentable>(_ subKey: String, fallback: T) -> T
        where T.RawValue == String
    {
        let key = Self.composedKey(engineID: self.engineID, subKey: subKey)
        return UserDefaults.standard.string(forKey: key).flatMap(T.init(rawValue:)) ?? fallback
    }

    // MARK: Factory

    func createContext() -> InputEngineContext { InputEngineContext() }

    // MARK: Lifecycle

    private(set) var isLoaded = false

    /// Subclass setup. Override to perform initialization, then call
    /// `super.load()` to mark the engine loaded and acquire the associated
    /// dictionary. Skipping `super.load()` (e.g. on failure) keeps
    /// `isLoaded == false` and acquires no handle, so the next `activate()`
    /// retries.
    func load() {
        isLoaded = true
        reconcileAssociatedDictionary(handle: &associatedDictionaryHandle)
    }

    /// Subclass cleanup. Override to release resources, then call
    /// `super.unload()` to release the associated dictionary and clear
    /// `isLoaded`.
    func unload() {
        associatedDictionaryHandle = nil
        isLoaded = false
    }

    // Override for per-session setup. Loads engine on first call.
    func activate(context: InputEngineContext, clientIdentifier: String?) {
        reloadConfig()
        if !isLoaded {
            #if DEBUG
            Logger.inputEngine.debug("Loading engine: \("\(type(of: self))", privacy: .public)")
            #endif
            load()
        }
        // Catches toggle changes from between sessions — load() runs only once.
        reconcileAssociatedDictionary(handle: &associatedDictionaryHandle)
        sessionAssociatedModeSelectionKeys = Self.storedAssociatedModeSelectionKeys
    }

    // Override for per-session cleanup (persist learning model, flush caches).
    // Must NOT touch marked text or candidate window — controller handles those.
    func deactivate(context: InputEngineContext, clientIdentifier: String?) {
    }

    // Notification that the client ended composition in-app (click elsewhere,
    // Cmd+A); app switch / focus loss goes through deactivate instead. The
    // context is already reset — engines holding composing state outside
    // `context` (e.g. on instance fields) should clear it here. Default: no-op.
    func compositionCommitted(context: InputEngineContext) {
    }

    // MARK: Event Handling

    func handleKey(
        context: InputEngineContext,
        keyEvent: KeyEventInput,
        candidateWindow: CandidateWindowState
    ) -> EngineHandleResult {
        if let numericPad = Self.numericPadResult(for: keyEvent, context: context) {
            return numericPad
        }

        if let optionFullwidth = Self.hostOptionFullwidthResult(for: keyEvent, context: context) {
            return optionFullwidth
        }

        // Catches Cmd / Ctrl / Option / Shift alike. Option makes a key
        // non-bare too, so the full-width rule has to run before this.
        if !keyEvent.isBareKey {
            return context.isComposing ? .handled() : .notHandled()
        }

        if keyEvent.isEscapeKey {
            // A window with no composition under it still ends the round.
            return context.isComposing || candidateWindow.isVisible
                ? .handled([.flushStaged()]) : .notHandled()
        }

        return .notHandled()
    }

    /// Fallback for engines whose backing resource isn't loaded: shows
    /// `message` as a status prompt instead of composing. Non-printing keys
    /// pass through when idle so the user can still type and navigate.
    func statusPromptResult(
        keyEvent: KeyEventInput, context: InputEngineContext, message: String
    ) -> EngineHandleResult {
        if !keyEvent.pureModifiers.intersection([.command, .control]).isEmpty {
            return context.isComposing ? .handled() : .notHandled()
        }
        if keyEvent.isEscapeKey || keyEvent.keyCode == KeyCode.backspace {
            return context.isComposing ? .handled([.resetContext]) : .notHandled()
        }
        if !keyEvent.isPrintingCharacter, !context.isComposing {
            return .notHandled()
        }
        return .handled([.updateMarkedText(message)])
    }

    /// Associated-mode key handler. `.notHandled` gets the host default after
    /// its actions: associated mode is dismissed (flushStaged), and Escape or
    /// Clear stops there while any other key is re-dispatched via `handleKey`.
    func handleAssociatedKey(
        context: InputEngineContext,
        keyEvent: KeyEventInput,
        candidateWindow: CandidateWindowState
    ) -> EngineHandleResult {
        .notHandled()
    }

    /// While composing, asks whether this key should flush the staged text
    /// first: returning true commits it (full teardown) and re-dispatches the
    /// key to `handleKey` on a fresh context. Default: false.
    func shouldFlushStagedBeforeHandling(
        context: InputEngineContext,
        keyEvent: KeyEventInput,
        candidateWindow: CandidateWindowState
    ) -> Bool {
        false
    }

    func candidateConfirmed(
        context: InputEngineContext, _ candidate: String, absoluteIndex: Int, raw: Candidate?,
        candidateWindow: CandidateWindowState
    ) -> EngineHandleResult {
        .notHandled()
    }

    /// Host default for a `.notHandled` confirm. Controller runs it after the
    /// engine's own actions, so it reads the state the engine just set. Not an
    /// override point — engines steer it with the `handled` bit.
    final func candidateConfirmedFallback(
        context: InputEngineContext, _ candidate: String, absoluteIndex: Int, raw: Candidate?,
        candidateWindow: CandidateWindowState
    ) -> [EngineAction] {
        if context.isAssociating {
            return [.flushStaged(candidate)]
        }
        // The eligibility gate measures the candidate alone; the staged prefix
        // folds into the held text so it is never dropped. An empty follow-up
        // list makes `.enterAssociatedMode` commit that held text.
        if enableAssociatedMode, candidate.count == 1 {
            let held = context.stagedText + candidate
            return [.enterAssociatedMode(held, lookupAssociatedCandidates(forHeldText: held))]
        }
        return [.flushStaged(candidate)]
    }

    func candidateSelectionChanged(
        context: InputEngineContext, _ candidate: String, absoluteIndex: Int, raw: Candidate,
        candidateWindow: CandidateWindowState
    ) -> EngineHandleResult {
        .notHandled()
    }

    // MARK: Subclass Override Points

    /// Settings UI; subclasses override to add their own sections.
    var settingsView: AnyView {
        AnyView(
            InputEngine.settingsForm {
                InputEngine.CandidateWindowSection(engine: self)
            }
        )
    }

    var candidateWindowConfiguration: CandidateWindowConfiguration {
        .init(
            layoutDirection: candidateWindowDirection,
            fontSize: CGFloat(candidateWindowFontSize)
        )
    }

    /// Engine-declared preference for the associated-mode selection keys.
    var associatedModeIndexLabels: AssociatedModeIndexLabels { .numbers }

    /// Characters that can begin a new code, used to detect selection-key
    /// conflicts. Only leading characters matter: associated mode starts on a
    /// fresh context and the first unbound key dismisses it, so non-leading
    /// code characters are never contested.
    var associatedSelectionKeyConflicts: Set<Character> { [] }

    /// The user's policy as of activate: a change in Settings waits for the
    /// next session, while the engine's own configuration applies at once.
    private var sessionAssociatedModeSelectionKeys = AssociatedModeSelectionKeys.followEngine

    static var storedAssociatedModeSelectionKeys: AssociatedModeSelectionKeys {
        UserDefaults.standard.string(forKey: associatedModeSelectionKeysKey)
            .flatMap(AssociatedModeSelectionKeys.init(rawValue:)) ?? .followEngine
    }

    /// What typing in associated mode starts from.
    var associatedCandidateWindowConfiguration: CandidateWindowConfiguration {
        resolveAssociatedCandidateWindowConfiguration(policy: sessionAssociatedModeSelectionKeys)
    }

    /// Applies a selection-key policy to the current configuration.
    func resolveAssociatedCandidateWindowConfiguration(
        policy: AssociatedModeSelectionKeys
    ) -> CandidateWindowConfiguration {
        var configuration = candidateWindowConfiguration
        switch policy {
        case .numbers:
            Self.applyDigitIndexLabels(&configuration, requireShift: false)
        case .shiftNumbers:
            Self.applyDigitIndexLabels(&configuration, requireShift: true)
        case .followEngine:
            var mode = associatedModeIndexLabels
            let conflicts = associatedSelectionKeyConflicts
            if mode == .numbers, !conflicts.isDisjoint(with: Self.digitConflictKeys) {
                mode = .shiftNumbers
            }
            switch mode {
            case .inherit:
                break
            case .numbers:
                Self.applyDigitIndexLabels(&configuration, requireShift: false)
            case .shiftNumbers:
                // Table codes are ASCII written against the US layout, so
                // character comparison stands in for the physical keys.
                if conflicts.isDisjoint(with: KeyboardEventMapping.usShiftedDigitCharacters) {
                    Self.applyDigitIndexLabels(&configuration, requireShift: true)
                } else {
                    // Both digit sets collide with leading roots: drop the
                    // label column; navigation keys must stay host-handled.
                    configuration.indexLabels = ""
                    configuration.handleNavigationKeys = true
                }
            }
        }
        return configuration
    }

    private static func applyDigitIndexLabels(
        _ configuration: inout CandidateWindowConfiguration, requireShift: Bool
    ) {
        configuration.indexLabels = digitIndexLabels
        configuration.pageSize = min(configuration.pageSize, digitIndexLabels.count)
        configuration.indexLabelDigitsRequireShift = requireShift
    }

    // Associated-phrase lookup backed by the locale-keyed associated
    // dictionary. The handle is non-nil only when the engine has opted in
    // (enableAssociatedMode) and a dictionary for its locale is bundled.
    func lookupAssociatedCandidates(for char: Character) -> [String] {
        associatedDictionaryHandle?.lookup(String(char)) ?? []
    }

    /// Follow-ups for held text of any length: the dictionary is keyed by its
    /// last character, so accumulated text keeps resolving.
    final func lookupAssociatedCandidates(forHeldText heldText: String) -> [String] {
        heldText.last.map { lookupAssociatedCandidates(for: $0) } ?? []
    }

    /// Staged-clear for engines that stage the highlighted candidate as a
    /// preview: without it the host would commit the preview and the candidate.
    /// The candidate stays as marked text because an empty value ends the
    /// composition, which a following associated mode continues.
    /// In associated mode the staged held text belongs to the follow-up.
    final func stagedPreviewClear(
        _ candidate: String, context: InputEngineContext
    ) -> [EngineAction] {
        guard !context.isAssociating, !candidate.isEmpty else { return [] }
        return [.updateMarkedText(candidate, staged: 0)]
    }

    // MARK: Utilities

    nonisolated static func toFullwidth(_ char: Character) -> Character? {
        if char == " " { return "\u{3000}" }
        guard let ascii = char.asciiValue, ascii >= 0x21, ascii <= 0x7E else { return nil }
        return Character(UnicodeScalar(UInt32(ascii) + 0xFEE0)!)
    }

    /// Full-width commit kernel of the Option keys and the full-width mode.
    /// Reads charactersIgnoringModifiers — layout-aware and Shift-carrying,
    /// so Shift yields full-width uppercase / symbols. Callers decide which
    /// keys and states it applies to.
    static func fullwidthFlushAction(for keyEvent: KeyEventInput) -> EngineAction? {
        guard let chars = keyEvent.charactersIgnoringModifiers,
              chars.count == 1, let char = chars.first,
              let fullwidth = toFullwidth(char) else { return nil }
        return .flushStaged(String(fullwidth))
    }

    /// Full-width mode's commit for a key the engine declined: unmodified or
    /// Shift keys only, so Cmd / Ctrl keys stay shortcuts and Option keys keep
    /// their one-shot route.
    static func fullwidthModeAction(for keyEvent: KeyEventInput) -> EngineAction? {
        guard !keyEvent.hasShortcutModifier else { return nil }
        return fullwidthFlushAction(for: keyEvent)
    }

    /// Shift+Space, the full-width mode's toggle key. Caps Lock is a lock,
    /// not a modifier, so it doesn't change the key.
    static func isFullwidthToggleKey(_ keyEvent: KeyEventInput) -> Bool {
        keyEvent.keyCode == KeyCode.space
            && keyEvent.pureModifiers.intersection([.command, .control, .option, .shift]) == .shift
    }

    /// Host-level Option+key full-width policy, shared so the wiring lives in
    /// one place. Returns nil for non-Option keys (caller continues its own
    /// dispatch). An Option key is swallowed while composing; when idle it
    /// commits its full-width form, or declines when it has none. Excludes
    /// Cmd/Ctrl so shortcuts reach the OS — engines without an upstream
    /// Cmd/Ctrl gate rely on this.
    static func hostOptionFullwidthResult(
        for keyEvent: KeyEventInput, context: InputEngineContext
    ) -> EngineHandleResult? {
        let mods = keyEvent.pureModifiers
        guard mods.contains(.option),
              mods.intersection([.command, .control]).isEmpty else { return nil }
        if let fullwidthFlush = fullwidthFlushAction(for: keyEvent) {
            return context.isComposing ? .handled() : .handled([fullwidthFlush])
        }
        return context.isComposing ? .handled() : .notHandled()
    }

    /// The numeric-keypad rule engines apply before interpreting characters:
    /// keypad character keys never compose — swallow while composing, pass
    /// through when idle. Cmd/Ctrl/Option combos return nil so shortcuts
    /// and the fullwidth path stay on their normal routes.
    static func numericPadResult(
        for keyEvent: KeyEventInput, context: InputEngineContext
    ) -> EngineHandleResult? {
        guard keyEvent.isNumericPadCharacterKey,
              keyEvent.pureModifiers.intersection([.command, .control, .option]).isEmpty
        else { return nil }
        return context.isComposing ? .handled() : .notHandled()
    }

    /// Same on-disk file → same string regardless of how callers spelled
    /// the URL. Lets FSEvents paths, recorded load paths, and containment
    /// checks compare against each other cleanly. A missing path resolves its
    /// longest existing prefix (`..` included) the way the OS would, then
    /// appends the rest.
    nonisolated static func canonicalPath(for url: URL) -> String {
        let components = url.pathComponents
        var existing = components.count
        while existing > 1, !FileManager.default.fileExists(
            atPath: NSString.path(withComponents: Array(components[..<existing]))) {
            existing -= 1
        }
        let prefix = URL(fileURLWithPath: NSString.path(withComponents: Array(components[..<existing])))
        return components[existing...]
            .reduce(prefix.resolvingSymlinksInPath()) { $0.appending(path: $1) }
            .standardizedFileURL.path
    }

    /// `canonicalPath(for:)` that resolves only the folder of `path`, not its
    /// last entry. FSEvents reports a change under the entry's own name, and a
    /// link there to an unresponsive volume can't stall the main thread.
    nonisolated static func canonicalPath(ofChangedEntry path: String) -> String {
        let folder = URL(
            fileURLWithPath: (path as NSString).deletingLastPathComponent, isDirectory: true)
        return (canonicalPath(for: folder) as NSString)
            .appendingPathComponent((path as NSString).lastPathComponent)
    }

    // MARK: - Output Conversion

    /// Whether the Traditional -> Simplified output toggle applies. Reads the
    /// overridable `intendedLanguage`, so manifest-driven engines resolve too.
    var supportsSimplifiedConversion: Bool {
        intendedLanguage?.hasPrefix("zh-Hant") == true
    }

    /// Character-level Traditional -> Simplified transform applied to committed
    /// output only; marked text and candidates stay Traditional. Not phrase-aware.
    func transformCommittedText(_ text: String) -> String {
        guard outputToSimplified, supportsSimplifiedConversion else { return text }
        let mutable = NSMutableString(string: text)
        var range = CFRangeMake(0, mutable.length)
        guard CFStringTransform(mutable as CFMutableString, &range, "Hant-Hans" as CFString, false) else {
            return text
        }
        return mutable as String
    }

    // MARK: - Full-Width Mode

    /// Whether the engine takes full-width characters: the one-shot Option
    /// keys and the full-width mode. Native engines all do.
    var supportsFullwidthInput: Bool { true }

    /// The mode and its menu entry wait for the engine to load: one whose
    /// source failed to load takes no full-width characters.
    var offersFullwidthMode: Bool { isLoaded && supportsFullwidthInput }

    /// Keys the engine declines commit their full-width form.
    var isFullwidthModeOn: Bool { offersFullwidthMode && fullwidthInput }

    /// False where the engine failed for one session only (a JS constructor
    /// that threw). The full-width mode and its toggle key then leave that
    /// session's keys to the client.
    func isRunning(in context: InputEngineContext) -> Bool { true }

    // MARK: - Capability Toggles

    /// The live value behind each capability toggle. A toggle's key is also
    /// its UserDefaults sub-key.
    private func capabilityToggle(_ key: String) -> ReferenceWritableKeyPath<InputEngine, Bool>? {
        switch key {
        case Self.outputToSimplifiedSubKey: \.outputToSimplified
        case Self.fullwidthInputSubKey: \.fullwidthInput
        default: nil
        }
    }

    func capabilityToggleValue(_ key: String) -> Bool? {
        capabilityToggle(key).map { self[keyPath: $0] }
    }

    /// Takes effect at once in every session of the engine, and persists.
    func setCapabilityToggle(_ key: String, _ value: Bool) {
        guard let toggle = capabilityToggle(key) else {
            Logger.inputEngine.fault("no capability toggle for key '\(key, privacy: .public)'")
            return
        }
        self[keyPath: toggle] = value
        UserDefaults.standard.set(value, forKey: Self.composedKey(engineID: engineID, subKey: key))
    }

    // MARK: - External Source

    /// URL of the externally supplied source backing this engine (a picked
    /// table file or folder); nil for bundled engines. Lets callers detect a
    /// source swap without enumerating engine families.
    var externalSourceURL: URL? { nil }

    /// User-facing name of the external source, normalized (blank → nil); nil
    /// for bundled engines or when the source's name is not known.
    var externalDisplayName: String? { nil }

    /// Reads the external source's name when nothing has read the source yet,
    /// for a window that lists the engine. Off the main thread, which every
    /// key waits for: the source may sit on a volume that is slow to answer.
    /// Base has no source.
    func refreshExternalDisplayName() async {}

    /// What the engine's slots are called apart from their number, as "JS"
    /// is for "JS 1"; nil for an engine that is not a slot.
    var slotKindName: String? { nil }

    /// The name our own windows list the engine under.
    var windowTitle: String {
        Self.windowTitle(
            modeName: Self.inputModeName(forEngineID: engineID),
            slotKindName: slotKindName, sourceName: externalDisplayName)
    }

    /// The input mode's own name, as in "JS 1", until the slot's source has a
    /// name to show instead of the number, as in "JS (Array)": the icon beside
    /// the title carries the number.
    nonisolated static func windowTitle(
        modeName: String, slotKindName: String?, sourceName: String?
    ) -> String {
        guard let slotKindName, let sourceName else { return modeName }
        return "\(slotKindName) (\(sourceName))"
    }

    /// False for a slot with no source picked.
    var isConfigured: Bool { slotKindName == nil || externalSourceURL != nil }

    /// Stands for the externally loaded source; nil for bundled engines, or when
    /// the source has neither an icon nor a name to draw one from.
    var externalIcon: NSImage? {
        externalDisplayName.flatMap(EngineBadge.shortened).map { EngineBadge.image(for: $0) }
    }

    /// Blank-insensitive normalization for externally sourced display names.
    nonisolated static func normalizedDisplayName(_ name: String?) -> String? {
        let trimmed = name?.trimmingCharacters(in: .whitespacesAndNewlines)
        return (trimmed?.isEmpty == false) ? trimmed : nil
    }

    /// Whether the external source is a program or a code table, so
    /// notifications can name it correctly.
    enum ExternalSourceKind { case engine, table }
    var externalSourceKind: ExternalSourceKind { .engine }

    /// Called from an external engine's file watcher on a change to the loaded
    /// source, keeping the change-notification wiring in one place.
    func notifyExternalModified(changedFile: String) {
        EngineModifiedNotifier.shared.notifyModified(
            engineID: engineID, engineName: externalDisplayName,
            kind: externalSourceKind, changedFile: changedFile,
            willReloadAutomatically: Self.autoReloadOnModified)
    }

    nonisolated static let autoReloadEnabledKey = "autoReloadOnEngineModified"
    nonisolated static let defaultAutoReloadOnModified = true

    /// Gates only change-driven reloads; re-picking a source always loads it.
    static var autoReloadOnModified: Bool {
        UserDefaults.standard.object(forKey: autoReloadEnabledKey) as? Bool
            ?? defaultAutoReloadOnModified
    }

    func reloadExternalSource() {
        // Hold the associated dictionary across the swap: releasing the last
        // handle evicts the slot outright, and reacquiring re-parses it.
        withExtendedLifetime(associatedDictionaryHandle) {
            unload()
            load()
        }
    }

    /// The user reloaded a changed source themselves, so withdraw the
    /// notification that asked them to.
    func applyPendingExternalChange() {
        EngineModifiedNotifier.shared.clearModified(engineID: engineID)
        reloadExternalSource()
    }

    // MARK: - Reverse Lookup

    /// Set when `prepareReverseLookup` itself loaded the engine, so
    /// `endReverseLookup` knows to unload it again. Cause-tracking: an engine
    /// that was already loaded (or is enabled for typing) is never torn down
    /// by the lookup window.
    var loadedForLookup = false

    /// Latched by subclasses when a prepare attempt failed, so the
    /// per-keystroke self-heal path doesn't retry the load. Cleared by
    /// `endReverseLookup` — reselecting the engine retries.
    var reverseLookupFailed = false

    /// Whether ending the lookup unloads the engine: the lookup loaded it and
    /// it isn't enabled for typing, so it never activates either.
    var lookupOwnsLoad: Bool {
        loadedForLookup && !Self.enabledEngines.contains(engineID)
    }

    /// Whether this engine can answer `reverseLookup`. The lookup window
    /// lists only engines returning true. Opt-in per subclass; must stay
    /// cheap — it runs during window setup and must not load the engine.
    var supportsReverseLookup: Bool { false }

    /// Makes `reverseLookup` answerable: loads the dictionary if needed and
    /// builds the char-to-codes index. Idempotent; returns readiness. Called
    /// when the user selects this engine in the lookup window, and again
    /// before each query batch so an externally unloaded engine self-heals.
    /// Suspends only in engines whose data loads asynchronously; synchronous
    /// implementations complete without hopping executors (the module
    /// defaults to MainActor isolation).
    @discardableResult
    func prepareReverseLookup() async -> Bool { true }

    /// Releases what `prepareReverseLookup` allocated. Subclasses release
    /// their reverse index (and any failure latch) first, then call super,
    /// which unloads the dictionary only when the lookup itself loaded it
    /// and the engine isn't enabled for typing.
    func endReverseLookup() {
        if lookupOwnsLoad {
            unload()
        }
        loadedForLookup = false
        reverseLookupFailed = false
    }

    /// All input codes producing `character`, in table order, matched code
    /// point for code point (key tables by `ExactString`). Empty when
    /// unsupported, not prepared, or the character has no codes.
    func reverseLookup(_ character: Character) -> [ReverseCode] { [] }

    // MARK: - Menu Items

    /// One engine-contributed entry in the IME menu.
    enum MenuItemDescriptor {
        case toggle(MenuToggleDescriptor)
        case command(MenuCommandDescriptor)
        case divider
    }

    /// Which namespace a toggle's click dispatches through. Custom and
    /// capability toggles never collide, even under the same key.
    enum MenuToggleKind {
        case custom
        case capability
    }

    /// Rendering data for a toggle menu entry; empty `keyEquivalent` =
    /// no shortcut.
    struct MenuToggleDescriptor {
        var kind: MenuToggleKind = .custom
        let key: String
        let title: String
        let isOn: Bool
        var isEnabled: Bool = true
        var keyEquivalent: String = ""
        var modifiers: NSEvent.ModifierFlags = []
    }

    /// Host action a `.command` menu entry triggers; an enum so the
    /// controller's selector dispatch stays exhaustive at compile time.
    enum MenuCommandID {
        case reverseLookup
    }

    /// Rendering data for a host-action menu entry; the controller maps
    /// `id` to its selector.
    struct MenuCommandDescriptor {
        let id: MenuCommandID
        let title: String
        var keyEquivalent: String = ""
        var modifiers: NSEvent.ModifierFlags = []
    }

    /// Engine-specific menu entries, placed ahead of the capability
    /// section by the default `menuItems` arrangement. Base has none.
    func customMenuItems() -> [MenuItemDescriptor] { [] }

    /// The reverse-lookup window entry. Omitting it also disables its
    /// keyboard shortcut for this engine.
    func reverseLookupMenuItem() -> MenuItemDescriptor? {
        guard supportsReverseLookup else { return nil }
        return .command(MenuCommandDescriptor(
            id: .reverseLookup,
            title: String(localized: "Find Input Code"),
            keyEquivalent: "l",
            modifiers: [.command, .control]))
    }

    /// Entries derived from the engine's capability declarations, so
    /// every engine type renders them identically.
    func capabilityMenuItems() -> [MenuItemDescriptor] {
        var items: [MenuItemDescriptor] = []
        // No key equivalent: IMK takes a key matching one before
        // `handle(_:client:)` sees it, and the toggle key's rules live there.
        if offersFullwidthMode {
            items.append(.toggle(MenuToggleDescriptor(
                kind: .capability,
                key: Self.fullwidthInputSubKey,
                title: String(localized: "Use Full-Width Characters"),
                isOn: fullwidthInput)))
        }
        // Like the full-width entry, this one waits for the engine to load.
        if isLoaded, supportsSimplifiedConversion {
            items.append(.toggle(MenuToggleDescriptor(
                kind: .capability,
                key: Self.outputToSimplifiedSubKey,
                title: String(localized: "Convert to Simplified Chinese"),
                isOn: outputToSimplified,
                keyEquivalent: "g",
                modifiers: [.command, .control])))
        }
        if let lookup = reverseLookupMenuItem() {
            items.append(lookup)
        }
        return items
    }

    /// The engine's full menu section, queried on every menu open:
    /// custom items first, then the capability items. Subclasses
    /// override to take over the arrangement; the app-level items
    /// stay with the controller.
    func menuItems() -> [MenuItemDescriptor] {
        let custom = customMenuItems()
        let capabilities = capabilityMenuItems()
        if custom.isEmpty { return capabilities }
        if capabilities.isEmpty { return custom }
        return custom + [.divider] + capabilities
    }

    /// Flips the menu entry for `key`: an IME-menu click, or the host's
    /// toggle key for a capability entry. Base handles the capability
    /// toggles; subclasses with custom items override the `.custom` route.
    func toggleMenuItem(kind: MenuToggleKind, key: String) {
        switch kind {
        case .capability:
            guard let value = capabilityToggleValue(key) else {
                Logger.inputEngine.fault(
                    "no capability toggle for key '\(key, privacy: .public)'"
                )
                return
            }
            setCapabilityToggle(key, !value)
        case .custom:
            Logger.inputEngine.error(
                "no custom menu entry for key '\(key, privacy: .public)'"
            )
        }
    }

}

// MARK: - SwiftUI Settings Helpers

extension InputEngine {
    /// Wraps content in the project's standard settings Form chrome:
    /// `.formStyle(.grouped)` + `.padding(.top, -20)` to cancel the 20pt
    /// top padding baked into grouped Form (see memory:
    /// swiftui-form-grouped-top-padding).
    static func settingsForm<Content: View>(
        @ViewBuilder _ content: () -> Content
    ) -> some View {
        Form { content() }
            .formStyle(.grouped)
            .padding(.top, -20)
    }

    /// Engines pass `engine: self` so the `@AppStorage` fallback dispatches
    /// through `defaultDirection` / `defaultFontSize` overrides (via
    /// metatype), staying in lockstep with `reloadConfig`.
    struct CandidateWindowSection: View {
        let title: LocalizedStringKey
        let includeDirection: Bool
        let includeFontSize: Bool

        @AppStorage private var direction: CandidateWindow.LayoutDirection
        @AppStorage private var fontSize: Int

        init(
            engine: InputEngine,
            title: LocalizedStringKey = "Candidate window",
            includeDirection: Bool = true,
            includeFontSize: Bool = true
        ) {
            self.title = title
            self.includeDirection = includeDirection
            self.includeFontSize = includeFontSize
            self._direction = AppStorage(
                wrappedValue: type(of: engine).defaultDirection,
                InputEngine.composedKey(engineID: engine.engineID, subKey: InputEngine.directionSubKey))
            self._fontSize = AppStorage(
                wrappedValue: type(of: engine).defaultFontSize,
                InputEngine.composedKey(engineID: engine.engineID, subKey: InputEngine.fontSizeSubKey))
        }

        var body: some View {
            // Avoid an empty Section header when caller didn't gate.
            if includeDirection || includeFontSize {
                Section(title) {
                    if includeDirection {
                        Picker("Orientation:", selection: $direction) {
                            Text("Horizontal").tag(CandidateWindow.LayoutDirection.horizontal)
                            Text("Vertical").tag(CandidateWindow.LayoutDirection.vertical)
                        }
                    }
                    if includeFontSize {
                        Picker("Font size:", selection: $fontSize) {
                            ForEach([14, 16, 18, 24, 36], id: \.self) {
                                Text(verbatim: "\($0)").tag($0)
                            }
                        }
                    }
                }
            }
        }
    }

    /// Toggle for the associated mode opt-in. Engines opting in to the
    /// feature include this in their `settingsView`.
    struct EnableAssociatedModeToggle: View {
        // Observed so the description recomputes when the engine publishes
        // (manifest reload, table swap); a plain reference would render stale.
        @ObservedObject private var engine: InputEngine
        @AppStorage private var value: Bool
        @AppStorage(InputEngine.associatedModeSelectionKeysKey)
        private var selectionKeys: AssociatedModeSelectionKeys = .followEngine

        init(engine: InputEngine, defaultOverride: Bool? = nil) {
            self.engine = engine
            self._value = AppStorage(
                wrappedValue: defaultOverride ?? type(of: engine).defaultEnableAssociatedMode,
                InputEngine.composedKey(engineID: engine.engineID, subKey: InputEngine.enableAssociatedModeSubKey))
        }

        var body: some View {
            VStack(alignment: .leading, spacing: 2) {
                Toggle("Show predictive completions", isOn: $value)
                Text(selectionKeysDescription(policy: selectionKeys))
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
            }
        }

        private func selectionKeysDescription(policy: AssociatedModeSelectionKeys) -> String {
            let configuration = engine.resolveAssociatedCandidateWindowConfiguration(policy: policy)
            if configuration.indexLabels.isEmpty {
                return String(localized: "Completions here are selected with the arrow keys and Enter — adjust in General settings.")
            }
            if configuration.indexLabelDigitsRequireShift {
                return String(localized: "Completions here are selected with Shift + number keys — adjust in General settings.")
            }
            if configuration.indexLabels == InputEngine.digitIndexLabels {
                return String(localized: "Completions here are selected with the number keys — adjust in General settings.")
            }
            return String(localized: "Completions here are selected with the keys “\(configuration.indexLabels)” — adjust in General settings.")
        }
    }

    /// Dimmed notice with a trailing button, for a condition the user can
    /// resolve from the pane they're already looking at.
    struct InlineNoticeRow: View {
        let systemImage: String
        let message: LocalizedStringKey
        let actionTitle: LocalizedStringKey
        let action: () -> Void

        var body: some View {
            HStack(spacing: 6) {
                Image(systemName: systemImage)
                    .foregroundStyle(.secondary)
                Text(message)
                    .foregroundStyle(.secondary)
                Spacer()
                Button(actionTitle, action: action)
            }
            .font(.callout)
        }
    }

    /// Asks the user to add the engine's input source in Keyboard settings,
    /// while macOS does not list it.
    struct InputSourceNotice: View {
        let engineID: String
        @ObservedObject private var enabled = InputEngine.enabledEnginesModel

        var body: some View {
            if !enabled.engines.contains(engineID) {
                InlineNoticeRow(
                    systemImage: "keyboard",
                    message: "Not in the system's input sources yet. Add “\(InputEngine.inputModeName(forEngineID: engineID))” in Keyboard settings.",
                    actionTitle: "Open Keyboard Settings"
                ) {
                    if let url = URL(string: "x-apple.systempreferences:com.apple.Keyboard-Settings.extension") {
                        NSWorkspace.shared.open(url)
                    }
                }
            }
        }
    }

    /// Prompt for a changed external source when automatic reloading is off.
    struct ExternalEngineReloadRow: View {
        let reload: () -> Void

        var body: some View {
            InlineNoticeRow(
                systemImage: "arrow.triangle.2.circlepath",
                message: "Changed on disk since it was last loaded.",
                actionTitle: "Reload",
                action: reload)
        }
    }

    /// Picker for the character-set scope. Engines that filter candidates by
    /// font coverage include this in their `settingsView`. `availability` hides
    /// scopes a table doesn't meaningfully offer; standard is always shown.
    struct CharacterSetScopePicker: View {
        @AppStorage private var scope: CharacterSetScope
        private let availability: ScopeAvailability

        init(engine: InputEngine, availability: ScopeAvailability) {
            self._scope = AppStorage(
                wrappedValue: type(of: engine).defaultCharacterSetScope,
                InputEngine.composedKey(engineID: engine.engineID, subKey: InputEngine.characterSetScopeSubKey))
            self.availability = availability
        }

        var body: some View {
            VStack(alignment: .leading, spacing: 2) {
                Picker("Character set", selection: shownScope) {
                    Text("Standard").tag(CharacterSetScope.standard)
                    if availability.displayable {
                        Text("All displayable").tag(CharacterSetScope.displayable)
                    }
                    if availability.full {
                        Text("Full").tag(CharacterSetScope.full)
                    }
                }
                .pickerStyle(.menu)
                if availability.full {
                    Text("Full keeps the entire table, which may include characters that need an extra font installed to display.")
                        .font(.subheadline)
                        .foregroundStyle(.secondary)
                }
            }
        }

        /// A hidden scope can't be a Picker tag, so map a stored-but-hidden value
        /// down to its nearest shown one (it degrades to the same filtering).
        private var shownScope: Binding<CharacterSetScope> {
            Binding(
                get: {
                    switch scope {
                    case .displayable where !availability.displayable: return .standard
                    case .full where !availability.full: return availability.displayable ? .displayable : .standard
                    default: return scope
                    }
                },
                set: { scope = $0 }
            )
        }
    }
}
