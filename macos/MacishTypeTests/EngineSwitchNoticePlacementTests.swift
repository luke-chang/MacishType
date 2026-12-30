import Foundation
import Testing

/// The indicator's spots are ones measured on macOS 27 for the same carets.
struct EngineSwitchNoticePlacementTests {
    private let bounds = NSRect(x: 0, y: 90, width: 1920, height: 1080)
    private let size = NSSize(width: 30, height: 23)

    private func notice(caretX: CGFloat = 605, caretY: CGFloat, hasIndicator: Bool = true) -> NSRect {
        let caret = NSRect(x: caretX, y: caretY, width: 1, height: 17)
        return NSRect(
            origin: EngineSwitchNoticePlacement.origin(
                for: size, caret: caret, in: bounds, hasIndicator: hasIndicator),
            size: size)
    }

    @Test func goesUnderTheIndicator() {
        let indicator = NSRect(x: 590, y: 573, width: 30, height: 23)
        #expect(notice(caretY: 600) == NSRect(x: 590, y: indicator.minY - 4 - 23, width: 30, height: 23))
    }

    @Test func goesAboveTheCaretWhenOnlyTheIndicatorFitsBelow() {
        // The last caret with room for both, and the first without.
        #expect(notice(caretY: 146).minY == 92)
        #expect(notice(caretY: 145).minY == 166)
        #expect(notice(caretY: 119).minY == 140)
    }

    @Test func goesAboveTheIndicatorWhenThatIsAbove() {
        let indicator = NSRect(x: 590, y: 139, width: 30, height: 23)
        #expect(notice(caretY: 118).minY == indicator.maxY + 4)
        // Behind the Dock, the indicator stops short of it.
        let stopped = NSRect(x: 590, y: 92, width: 30, height: 23)
        #expect(notice(caretY: 10).minY == stopped.maxY + 4)
    }

    @Test func takesTheIndicatorsPlaceWhenThereIsNone() {
        #expect(notice(caretY: 600, hasIndicator: false) == NSRect(x: 590, y: 573, width: 30, height: 23))
        #expect(notice(caretY: 119, hasIndicator: false).minY == 92)
        #expect(notice(caretY: 118, hasIndicator: false).minY == 139)
        #expect(notice(caretY: 10, hasIndicator: false).minY == 92)
    }

    @Test func onlyAShortWindowAtTheIndicatorsSpotIsTheIndicator() {
        func isFound(_ window: NSRect, caretY: CGFloat = 600) -> Bool {
            let caret = NSRect(x: 605, y: caretY, width: 1, height: 17)
            return EngineSwitchNoticePlacement.hasIndicator(among: [window], caret: caret, in: bounds)
        }
        let measured = NSRect(x: 563, y: 546, width: 84, height: 77)
        #expect(isFound(measured))
        // Listing six input sources.
        #expect(isFound(NSRect(x: 413, y: 543, width: 384, height: 83)))
        #expect(isFound(NSRect(x: 563, y: 112, width: 84, height: 77), caretY: 118))
        #expect(!isFound(measured.offsetBy(dx: 100, dy: 0)))
        #expect(!isFound(NSRect(x: 400, y: 400, width: 800, height: 600)))
    }

    @Test func keepsTheIndicatorsMarginAtTheEdges() {
        #expect(notice(caretX: 3, caretY: 600).minX == 2)
        #expect(notice(caretX: 1916, caretY: 600).maxX == 1918)
        #expect(notice(caretY: 1300).maxY == 1168)
    }
}
