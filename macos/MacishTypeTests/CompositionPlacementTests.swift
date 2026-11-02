import AppKit
import Testing

/// Windows as a test sets them: a cached reading, and a fresh one when it
/// differs.
private final class FakeWindows: ClientWindowSource {
    let isChromiumBrowser: Bool
    let cachedFrames: [NSRect]
    let freshFrames: [NSRect]

    init(isChromiumBrowser: Bool, frames: [NSRect], freshFrames: [NSRect]?) {
        self.isChromiumBrowser = isChromiumBrowser
        self.cachedFrames = frames
        self.freshFrames = freshFrames ?? frames
    }

    func frames(fresh: Bool) -> [NSRect] { fresh ? freshFrames : cachedFrames }

    /// A browser window whose top edge is at y = 1026, as measured in Chrome.
    nonisolated static let browserWindow = NSRect(x: 123, y: 100, width: 1300, height: 926)
}

/// Positions measured in Chrome and Google Docs (2026-11).
private enum Spot {
    /// Docs' element clamped into the page corner at the window's left edge.
    static let edgeCorner = NSRect(x: 136, y: 913, width: 1, height: 22)
    /// The same, for a page beside a split view's left pane.
    static let paneCorner = NSRect(x: 784, y: 913, width: 1, height: 22)
    /// A caret in the document body.
    static let bodyCaret = NSRect(x: 1196, y: 677, width: 1, height: 17)
    /// The composition's true start in the body, answered after the write.
    static let bodyStart = NSRect(x: 1181, y: 674, width: 1, height: 20)
    /// Safari's report of the element, above the window.
    static let aboveWindow = NSRect(x: 130, y: 11_000, width: 1, height: 20)
}

@MainActor
struct CompositionPlacementTests {
    private let epoch = ContinuousClock.now

    private func later(_ milliseconds: Int) -> ContinuousClock.Instant {
        epoch + .milliseconds(milliseconds)
    }

    private func makePlacement(chromium: Bool = true,
                               frames: [NSRect] = [FakeWindows.browserWindow],
                               freshFrames: [NSRect]? = nil) -> CompositionPlacement {
        CompositionPlacement(windows: FakeWindows(isChromiumBrowser: chromium, frames: frames,
                                                  freshFrames: freshFrames))
    }

    /// Starts a one-character composition after a caret reading.
    private func begin(_ placement: CompositionPlacement, at milliseconds: Int,
                       caret: NSRect = .zero) {
        placement.compositionWillStart(at: later(milliseconds)) { caret }
        placement.markedTextWritten("a")
    }

    /// Commits a composition that answered `answer` first, as the controller
    /// sees it when the client cannot be told apart yet.
    private func commitComposition(_ placement: CompositionPlacement, answering answer: NSRect) {
        begin(placement, at: 0)
        placement.judgeFirstAnswer(answer)
        placement.textCommitted()
        placement.compositionEnded(at: later(100))
    }

    @Test func safariReportsTheElementAboveTheWindow() {
        let placement = makePlacement(chromium: false)
        #expect(placement.answersOffscreen(Spot.aboveWindow))
        #expect(!placement.answersOffscreen(Spot.bodyCaret))
    }

    @Test func theCornerAtTheLeftEdgeIsTheElementOnlyInABrowser() {
        #expect(makePlacement().answersOffscreen(Spot.edgeCorner))
        #expect(!makePlacement(chromium: false).answersOffscreen(Spot.edgeCorner))
    }

    @Test func aFirstReadingOfTheElementClassifiesTheClient() {
        let placement = makePlacement()
        begin(placement, at: 0, caret: Spot.edgeCorner)
        #expect(placement.isClassified)
        #expect(placement.placesLate)
    }

