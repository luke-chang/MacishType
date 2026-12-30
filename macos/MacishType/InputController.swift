import Cocoa
import InputMethodKit
import OSLog

private extension NSRange {
    static let notFound = NSRange(location: NSNotFound, length: NSNotFound)
}

@objc(InputController)
class InputController: IMKInputController {
    private var engine: InputEngine!
    private var engineContext: InputEngineContext!
    private var appearanceStale = true
    private var noPositionReported = false
    private var shiftHold = ShiftHold()

    // Dispatch routes for the toggle items built by the latest `menu()`,
    // indexed by the item's tag. The tag (a plain Int) survives whatever
    // marshaling IMKit applies to menu items, which `representedObject`
    // does not guarantee, so the (kind, key) pair rides in this side
    // table instead.
    private var menuToggles: [(kind: InputEngine.MenuToggleKind, key: String)] = []

    // Key equivalents of the latest `menu()`'s items.
    private var menuKeyEquivalents: [(key: String, modifiers: NSEvent.ModifierFlags)] = []

    // Built fresh each call so per-engine items and their checkmark state
    // reflect the active engine. The engine owns the section's arrangement
    // (via menuItems()); this method only renders descriptors and pins the
    // app-level items at the bottom.
    override func menu() -> NSMenu! {
        let menu = NSMenu()
        // Auto-enablement would override engine items' explicit isEnabled.
        menu.autoenablesItems = false

        menuToggles.removeAll()
        for descriptor in engine?.menuItems() ?? [] {
            switch descriptor {
            case .divider:
                addSeparatorIfNeeded(menu)
            case .toggle(let toggle):
                let item = NSMenuItem(
                    title: toggle.title,
                    action: #selector(toggleMenuItem(_:)),
                    keyEquivalent: toggle.keyEquivalent
                )
                item.keyEquivalentModifierMask = toggle.modifiers
                item.target = self
                item.state = toggle.isOn ? .on : .off
                item.isEnabled = toggle.isEnabled
                item.tag = menuToggles.count
                menuToggles.append((toggle.kind, toggle.key))
                menu.addItem(item)
            case .command(let command):
                let item = NSMenuItem(
                    title: command.title,
                    action: Self.selector(for: command.id),
                    keyEquivalent: command.keyEquivalent
                )
                item.keyEquivalentModifierMask = command.modifiers
                item.target = self
                menu.addItem(item)
            }
        }
        addSeparatorIfNeeded(menu)

        let settingsItem = NSMenuItem(
            title: String(localized: "Settings…"),
            action: #selector(showPreferences(_:)),
            keyEquivalent: ","
        )
        settingsItem.target = self
        settingsItem.keyEquivalentModifierMask = [.command]
        menu.addItem(settingsItem)

        let aboutItem = NSMenuItem(
            title: String(localized: "About MacishType"),
            action: #selector(showAboutWindow(_:)),
            keyEquivalent: ""
        )
        aboutItem.target = self
        menu.addItem(aboutItem)

        menuKeyEquivalents = menu.items
            .filter { $0.isEnabled && !$0.keyEquivalent.isEmpty }
            .map { ($0.keyEquivalent, $0.keyEquivalentModifierMask) }
        return menu
    }

    /// Skips the separator when the menu is empty or already ends with
    /// one, so engine dividers and section boundaries never stack.
    private func addSeparatorIfNeeded(_ menu: NSMenu) {
        guard let last = menu.items.last, !last.isSeparatorItem else { return }
        menu.addItem(.separator())
    }

    private static func selector(for id: InputEngine.MenuCommandID) -> Selector {
        switch id {
        case .reverseLookup: return #selector(showCodeLookup(_:))
        }
    }

    @objc private func toggleMenuItem(_ sender: Any?) {
        guard let item = Self.commandMenuItem(from: sender),
              menuToggles.indices.contains(item.tag) else { return }
        let toggle = menuToggles[item.tag]
        // Before the engine's togglechange listeners run, which can outlast
        // the modifiers being held.
        let fromKey = Self.isKeyEquivalentPress(item)
        engine?.toggleMenuItem(kind: toggle.kind, key: toggle.key)
        if fromKey, toggle.kind == .capability {
            menuKeyToggled(key: toggle.key)
        }
    }

    /// Whether the item's action came from its key: IMK sends a click and
    /// the key the same way, but only the key has the item's modifiers held.
    private static func isKeyEquivalentPress(_ item: NSMenuItem) -> Bool {
        !item.keyEquivalent.isEmpty && !item.keyEquivalentModifierMask.isEmpty
            && NSEvent.modifierFlags.isSuperset(of: item.keyEquivalentModifierMask)
    }

    /// A capability toggle flipped by its menu key. Unlike the full-width
    /// key, it leaves a composition or a list alone (Simplified output
    /// applies when that commits), so its notice shows only with nothing up.
    private func menuKeyToggled(key: String) {
        guard let engineContext, let client = client(),
              !engineContext.isComposing else { return }
        // Claimed first, as `handle` does, so a concealed panel another
        // client left is dropped rather than counted as up.
        claimCandidateWindow(client: client)
        guard !CandidateWindow.shared.showsEngineContent else { return }
        showToggleNotice(key: key, client: client)
    }

    /// IMKit dispatches menu-item actions with the command infoDictionary as
    /// the sender — {kIMKCommandMenuItemName: the selected NSMenuItem,
    /// kIMKCommandClientName: the client} — not the NSMenuItem itself.
    private static func commandMenuItem(from sender: Any?) -> NSMenuItem? {
        if let item = sender as? NSMenuItem { return item }
        return (sender as? NSDictionary)?[kIMKCommandMenuItemName] as? NSMenuItem
    }

    @MainActor override func showPreferences(_ sender: Any!) {
        let initialID = engine?.engineID
        WindowManager.shared.openSettings(initialEngineID: initialID)
    }

    @MainActor @objc private func showAboutWindow(_ sender: Any?) {
        WindowManager.shared.openAbout()
    }

    /// Reads the selection BEFORE opening the window: WindowManager's
    /// NSApp.activate() steals the client's focus, after which the client's
    /// selection is no longer readable.
    @MainActor @objc private func showCodeLookup(_ sender: Any?) {
        WindowManager.shared.openCodeLookup(
            seedText: selectedClientText(), initialEngineID: engine?.engineID)
    }

