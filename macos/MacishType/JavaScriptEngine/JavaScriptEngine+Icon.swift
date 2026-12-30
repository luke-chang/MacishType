import Cocoa
import OSLog

extension JavaScriptEngine {
    nonisolated private static let symbolicIconSuffix = "-symbolic.svg"
    nonisolated private static let iconSuffixes = [symbolicIconSuffix, ".svg", ".png"]
    nonisolated private static let iconMaxBytes = 1024 * 1024

    /// The first of the icon's variants that loads. The symbolic one is a
    /// template, for the caller to tint.
    nonisolated static func loadIcon(named declaredName: String?, in folder: URL) -> NSImage? {
        let baseName = declaredName ?? "icon"
        guard !hasRefusedCharacter(baseName) else { return nil }
        let rootPath = canonicalPath(for: folder)
        for suffix in iconSuffixes {
            let url = folder.appending(path: baseName + suffix)
            guard let path = try? vetFetchTarget(url, inFolder: rootPath) else { continue }
            do {
                let bytes = try [UInt8](contentsOf: URL(fileURLWithPath: path), maxSize: iconMaxBytes)
                if let image = NSImage(data: Data(bytes)), image.isValid {
                    image.isTemplate = suffix == symbolicIconSuffix
                    return image
                }
                Logger.javaScriptEngine.error("icon is not an image: \(path, privacy: .public)")
            } catch {
                Logger.javaScriptEngine.error(
                    "icon unreadable: \(path, privacy: .public): \(String(describing: error), privacy: .public)")
            }
        }
        return nil
    }
}
