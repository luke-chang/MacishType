import AppKit

/// The client's windows, as the placement rules read them.
protocol ClientWindowSource: AnyObject {
    var isChromiumBrowser: Bool { get }
    /// The client's on-screen windows; `fresh` asks for a reading not cached.
    func frames(fresh: Bool) -> [NSRect]
}

/// Judges where a composition starts for one input controller's client,
/// whose answers may come from a text input element kept offscreen, as
/// Google Docs keeps it until it catches up with the caret. IMKit keeps one
/// controller per client, and each index's first answer until the
/// composition ends.
final class CompositionPlacement {
    /// What index 0 of the live composition is good for.
    enum Start: Equatable {
        case unasked
        case asked
        /// Answered with the offscreen element, and nothing stands in for it yet.
        case unusable
        /// Index 0 is not the start; this rect stands in for it.
        case substitute(NSRect)
    }

    private(set) var start = Start.unasked

    // The live composition.

    /// The marked text as last written to the client.
    private var markedTextAtClient = ""
    /// UTF-16 offsets asked, whose first answers IMKit keeps.
    private var askedOffsets = Set<Int>()
    /// The caret read just before the composition started; nil when it could
    /// not be read cleanly.
    private var caretBefore: NSRect?
    /// A first composition begun at the top of a browser window, where the
    /// caret read before it may be the element clamped into a page that
    /// starts away from the window's edge (split view, vertical tabs).
    private var lateFirstComposition = false

    // The client.

    /// Non-nil once the client is classified as answering with the offscreen
    /// element: the run of compositions since that read like a plain field.
    private var plainRun: Int?
    private var probed = false
    /// A client applies a composition's end on its own time, so a caret read
    /// soon after one can still stand where the text used to be.
    private var lastCompositionEndAt: ContinuousClock.Instant?
    /// Where a composition's start was last placed, from an answer trusted.
    private var lastPlacedStart: NSRect?
    /// The last composition's first index-0 answer, and whether text has been
    /// committed since.
    private var previousFirstAnswer: NSRect?
    private var committedSincePreviousFirstAnswer = false

    private let windows: ClientWindowSource

    init(windows: ClientWindowSource) {
        self.windows = windows
    }

    var isClassified: Bool { plainRun != nil }
    /// The live composition is placed once the client has taken each write.
    var placesLate: Bool { isClassified || lateFirstComposition }

    /// This many compositions in a row that read like a plain field clear a
    /// classification. Ones that tell nothing do not count, or Docs in a
    /// split view, whose element shows no shape, would be cleared over and over.
    static let plainRunToForget = 5
    private static let compositionEndSettleTime = Duration.milliseconds(150)
    /// Sheets' cell editor answers its offscreen spot a few points in, and
    /// Chrome's split view sets each pane about 13 points in from the edge.
    private static let offscreenEdgeTolerance: CGFloat = 16
    /// Deep enough to cover a browser's tab strip, toolbar and bookmarks bar.
    /// Only a window well taller than this is tested against it: in a short
    /// panel every caret at the left edge would fall inside.
    private static let offscreenTopBand: CGFloat = 160
    /// A plain field answers past the composition by at least a narrow
    /// character; closer than this is one spot read twice.
    private static let plainFieldMinimumOffset: CGFloat = 3
    /// How far apart an answer and the caret can stand and still be one
    /// spot: Safari's differ by a point or two.
    private static let caretAgreementTolerance: CGFloat = 4

    // MARK: - Lifecycle

    /// Reads the caret through `readCaret` before a key's actions start a
    /// composition; with none alive, the query leaves nothing behind. The
    /// caret stands in for an index 0 that answers with the offscreen
    /// element. The first reading also classifies the client, and in a
    /// browser, one at the top of a window has its composition placed late.
    func compositionWillStart(at now: ContinuousClock.Instant = .now, readCaret: () -> NSRect) {
        guard markedTextAtClient.isEmpty else { return }
        caretBefore = nil
        if let lastCompositionEndAt,
           now - lastCompositionEndAt < Self.compositionEndSettleTime { return }
        let caret = readCaret()
        guard caret.origin != .zero else { return }
        caretBefore = caret
        guard !probed, !isClassified else { return }
        probed = true
        if answersOffscreen(caret) {
            plainRun = 0
        } else if windows.isChromiumBrowser, isAtWindowTop(caret) {
            lateFirstComposition = true
        }
    }

    /// Notes marked text written to the client; true when the write ended a
    /// composition.
    @discardableResult
    func markedTextWritten(_ text: String) -> Bool {
        let previous = markedTextAtClient
        markedTextAtClient = text
        if !text.isEmpty, !text.utf16.starts(with: previous.utf16) {
            // Anything but an append resets IMKit's answers past index 0.
            askedOffsets = askedOffsets.filter { $0 == 0 }
        }
        return text.isEmpty && !previous.isEmpty
    }

