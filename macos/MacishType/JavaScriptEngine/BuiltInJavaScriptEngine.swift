import Foundation

/// One of the repo's JS engines, which the build copies into the bundle's
/// `Engines/<engineID>/` folder and declares an input mode for.
final class BuiltInJavaScriptEngine: JavaScriptEngine {
    private let id: String

    init(engineID: String) {
        id = engineID
        super.init()
    }

    override var engineID: String { id }

    override var engineFolderURL: URL? {
        Bundle.main.resourceURL?.appending(path: "Engines/\(id)", directoryHint: .isDirectory)
    }
}
