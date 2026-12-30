#!/usr/bin/env swift

import AppKit

// MARK: - Argument parsing

let args = Array(CommandLine.arguments.dropFirst())

guard args.count == 2, args[1].hasSuffix(".svg") else {
    let script = URL(fileURLWithPath: CommandLine.arguments[0]).lastPathComponent
    print("""
    Usage: swift \(script) <character> <output.svg>

    Generate a symbolic SVG badge for an input method's menu bar icon, a
    JavaScript engine or a Linux desktop panel: a rounded rectangle with the
    character cut out as transparent. The macOS build turns every
    *-symbolic.svg among the app's resources into the TIFF the system reads.

    Arguments:
      character    One CJK character or up to two Latin letters (e.g. "注", "MT")
      output.svg   Path of the SVG, relative to the current directory; name it
                   *-symbolic.svg so that it is recolored to its surroundings

    Examples:
      swift \(script) MT MacishType/Resources/MenuIcon-symbolic.svg
      swift \(script) 例 ../engines/example/icon-symbolic.svg
    """)
    exit(1)
}

let character = args[0]
let outputPath = args[1]

// MARK: - SVG generation

/// The text's outline on a 16 pt canvas, y axis down: centered on its advance
/// horizontally and on its ink vertically. Two letters are set smaller, so
/// they take a heavier weight to match a CJK glyph's strokes.
func badgeOutline(of text: String, canvas: CGFloat) -> CGPath {
    let isPair = text.count > 1
    let fontSize = canvas * (isPair ? 0.55 : 0.75)
    let line = CTLineCreateWithAttributedString(NSAttributedString(string: text, attributes: [
        .font: NSFont.systemFont(ofSize: fontSize, weight: isPair ? .semibold : .medium),
        // Without it the CJK font follows the system language.
        NSAttributedString.Key(kCTLanguageAttributeName as String): "zh-Hant",
    ]))

    let outline = CGMutablePath()
    for run in CTLineGetGlyphRuns(line) as! [CTRun] {
        let attributes = CTRunGetAttributes(run) as NSDictionary
        let font = attributes[kCTFontAttributeName] as! CTFont
        let count = CTRunGetGlyphCount(run)
        var glyphs = [CGGlyph](repeating: 0, count: count)
        var positions = [CGPoint](repeating: .zero, count: count)
        CTRunGetGlyphs(run, CFRange(), &glyphs)
        CTRunGetPositions(run, CFRange(), &positions)
        for (glyph, position) in zip(glyphs, positions) {
            guard let path = CTFontCreatePathForGlyph(font, glyph, nil) else { continue }
            outline.addPath(path, transform: CGAffineTransform(translationX: position.x, y: position.y))
        }
    }

    let advance = CTLineGetTypographicBounds(line, nil, nil, nil)
    var transform = CGAffineTransform(
        a: 1, b: 0, c: 0, d: -1,
        tx: (canvas - advance) / 2, ty: canvas / 2 + outline.boundingBoxOfPath.midY)
    // The strokes of a glyph overlap, which an even-odd fill would turn into
    // holes.
    return outline.normalized(using: .winding).copy(using: &transform)!
}

func svgPathData(_ path: CGPath) -> String {
    func format(_ value: CGFloat) -> String {
        let text = String(format: "%.3f", value)
        return text == "-0.000" ? "0.000" : text
    }
    func pair(_ point: CGPoint) -> String { "\(format(point.x)) \(format(point.y))" }

    var data = ""
    var current = CGPoint.zero

    func addLine(to end: CGPoint) {
        let sameX = format(end.x) == format(current.x)
        let sameY = format(end.y) == format(current.y)
        if sameX && sameY { return }
        data += sameX ? "V\(format(end.y))" : sameY ? "H\(format(end.x))" : "L\(pair(end))"
    }
    /// The system fonts write straight edges as curves too.
    func isStraight(_ controls: [CGPoint], to end: CGPoint) -> Bool {
        let chord = CGVector(dx: end.x - current.x, dy: end.y - current.y)
        let length = hypot(chord.dx, chord.dy)
        return controls.allSatisfy { control in
            let offset = CGVector(dx: control.x - current.x, dy: control.y - current.y)
            guard length > 0.0005 else { return hypot(offset.dx, offset.dy) < 0.0005 }
            return abs(chord.dx * offset.dy - chord.dy * offset.dx) / length < 0.0005
        }
    }

    path.applyWithBlock { pointer in
        let element = pointer.pointee
        let points = element.points
        switch element.type {
        case .moveToPoint:
            data += "M\(pair(points[0]))"
            current = points[0]
        case .addLineToPoint:
            addLine(to: points[0])
            current = points[0]
        case .addQuadCurveToPoint:
            if isStraight([points[0]], to: points[1]) {
                addLine(to: points[1])
            } else {
                data += "Q\(pair(points[0])) \(pair(points[1]))"
            }
            current = points[1]
        case .addCurveToPoint:
            if isStraight([points[0], points[1]], to: points[2]) {
                addLine(to: points[2])
            } else {
                data += "C\(pair(points[0])) \(pair(points[1])) \(pair(points[2]))"
            }
            current = points[2]
        case .closeSubpath:
            data += "Z"
        @unknown default:
            break
        }
    }
    return data
}

/// One even-odd path holds the rectangle and the glyphs, so the knockout is a
/// hole in the geometry: GTK and GNOME recolor a symbolic icon by overriding
/// every fill, which a mask would not survive. The stylesheet and class follow
/// KDE's recoloring convention.
func generateSVG(text: String, outputPath: String) throws {
    let rectangle = "M 3.5 0 H 12.5 A 3.5 3.5 0 0 1 16 3.5 V 12.5 A 3.5 3.5 0 0 1 12.5 16 "
        + "H 3.5 A 3.5 3.5 0 0 1 0 12.5 V 3.5 A 3.5 3.5 0 0 1 3.5 0 Z"
    let svg = """
    <svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16">
      <defs>
        <style type="text/css" id="current-color-scheme">.ColorScheme-Text{color:#232629;}</style>
      </defs>
      <path class="ColorScheme-Text" fill="currentColor" fill-rule="evenodd"
            d="\(rectangle) \(svgPathData(badgeOutline(of: text, canvas: 16)))"/>
    </svg>

    """
    try svg.write(toFile: outputPath, atomically: true, encoding: .utf8)
}

// MARK: - Main

do {
    try generateSVG(text: character, outputPath: outputPath)
} catch {
    print("error: \(error.localizedDescription)")
    exit(1)
}
print("Generated: \(outputPath)")