    /// The client's current selection; nil when there is none or the client
    /// can't report it. Clients without TSMDocumentAccess return
    /// {NSNotFound, NSNotFound}, and NSNotFound is NSIntegerMax — a bare
    /// `length > 0` check would pass, so both fields need explicit guards.
    private func selectedClientText() -> String? {
        guard let client = client() else { return nil }
        var range = client.selectedRange()
        guard range.location != NSNotFound, range.length != NSNotFound, range.length > 0
        else { return nil }
        // Cap absurd selections (select-all in a huge document).
        let wasCapped = range.length > 256
        range.length = min(range.length, 256)
        guard var text = client.attributedSubstring(from: range)?.string else { return nil }
        // A capped range can bisect a surrogate pair; the lone high surrogate
        // bridges into Swift as U+FFFD. Drop it so the seed ends on a whole
        // character.
        if wasCapped, text.hasSuffix("\u{FFFD}") {
            text.removeLast()
        }
        return text
    }

    // MARK: - Input Mode

    override func setValue(_ value: Any!, forTag tag: Int, client sender: Any!) {
        #if DEBUG
        let clientID = (sender as? IMKTextInput)?.bundleIdentifier() ?? "unknown"
        Logger.inputController.debug("setValue ctrl=\("\(ObjectIdentifier(self))", privacy: .public) tag=\(tag, privacy: .public) value=\(String(describing: value), privacy: .public) client=\(clientID, privacy: .public)")
        #endif
        if let modeID = value as? String {
            switchEngine(to: modeID)
            EngineSwitchNotice.shared.sessionModeSet(modeID, owner: self) { [weak self] in
                self?.switchNoticeTarget()
            }
        }
        super.setValue(value, forTag: tag, client: sender)
    }

    private func switchEngine(to inputModeID: String) {
        guard let newEngine = InputEngine.engine(for: inputModeID) else {
            Logger.inputController.fault("switchEngine no match for \(inputModeID, privacy: .public)")
            return
        }
        // Same engine: preserve composition. activateEngine is isActivated-guarded.
        if engine === newEngine {
            activateEngine()
            return
        }
        #if DEBUG
        Logger.inputController.debug("switchEngine ctrl=\("\(ObjectIdentifier(self))", privacy: .public) \(inputModeID, privacy: .public)")
        #endif
        deactivateEngine()
        engine = newEngine
        engineContext = newEngine.createContext()
        activateEngine()
    }

    /// Asks the client for its caret directly: with no composition the answer
    /// is the live insertion point, and nothing is kept for the next one.
    private func switchNoticeTarget() -> EngineSwitchNotice.Target? {
        guard let engine, let engineContext, !engineContext.isComposing,
              let client = client(), let icon = engine.externalIcon else { return nil }
        var caret = NSRect.zero
        _ = client.attributes(forCharacterIndex: 0, lineHeightRectangle: &caret)
        guard caret.origin != .zero, !placement.answersOffscreen(caret) else { return nil }
        return .init(icon: icon, caret: caret, windowLevel: client.windowLevel(),
                     bundleIdentifier: Self.resolvedBundleIdentifier(client))
    }

    private func activateEngine() {
        guard let engine, let engineContext else { return }
        #if DEBUG
        Logger.inputController.debug("activateEngine ctrl=\("\(ObjectIdentifier(self))", privacy: .public) engine=\("\(type(of: engine))", privacy: .public) activated=\(engineContext.isActivated, privacy: .public)")
        #endif
        if !engineContext.isActivated {
            engineContext.isActivated = true
            engine.activate(context: engineContext,
                            clientIdentifier: client()?.bundleIdentifier())
        }
        // The shared window may have been reconfigured by another controller
        // since we were last active; a list of this session's keeps its
        // configuration until the engine sends the next one. Must run after
        // engine.activate() so candidateWindowConfiguration reads ivars freshly
        // synced by reloadConfig() in activate().
        let window = CandidateWindow.shared
        if window.candidateDelegate !== self || !window.hasCandidates {
            window.configure(engine.candidateWindowConfiguration)
        }
    }

    private func deactivateEngine() {
        guard let engine, let engineContext else { return }
        #if DEBUG
        Logger.inputController.debug("deactivateEngine ctrl=\("\(ObjectIdentifier(self))", privacy: .public) engine=\("\(type(of: engine))", privacy: .public) activated=\(engineContext.isActivated, privacy: .public)")
        #endif
        let currentClient = client()
        endComposition(client: currentClient, insert: engineContext.stagedText)
        if engineContext.isActivated {
            engineContext.isActivated = false
            engine.deactivate(context: engineContext, clientIdentifier: currentClient?.bundleIdentifier())
        }
    }

    // Inserts `insertion` as committed text (which implicitly replaces any
    // marked text), or clears marked text when nil/empty. Then hides candidate
    // window if we own it, and resets context.
    private func endComposition(client: IMKTextInput?, insert insertion: String? = nil) {
        guard let engineContext else { return }
        if let client {
            if let insertion, !insertion.isEmpty {
                let output = engine?.transformCommittedText(insertion) ?? insertion
                client.insertText(output, replacementRange: .notFound)
                placement.textCommitted()
            } else {
                setMarkedText("", client: client)
            }
        }
        if CandidateWindow.shared.candidateDelegate === self {
            hideCandidateWindow()
        }
        resetCompositionTracking()
        engineContext.reset()
    }

    // MARK: - IMK Lifecycle

    override func activateServer(_ sender: Any!) {
        #if DEBUG
        let clientID = (sender as? IMKTextInput)?.bundleIdentifier() ?? "unknown"
        let clientLevel = (sender as? IMKTextInput)?.windowLevel() ?? 0
        Logger.inputController.debug("activateServer ctrl=\("\(ObjectIdentifier(self))", privacy: .public) engine=\(self.engine == nil ? "nil" : "set", privacy: .public) client=\(clientID, privacy: .public) windowLevel=\(clientLevel, privacy: .public)")
        #endif
        super.activateServer(sender)
        appearanceStale = true
        noPositionReported = false
        // Shift may have come up or gone down elsewhere while away.
        shiftHold = ShiftHold()
        hideCandidateWindow()
        applyKeyboardLayoutOverride(sender)
    }

    private static let overrideKeyboardSel = NSSelectorFromString("overrideKeyboardWithKeyboardNamed:")

