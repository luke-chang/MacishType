import AppKit
import Carbon.HIToolbox
import Testing

/// Array's typing is array30's, tested in `engines/array30/index.test.mjs`.
@MainActor
struct ArrayEngineTests {
    /// The test bundle stages no engine, so this load always fails.
    @Test func aFailedLoadSaysSoOnAPrintingKey() {
        let engine = ArrayEngine()
        engine.load()
        defer { engine.unload() }
        #expect(!engine.isModuleLoaded)

        let context = engine.createContext()
        let key = KeyEventInput(
            keyCode: UInt16(kVK_ANSI_A), characters: "a", charactersIgnoringModifiers: "a",
            modifiers: [], isRepeat: false)
        let result = engine.handleKey(
            context: context, keyEvent: key, candidateWindow: hiddenCandidateWindow)
        #expect(result.isHandled)
        #expect(markedText(result.actions)?.text == JavaScriptEngine.loadFailedMessage)
    }
}
