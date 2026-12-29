import Foundation
import JavaScriptCore
import Testing

/// `canonicalPath`/`isContained` gate whether entry, import, and fetch
/// paths stay inside the engine folder — the security boundary.
struct JavaScriptEnginePathTests {
    @Test func containmentRequiresAPathComponentBoundary() {
        let root = "/tmp/engine"
        #expect(JavaScriptEngine.isContained(
            url: URL(fileURLWithPath: "/tmp/engine/index.js"), in: root))
        #expect(JavaScriptEngine.isContained(
            url: URL(fileURLWithPath: "/tmp/engine"), in: root))  // the root itself
        // Sibling sharing the prefix string must not pass.
        #expect(!JavaScriptEngine.isContained(
            url: URL(fileURLWithPath: "/tmp/engine-evil/index.js"), in: root))
        #expect(!JavaScriptEngine.isContained(
            url: URL(fileURLWithPath: "/tmp/other/index.js"), in: root))
    }

    @Test func trailingSlashOnTheRootDoesNotDoubleUp() {
        #expect(JavaScriptEngine.isContained(
            url: URL(fileURLWithPath: "/tmp/engine/a.js"), in: "/tmp/engine/"))
        #expect(!JavaScriptEngine.isContained(
            url: URL(fileURLWithPath: "/tmp/engine-evil/a.js"), in: "/tmp/engine/"))
    }

    @Test func parentReferencesAreResolvedBeforeTheCheck() {
        let escape = URL(fileURLWithPath: "/tmp/engine/sub/../../outside/x.js")
        #expect(JavaScriptEngine.canonicalPath(for: escape) == "/tmp/outside/x.js")
        #expect(!JavaScriptEngine.isContained(url: escape, in: "/tmp/engine"))
    }

    private func makeDirectory(_ path: String, in base: URL) throws -> URL {
        let url = base.appendingPathComponent(path)
        try FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        return url
    }

    private func newTemporaryBase() -> URL {
        FileManager.default.temporaryDirectory.appendingPathComponent("path-test-\(UUID().uuidString)")
    }

    /// FSEvents reports the realpath form (`/private/var/...`).
    private func reportedForm(of url: URL) throws -> URL {
        URL(fileURLWithPath: try #require(
            url.resourceValues(forKeys: [.canonicalPathKey]).canonicalPath))
    }

    @Test func symlinkedPathsCanonicalizeToTheirTarget() throws {
        let base = newTemporaryBase()
        defer { try? FileManager.default.removeItem(at: base) }
        let real = try makeDirectory("real", in: base)
        let link = base.appendingPathComponent("link")
        try FileManager.default.createSymbolicLink(at: link, withDestinationURL: real)

        let viaLink = link.appendingPathComponent("file.js")
        let direct = real.appendingPathComponent("file.js")
        let nested = link.appendingPathComponent("sub/file.js")
        // Deletion events and a `_storage/` not created yet canonicalize while
        // missing, so the missing form has to match the existing one.
        let viaLinkBefore = JavaScriptEngine.canonicalPath(for: viaLink)
        let nestedBefore = JavaScriptEngine.canonicalPath(for: nested)
        try Data().write(to: direct)
        try Data().write(to: try makeDirectory("sub", in: real).appendingPathComponent("file.js"))
        #expect(viaLinkBefore == JavaScriptEngine.canonicalPath(for: viaLink))
        #expect(viaLinkBefore == JavaScriptEngine.canonicalPath(for: try reportedForm(of: direct)))
        #expect(nestedBefore == JavaScriptEngine.canonicalPath(for: nested))
        #expect(JavaScriptEngine.isContained(
            url: viaLink, in: JavaScriptEngine.canonicalPath(for: real)))
    }

    @Test func aChangedEntryCanonicalizesWithoutFollowingIt() throws {
        let base = newTemporaryBase()
        defer { try? FileManager.default.removeItem(at: base) }
        let engine = try makeDirectory("engine", in: base)
        try Data().write(to: engine.appendingPathComponent("real.json"))
        try FileManager.default.createSymbolicLink(
            atPath: engine.appendingPathComponent("link.json").path, withDestinationPath: "real.json")

        let reported = try reportedForm(of: engine).path
        func changed(_ name: String) -> String {
            JavaScriptEngine.canonicalPath(ofChangedEntry: reported + "/" + name)
        }
        for name in ["real.json", "gone.json"] {
            #expect(changed(name)
                == JavaScriptEngine.canonicalPath(for: engine.appendingPathComponent(name)))
        }
        // Named as itself, not as where it points.
        #expect(changed("link.json") == JavaScriptEngine.canonicalPath(for: engine) + "/link.json")
    }

    @Test func aSymlinkedEntryValidates() throws {
        let base = newTemporaryBase()
        defer { try? FileManager.default.removeItem(at: base) }
        let engine = try makeDirectory("engine", in: base)
        try Data().write(to: engine.appendingPathComponent("real.js"))
        try FileManager.default.createSymbolicLink(
            atPath: engine.appendingPathComponent("index.js").path, withDestinationPath: "real.js")
        #expect(JavaScriptEngine.validateEntry("index.js", in: engine) == nil)
        #expect(JavaScriptEngine.validateEntry("absent.js", in: engine) != nil)
    }

    @Test func aManifestIsAFileOrALinkToOneOfUpToOneMebibyte() throws {
        let base = newTemporaryBase()
        defer { try? FileManager.default.removeItem(at: base) }
        let engine = try makeDirectory("engine", in: base)
        let real = engine.appendingPathComponent("real.json")
        try FileManager.default.createSymbolicLink(
            at: engine.appendingPathComponent("manifest.json"), withDestinationURL: real)

        let limit = 1024 * 1024
        let content = Data(#"{"entry": "index.js"}"#.utf8)
        let full = content + Data(repeating: UInt8(ascii: " "), count: limit - content.count)
        try full.write(to: real)
        #expect(JavaScriptEngine.parseManifest(in: engine).manifest?.entry == "index.js")
        try (full + Data(" ".utf8)).write(to: real)
        #expect(JavaScriptEngine.parseManifest(in: engine).failure
            == "manifest.json unreadable: \(limit + 1) bytes is over the limit of \(limit)")
        try Data().write(to: real)
        let failure = try #require(JavaScriptEngine.parseManifest(in: engine).failure)
        #expect(failure.hasPrefix("manifest.json malformed: "))
    }

    /// macOS takes both characters in a file name, so the files are there to
    /// find: only the rule refuses them. `ModuleLoaderTests` covers imports.
    @MainActor
    @Test func backslashesAndColonsAreRefusedInEntryAndFetchPaths() throws {
        let base = newTemporaryBase()
        defer { try? FileManager.default.removeItem(at: base) }
        let folder = try makeDirectory("engine", in: base)
        for name in ["sub\\x.js", "x.js::$DATA"] {
            try Data().write(to: folder.appendingPathComponent(name))
            let failure = try #require(JavaScriptEngine.validateEntry(name, in: folder))
            #expect(failure.contains("backslash"))
        }

        let engine = FolderEngine(folder: folder)
        let context = try #require(JSContext())
        var rejections: [String] = []
        let record: @convention(block) (JSValue) -> Void = { rejections.append($0.toString()) }
        let reject = JavaScriptEngine.jsFunction(record, in: context)
        let resolve = try #require(context.evaluateScript("(() => {})"))
        for path in ["./sub\\x.js", "./x.js::$DATA",
                     "engine:///sub\\x.js", "engine:///sub%5Cx.js",
                     "engine:///x.js::$DATA", "engine:///x.js%3A%3A$DATA"] {
            engine.handleFetch(path: path, resolve: resolve, reject: reject)
        }
        #expect(rejections.count == 6)
        #expect(rejections.allSatisfy { $0.contains("fetch: backslash and colon") })
    }

    @Test func onlyRegularFilesInsideTheFolderAreFetchable() throws {
        let base = newTemporaryBase()
        defer { try? FileManager.default.removeItem(at: base) }
        let engine = try makeDirectory("engine", in: base)
        let outside = try makeDirectory("outside", in: base)
        try Data().write(to: engine.appendingPathComponent("real.json"))
        try Data().write(to: outside.appendingPathComponent("secret.json"))
        _ = try makeDirectory("folder.json", in: engine)
        let links = [
            "link.json": "real.json", "escape.json": "../outside/secret.json",
            "dangling.json": "nowhere.json", "loop.json": "loop.json",
        ]
        for (name, destination) in links {
            try FileManager.default.createSymbolicLink(
                atPath: engine.appendingPathComponent(name).path, withDestinationPath: destination)
        }

        let root = JavaScriptEngine.canonicalPath(for: engine)
        func vet(_ path: String) throws -> String {
            try JavaScriptEngine.vetFetchTarget(engine.appendingPathComponent(path), inFolder: root)
        }
        let candidates = ["real.json", "link.json", "escape.json", "dangling.json", "loop.json",
                          "folder.json", "absent.json", "real.json/x.json"]
        #expect(candidates.filter { (try? vet($0)) != nil } == ["real.json", "link.json"])

        #expect(try vet("link.json") == JavaScriptEngine.canonicalPath(
            for: engine.appendingPathComponent("real.json")))
        #expect(throws: JavaScriptEngine.FetchRefusal.escapesFolder) { try vet("escape.json") }
        // Missing, but outside: the escape is what gets reported.
        #expect(throws: JavaScriptEngine.FetchRefusal.escapesFolder) {
            try vet("../outside/absent.json")
        }
        #expect(throws: JavaScriptEngine.FetchRefusal.unresolvableLink) { try vet("dangling.json") }
        #expect(throws: JavaScriptEngine.FetchRefusal.unresolvableLink) { try vet("loop.json") }
        #expect(throws: JavaScriptEngine.FetchRefusal.notRegularFile) { try vet("folder.json") }
        #expect(throws: CocoaError.self) { try vet("absent.json") }
    }

    @Test func aBodyReadVetsTheFetchedFileAgain() throws {
        let base = newTemporaryBase()
        defer { try? FileManager.default.removeItem(at: base) }
        let engine = try makeDirectory("engine", in: base)
        let fetched = engine.appendingPathComponent("table.json")
        try Data("table".utf8).write(to: fetched)
        let file = JavaScriptEngine.FetchedFile(
            url: fetched, rootPath: JavaScriptEngine.canonicalPath(for: engine), path: "./table.json")
        #expect(try file.read() == Data("table".utf8))

        let secret = try makeDirectory("outside", in: base).appendingPathComponent("table.json")
        try Data("secret".utf8).write(to: secret)
        try FileManager.default.removeItem(at: fetched)
        try FileManager.default.createSymbolicLink(at: fetched, withDestinationURL: secret)
        #expect(throws: JavaScriptEngine.FetchRefusal.escapesFolder) { try file.read() }
        #expect(file.failureMessage(JavaScriptEngine.FetchRefusal.escapesFolder)
            == "Body read failed: path './table.json' escapes engine folder")
    }

    @Test func aDotDotClimbOutIsSeenWithoutTheDisk() {
        #expect(JavaScriptEngine.climbsOutOfFolder("../x.json"))
        #expect(JavaScriptEngine.climbsOutOfFolder("a/../../x.json"))
        #expect(JavaScriptEngine.climbsOutOfFolder("./../engine/x.json"))
        #expect(!JavaScriptEngine.climbsOutOfFolder("a/../x.json"))
        #expect(!JavaScriptEngine.climbsOutOfFolder("a/./b//x.json"))
        #expect(!JavaScriptEngine.climbsOutOfFolder("..x/y..json"))
    }

    @Test func parentReferencesInMissingPathsFollowSymlinks() throws {
        let base = newTemporaryBase()
        defer { try? FileManager.default.removeItem(at: base) }
        let engine = try makeDirectory("engine", in: base)
        try FileManager.default.createSymbolicLink(
            at: engine.appendingPathComponent("link"),
            withDestinationURL: try makeDirectory("outside/a/b", in: base))
        // The OS resolves `link/..` to outside/a, where the missing x.js would land.
        let escape = engine.appendingPathComponent("link/../x.js")
        #expect(!JavaScriptEngine.isContained(
            url: escape, in: JavaScriptEngine.canonicalPath(for: engine)))
    }

    @MainActor
    @Test(.timeLimit(.minutes(1)))
    func everyRecoveredFetchTargetIsWatchedFromThenOn() async throws {
        let base = newTemporaryBase()
        defer { try? FileManager.default.removeItem(at: base) }
        let folder = try makeDirectory("engine", in: base)
        let engine = FolderEngine(folder: folder)
        var passes = engine.passes.makeAsyncIterator()
        let targets = ["a.json", "b.json", "c.json"].map { folder.appendingPathComponent($0) }
        targets.forEach(engine.recordFailedFetch)
        engine.recheckFailedFetchTargets()
        #expect(await passes.next() == [])

        for target in targets.prefix(2) {
            try Data().write(to: target)
        }
        engine.recheckFailedFetchTargets()
        #expect(await passes.next() == Array(targets.prefix(2)))
        #expect(engine.loadedFilePaths
            == Set(targets.prefix(2).map { JavaScriptEngine.canonicalPath(for: $0) }))
        engine.recheckFailedFetchTargets()
        #expect(await passes.next() == [])
        #expect(!engine.outstandingAtLastPass)
    }

    @MainActor
    @Test(.timeLimit(.minutes(1)))
    func aPassOutAtTeardownLandsOnNothing() async throws {
        let base = newTemporaryBase()
        defer { try? FileManager.default.removeItem(at: base) }
        let folder = try makeDirectory("engine", in: base)
        let engine = FolderEngine(folder: folder)
        var passes = engine.passes.makeAsyncIterator()
        let target = folder.appendingPathComponent("a.json")
        try Data().write(to: target)
        engine.recordFailedFetch(target)

        engine.recheckFailedFetchTargets()
        engine.unload()
        #expect(await passes.next() == [])
        #expect(engine.loadedFilePaths.isEmpty)
        // The next load may name another folder.
        #expect(engine.cachedEngineFolderRoot == nil)

        engine.recordFailedFetch(target)
        engine.recheckFailedFetchTargets()
        #expect(await passes.next() == [target])
    }

    @MainActor
    @Test(.timeLimit(.minutes(1)))
    func aPassFromAnEarlierLoadDoesNotHoldUpTheNextOne() async throws {
        let base = newTemporaryBase()
        defer { try? FileManager.default.removeItem(at: base) }
        let folder = try makeDirectory("engine", in: base)
        let engine = FolderEngine(folder: folder)
        var passes = engine.passes.makeAsyncIterator()
        let target = folder.appendingPathComponent("a.json")
        try Data().write(to: target)
        engine.recordFailedFetch(target)

        engine.recheckFailedFetchTargets()
        engine.unload()
        engine.recordFailedFetch(target)
        engine.recheckFailedFetchTargets()
        let landed = [await passes.next(), await passes.next()]
        #expect(Set(landed) == [[], [target]])
    }

    @MainActor
    @Test(.timeLimit(.minutes(1)))
    func requestsDuringAPassFoldIntoOneRerun() async throws {
        let base = newTemporaryBase()
        defer { try? FileManager.default.removeItem(at: base) }
        let folder = try makeDirectory("engine", in: base)
        let engine = FolderEngine(folder: folder)
        var passes = engine.passes.makeAsyncIterator()
        engine.recordFailedFetch(folder.appendingPathComponent("a.json"))

        for _ in 0..<3 {
            engine.recheckFailedFetchTargets()
        }
        #expect(await passes.next() == [])
        #expect(await passes.next() == [])
        #expect(!engine.outstandingAtLastPass)
    }

    /// The fetch that failed never got its file, whatever the engine has
    /// fetched since.
    @MainActor
    @Test(.timeLimit(.minutes(1)))
    func aFailedPathRecoversEvenWhenItsFileIsLoaded() async throws {
        let base = newTemporaryBase()
        defer { try? FileManager.default.removeItem(at: base) }
        let folder = try makeDirectory("engine", in: base)
        let engine = FolderEngine(folder: folder)
        var passes = engine.passes.makeAsyncIterator()
        let loaded = folder.appendingPathComponent("a.json")
        let linked = folder.appendingPathComponent("b.json")
        [loaded, linked].forEach(engine.recordFailedFetch)
        try Data().write(to: loaded)
        try FileManager.default.createSymbolicLink(at: linked, withDestinationURL: loaded)
        // A later fetch of a.json found it.
        engine.recordLoadedFile(canonicalPath: JavaScriptEngine.canonicalPath(for: loaded))

        engine.recheckFailedFetchTargets()
        #expect(await passes.next() == [loaded, linked])
    }
}

/// `JavaScriptEngine` is abstract; this one has only a folder.
final class FolderEngine: JavaScriptEngine {
    let folder: URL
    /// What each pass recovered, in the order the passes landed.
    let (passes, landed) = AsyncStream.makeStream(of: [URL].self)
    /// Whether another pass was still out when the latest one landed.
    private(set) var outstandingAtLastPass = false

    init(folder: URL) {
        self.folder = folder
        super.init()
    }

    override var engineID: String { "StubFolder" }
    override var engineFolderURL: URL? { folder }

    override func fetchRecheckFinished(recovered: [URL]) {
        outstandingAtLastPass = hasFetchRechecksOutstanding
        landed.yield(recovered)
    }
}
