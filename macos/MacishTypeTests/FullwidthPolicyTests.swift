import AppKit
import Testing

/// Covers the shared host full-width policies (Option+key, the full-width
/// mode and its toggle key) and their kernel.
@MainActor
struct FullwidthPolicyTests {
    private func makeKey(
        keyCode: UInt16 = 0,
        characters: String? = nil,
        charactersIgnoringModifiers: String? = nil,
        modifiers: NSEvent.ModifierFlags = []
    ) -> KeyEventInput {
        KeyEventInput(
            keyCode: keyCode, characters: characters,
            charactersIgnoringModifiers: charactersIgnoringModifiers,
            modifiers: modifiers, isRepeat: false)
    }

    /// The flushed string of a `.handled([.flushStaged(_)])` result, else nil.
    private func flushText(_ result: EngineHandleResult?) -> String? {
        guard let result, result.isHandled else { return nil }
        return flushedText(result.actions)
    }

    // MARK: hostOptionFullwidthResult

    @Test func idleOptionMappingKeyCommitsFullwidth() {
        let context = InputEngineContext()
        #expect(flushText(InputEngine.hostOptionFullwidthResult(
            for: makeKey(charactersIgnoringModifiers: "a", modifiers: [.option]),
            context: context)) == "ａ")
        #expect(flushText(InputEngine.hostOptionFullwidthResult(
            for: makeKey(charactersIgnoringModifiers: " ", modifiers: [.option]),
            context: context)) == "\u{3000}")
        #expect(flushText(InputEngine.hostOptionFullwidthResult(
            for: makeKey(charactersIgnoringModifiers: "!", modifiers: [.option]),
            context: context)) == "！")
    }

    @Test func composingOptionMappingKeyIsSwallowed() {
        let context = InputEngineContext()
        context.markedText = "x"
        let result = InputEngine.hostOptionFullwidthResult(
            for: makeKey(charactersIgnoringModifiers: "a", modifiers: [.option]),
            context: context)
        guard case .handled(let actions)? = result else {
            Issue.record("expected .handled (swallow) while composing")
            return
        }
        #expect(actions.isEmpty)
    }

    @Test func idleOptionNonMappingKeyDeclines() {
        let context = InputEngineContext()
        // No base char to map (nil), or a non-ASCII base char: both decline.
        for result in [
            InputEngine.hostOptionFullwidthResult(
                for: makeKey(charactersIgnoringModifiers: nil, modifiers: [.option]),
                context: context),
            InputEngine.hostOptionFullwidthResult(
                for: makeKey(charactersIgnoringModifiers: "é", modifiers: [.option]),
                context: context),
        ] {
            guard case .notHandled(let actions)? = result else {
                Issue.record("expected .notHandled for non-mapping Option key")
                return
            }
            #expect(actions.isEmpty)
        }
    }

    @Test func optionWithCommandControlOrNoOptionReturnsNil() {
        let context = InputEngineContext()
        #expect(InputEngine.hostOptionFullwidthResult(
            for: makeKey(charactersIgnoringModifiers: "a", modifiers: [.option, .command]),
            context: context) == nil)
        #expect(InputEngine.hostOptionFullwidthResult(
            for: makeKey(charactersIgnoringModifiers: "a", modifiers: [.option, .control]),
            context: context) == nil)
        #expect(InputEngine.hostOptionFullwidthResult(
            for: makeKey(charactersIgnoringModifiers: "a", modifiers: []),
            context: context) == nil)
    }

    // MARK: fullwidthModeAction

    @Test func modeConvertsUnmodifiedShiftedAndCapsLockKeys() {
        #expect(flushedText(InputEngine.fullwidthModeAction(
            for: makeKey(charactersIgnoringModifiers: "a"))) == "ａ")
        #expect(flushedText(InputEngine.fullwidthModeAction(
            for: makeKey(charactersIgnoringModifiers: "A", modifiers: [.shift]))) == "Ａ")
        #expect(flushedText(InputEngine.fullwidthModeAction(
            for: makeKey(charactersIgnoringModifiers: "A", modifiers: [.capsLock]))) == "Ａ")
        #expect(flushedText(InputEngine.fullwidthModeAction(
            for: makeKey(keyCode: KeyCode.space, charactersIgnoringModifiers: " ",
                         modifiers: [.shift]))) == "\u{3000}")
        #expect(flushedText(InputEngine.fullwidthModeAction(
            for: makeKey(charactersIgnoringModifiers: "1", modifiers: [.numericPad]))) == "１")
    }

    @Test func modeLeavesShortcutsOptionAndUnmappableKeys() {
        #expect(InputEngine.fullwidthModeAction(
            for: makeKey(charactersIgnoringModifiers: "a", modifiers: [.command])) == nil)
        #expect(InputEngine.fullwidthModeAction(
            for: makeKey(charactersIgnoringModifiers: "a", modifiers: [.control, .shift])) == nil)
        // Option keys keep their one-shot route.
        #expect(InputEngine.fullwidthModeAction(
            for: makeKey(charactersIgnoringModifiers: "a", modifiers: [.option])) == nil)
        #expect(InputEngine.fullwidthModeAction(
            for: makeKey(charactersIgnoringModifiers: "\r")) == nil)
        #expect(InputEngine.fullwidthModeAction(
            for: makeKey(charactersIgnoringModifiers: "é")) == nil)
    }

    // MARK: isFullwidthToggleKey

    @Test func toggleKeyIsShiftSpaceAlone() {
        #expect(InputEngine.isFullwidthToggleKey(
            makeKey(keyCode: KeyCode.space, modifiers: [.shift])))
        #expect(InputEngine.isFullwidthToggleKey(
            makeKey(keyCode: KeyCode.space, modifiers: [.shift, .capsLock])))
        #expect(!InputEngine.isFullwidthToggleKey(makeKey(keyCode: KeyCode.space)))
        #expect(!InputEngine.isFullwidthToggleKey(
            makeKey(keyCode: KeyCode.space, modifiers: [.shift, .control])))
        #expect(!InputEngine.isFullwidthToggleKey(
            makeKey(keyCode: KeyCode.space, modifiers: [.shift, .option])))
        #expect(!InputEngine.isFullwidthToggleKey(
            makeKey(keyCode: KeyCode.space, modifiers: [.shift, .command])))
        #expect(!InputEngine.isFullwidthToggleKey(
            makeKey(keyCode: KeyCode.tab, modifiers: [.shift])))
    }

    // MARK: toFullwidth / fullwidthFlushAction kernel

    @Test func toFullwidthMapsAsciiPrintablesAndSpaceOnly() {
        #expect(InputEngine.toFullwidth("a").map(String.init) == "ａ")
        #expect(InputEngine.toFullwidth("A").map(String.init) == "Ａ")
        #expect(InputEngine.toFullwidth("!").map(String.init) == "！")
        #expect(InputEngine.toFullwidth(" ").map(String.init) == "\u{3000}")
        #expect(InputEngine.toFullwidth("é") == nil)       // non-ASCII
        #expect(InputEngine.toFullwidth("\u{7F}") == nil)  // DEL, above printable range
    }

    @Test func fullwidthFlushActionReadsCharactersIgnoringModifiers() {
        guard case .flushStaged(let text)? = InputEngine.fullwidthFlushAction(
            for: makeKey(charactersIgnoringModifiers: "a", modifiers: [.option])) else {
            Issue.record("expected .flushStaged")
            return
        }
        #expect(text == "ａ")
        #expect(InputEngine.fullwidthFlushAction(
            for: makeKey(charactersIgnoringModifiers: nil, modifiers: [.option])) == nil)
        #expect(InputEngine.fullwidthFlushAction(
            for: makeKey(charactersIgnoringModifiers: "é", modifiers: [.option])) == nil)
    }
}