    /// A composition's end: IMKit forgets its answers.
    func compositionEnded(at now: ContinuousClock.Instant = .now) {
        start = .unasked
        caretBefore = nil
        lateFirstComposition = false
        askedOffsets = []
        markedTextAtClient = ""
        lastCompositionEndAt = now
    }

    func textCommitted() {
        committedSincePreviousFirstAnswer = true
    }

    /// A key passed to the client can move the caret back: Backspace, or
    /// Return in a field that clears itself, as a search or chat box does.
    func keyPassedToClient() {
        committedSincePreviousFirstAnswer = false
    }

    /// Notes an index asked in the live composition.
    func noteAsked(_ offset: Int) {
        if !markedTextAtClient.isEmpty { askedOffsets.insert(offset) }
    }

    /// Notes the start an update was placed at, for `fallbackStart`; none
    /// while index 0 is unusable, since its answer is the element.
    func placedStart(_ rect: NSRect) {
        guard rect.origin != .zero, start != .unusable else { return }
        lastPlacedStart = rect
    }

    // MARK: - Verdicts

    /// Whether an update anchored at `anchorIndex` waits for the client to
    /// take the write. A sound index 0 holds, but another index asked now
    /// would be answered before the write.
    func defersPlacement(anchorIndex: Int) -> Bool {
        switch start {
        case .unasked: return placesLate
        case .asked: return placesLate && anchorIndex > 0
        case .unusable: return true
        case .substitute: return false
        }
    }

    /// Judges a composition's first index-0 answer, asked before the write.
    /// Beyond the offscreen shapes, a Chromium browser's answer is the element
    /// when it stands apart from the caret read just before (a plain field
    /// answers both from one cached caret), or when it repeats the last
    /// composition's first answer at the top of a window although text was
    /// committed since (a caret moves with a commit). The caret read before
    /// then stands in, unless it agrees with that answer. With no position
    /// answered, the caret stands in and nothing is judged.
    func judgeFirstAnswer(_ answer: NSRect) {
        guard start == .unasked else { return }
        guard answer.origin != .zero else {
            start = usableCaretBefore().map { .substitute($0) } ?? .asked
            return
        }
        let repeated = committedSincePreviousFirstAnswer
            && previousFirstAnswer.map { Self.isSameSpot($0, answer) } == true
        previousFirstAnswer = answer
        committedSincePreviousFirstAnswer = false
        let isChromium = windows.isChromiumBrowser
        let offscreen = answersOffscreen(answer)
        let caret = offscreen || isChromium ? usableCaretBefore() : nil
        var verdict = Start.asked
        if offscreen {
            verdict = .unusable
        } else if isChromium, let caret, !Self.agrees(answer, caret) {
            verdict = .substitute(caret)
        } else if isChromium, repeated, isAtWindowTop(answer) {
            verdict = .unusable
        }
        if verdict != .asked {
            plainRun = 0
            // The last composition may have been placed at this very answer.
            if let last = lastPlacedStart, Self.agrees(last, answer) { lastPlacedStart = nil }
            if verdict == .unusable, let caret, !Self.agrees(caret, answer) {
                verdict = .substitute(caret)
            }
        }
        start = verdict
    }

    /// Judges index 0, read through `readStart` once the client has taken
    /// the write, and counts the composition toward the client's
    /// classification.
    func judgeAnswerAfterWrite(readStart: () -> NSRect) {
        guard start == .unasked else { return }
        let weighed = weighedAnswerAfterWrite(readStart())
        start = weighed.start
        noteComposition(sawOffscreen: weighed.sawOffscreen, plainField: weighed.plainField)
    }

    /// Reckons an unusable start back from the last character of `text`.
    /// `readLastCharacter` asks that offset after the write and returns its
    /// rect with the start reckoned from it; it is not called once the offset
    /// has been asked before the write, since IMKit keeps that answer.
    func reckonStart(text: String,
                     readLastCharacter: (_ offset: Int) -> (rect: NSRect, start: NSRect)) {
        guard start == .unusable, text.count >= 2 else { return }
        let offset = text.prefix(text.count - 1).utf16.count
        guard !askedOffsets.contains(offset) else { return }
        let reading = readLastCharacter(offset)
        guard reading.rect.origin != .zero, !answersOffscreen(reading.rect) else { return }
        start = .substitute(reading.start)
    }