    /// Pin the layout the IM reads keys with, per the General setting (empty =
    /// follow the system). Re-applied each activation since the override is
    /// per-session. Sent by selector as `overrideKeyboardWithKeyboardNamed:`
    /// isn't surfaced in Swift; a stale (uninstalled) ID silently no-ops.
    private func applyKeyboardLayoutOverride(_ sender: Any!) {
        let layoutID = UserDefaults.standard.string(forKey: KeyboardLayouts.overrideDefaultsKey) ?? ""
        guard !layoutID.isEmpty,
              let client = sender as AnyObject?,
              client.responds(to: Self.overrideKeyboardSel) else { return }
        _ = client.perform(Self.overrideKeyboardSel, with: layoutID)
    }

    override func deactivateServer(_ sender: Any!) {
        #if DEBUG
        let clientID = (sender as? IMKTextInput)?.bundleIdentifier() ?? "unknown"
        Logger.inputController.debug("deactivateServer ctrl=\("\(ObjectIdentifier(self))", privacy: .public) engine=\(self.engine == nil ? "nil" : "set", privacy: .public) client=\(clientID, privacy: .public)")
        #endif
        EngineSwitchNotice.shared.sessionEnded(owner: self)
        deactivateEngine()
        shiftHold = ShiftHold()
        super.deactivateServer(sender)
    }

    private static let windowEffectiveAppearanceSel = NSSelectorFromString("windowEffectiveAppearance")

    private static func clientAppearance(from sender: Any?) -> NSAppearance? {
        guard let obj = sender as AnyObject?, obj.responds(to: windowEffectiveAppearanceSel) else { return nil }
        return obj.perform(windowEffectiveAppearanceSel)?.takeUnretainedValue() as? NSAppearance
    }

    // Some clients (e.g. Open/Save panels) are XPC services whose bundle ID
    // has no matching .app. Use the frontmost application as the real owner.
    private static func resolvedBundleIdentifier(_ sender: Any?) -> String? {
        guard let clientID = (sender as? IMKTextInput)?.bundleIdentifier() else { return nil }
        if NSWorkspace.shared.urlForApplication(withBundleIdentifier: clientID) == nil {
            let resolved = NSWorkspace.shared.frontmostApplication?.bundleIdentifier
            Logger.inputController.info("Client \(clientID, privacy: .public) is not an app, resolved to \(resolved ?? "nil", privacy: .public)")
            return resolved
        }
        return clientID
    }

    // Called by the system when composition must end (e.g. Cmd+A select
    // all, mouse click outside). Do NOT call super — it triggers an
    // immediate deactivateServer, which crashes or switches away from
    // the input method. stagedText (if any) is committed; rest is dropped.
    override func commitComposition(_ sender: Any!) {
        #if DEBUG
        let clientID = (sender as? IMKTextInput)?.bundleIdentifier() ?? "unknown"
        Logger.inputController.debug("commitComposition ctrl=\("\(ObjectIdentifier(self))", privacy: .public) client=\(clientID, privacy: .public)")
        #endif
        let client = sender as? IMKTextInput
        if let client, engineContext?.isComposing == true, isNotesRecalculating(client) { return }
        endCompositionFromOutside(client: client)
    }

    /// Notes ends the composition each time it recalculates its math results,
    /// yet keeps the marked text for it to go on. It answers nothing meanwhile,
    /// as for a real end, but that comes from a shortcut or a click.
    private func isNotesRecalculating(_ client: IMKTextInput) -> Bool {
        Self.lastCommandAt < Self.lastKeyAt
            && NSEvent.modifierFlags.isDisjoint(with: Self.shortcutModifiers)
            && client.bundleIdentifier() == Self.notesBundleID
            && client.selectedRange().location == NSNotFound
    }

    private static let notesBundleID = "com.apple.Notes"
    private static let shortcutModifiers: NSEvent.ModifierFlags = [.command, .control, .option]

    /// When a plain key was last pressed, and a shortcut's modifier or a mouse
    /// button. The events' own times: a busy client hands keys over late, so a
    /// modifier can also arrive after a newer click. Some tools send a shortcut
    /// without its modifier's own event.
    private static var lastKeyAt: TimeInterval = 0
    private static var lastCommandAt: TimeInterval = 0

    /// Notes the clicks from its first use on. `CGEventSource` counts a click
    /// too late: it still has the one before when Notes ends the composition.
    private static let clickMonitor = NSEvent.addGlobalMonitorForEvents(
        matching: [.leftMouseDown, .rightMouseDown, .otherMouseDown]) {
            lastCommandAt = max(lastCommandAt, $0.timestamp)
        }

    /// Ends the composition and anything the engine has up from outside the
    /// engine's calls: the staged prefix commits, the rest is dropped, and
    /// the engine is told. The session stays activated.
    private func endCompositionFromOutside(client: IMKTextInput?) {
        endComposition(client: client, insert: engineContext?.stagedText)
        if let engineContext { engine?.compositionCommitted(context: engineContext) }
    }

    // MARK: - Event Handling

    /// keyDown plus flagsChanged — the latter only feeds the Shift-gated
    /// digit labels and the Shift hold, and is never consumed.
    override func recognizedEvents(_ sender: Any!) -> Int {
        Int(NSEvent.EventTypeMask([.keyDown, .flagsChanged]).rawValue)
    }

