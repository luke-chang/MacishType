#!/usr/bin/env swift

import AppKit

// MARK: - Argument parsing

let args = Array(CommandLine.arguments.dropFirst())

guard let character = args.first else {
    let script = URL(fileURLWithPath: CommandLine.arguments[0]).lastPathComponent
    print("""
    Usage: swift \(script) <character> [output_path]
           swift \(script) <character> <output.svg>

    Generate a menu bar icon TIFF for macOS input methods, or the same badge
    as a symbolic SVG for a JavaScript engine or a Linux desktop panel.
    The icon is a rounded rectangle with the character cut out as transparent.

    Arguments:
      character    One CJK character or up to two Latin letters (e.g. "注", "MT")
      output_path  Relative path under MacishType/ without extension (default: "Resources/MenuIcon")
      output.svg   Path of the SVG, relative to the current directory; name it
                   *-symbolic.svg so that it is recolored to its surroundings

    Output:
      MacishType/<output_path>.tiff (multi-image TIFF with 1x and 2x)

    Examples:
      swift \(script) 注
      swift \(script) C CINEngine/CINExternalEngine/Resources/CINMenuIcon
      swift \(script) 例 engines/example/icon-symbolic.svg
    """)
    exit(1)
}

let outputPath = args.count >= 2 ? args[1] : "Resources/MenuIcon"
let outputName = URL(fileURLWithPath: outputPath).lastPathComponent

// MARK: - Path resolution

let scriptDir = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
let projectDir = scriptDir.deletingLastPathComponent()
let outputDir = projectDir.appendingPathComponent("MacishType")
    .appendingPathComponent(URL(fileURLWithPath: outputPath).deletingLastPathComponent().relativePath).path

// MARK: - Icon generation

func generateIcon(size: Int, scale: Int, text: String, outputPath: String) {
    let pointSize = size
    let pixelSize = size * scale

    let rep = NSBitmapImageRep(
        bitmapDataPlanes: nil,
        pixelsWide: pixelSize,
        pixelsHigh: pixelSize,
        bitsPerSample: 8,
        samplesPerPixel: 2,
        hasAlpha: true,
        isPlanar: false,
        colorSpaceName: .deviceWhite,
        bytesPerRow: 0,
        bitsPerPixel: 0
    )!

    NSGraphicsContext.saveGraphicsState()
    let context = NSGraphicsContext(bitmapImageRep: rep)!
    NSGraphicsContext.current = context

    let cgContext = context.cgContext
    cgContext.scaleBy(x: CGFloat(scale), y: CGFloat(scale))

    // Transparent background
    cgContext.clear(CGRect(x: 0, y: 0, width: pointSize, height: pointSize))

    let bounds = CGRect(x: 0, y: 0, width: CGFloat(pointSize), height: CGFloat(pointSize))
    let cornerRadius: CGFloat = 3.5
    let path = NSBezierPath(roundedRect: bounds, xRadius: cornerRadius, yRadius: cornerRadius)

    // Fill rounded rectangle with black at full alpha
    NSColor(white: 0, alpha: 1).setFill()
    path.fill()

    // Subtract text from the alpha channel using .destinationOut blend mode
    // Stroke centers become transparent, anti-aliased edges become semi-transparent
    cgContext.saveGState()
    path.addClip()
    cgContext.setBlendMode(.destinationOut)

    let fontScale: CGFloat = text.count > 1 ? 0.55 : 0.75
    let fontSize = CGFloat(pointSize) * fontScale
    let font = NSFont.systemFont(ofSize: fontSize, weight: .medium)

    let style = NSMutableParagraphStyle()
    style.alignment = .center

    let attributes: [NSAttributedString.Key: Any] = [
        .font: font,
        .foregroundColor: NSColor(white: 0, alpha: 1),
        .paragraphStyle: style,
    ]

    let string = text as NSString
    let textSize = string.size(withAttributes: attributes)
    let textRect = CGRect(
        x: 0,
        y: (CGFloat(pointSize) - textSize.height) / 2,
        width: CGFloat(pointSize),
        height: textSize.height
    )
    string.draw(in: textRect, withAttributes: attributes)

    cgContext.restoreGState()
    NSGraphicsContext.restoreGraphicsState()

    let tiffData = rep.tiffRepresentation!
    try! tiffData.write(to: URL(fileURLWithPath: outputPath))
}

// MARK: - SVG generation

/// The text's outline on a 16 pt canvas, y axis down: centered on its advance
/// horizontally and on its ink vertically.
func badgeOutline(of text: String, canvas: CGFloat) -> CGPath {
    let fontSize = canvas * (text.count > 1 ? 0.55 : 0.75)
    let line = CTLineCreateWithAttributedString(NSAttributedString(string: text, attributes: [
        .font: NSFont.systemFont(ofSize: fontSize, weight: .medium),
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

if outputPath.hasSuffix(".svg") {
    do {
        try generateSVG(text: character, outputPath: outputPath)
    } catch {
        print("error: \(error.localizedDescription)")
        exit(1)
    }
    print("Generated: \(outputPath)")
    exit(0)
}

let tmpDir = "/tmp/macishtype_icons"
try! FileManager.default.createDirectory(atPath: tmpDir, withIntermediateDirectories: true)

let path1x = "\(tmpDir)/\(outputName)_1x.tiff"
let path2x = "\(tmpDir)/\(outputName)_2x.tiff"
generateIcon(size: 16, scale: 1, text: character, outputPath: path1x)
generateIcon(size: 16, scale: 2, text: character, outputPath: path2x)

// Set 2x DPI to 144
let sips = Process()
sips.executableURL = URL(fileURLWithPath: "/usr/bin/sips")
sips.arguments = ["-s", "dpiWidth", "144", "-s", "dpiHeight", "144", path2x]
sips.standardOutput = FileHandle.nullDevice
sips.standardError = FileHandle.nullDevice
try! sips.run()
sips.waitUntilExit()

// Merge into single multi-image TIFF
let finalPath = "\(outputDir)/\(outputName).tiff"
let tiffutil = Process()
tiffutil.executableURL = URL(fileURLWithPath: "/usr/bin/tiffutil")
tiffutil.arguments = ["-cathidpicheck", path1x, path2x, "-out", finalPath]
tiffutil.standardOutput = FileHandle.nullDevice
tiffutil.standardError = FileHandle.nullDevice
try! tiffutil.run()
tiffutil.waitUntilExit()

print("Generated: \(finalPath)")