    /// The start last placed, while it lies in one of the client's windows
    /// and is not the offscreen element.
    var fallbackStart: NSRect? {
        guard let lastPlacedStart,
              Self.isInside(lastPlacedStart, anyOf: windows.frames(fresh: false)),
              !answersOffscreen(lastPlacedStart)
        else { return nil }
        return lastPlacedStart
    }

    /// Whether `rect` is the offscreen element. A reading of the client's
    /// windows serves for a while; a verdict of offscreen, or a rect inside
    /// none of the windows read, stands only on a fresh reading.
    func answersOffscreen(_ rect: NSRect) -> Bool {
        guard rect.origin != .zero else { return false }
        let frames = windows.frames(fresh: false)
        let atEdge = windows.isChromiumBrowser
        if Self.isInside(rect, anyOf: frames),
           !Self.isOffscreenElementAnswer(rect, in: frames, atEdge: atEdge) {
            return false
        }
        return Self.isOffscreenElementAnswer(rect, in: windows.frames(fresh: true), atEdge: atEdge)
    }

    /// Weighs index 0 after the write against the caret read before. A plain
    /// Chromium field then answers the caret past the composition, so an
    /// answer right of the caret on its line marks one, and the caret is the
    /// start. `sawOffscreen`: either reading was the element, as a caret on
    /// another line than the start is.
    private func weighedAnswerAfterWrite(_ answer: NSRect)
        -> (start: Start, sawOffscreen: Bool, plainField: Bool) {
        let caret = usableCaretBefore()
        let caretOffscreen = caretBefore != nil && caret == nil
        if answersOffscreen(answer) {
            return (caret.map { .substitute($0) } ?? .unusable, true, false)
        }
        guard let caret else { return (.asked, caretOffscreen, false) }
        guard answer.origin != .zero else { return (.substitute(caret), false, false) }
        guard Self.isSameLine(answer, caret) else { return (.asked, true, false) }
        let plainField = answer.minX > caret.minX + Self.plainFieldMinimumOffset
        return (plainField ? .substitute(caret) : .asked, false, plainField)
    }

    /// An offscreen reading starts the run over, classifying a client not yet
    /// classified; a composition that read like a plain field extends it; one
    /// that tells nothing either way leaves it.
    private func noteComposition(sawOffscreen: Bool, plainField: Bool) {
        let next: Int
        if sawOffscreen {
            next = 0
        } else if let run = plainRun {
            next = plainField ? run + 1 : run
        } else {
            return
        }
        plainRun = next < Self.plainRunToForget ? next : nil
    }

    private func usableCaretBefore() -> NSRect? {
        caretBefore.flatMap { answersOffscreen($0) ? nil : $0 }
    }

    private func isAtWindowTop(_ rect: NSRect) -> Bool {
        windows.frames(fresh: false).contains { frame in
            rect.minX >= frame.minX && rect.minX <= frame.maxX && Self.isInTopBand(rect, of: frame)
        }
    }

    // MARK: - Geometry

    /// Safari reports the offscreen element above the window, inside none of
    /// the client's windows. Chromium clamps it into the page's top-left
    /// corner, caught in a browser (`atEdge`) at a window's left edge near
    /// its top, where elsewhere a real caret can sit. `frames` run front to
    /// back, and a rect inside one is weighed against the frontmost holding
    /// it, not a window behind.
    private static func isOffscreenElementAnswer(_ rect: NSRect, in frames: [NSRect],
                                                 atEdge: Bool) -> Bool {
        func isAtEdge(of frame: NSRect) -> Bool {
            atEdge && rect.minX - frame.minX <= offscreenEdgeTolerance && isInTopBand(rect, of: frame)
        }
        if let holder = frames.first(where: { isInside(rect, anyOf: [$0]) }) {
            return isAtEdge(of: holder)
        }
        return frames.contains { frame in
            guard rect.minX >= frame.minX - offscreenEdgeTolerance, rect.minX <= frame.maxX
            else { return false }
            return rect.minY >= frame.maxY || isAtEdge(of: frame)
        }
    }

    private static func isSameSpot(_ first: NSRect, _ second: NSRect) -> Bool {
        abs(first.minX - second.minX) <= 1 && abs(first.minY - second.minY) <= 1
    }

    private static func isSameLine(_ first: NSRect, _ second: NSRect) -> Bool {
        abs(first.midY - second.midY) < max(first.height, second.height) / 2
    }

    /// One spot read twice, as an answer and the caret agree.
    private static func agrees(_ first: NSRect, _ second: NSRect) -> Bool {
        isSameLine(first, second) && abs(first.minX - second.minX) <= caretAgreementTolerance
    }