    override func handle(_ event: NSEvent!, client sender: Any!) -> Bool {
        if !event.modifierFlags.isDisjoint(with: Self.shortcutModifiers) {
            Self.lastCommandAt = max(Self.lastCommandAt, event.timestamp)
        } else if event.type == .keyDown {
            Self.lastKeyAt = event.timestamp
        }
        // Before anything touches `characters` — NSEvent raises on non-key
        // events.
        if event.type == .flagsChanged {
            let shiftDown = event.modifierFlags.contains(.shift)
            CandidateWindow.shared.shiftHeld = shiftDown
            shiftHold.modifiersChanged(shiftDown: shiftDown)
            return false
        }
        // The same keys can come as a keyDown; they still stay off the engine.
        if KeyboardEventMapping.isStateOnlyKey(event.keyCode) { return false }
        EngineSwitchNotice.shared.dismiss()
        let shiftTypedOtherKey = shiftHold.hasTypedOtherKey
        shiftHold.keyDown(keyCode: event.keyCode, shiftDown: event.modifierFlags.contains(.shift))
        guard let client = sender as? IMKTextInput,
              let engine, let engineContext else { return false }
        // A menu key is the host's while its item is offered: IMK runs the
        // item's action for the press, and the repeats reach neither the
        // engine nor the client either.
        if isMenuKeyRepeat(event) { return true }
        claimCandidateWindow(client: client)
        let candidateWindowState = currentCandidateWindowState()
        // charactersIgnoringModifiers is unreliable in IMK: strips Shift along
        // with Option and resolves dead keys to combining marks (Option+E → "´"
        // not "e"). characters(byApplyingModifiers:) routes through the OS
        // layout query and returns the expected base / shifted character.
        // Caps Lock stays in: the answer should be the character this key would
        // type without Option, which is what the full-width commit converts.
        let casingOnly = event.modifierFlags.intersection([.shift, .capsLock])
        let charactersIgnoringModifiers = event.characters(byApplyingModifiers: casingOnly)
        let keyEvent = KeyEventInput(
            keyCode: event.keyCode,
            characters: event.characters,
            charactersIgnoringModifiers: charactersIgnoringModifiers,
            modifiers: event.modifierFlags,
            isRepeat: event.isARepeat)
        if !shiftTypedOtherKey, InputEngine.isFullwidthToggleKey(keyEvent),
           engine.offersFullwidthMode, engine.isRunning(in: engineContext),
           InputEngine.shiftSpaceTogglesFullwidth {
            // A held key repeats; only the press itself toggles.
            if !keyEvent.isRepeat { toggleFullwidthMode(client: client) }
            return true
        }
        // A host notice is a passing hint: the next key takes it down.
        if CandidateWindow.shared.showsHostNotice {
            CandidateWindow.shared.updateMessage("")
        }
        // Tier 1a: policy-gated candidate-window key handling
        if dispatchCandidateWindowKey(keyEvent) {
            return true
        }
        if engineContext.isAssociating {
            // Tier 1b: engine override point
            switch engine.handleAssociatedKey(
                context: engineContext, keyEvent: keyEvent,
                candidateWindow: candidateWindowState
            ) {
            case .handled(let actions):
                executeActions(actions, client: client)
                return true
            case .notHandled(let actions):
                // Tier 2: dismiss; Escape or Clear ends there, anything else
                // falls through to engine.handleKey
                executeActions(actions + [.flushStaged()], client: client)
                if keyEvent.isEscapeKey { return true }
            }
        } else {
            // Tier 1b: while a composition is in progress, let the engine commit
            // the staged text and re-dispatch this key on a fresh context.
            if !engineContext.markedText.isEmpty,
               engine.shouldFlushStagedBeforeHandling(
                   context: engineContext, keyEvent: keyEvent,
                   candidateWindow: candidateWindowState) {
                executeActions([.flushStaged()], client: client)
                // falls through to engine.handleKey on the reset context
            }
        }
        // A preceding tier may have flushed (hiding the window and resetting the
        // context), so re-query the window state for handleKey, and read the
        // composition as handleKey sees it.
        let foundComposition = engineContext.isComposing
        let result = engine.handleKey(
            context: engineContext,
            keyEvent: keyEvent,
            candidateWindow: currentCandidateWindowState())
        if Self.isLateCandidatePlacementEnabled, Self.startsMarkedText(result.actions) {
            placement.compositionWillStart {
                var caret = NSRect.zero
                _ = client.attributes(forCharacterIndex: 0, lineHeightRectangle: &caret)
                return caret
            }
        }
        executeActions(result.actions, client: client)
        if result.isHandled { return true }
        // A shortcut that found a composition leaves everything up.
        if foundComposition, keyEvent.hasShortcutModifier {
            placement.keyPassedToClient()
            return false
        }
        return endDeclinedKey(keyEvent, client: client)
    }

    /// The full-width mode's toggle key. Whatever the engine has up ends
    /// first, the way an in-app commit ends it, so the key does the same in
    /// every state; then a notice says which way the mode went.
    private func toggleFullwidthMode(client: IMKTextInput) {
        if engineContext.isComposing {
            endCompositionFromOutside(client: client)
        } else if CandidateWindow.shared.showsEngineContent {
            // Nothing composing: like a declined key, end only what the
            // engine has up and leave the client alone.
            hideCandidateWindow()
            engine.compositionCommitted(context: engineContext)
        }
        engine.toggleMenuItem(kind: .capability, key: InputEngine.fullwidthInputSubKey)
        showToggleNotice(key: InputEngine.fullwidthInputSubKey, client: client)
    }

    /// A second's notice of the state a capability toggle's key left, read
    /// back since the engine's togglechange listener may have set it again.
    private func showToggleNotice(key: String, client: IMKTextInput) {
        guard let engine else { return }
        let notice: String? = switch key {
        case InputEngine.fullwidthInputSubKey:
            engine.fullwidthInput
                ? String(localized: "Full-width characters")
                : String(localized: "Half-width characters")
        case InputEngine.outputToSimplifiedSubKey:
            engine.outputToSimplified
                ? String(localized: "Simplified Chinese conversion on")
                : String(localized: "Simplified Chinese conversion off")
        default:
            nil
        }
        guard let notice else { return }
        updateMessage(notice, anchorAt: 0, duration: 1000, hostNotice: true, client: client)
    }

    private func isMenuKeyRepeat(_ event: NSEvent) -> Bool {
        guard event.isARepeat else { return false }
        let modifiers = event.modifierFlags.intersection([.command, .control, .option, .shift])
        guard menuKeyEquivalents.contains(where: { $0.modifiers == modifiers }) else { return false }
        // With Command applied: some layouts (Dvorak - QWERTY ⌘) move their
        // keys under it, and key equivalents follow that layer.
        let key = event.characters(byApplyingModifiers: modifiers.intersection(.command))
        return menuKeyEquivalents.contains { $0.modifiers == modifiers && $0.key == key }
    }