    @Test func aFirstCompositionAtTheTopOfABrowserWindowIsPlacedLate() {
        let placement = makePlacement()
        begin(placement, at: 0, caret: Spot.paneCorner)
        #expect(!placement.isClassified)
        #expect(placement.placesLate)

        // The caret read before stood on another line than the start.
        placement.judgeAnswerAfterWrite { Spot.bodyStart }
        #expect(placement.start == .asked)
        #expect(placement.isClassified)
    }

    @Test func aFirstCompositionAtTheTopElsewhereIsPlacedAtOnce() {
        let placement = makePlacement(chromium: false)
        begin(placement, at: 0, caret: Spot.paneCorner)
        #expect(!placement.placesLate)
    }

    @Test func anUpdateWaitsForTheWriteOnlyWhereAnAnswerWouldComeTooEarly() {
        let plain = makePlacement(chromium: false)
        begin(plain, at: 0)
        #expect(!plain.defersPlacement(anchorIndex: 1))

        let classified = makePlacement()
        begin(classified, at: 0, caret: Spot.edgeCorner)
        #expect(classified.defersPlacement(anchorIndex: 0))
        classified.judgeAnswerAfterWrite { Spot.bodyStart }
        #expect(classified.start == .asked)
        #expect(!classified.defersPlacement(anchorIndex: 0))
        #expect(classified.defersPlacement(anchorIndex: 2))

        let unusable = makePlacement(chromium: false)
        begin(unusable, at: 0)
        unusable.judgeFirstAnswer(Spot.aboveWindow)
        #expect(unusable.start == .unusable)
        #expect(unusable.defersPlacement(anchorIndex: 0))

        let substituted = makePlacement()
        begin(substituted, at: 0, caret: Spot.bodyCaret)
        substituted.judgeFirstAnswer(Spot.paneCorner)
        #expect(!substituted.defersPlacement(anchorIndex: 2))
    }

    @Test func aFirstAnswerApartFromTheCaretIsTheElementInABrowser() {
        let browser = makePlacement()
        begin(browser, at: 0, caret: Spot.bodyCaret)
        browser.judgeFirstAnswer(Spot.paneCorner)
        #expect(browser.start == .substitute(Spot.bodyCaret))
        #expect(browser.isClassified)

        let other = makePlacement(chromium: false)
        begin(other, at: 0, caret: Spot.bodyCaret)
        other.judgeFirstAnswer(Spot.paneCorner)
        #expect(other.start == .asked)
        #expect(!other.isClassified)
    }

    @Test func anAnswerRepeatedAcrossACommitAtTheTopIsTheElement() {
        let placement = makePlacement()
        commitComposition(placement, answering: Spot.paneCorner)

        begin(placement, at: 1000)
        placement.judgeFirstAnswer(Spot.paneCorner)
        #expect(placement.start == .unusable)
        #expect(placement.isClassified)
    }

    /// Backspace, or Return in a field that clears itself, can bring the
    /// caret back to the spot of the last first answer.
    @Test func aKeyPassedToTheClientVoidsTheCommit() {
        let placement = makePlacement()
        commitComposition(placement, answering: Spot.paneCorner)
        placement.keyPassedToClient()

        begin(placement, at: 1000)
        placement.judgeFirstAnswer(Spot.paneCorner)
        #expect(placement.start == .asked)
        #expect(!placement.isClassified)
    }

    /// A caret a few points off the repeated answer is that answer read
    /// again, not a stand-in for it.
    @Test func aCaretAgreeingWithARejectedAnswerDoesNotStandIn() {
        let placement = makePlacement()
        commitComposition(placement, answering: Spot.paneCorner)

        let nearlyTheCorner = NSRect(x: 784, y: 911, width: 1, height: 24)
        begin(placement, at: 1000, caret: nearlyTheCorner)
        placement.judgeFirstAnswer(Spot.paneCorner)
        #expect(placement.start == .unusable)
    }

