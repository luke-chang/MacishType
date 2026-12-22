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
    ) throws -> (logged: [String], failure: String?, engine: FolderEngine) {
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
        return (logged, failure, engine)
    }

    @Test func aRootImportSharesTheModuleARelativeOneLoads() throws {
        let result = try load(
            """
            import made, { count, bump } from "/lib/util.js";
            import { count as same } from "./lib/util.js";
            bump();
            log([made, count, same].join());
            """,
            files: ["lib/util.js": """
                import { name } from "./name.js";
                log(import.meta.url);
                export let count = 0;
                export const bump = () => { count++; };
                export default name;
                """,
                "lib/name.js": "export const name = 'util';"])
        #expect(result.failure == nil)
        #expect(result.logged == ["engine:///lib/util.js", "util,1,1"])
        #expect(result.engine.loadedFilePaths.count == 2)
    }

    @Test func rootImportsRunInOrderAndOnce() throws {
        let result = try load(
            """
            import "./a.js"; import "/b.js"; import "./c.js"; import "./b.js"; import "/b.js";
            log("entry");
            """,
            files: ["a.js": "log('a');", "b.js": "import '/d.js'; log('b'); export default 1;",
                    "c.js": "import '/d.js'; log('c');", "d.js": "log('d');"])
        #expect(result.failure == nil)
        #expect(result.logged == ["a", "d", "b", "c", "entry"])
    }

    @Test func rootImportsReachACycleAndANonASCIIPath() throws {
        let result = try load(
            "import a from '/中 文/a.js'; log(a());",
            files: ["中 文/a.js": "import b from '/中 文/b.js'; export default function a() { return 'a' + b(); }",
                    "中 文/b.js": "import a from './a.js'; export default () => 'b' + typeof a;"])
        #expect(result.failure == nil)
        #expect(result.logged == ["abfunction"])
    }

    @Test func dynamicImportsAreRefused() throws {
        let result = try load(
            """
            import "./a.js";
            for (const load of [() => import("./b.js"), () => import("/b.js"), () => import("/a.js")]) {
              load().then(() => log("loaded"), (error) => log(error.message));
            }
            """,
            files: ["a.js": "export const a = 1;", "b.js": "export const b = 1;"])
        #expect(result.failure == nil)
        #expect(result.logged == Array(repeating: "dynamic import() is not supported", count: 3))
    }

    @Test(arguments: [
        ("import missing from '/x.js';", "default"),
        ("import { missing } from '/x.js';", "missing"),
        ("import '/absent.js';", "file module load failed"),
        ("import '/broken.js';", "SyntaxError"),
        ("import './sub\\\\x.js';", "backslash and colon"),
        ("import './sub%5Cx.js';", "backslash and colon"),
        ("import './x.js::$DATA';", "backslash and colon"),
        ("import './x.js%3A%3A$DATA';", "backslash and colon"),
        ("import '/C:/x.js';", "backslash and colon"),
        ("import '/sub%5Cx.js';", "backslash and colon"),
        ("import '//host/x.js';", "unknown module"),
    ])
    func aFailedImportSaysWhy(entry: String, reason: String) throws {
        let result = try load(
            entry + "log('ran');",
            files: ["x.js": "export const a = 1;", "broken.js": "let let = ;"])
        let failure = try #require(result.failure)
        #expect(failure.contains(reason))
        #expect(result.logged.isEmpty)
    }

    @Test(arguments: [
        ("export default class {}", true),
        ("const x = 1; export { x as default };", true),
        ("export { default } from './y.js';", true),
        ("export * as default from './y.js';", true),
        ("import y from './y.js'; export default y // tail", true),
        ("export default await 1;", true),
        ("export const a = 1;", false),
        ("export * from './y.js';", false),
        ("switch (1) { default: } // export default 1", false),
        ("export const s = `export default 1`, r = /export default/;", false),
    ])
    func aDefaultExportIsFoundInTheSyntax(source: String, expected: Bool) {
        #expect(ModuleSyntax.hasDefaultExport(source) == expected)
    }

    /// Running it would never return.
    @Test(.timeLimit(.minutes(1)))
    func lookingForADefaultExportRunsNothing() {
        #expect(ModuleSyntax.hasDefaultExport("for (;;) {} export default 1;"))
        #expect(!ModuleSyntax.hasDefaultExport("for (;;) {}"))
    }
}