    /// Points the shared candidate window at this client. Only from what the
    /// client's own keys run: `activateServer` also comes from short-lived
    /// system services, which would take the window over.
    private func claimCandidateWindow(client: IMKTextInput) {
        var themeStale = false
        if CandidateWindow.shared.candidateDelegate !== self {
            CandidateWindow.shared.dropConcealedShow()
            CandidateWindow.shared.candidateDelegate = self
            CandidateWindow.shared.bundleIdentifier = Self.resolvedBundleIdentifier(client)
            if CandidateWindow.shared.bundleIdentifier == Self.notesBundleID { _ = Self.clickMonitor }
            CandidateWindow.shared.clientWindowLevel = client.windowLevel()
            themeStale = true
        }
        // Queried once per activation cycle (flag set in activateServer).
        // Separate from the delegate check above because the same controller
        // can be reused across activations within the same app, where the
        // delegate hasn't changed but the client's appearance may have.
        if appearanceStale {
            appearanceStale = false
            let appearance = Self.clientAppearance(from: client)
            if CandidateWindow.shared.clientAppearance !== appearance {
                CandidateWindow.shared.clientAppearance = appearance
                themeStale = true
            }
        }
        if themeStale {
            CandidateWindow.shared.syncTheme()
        }
    }

    /// A key the engine declines ends whatever it has up, including what its
    /// actions for that key raised: a composition ends as a commit in the
    /// client ends it, and otherwise the list or message goes. In full-width
    /// mode the key then commits its full-width form, which consumes it.
    private func endDeclinedKey(_ keyEvent: KeyEventInput, client: IMKTextInput) -> Bool {
        let wasComposing = engineContext.isComposing
        var fullwidth: EngineAction?
        if engine.isFullwidthModeOn, engine.isRunning(in: engineContext) {
            fullwidth = InputEngine.fullwidthModeAction(for: keyEvent)
        }
        if let fullwidth {
            // The staged prefix and the full-width character in one commit.
            executeActions([fullwidth], client: client)
        } else if wasComposing {
            executeActions([.flushStaged()], client: client)
        } else if CandidateWindow.shared.isVisible {
            hideCandidateWindow()
        }
        if wasComposing { engine.compositionCommitted(context: engineContext) }
        if fullwidth == nil { placement.keyPassedToClient() }
        return fullwidth != nil
    }

    // MARK: - Action Executor

    private func executeActions(_ actions: [EngineAction], client: IMKTextInput) {
        for action in actions {
            switch action {
            case .updateMarkedText(let text, let cursor, let emphasis, let staged):
                if setMarkedText(text, cursor: cursor, emphasis: emphasis, client: client) {
                    // `endComposition` does its own reset once the window is hidden.
                    resetCompositionTracking(placingConcealedPanelIn: client)
                }
                let effective = staged < 0 ? text.count : Self.clampIndex(staged, to: text.count)
                engineContext.stagedText = String(text.prefix(effective))
            case .updateCandidates(let candidates, let anchorAt, let initialHighlight, let configure):
                var cfg = baselineCandidateWindowConfiguration
                configure?(&cfg)
                updateCandidates(candidates, anchorAt: anchorAt,
                                 initialHighlight: initialHighlight,
                                 configuration: cfg, client: client)
            case .updateMessage(let text, let anchorAt, let duration):
                updateMessage(text, anchorAt: anchorAt, duration: duration, client: client)
            case .commit(let candidate):
                // Engine-driven commit: no specific candidate-list index.
                candidateConfirmed(candidate.text, absoluteIndex: -1, raw: candidate)
            case .commitSelectedCandidate:
                CandidateWindow.shared.commitSelectedCandidate()
            case .commitCandidateAtIndex(let index):
                // An index the engine names past the page's last candidate is
                // a no-op with no fallback.
                _ = CandidateWindow.shared.commitCandidate(at: index)
            case .navigateCandidates(let direction, let wrapping):
                CandidateWindow.shared.handleNavigation(direction: direction, wrapping: wrapping)
            case .resetContext:
                endComposition(client: client)
            case .flushStaged(let append):
                endComposition(client: client, insert: engineContext.stagedText + append)
            case .enterAssociatedMode(let heldText, let candidates):
                // The held text is what keeps the composition alive under the
                // follow-ups; with none there is no mode to enter. Say so, then
                // take the empty-list exit.
                if heldText.isEmpty, !candidates.isEmpty {
                    Logger.inputController.notice(
                        "enterAssociatedMode with an empty held text: \(candidates.count, privacy: .public) follow-ups dropped, composition ended")
                }
                // No follow-ups: commit what has accumulated rather than leave a
                // preedit under a hidden window. Not .flushStaged — heldText
                // already includes stagedText, which flushStaged would prepend
                // a second time.
                if heldText.isEmpty || candidates.isEmpty {
                    endComposition(client: client, insert: heldText)
                    break
                }
                // Clear any leftover composing state from the emitting engine
                // (e.g. composingBuffer that produced this committed char).
                engineContext.reset()
                // reset() clears isAssociating, so set it after — the
                // updateCandidates below rebases on it.
                engineContext.isAssociating = true
                executeActions([
                    .updateMarkedText(heldText, staged: -1),
                    .updateCandidates(candidates, anchorAt: heldText.count, initialHighlight: -1)
                ], client: client)
            case .beep:
                AlertSound.play()
            }
        }
    }

    // MARK: - Marked Text

    /// Engine indices arrive unchecked, and `String.prefix` traps on a
    /// negative count. Clamp to `0...length` like the other hosts.
    private static func clampIndex(_ index: Int, to length: Int) -> Int {
        min(max(index, 0), length)
    }

    /// Returns whether the write ended a composition.
    @discardableResult
    private func setMarkedText(
        _ text: String, cursor: Int? = nil, emphasis: Range<Int>? = nil, client: IMKTextInput
    ) -> Bool {
        // Substitution is 1-for-1, so character-based cursor/emphasis stay valid.
        let display = Self.displayableMarkedText(text)
        let endsComposition = placement.markedTextWritten(display)
        engineContext.markedText = display
        let length = display.count
        let charIndex = Self.clampIndex(cursor ?? length, to: length)
        let cursorPosition = display.prefix(charIndex).utf16.count
        let attr = NSMutableAttributedString(
            string: display,
            attributes: [
                .underlineStyle: NSUnderlineStyle.single.rawValue,
                .markedClauseSegment: 0
            ]
        )
        if let emphasis = emphasis?.clamped(to: 0..<length), !emphasis.isEmpty {
            let utf16Start = display.prefix(emphasis.lowerBound).utf16.count
            let utf16End = display.prefix(emphasis.upperBound).utf16.count
            attr.addAttribute(
                .underlineStyle, value: NSUnderlineStyle.thick.rawValue,
                range: NSRange(location: utf16Start, length: utf16End - utf16Start)
            )
        }
        client.setMarkedText(
            attr,
            selectionRange: NSRange(location: cursorPosition, length: 0),
            replacementRange: .notFound
        )
        return endsComposition
    }

