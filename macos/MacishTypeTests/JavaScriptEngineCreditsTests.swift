import Foundation
import Testing

/// The `url` cases are `check_credits`' in jshost/tests/RunContractTests.py.
struct JavaScriptEngineCreditsTests {
    private typealias Credit = JavaScriptEngine.Manifest.Credit

    private func withEngineFolder(_ body: (URL) throws -> Void) throws {
        let parent = FileManager.default.temporaryDirectory
            .appending(path: "JavaScriptEngineCreditsTests-\(UUID().uuidString)")
        let folder = parent.appending(path: "engine")
        try FileManager.default.createDirectory(
            at: folder.appending(path: "sub"), withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: parent) }
        for path in ["TERMS.txt", "sub/Upper.TXT", "index.js", "../outside.txt"] {
            try Data("Terms\n".utf8).write(to: folder.appending(path: path))
        }
        try body(folder)
    }

    private func target(_ url: String, in folder: URL) throws -> Credit.Target? {
        let json = try JSONEncoder().encode(["name": "Table", "license": "Terms", "url": url])
        return try JSONDecoder().decode(Credit.self, from: json).target(in: folder)
    }

    @Test func httpsURLsOpenInTheBrowser() throws {
        let folder = URL(filePath: "/engine")
        let url = try #require(URL(string: "https://example.com/a%20b?c=d#e"))
        #expect(try target(url.absoluteString, in: folder) == .web(url))
        for refused in ["https://", "https://example.com/a b", "https://example.com/\"",
                        "https://example.com/\u{5B57}", "https://example.com/a%20b[1]",
                        "http://example.com/", "file:///etc/hosts"] {
            #expect(try target(refused, in: folder) == nil, "\(refused)")
        }
    }

    @Test func textFilesResolveInsideTheFolder() throws {
        try withEngineFolder { folder in
            for (url, name) in [("TERMS.txt", "TERMS.txt"), ("./sub/../sub/Upper.TXT", "Upper.TXT")] {
                guard case .file(let file) = try target(url, in: folder) else {
                    Issue.record("\(url) has no target")
                    continue
                }
                #expect(file.lastPathComponent == name)
            }
            for refused in ["", "../outside.txt", "missing.txt", "sub", "index.js",
                            "index.js\0.txt", "C:/Windows/win.ini", "sub\\Upper.TXT"] {
                #expect(try target(refused, in: folder) == nil, "\(refused.debugDescription)")
            }
        }
    }

    @Test func aLinkIsJudgedByTheFileItLeadsTo() throws {
        try withEngineFolder { folder in
            for (link, destination) in [("out.txt", "../outside.txt"), ("code.txt", "index.js")] {
                try FileManager.default.createSymbolicLink(
                    atPath: folder.appending(path: link).path, withDestinationPath: destination)
                #expect(try target(link, in: folder) == nil, "\(link)")
            }
        }
    }
}
