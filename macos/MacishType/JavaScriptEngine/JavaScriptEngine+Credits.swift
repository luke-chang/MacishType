import Foundation
import OSLog

extension JavaScriptEngine.Manifest.Credit {
    nonisolated enum Target: Equatable {
        case web(URL)
        case file(URL)
    }

    /// Where `url` leads, a file by its canonical path. nil without one, or,
    /// logged, for one the contract refuses.
    nonisolated func target(in folder: URL) -> Target? {
        guard let url else { return nil }
        if let webURL = Self.webURL(url) { return .web(webURL) }
        if !JavaScriptEngine.hasRefusedCharacter(url),
           let path = try? JavaScriptEngine.vetFetchTarget(
               folder.appending(path: url), inFolder: JavaScriptEngine.canonicalPath(for: folder)) {
            let file = URL(fileURLWithPath: path)
            if file.pathExtension.lowercased() == "txt" { return .file(file) }
        }
        Logger.javaScriptEngine.error(
            "manifest credits url '\(url, privacy: .public)' ignored: neither an https URL nor a .txt file in the engine folder")
        return nil
    }

    /// Strict: by default `URL(string:)` encodes an invalid character, and
    /// then the escapes already there a second time.
    nonisolated private static func webURL(_ text: String) -> URL? {
        guard text.hasPrefix("https://"),
              let url = URL(string: text, encodingInvalidCharacters: false),
              url.host()?.isEmpty == false else { return nil }
        return url
    }
}