    /// Substitute characters this Mac can't render with a placeholder: some
    /// clients freeze their marked-text layout once they draw a LastResort
    /// glyph. The real character still reaches the candidate window and the
    /// committed text. Coverage matches the candidate filter (`FontCoverage`).
    private static func displayableMarkedText(_ text: String) -> String {
        guard !text.isEmpty else { return text }
        var result = ""
        var substituted = false
        for character in text {
            if FontCoverage.shared.classify(String(character)) == .none {
                result.append("\u{FFFD}")
                substituted = true
            } else {
                result.append(character)
            }
        }
        return substituted ? result : text
    }


    // MARK: - Candidate Window

    /// Window geometry for a candidate update: `anchored` measures it before
    /// the update, whose selection hook can rewrite marked text; `placeLate`
    /// after the client has taken the write.
    private struct CandidateAnchor {
        var nearRect: NSRect
        let startX: CGFloat
        let font: NSFont?
        /// The composition's start, answered by index 0 or standing in for it;
        /// zero when unknown.
        let startRect: NSRect
        /// The end is `startX` plus the text's width, for a start the client
        /// did not answer.
        var endFromWidth = false
    }

    /// A zero `nearRect` (the client reported no position) still shows the
    /// window, at the screen's fallback corner: a misplaced list still takes
    /// a selection.
    private func measureCandidateAnchor(anchorAt: Int, client: IMKTextInput) -> CandidateAnchor {
        let text = engineContext.markedText
        let length = text.count
        let index = Self.clampIndex(anchorAt, to: length)
        let fontKey = NSAttributedString.Key.font.rawValue

        var lineHeightRect = NSRect.zero
        var attrs: [AnyHashable: Any]?
        if index == length, length > 0 {
            // Past the end: simulate by querying the last character's rect and
            // shifting x by its width. Avoids the cache poisoning caused by
            // querying utf16 index == length directly.
            attrs = askAttributes(at: Self.lastCharacterOffset(in: text), client: client,
                                  rect: &lineHeightRect)
            if lineHeightRect.origin != .zero {
                let font = (attrs?[fontKey] as? NSFont)
                    ?? NSFont.systemFont(ofSize: NSFont.systemFontSize)
                let lastChar = String(text.suffix(1))
                lineHeightRect.origin.x += lastChar.size(withAttributes: [.font: font]).width
            }
        } else {
            // Index 0 with no composition is past the end too, but with no
            // session there is no cache to poison; clients answer with the
            // live insertion point.
            let utf16Idx = text.prefix(index).utf16.count
            attrs = askAttributes(at: utf16Idx, client: client, rect: &lineHeightRect)
        }

        var startRect = NSRect.zero
        var startAttrs: [AnyHashable: Any]?
        if length > 0 {
            startAttrs = askAttributes(at: 0, client: client, rect: &startRect)
        }
        if lineHeightRect.origin == .zero {
            lineHeightRect = startRect
            attrs = startAttrs ?? attrs
        }
        if lineHeightRect.origin == .zero, !noPositionReported {
            noPositionReported = true
            Logger.inputController.notice(
                "client reported no position for the candidate window; showing it at the fallback location")
        }
        return CandidateAnchor(
            nearRect: lineHeightRect,
            startX: startRect.origin != .zero ? startRect.minX : lineHeightRect.minX,
            font: attrs?[fontKey] as? NSFont,
            startRect: startRect
        )
    }

    private func applyCandidateAnchor(_ anchor: CandidateAnchor, client: IMKTextInput) {
        let startX = anchor.startX
        let font = anchor.font ?? NSFont.systemFont(ofSize: NSFont.systemFontSize)
        let endFromWidth = anchor.endFromWidth
        CandidateWindow.shared.compositionStartX = startX
        placement.placedStart(anchor.startRect)

        // Lazy because each queried index freezes in the client's position
        // cache. Resolved at call time rather than captured — navigation
        // rewrites marked text without going through updateCandidates, so a
        // snapshot would query past the end of the live composition.
        CandidateWindow.shared.setCompositionEndXProvider { [weak self, weak client] in
            guard let self else { return startX }
            let text = self.engineContext.markedText
            if endFromWidth { return startX + text.size(withAttributes: [.font: font]).width }
            guard let client, !text.isEmpty else { return startX }
            guard text.utf16.count >= 2 else {
                return startX + text.size(withAttributes: [.font: font]).width
            }
            var lastRect = NSRect.zero
            _ = self.askAttributes(at: Self.lastCharacterOffset(in: text), client: client,
                                   rect: &lastRect)
            guard lastRect.origin != .zero else { return startX }
            return lastRect.minX + String(text.suffix(1)).size(withAttributes: [.font: font]).width
        }

        CandidateWindow.shared.show(near: anchor.nearRect)
    }

    private func hideCandidateWindow() {
        CandidateWindow.shared.hide()
    }

    private func updateCandidates(
        _ candidates: [Candidate], anchorAt: Int, initialHighlight: Int,
        configuration: CandidateWindowConfiguration?, client: IMKTextInput
    ) {
        guard !candidates.isEmpty else {
            hideCandidateWindow()
            return
        }
        anchored(anchorAt: anchorAt, client: client) {
            CandidateWindow.shared.updateCandidates(candidates,
                                                    initialHighlight: initialHighlight,
                                                    configuration: configuration)
        }
    }

    private func updateMessage(_ text: String, anchorAt: Int, duration: Int,
                               hostNotice: Bool = false, client: IMKTextInput) {
        // Dismissal takes no anchor: measuring one would end in a reposition
        // that orders the just-hidden panel back on screen.
        guard !text.isEmpty else {
            CandidateWindow.shared.updateMessage("")
            return
        }
        anchored(anchorAt: anchorAt, client: client) {
            CandidateWindow.shared.updateMessage(text, duration: duration, hostNotice: hostNotice)
        }
    }