    @Test func noPositionAnsweredLetsTheCaretStandInWithoutClassifying() {
        let first = makePlacement()
        begin(first, at: 0, caret: Spot.bodyCaret)
        first.judgeFirstAnswer(.zero)
        #expect(first.start == .substitute(Spot.bodyCaret))
        #expect(!first.isClassified)

        let late = makePlacement()
        begin(late, at: 0, caret: Spot.bodyCaret)
        late.judgeAnswerAfterWrite { .zero }
        #expect(late.start == .substitute(Spot.bodyCaret))
        #expect(!late.isClassified)
    }

    /// Windows stacked with one left edge: a caret low in the upper one lies
    /// above the lower one, not in its top band.
    @Test func aCaretAboveAnotherWindowIsNotInItsTopBand() {
        let upper = NSRect(x: 0, y: 600, width: 1000, height: 500)
        let lower = NSRect(x: 0, y: 50, width: 1000, height: 500)
        let placement = makePlacement(frames: [upper, lower])
        #expect(!placement.answersOffscreen(NSRect(x: 8, y: 700, width: 1, height: 20)))
    }

    /// A background window whose left edge lies near a caret in the front
    /// window does not make that caret the element.
    @Test func aCaretIsWeighedOnlyAgainstTheFrontmostWindowHoldingIt() {
        let front = NSRect(x: 0, y: 100, width: 1400, height: 900)
        let behind = NSRect(x: 290, y: 100, width: 800, height: 950)
        let placement = makePlacement(frames: [front, behind])
        #expect(!placement.answersOffscreen(NSRect(x: 300, y: 880, width: 1, height: 20)))
    }

    @Test func aReadingWithNoWindowsIsTakenAgain() {
        let placement = makePlacement(chromium: false, frames: [],
                                      freshFrames: [FakeWindows.browserWindow])
        #expect(placement.answersOffscreen(Spot.aboveWindow))
    }

    @Test func plainFieldReadingsStandInTheCaretAndClearTheClassification() {
        let placement = makePlacement()
        begin(placement, at: 0, caret: Spot.edgeCorner)
        placement.compositionEnded(at: later(100))
        #expect(placement.isClassified)

        let caret = NSRect(x: 500, y: 600, width: 1, height: 20)
        let pastTheComposition = NSRect(x: 510, y: 600, width: 1, height: 20)
        for composition in 1...CompositionPlacement.plainRunToForget {
            begin(placement, at: composition * 1000, caret: caret)
            placement.judgeAnswerAfterWrite { pastTheComposition }
            #expect(placement.start == .substitute(caret))
            placement.compositionEnded(at: later(composition * 1000 + 100))
        }
        #expect(!placement.isClassified)
    }

    @Test func aCompositionThatTellsNothingLeavesTheRun() {
        let placement = makePlacement()
        begin(placement, at: 0, caret: Spot.edgeCorner)
        placement.compositionEnded(at: later(100))

        for composition in 1...(CompositionPlacement.plainRunToForget * 2) {
            begin(placement, at: composition * 1000, caret: Spot.bodyStart)
            placement.judgeAnswerAfterWrite { Spot.bodyStart }
            #expect(placement.start == .asked)
            placement.compositionEnded(at: later(composition * 1000 + 100))
        }
        #expect(placement.isClassified)
    }

    @Test func theCaretIsNotReadRightAfterACompositionEnds() {
        let placement = makePlacement(chromium: false)
        placement.compositionEnded(at: later(0))
        var reads = 0
        placement.compositionWillStart(at: later(100)) {
            reads += 1
            return Spot.bodyCaret
        }
        #expect(reads == 0)
        placement.compositionWillStart(at: later(200)) {
            reads += 1
            return Spot.bodyCaret
        }
        #expect(reads == 1)
    }

    @Test func onlyAWriteThatEmptiesACompositionEndsIt() {
        let placement = makePlacement(chromium: false)
        #expect(!placement.markedTextWritten("a"))
        #expect(placement.markedTextWritten(""))
        #expect(!placement.markedTextWritten(""))
    }

