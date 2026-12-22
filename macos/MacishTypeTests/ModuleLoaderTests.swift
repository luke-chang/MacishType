import Foundation
import JavaScriptCore
import Testing

/// Loads real module graphs through `ModuleLoader`, without the host bridges.
@MainActor
struct ModuleLoaderTests {
    /// Runs `entry` as the engine's index.js next to `files`. `log(x)` in any
    /// of them adds to `logged`; `failure` is why the load was rejected.
    private func load(
        _ entry: String, files: [String: String]
    ) throws -> (logged: [String], failure: String?) {
        let folder = FileManager.default.temporaryDirectory
            .appendingPathComponent("module-test-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: folder) }
        for (path, source) in files {
            let url = folder.appendingPathComponent(path)
            try FileManager.default.createDirectory(
                at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            try Data(source.utf8).write(to: url)
        }

        let engine = FolderEngine(folder: folder)
        engine.virtualMachine = JSVirtualMachine()
        let context = try #require(JSContext(virtualMachine: engine.virtualMachine))
        let loader = ModuleLoader(owner: engine)
        context.moduleLoaderDelegate = loader

        var logged: [String] = []
        let log: @convention(block) (JSValue) -> Void = { logged.append($0.toString()) }
        context.setObject(log, forKeyedSubscript: "log" as NSString)

        let url = JavaScriptEngine.syntheticURL(forRelativePath: "index.js")
        engine.moduleSourceByIdentifier[url.absoluteString] = (entry, url)
        let script = try JSScript(
            of: .module, withSource: entry, andSourceURL: url, andBytecodeCache: nil,
            in: engine.virtualMachine)
        var failure: String?
        let onRejected: @convention(block) (JSValue) -> Void = { failure = $0.toString() }
        withExtendedLifetime(loader) {
            _ = context.evaluateJSScript(script)?.invokeMethod(
                "catch", withArguments: [JavaScriptEngine.jsFunction(onRejected, in: context)])
        }
        return (logged, failure)
    }

    @Test(arguments: [
        ("import './sub\\\\x.js';", "backslash and colon"),
        ("import './sub%5Cx.js';", "backslash and colon"),
        ("import './x.js::$DATA';", "backslash and colon"),
        ("import './x.js%3A%3A$DATA';", "backslash and colon"),
    ])
    func aFailedImportSaysWhy(entry: String, reason: String) throws {
        let result = try load(
            entry + "log('ran');",
            files: ["x.js": "export const a = 1;"])
        let failure = try #require(result.failure)
        #expect(failure.contains(reason))
        #expect(result.logged.isEmpty)
    }
}