    /// Runs a window update between an anchor measurement and the reposition
    /// it feeds. Applying an update fires candidateSelectionChanged
    /// synchronously and that hook may rewrite marked text, while `anchorAt`
    /// indexes the text as it is now. A client that answers with an offscreen
    /// element is placed late instead.
    private func anchored(anchorAt: Int, client: IMKTextInput, _ update: () -> Void) {
        guard Self.isLateCandidatePlacementEnabled else {
            let anchor = measureCandidateAnchor(anchorAt: anchorAt, client: client)
            guard applyKeepingWindow(update) != nil else { return }
            discardLatePlacement()
            applyCandidateAnchor(anchor, client: client)
            return
        }
        let text = engineContext.markedText
        let anchorIndex = Self.clampIndex(anchorAt, to: text.count)
        if !text.isEmpty {
            if case .substitute(let start) = placement.start {
                // A stand-in start needs nothing more from the client.
                let anchor = substituteAnchor(start, anchorIndex: anchorIndex, text: text)
                guard applyKeepingWindow(update) != nil else { return }
                discardLatePlacement()
                applyCandidateAnchor(anchor, client: client)
                return
            }
            if placement.defersPlacement(anchorIndex: anchorIndex) {
                guard let hides = applyKeepingWindow(update) else { return }
                scheduleLatePlacement(anchorText: String(text.prefix(anchorIndex)),
                                      client: client, hides: hides)
                return
            }
        }
        let anchor = measureCandidateAnchor(anchorAt: anchorAt, client: client)
        if !text.isEmpty { placement.judgeFirstAnswer(anchor.startRect) }
        guard let hides = applyKeepingWindow(update) else { return }
        discardLatePlacement()
        switch placement.start {
        case .substitute(let start):
            applyCandidateAnchor(substituteAnchor(start, anchorIndex: anchorIndex, text: text),
                                 client: client)
        case .unusable:
            scheduleLatePlacement(anchorText: String(text.prefix(anchorIndex)),
                                  client: client, hides: hides)
        case .unasked, .asked:
            applyCandidateAnchor(anchor, client: client)
        }
    }

    /// Applies a window update and returns the hide count it left, or nil
    /// when a hook took the window over: one that hides it, as ending the
    /// composition does, must not see it shown again, and one that sent
    /// another update has placed that itself.
    private func applyKeepingWindow(_ update: () -> Void) -> Int? {
        let window = CandidateWindow.shared
        let hides = window.hideCount
        let updates = window.updateCount
        update()
        return window.hideCount == hides && window.updateCount == updates + 1 ? hides : nil
    }

    // MARK: - Late Placement

    private lazy var placement = CompositionPlacement(windows: ClientWindows { [weak self] in
        self?.client()?.bundleIdentifier()
    })
    private var latePlacement: Task<Void, Never>?
    private var latePlacementRequest: (anchorText: String, client: IMKTextInput, hides: Int)?

    /// Defaults key for everything in this section; on unless set to false.
    private static let lateCandidatePlacementKey = "lateCandidatePlacement"
    private static var isLateCandidatePlacementEnabled: Bool {
        UserDefaults.standard.object(forKey: lateCandidatePlacementKey) as? Bool ?? true
    }
    private static let lateAnchorDelay = Duration.milliseconds(50)

    private static func startsMarkedText(_ actions: [EngineAction]) -> Bool {
        actions.contains { action in
            switch action {
            case .updateMarkedText(let text, _, _, _): return !text.isEmpty
            case .enterAssociatedMode(let heldText, let candidates):
                return !heldText.isEmpty && !candidates.isEmpty
            default: return false
            }
        }
    }

    /// Asks the client about one index of the live composition, noting it:
    /// IMKit keeps the first answer for each index until the composition ends.
    private func askAttributes(at offset: Int, client: IMKTextInput,
                               rect: inout NSRect) -> [AnyHashable: Any]? {
        placement.noteAsked(offset)
        return client.attributes(forCharacterIndex: offset, lineHeightRectangle: &rect)
    }

    /// A composition's end. With `client`, a panel left concealed is placed
    /// late at the live insertion point, unless the window is hidden first.
    private func resetCompositionTracking(placingConcealedPanelIn client: IMKTextInput? = nil) {
        placement.compositionEnded()
        discardLatePlacement()
        if let client, CandidateWindow.shared.isConcealed,
           CandidateWindow.shared.candidateDelegate === self {
            scheduleLatePlacement(anchorText: "", client: client,
                                  hides: CandidateWindow.shared.hideCount)
        }
    }

    /// Places the newest request 50 ms on. A window not yet up goes up
    /// concealed so keys act on the new list, and keeps its first deadline
    /// through a burst of keys; a window already seen waits for the burst to
    /// end.
    private func scheduleLatePlacement(anchorText: String, client: IMKTextInput, hides: Int) {
        latePlacementRequest = (anchorText, client, hides)
        // Also for a burst: a list that switched panels has its new one down.
        CandidateWindow.shared.showConcealed()
        if CandidateWindow.shared.isConcealed, latePlacement != nil { return }
        latePlacement?.cancel()
        latePlacement = Task { [weak self] in
            try? await Task.sleep(for: Self.lateAnchorDelay)
            guard !Task.isCancelled else { return }
            guard let self else {
                // A panel left concealed by a controller gone with its client
                // would keep an unseen list up for keys.
                if CandidateWindow.shared.candidateDelegate == nil {
                    CandidateWindow.shared.dropConcealedShow()
                }
                return
            }
            self.runLatePlacement()
        }
    }

    /// For a placement made at once, which supersedes any pending one.
    private func discardLatePlacement() {
        latePlacement?.cancel()
        latePlacement = nil
        latePlacementRequest = nil
    }

    /// A hide since the request cancels it, and so does another controller
    /// taking the window over: the panel is no longer this client's.
    private func runLatePlacement() {
        latePlacement = nil
        guard let request = latePlacementRequest else { return }
        latePlacementRequest = nil
        guard CandidateWindow.shared.hideCount == request.hides,
              CandidateWindow.shared.candidateDelegate === self else { return }
        placeLate(anchorText: request.anchorText, client: request.client)
    }

