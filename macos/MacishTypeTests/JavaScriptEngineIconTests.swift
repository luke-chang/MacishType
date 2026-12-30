import AppKit
import Foundation
import Testing

struct JavaScriptEngineIconTests {
    private static let svg = """
        <svg xmlns="http://www.w3.org/2000/svg" width="16" height="16"><path d="M0 0H16V16H0Z"/></svg>
        """

    private func withFolder(_ body: (URL) throws -> Void) throws {
        let folder = FileManager.default.temporaryDirectory
            .appending(path: "JavaScriptEngineIconTests-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: folder) }
        try body(folder)
    }

    private func write(_ text: String, to url: URL) throws {
        try Data(text.utf8).write(to: url)
    }

    @Test func symbolicIconWinsAndIsATemplate() throws {
        try withFolder { folder in
            #expect(JavaScriptEngine.loadIcon(named: nil, in: folder) == nil)
            try write(Self.svg, to: folder.appending(path: "icon.svg"))
            #expect(JavaScriptEngine.loadIcon(named: nil, in: folder)?.isTemplate == false)
            try write(Self.svg, to: folder.appending(path: "icon-symbolic.svg"))
            #expect(JavaScriptEngine.loadIcon(named: nil, in: folder)?.isTemplate == true)
        }
    }

    @Test func declaredNameReplacesTheDefault() throws {
        try withFolder { folder in
            try write(Self.svg, to: folder.appending(path: "icon.svg"))
            try write(Self.svg, to: folder.appending(path: "logo.svg"))
            #expect(JavaScriptEngine.loadIcon(named: "logo", in: folder) != nil)
            #expect(JavaScriptEngine.loadIcon(named: "missing", in: folder) == nil)
        }
    }

    @Test func iconOutsideTheFolderIsRefused() throws {
        try withFolder { parent in
            let folder = parent.appending(path: "engine")
            try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
            try write(Self.svg, to: parent.appending(path: "outside.svg"))
            #expect(JavaScriptEngine.loadIcon(named: "../outside", in: folder) == nil)
            try FileManager.default.createSymbolicLink(
                at: folder.appending(path: "icon.svg"),
                withDestinationURL: parent.appending(path: "outside.svg"))
            #expect(JavaScriptEngine.loadIcon(named: nil, in: folder) == nil)
        }
    }

    @Test func unusableIconFallsThroughToTheNext() throws {
        try withFolder { folder in
            try write("not an image", to: folder.appending(path: "icon-symbolic.svg"))
            #expect(JavaScriptEngine.loadIcon(named: nil, in: folder) == nil)
            try write(Self.svg, to: folder.appending(path: "icon.svg"))
            #expect(JavaScriptEngine.loadIcon(named: nil, in: folder)?.isTemplate == false)
        }
    }
}