    private static func isInside(_ rect: NSRect, anyOf frames: [NSRect]) -> Bool {
        frames.contains { $0.contains(NSPoint(x: rect.minX, y: rect.midY)) }
    }

    /// Near the top of a window, where a page begins below the browser's
    /// toolbars.
    private static func isInTopBand(_ rect: NSRect, of frame: NSRect) -> Bool {
        frame.height > offscreenTopBand * 2
            && rect.maxY <= frame.maxY && rect.maxY >= frame.maxY - offscreenTopBand
    }
}

/// The client's windows, read from the window server for the processes its
/// bundle identifier names; a client whose window another process owns has
/// none to read.
final class ClientWindows: ClientWindowSource {
    /// How long a reading serves. A window moved within it is caught by a
    /// later composition.
    private static let lifetime = Duration.seconds(1)
    /// A reading this recent is as good as a fresh one.
    private static let freshness = Duration.milliseconds(100)
    /// Whether an app is a Chromium browser, by bundle identifier.
    private static var chromiumBrowsers: [String: Bool] = [:]

    private let bundleIdentifier: () -> String?
    private var reading: (frames: [NSRect], readAt: ContinuousClock.Instant)?
    /// Looked up once: a controller keeps its client.
    private lazy var processes: (ids: Set<pid_t>, isChromiumBrowser: Bool) = {
        guard let bundleID = bundleIdentifier() else { return ([], false) }
        let apps = NSRunningApplication.runningApplications(withBundleIdentifier: bundleID)
        return (Set(apps.map(\.processIdentifier)),
                Self.isChromiumBrowser(bundleIdentifier: bundleID, at: apps.first?.bundleURL))
    }()

    init(bundleIdentifier: @escaping () -> String?) {
        self.bundleIdentifier = bundleIdentifier
    }

    var isChromiumBrowser: Bool { processes.isChromiumBrowser }

    func frames(fresh: Bool) -> [NSRect] {
        let now = ContinuousClock.now
        if let reading {
            let age = now - reading.readAt
            if age < Self.freshness || (!fresh && age < Self.lifetime) {
                return reading.frames
            }
        }
        let pids = processes.ids
        var frames: [NSRect] = []
        if !pids.isEmpty,
           let windows = CGWindowListCopyWindowInfo(
               [.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [NSDictionary],
           let primaryHeight = NSScreen.screens.first?.frame.height {
            frames = windows.compactMap { info -> NSRect? in
                guard let pid = info[kCGWindowOwnerPID as String] as? pid_t, pids.contains(pid),
                      let boundsInfo = info[kCGWindowBounds as String] as? NSDictionary,
                      let bounds = CGRect(dictionaryRepresentation: boundsInfo as CFDictionary)
                else { return nil }
                // Window-server bounds have a top-left origin on the primary screen.
                return NSRect(x: bounds.minX, y: primaryHeight - bounds.maxY,
                              width: bounds.width, height: bounds.height)
            }
        }
        reading = (frames, now)
        return frames
    }

    /// Chrome and its kind keep a renderer helper app in a framework's
    /// `Helpers`; Electron apps keep theirs beside their frameworks. A web app
    /// such a browser installed runs in a shim whose bundle identifier extends
    /// the browser's with `.app.`: the sandbox keeps the shim's own files out
    /// of reach.
    static func isChromiumBrowser(
        bundleIdentifier: String, at bundleURL: URL?,
        locatingBrowser: (String) -> URL? = { NSWorkspace.shared.urlForApplication(withBundleIdentifier: $0) }
    ) -> Bool {
        if let known = chromiumBrowsers[bundleIdentifier] { return known }
        var found = false
        if let bundleURL { found = hasRendererHelperInFramework(bundleURL) }
        if !found, let separator = bundleIdentifier.range(of: ".app.", options: .backwards),
           let browserURL = locatingBrowser(String(bundleIdentifier[..<separator.lowerBound])) {
            found = hasRendererHelperInFramework(browserURL)
        }
        chromiumBrowsers[bundleIdentifier] = found
        return found
    }

    private static func hasRendererHelperInFramework(_ bundleURL: URL) -> Bool {
        let fileManager = FileManager.default
        let frameworks = bundleURL.appendingPathComponent("Contents/Frameworks")
        let entries = (try? fileManager.contentsOfDirectory(atPath: frameworks.path)) ?? []
        return entries.contains { entry in
            guard entry.hasSuffix(".framework") else { return false }
            let helpers = frameworks.appendingPathComponent(entry).appendingPathComponent("Helpers")
            return ((try? fileManager.contentsOfDirectory(atPath: helpers.path)) ?? [])
                .contains { $0.hasSuffix("Helper (Renderer).app") }
        }
    }
}
