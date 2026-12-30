import Cocoa

/// Stands in for the icon of an engine that has none.
enum EngineBadge {
    private static let canvas: CGFloat = 16
    private static let cornerRadius: CGFloat = 3.5
    private static let sideMargin: CGFloat = 1

    /// A template drawn as `Scripts/GenerateIcon.swift` draws the menu bar
    /// icons: a rounded square with the text knocked out. Text too long for a
    /// square widens it.
    static func image(for text: String) -> NSImage {
        let fontSize = canvas * (text.count > 1 ? 0.55 : 0.75)
        let attributes: [NSAttributedString.Key: Any] = [
            .font: NSFont.systemFont(ofSize: fontSize, weight: .medium),
            // Without it the CJK font follows the system language.
            NSAttributedString.Key(kCTLanguageAttributeName as String): "zh-Hant",
        ]
        let textSize = text.size(withAttributes: attributes)
        let size = NSSize(width: max(canvas, ceil(textSize.width + 2 * sideMargin)), height: canvas)
        let image = NSImage(size: size, flipped: false) { rect in
            guard let context = NSGraphicsContext.current?.cgContext else { return false }
            // The knockout must not reach what the image is drawn over.
            context.beginTransparencyLayer(auxiliaryInfo: nil)
            NSColor.black.setFill()
            NSBezierPath(roundedRect: rect, xRadius: cornerRadius, yRadius: cornerRadius).fill()
            context.setBlendMode(.destinationOut)
            text.draw(at: NSPoint(x: rect.midX - textSize.width / 2, y: rect.midY - textSize.height / 2),
                      withAttributes: attributes)
            context.endTransparencyLayer()
            return true
        }
        image.isTemplate = true
        return image
    }

    /// The first CJK glyph, or the first two Latin letters (one when a CJK
    /// glyph follows). ASCII digits, spaces and punctuation are passed over; nil
    /// when the name has nothing else.
    nonisolated static func shortened(_ name: String) -> String? {
        let letters = name.unicodeScalars.filter { !$0.isASCII || $0.properties.isAlphabetic }
        let firstTwo = letters.prefix(2)
        let short = String(firstTwo.allSatisfy(\.isASCII) ? firstTwo : letters.prefix(1))
        return short.isEmpty ? nil : short
    }
}
