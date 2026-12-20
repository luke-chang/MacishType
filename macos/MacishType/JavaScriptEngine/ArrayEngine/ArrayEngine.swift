import Foundation

/// Array: the repo's array30 JS engine, which Stage Engine Resources
/// copies into the bundle's `Array/` folder.
final class ArrayEngine: JavaScriptEngine {
    static let shared = ArrayEngine()
    override var engineID: String { "Array" }

    override var engineFolderURL: URL? {
        Bundle.main.resourceURL?.appending(path: engineID, directoryHint: .isDirectory)
    }
}
