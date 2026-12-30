import AppKit
import Foundation
import Testing

struct EngineBadgeTests {
    // MARK: Text

    @Test(arguments: [
        ("行列", "行"), ("Array", "Ar"), ("A行列", "A"), ("行A", "行"),
        ("30 行列", "行"), ("X 2 Y", "XY"), ("Q", "Q"), ("123", nil), ("", nil),
    ])
    func namesShortenToAGlyphOrTwoLetters(name: String, expected: String?) {
        #expect(EngineBadge.shortened(name) == expected)
    }

    // MARK: Drawn icon

    private func alpha(of image: NSImage) throws -> (_ x: Int, _ y: Int) -> CGFloat {
        let rep = try #require(NSBitmapImageRep(
            bitmapDataPlanes: nil, pixelsWide: Int(image.size.width) * 4, pixelsHigh: Int(image.size.height) * 4,
            bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
            colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0))
        rep.size = image.size
        NSGraphicsContext.saveGraphicsState()
        defer { NSGraphicsContext.restoreGraphicsState() }
        NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
        image.draw(in: NSRect(origin: .zero, size: image.size))
        return { rep.colorAt(x: $0, y: $1)?.alphaComponent ?? -1 }
    }

    @Test func textIsKnockedOutOfARoundedSquare() throws {
        let image = EngineBadge.image(for: "I")
        #expect(image.isTemplate)
        #expect(image.size == NSSize(width: 16, height: 16))
        let alpha = try alpha(of: image)
        #expect(alpha(0, 0) == 0)
        #expect(alpha(4, 32) == 1)
        #expect(alpha(32, 32) == 0)
    }

    @Test func onlyLongTextWidensTheSquare() {
        #expect(EngineBadge.image(for: "Ar").size.width == 16)
        #expect(EngineBadge.image(for: "行列").size.width > 16)
        #expect(EngineBadge.image(for: "行列").size.height == 16)
    }
}