    /// The last character's offset, once asked before the write, keeps that
    /// answer; a rewrite resets every offset but index 0.
    @Test func theStartIsReckonedOnlyFromAnOffsetNotYetAsked() {
        let placement = makePlacement(chromium: false)
        begin(placement, at: 0)
        placement.judgeFirstAnswer(Spot.aboveWindow)
        #expect(placement.start == .unusable)

        let lastCharacter = NSRect(x: 620, y: 500, width: 1, height: 20)
        let reckoned = NSRect(x: 600, y: 500, width: 1, height: 20)
        var reads = 0
        placement.markedTextWritten("ab")
        placement.noteAsked(1)
        placement.reckonStart(text: "ab") { _ in
            reads += 1
            return (lastCharacter, reckoned)
        }
        #expect(reads == 0)
        #expect(placement.start == .unusable)

        placement.markedTextWritten("字詞")
        placement.reckonStart(text: "字詞") { offset in
            reads += 1
            #expect(offset == 1)
            return (lastCharacter, reckoned)
        }
        #expect(reads == 1)
        #expect(placement.start == .substitute(reckoned))
    }

    @Test func theFallbackStartIsATrustedStartInsideTheClientsWindows() {
        let placement = makePlacement()
        placement.placedStart(Spot.bodyStart)
        #expect(placement.fallbackStart == Spot.bodyStart)
        placement.placedStart(Spot.aboveWindow)
        #expect(placement.fallbackStart == nil)

        let unusable = makePlacement(chromium: false)
        begin(unusable, at: 0)
        unusable.judgeFirstAnswer(Spot.aboveWindow)
        unusable.placedStart(Spot.bodyStart)
        #expect(unusable.fallbackStart == nil)
    }

    /// Bundles laid out as Chrome and an Electron app, and a web app Chrome
    /// installed, known by its bundle identifier alone.
    @Test func browsersAndTheirInstalledWebAppsAreChromiumBrowsers() throws {
        let fileManager = FileManager.default
        let root = fileManager.temporaryDirectory
            .appendingPathComponent("CompositionPlacementTests-\(UUID().uuidString)")
        defer { try? fileManager.removeItem(at: root) }
        let prefix = "test.\(UUID().uuidString)"

        let browser = root.appendingPathComponent("Browser.app")
        try fileManager.createDirectory(
            at: browser.appendingPathComponent(
                "Contents/Frameworks/Browser Framework.framework/Helpers/Browser Helper (Renderer).app"),
            withIntermediateDirectories: true)

        let electron = root.appendingPathComponent("Electron.app")
        try fileManager.createDirectory(
            at: electron.appendingPathComponent("Contents/Frameworks/Electron Helper (Renderer).app"),
            withIntermediateDirectories: true)
        try fileManager.createDirectory(
            at: electron.appendingPathComponent("Contents/Frameworks/Electron Framework.framework/Helpers"),
            withIntermediateDirectories: true)

        let browserID = "\(prefix).browser"
        let locate = { (bundleID: String) in bundleID == browserID ? browser : nil }
        #expect(ClientWindows.isChromiumBrowser(bundleIdentifier: browserID, at: browser,
                                                locatingBrowser: locate))
        #expect(!ClientWindows.isChromiumBrowser(bundleIdentifier: "\(prefix).electron", at: electron,
                                                 locatingBrowser: locate))
        #expect(ClientWindows.isChromiumBrowser(
            bundleIdentifier: "\(browserID).app.mpnpojknpmmopombnjdcgaaiekajbnjb",
            at: root.appendingPathComponent("Unreadable.app"), locatingBrowser: locate))
        #expect(!ClientWindows.isChromiumBrowser(
            bundleIdentifier: "\(prefix).other.app.mpnpojknpmmopombnjdcgaaiekajbnjb",
            at: nil, locatingBrowser: locate))
    }
}
