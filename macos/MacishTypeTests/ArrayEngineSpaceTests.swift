import AppKit
import Testing

/// Space in a candidate list: it pages a list the page on screen doesn't hold
/// in full, wrapping at the end, and commits from one it does.
@MainActor
struct ArrayEngineSpaceTests {
    /// "aa" holds one more character than a page, "ab" two.
    private static let mainTable = Array("""
        aa\t一
        aa\t二
        aa\t三
        aa\t四
        aa\t五
        aa\t六
        aa\t七
        aa\t八
        aa\t九
        aa\t十
        aa\t百
        ab\t千
        ab\t萬

        """.utf8)

    /// A window whose page on screen holds the first `shown` candidates.
    private static func window(showing shown: Int) -> CandidateWindowState {
        CandidateWindowState(
            isVisible: true, configuration: ArrayEngine.shared.candidateWindowConfiguration,
            message: nil, pageRange: 0..<shown)
    }

    /// Presses Space twice on `code`: the first resolves it into a candidate
    /// list, the second, with `shown` candidates on the page, is the one under
    /// test. A fresh instance rather than `ArrayEngine.shared`: `load()`
    /// installs a font-coverage observer that `unload()` takes back down.
    private func secondSpace(composing code: String, showing shown: Int) -> EngineHandleResult {
        let engine = ArrayEngine()
        engine.load(ArrayDictionary(locale: "zh-Hant", scope: .full, mainTableBytes: Self.mainTable))
        defer { engine.unload() }
        let context = engine.createContext() as! ArrayEngineContext
        context.code = code
        let space = KeyEventInput(
            keyCode: KeyCode.space, characters: " ", charactersIgnoringModifiers: " ",
            modifiers: [], isRepeat: false)
        _ = engine.handleKey(context: context, keyEvent: space, candidateWindow: hiddenCandidateWindow)
        #expect(context.selecting)
        return engine.handleKey(
            context: context, keyEvent: space, candidateWindow: Self.window(showing: shown))
    }

    private func expectForwardPage(_ result: EngineHandleResult) {
        guard case .navigateCandidates(.pageForward, let wrapping)? = result.actions.first else {
            Issue.record("expected a forward page, got \(result.actions)")
            return
        }
        #expect(wrapping)
        #expect(result.actions.count == 1)
    }

    @Test func spacePagesAListLongerThanOnePage() {
        expectForwardPage(secondSpace(composing: "aa", showing: 10))
    }

    /// The horizontal paging panel fits a page to its candidates' widths.
    @Test func spacePagesAShortListWhosePageShowsOnlyPartOfIt() {
        expectForwardPage(secondSpace(composing: "ab", showing: 1))
    }

    @Test func spaceCommitsFromAListThePageHoldsInFull() {
        let result = secondSpace(composing: "ab", showing: 2)
        guard case .commitSelectedCandidate? = result.actions.first else {
            Issue.record("expected a commit, got \(result.actions)")
            return
        }
        #expect(result.actions.count == 1)
    }
}