    /// `anchorText` is the text before the anchor when the update was made. A
    /// selection hook that has rewritten the text since leaves the anchor
    /// where the update put it: that text's width from the start.
    private func placeLate(anchorText: String, client: IMKTextInput) {
        let text = engineContext.markedText
        guard !text.isEmpty else {
            // A panel kept up past its composition goes to the live insertion
            // point, unless that answers with no position or the element.
            let anchor = measureCandidateAnchor(anchorAt: 0, client: client)
            if anchor.nearRect.origin == .zero || placement.answersOffscreen(anchor.nearRect) {
                CandidateWindow.shared.show(near: CandidateWindow.shared.lastShowNearRect)
            } else {
                applyCandidateAnchor(anchor, client: client)
            }
            return
        }
        let rewritten = !text.prefix(anchorText.count).utf16.elementsEqual(anchorText.utf16)
        let anchorIndex = rewritten ? 0 : anchorText.count
        placement.judgeAnswerAfterWrite {
            var answer = NSRect.zero
            _ = askAttributes(at: 0, client: client, rect: &answer)
            return answer
        }
        // The caret has been weighed already; the last character is the one
        // reading left.
        placement.reckonStart(text: text) { offset in
            var last = NSRect.zero
            let attrs = askAttributes(at: offset, client: client, rect: &last)
            let font = (attrs?[NSAttributedString.Key.font.rawValue] as? NSFont)
                ?? Self.estimatedFont(lineHeight: last.height)
            var start = last
            start.origin.x -= String(text.dropLast()).size(withAttributes: [.font: font]).width
            return (last, start)
        }
        var anchor: CandidateAnchor
        switch placement.start {
        case .substitute(let start):
            anchor = substituteAnchor(start, anchorIndex: anchorIndex, text: text)
        case .unusable:
            // Index 0 would only repeat the offscreen answer.
            anchor = placement.fallbackStart.map {
                substituteAnchor($0, anchorIndex: anchorIndex, text: text)
            } ?? measureCandidateAnchor(anchorAt: anchorIndex, client: client)
        case .unasked, .asked:
            anchor = measureCandidateAnchor(anchorAt: anchorIndex, client: client)
        }
        if rewritten {
            let font = anchor.font ?? Self.estimatedFont(lineHeight: anchor.nearRect.height)
            anchor.nearRect.origin.x = anchor.startX + anchorText.size(withAttributes: [.font: font]).width
        }
        applyCandidateAnchor(anchor, client: client)
    }

    private func substituteAnchor(_ start: NSRect, anchorIndex: Int, text: String) -> CandidateAnchor {
        let font = Self.estimatedFont(lineHeight: start.height)
        var near = start
        if anchorIndex > 0 {
            near.origin.x += String(text.prefix(anchorIndex)).size(withAttributes: [.font: font]).width
        }
        return CandidateAnchor(nearRect: near, startX: start.minX, font: font, startRect: start,
                               endFromWidth: true)
    }

    private static func estimatedFont(lineHeight: CGFloat) -> NSFont {
        NSFont.systemFont(ofSize: max(lineHeight / 1.2, NSFont.smallSystemFontSize))
    }

    /// The UTF-16 offset where the last character starts.
    private static func lastCharacterOffset(in text: String) -> Int {
        text.prefix(text.count - 1).utf16.count
    }
}

// MARK: - CandidateWindowDelegate

extension InputController: CandidateWindowDelegate {
    func candidateConfirmed(_ candidate: String, absoluteIndex: Int, raw: Candidate?) {
        guard let client = client() else { return }
        let result = engine.candidateConfirmed(
            context: engineContext, candidate, absoluteIndex: absoluteIndex, raw: raw,
            candidateWindow: currentCandidateWindowState())
        // The engine's actions land first: the fallback layers on top of them and
        // reads context / window state afterwards.
        executeActions(result.actions, client: client)
        guard !result.isHandled else { return }
        executeActions(engine.candidateConfirmedFallback(
            context: engineContext, candidate, absoluteIndex: absoluteIndex, raw: raw,
            candidateWindow: currentCandidateWindowState()), client: client)
    }

    func candidateSelectionChanged(_ candidate: String, absoluteIndex: Int, raw: Candidate) {
        guard let client = client() else { return }
        // The contract gives this the same result shape as candidateConfirmed;
        // there is no host default to fall back to yet.
        executeActions(engine.candidateSelectionChanged(
            context: engineContext, candidate, absoluteIndex: absoluteIndex, raw: raw,
            candidateWindow: currentCandidateWindowState()).actions, client: client)
    }
}

private extension InputController {
    func currentCandidateWindowState() -> CandidateWindowState {
        let window = CandidateWindow.shared
        return CandidateWindowState(
            isVisible: window.hasCandidates,
            configuration: window.currentConfiguration ?? baselineCandidateWindowConfiguration,
            // The host's notice is not the engine's to see.
            message: window.showsHostNotice ? nil : window.messageText,
            pageRange: window.pageRange)
    }

    /// Associated mode rebases every update on the associated policy, so
    /// engine-driven refreshes keep the policy window.
    var baselineCandidateWindowConfiguration: CandidateWindowConfiguration {
        engineContext.isAssociating
            ? engine.associatedCandidateWindowConfiguration
            : engine.candidateWindowConfiguration
    }

    /// Policy-gated candidate-window dispatch. Returns true if the key
    /// was consumed. No-op when the window is hidden.
    func dispatchCandidateWindowKey(_ keyEvent: KeyEventInput) -> Bool {
        guard let cfg = CandidateWindow.shared.currentConfiguration else { return false }
        let pureMods = keyEvent.pureModifiers
        if !pureMods.intersection([.command, .control]).isEmpty { return false }

        if cfg.handleIndexLabelKeys {
            let character = keyEvent.characters.flatMap { $0.count == 1 ? $0.first : nil }
            // A label with no candidate behind it — the trailing slots of a
            // short last page — is not the host's to eat: the commit declines
            // and the key travels on to the engine like any other.
            if let index = cfg.candidateIndex(
                forWebCode: KeyboardEventMapping.webCode(for: keyEvent.keyCode),
                modifiers: pureMods, character: character),
               CandidateWindow.shared.commitCandidate(at: index) {
                return true
            }
        }
        if cfg.handleNavigationKeys {
            if let intent = cfg.navigationIntent(keyCode: keyEvent.keyCode, modifiers: pureMods) {
                CandidateWindow.shared.handleNavigation(
                    direction: intent.direction, wrapping: intent.wrapping)
                return true
            }
            // Only an unmodified Return commits (Cmd / Ctrl already filtered
            // above). Nothing picked in associated mode means no candidate to
            // commit, so Return dismisses through the normal tiers instead.
            if keyEvent.isReturnKey,
               pureMods.intersection([.shift, .option]).isEmpty,
               !engineContext.isAssociating || CandidateWindow.shared.hasSelection {
                CandidateWindow.shared.commitSelectedCandidate()
                return true
            }
        }
        return false
    }
}
