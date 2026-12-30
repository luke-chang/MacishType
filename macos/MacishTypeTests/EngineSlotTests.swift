import AppKit
import Foundation
import Testing

@MainActor
struct EngineSlotTests {
    @Test func aSuggestedFolderGoesToTheSlotThatHasIt() {
        let index = JSExternalEngine.slotIndex(
            forSuggestedFolder: "/engines/b", among: [nil, "/engines/a", "/engines/b"])
        #expect(index == 2)
    }

    @Test func aNewFolderGoesToTheFirstEmptySlot() {
        let index = JSExternalEngine.slotIndex(
            forSuggestedFolder: "/engines/c", among: ["/engines/a", nil, nil])
        #expect(index == 1)
    }

    @Test func aNewFolderReplacesTheFirstSlotWhenAllAreTaken() {
        let index = JSExternalEngine.slotIndex(
            forSuggestedFolder: "/engines/d", among: ["/engines/a", "/engines/b", "/engines/c"])
        #expect(index == 0)
        #expect(JSExternalEngine.slotIndex(forSuggestedFolder: "/engines/d", among: []) == nil)
    }

    /// What lets two folder links in a row land in two slots: the second one
    /// looks for an empty slot only after the first one's folder is in place.
    @Test func aPickerWaitsForTheOneBeforeIt() async {
        var events: [String] = []
        await withCheckedContinuation { finished in
            SecurityScopedBookmark.queuePick {
                events.append("first opens")
                try? await Task.sleep(for: .milliseconds(20))
                events.append("first is done")
            }
            SecurityScopedBookmark.queuePick {
                events.append("second opens")
                finished.resume()
            }
        }
        #expect(events == ["first opens", "first is done", "second opens"])
    }

    /// Stores a pick of `file`, or of the folder itself, in a new folder that
    /// holds a CIN table and a JS engine's manifest.
    private func withPicked(
        _ file: String? = nil, bookmark: String, _ body: () async throws -> Void
    ) async throws {
        let folder = FileManager.default.temporaryDirectory.appending(path: UUID().uuidString)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: folder) }
        try "%cname 測試\n%chardef begin\na 一\n%chardef end\n"
            .write(to: folder.appending(path: "table.cin"), atomically: true, encoding: .utf8)
        try #"{"entry": "index.js", "name": "Sample"}"#
            .write(to: folder.appending(path: "manifest.json"), atomically: true, encoding: .utf8)

        let picked = file.map { folder.appending(path: $0) } ?? folder
        let key = "\(bookmark)_bookmarkData"
        UserDefaults.standard.set(try picked.bookmarkData(options: .withSecurityScope), forKey: key)
        defer { UserDefaults.standard.removeObject(forKey: key) }
        try await body()
    }

    @Test func aSlotReadsItsNameWithoutLoading() async throws {
        try await withPicked("table.cin", bookmark: "CINExternal97_tableFile") {
            let engine = CINExternalEngine(engineID: "CINExternal97")
            #expect(engine.isConfigured)
            #expect(engine.externalDisplayName == nil)
            await engine.refreshExternalDisplayName()
            #expect(engine.externalDisplayName == "測試")
            // A table kept outside a load would miss later edits.
            #expect(engine.table == nil)
        }
        try await withPicked(bookmark: "JSExternal97_engineFolder") {
            let engine = JSExternalEngine(engineID: "JSExternal97")
            await engine.refreshExternalDisplayName()
            #expect(engine.externalDisplayName == "Sample")
            #expect(!engine.isLoaded)
        }
    }

    /// What keeps a renamed folder from being loaded in a second slot.
    @Test func aPickIsFoundWhereItWasMoved() async throws {
        try await withPicked(bookmark: "JSExternal99_engineFolder") {
            let bookmark = SecurityScopedBookmark(identifier: "JSExternal99_engineFolder")
            let folder = try #require(bookmark.url)
            #expect(await bookmark.currentPath() == InputEngine.canonicalPath(for: folder))

            let moved = folder.deletingLastPathComponent().appending(path: UUID().uuidString)
            try FileManager.default.moveItem(at: folder, to: moved)
            defer { try? FileManager.default.removeItem(at: moved) }
            #expect(await bookmark.currentPath() == InputEngine.canonicalPath(for: moved))

            bookmark.clear()
            #expect(await bookmark.currentPath() == nil)
        }
    }

    /// What keeps a volume that doesn't answer from holding up every picker.
    @Test func aReadThatHangsIsGivenUp() async {
        #expect(await SecurityScopedBookmark.answer(within: 5) { "path" } == "path")
        #expect(await SecurityScopedBookmark.answer(within: 5) { String?.none } == nil)

        let start = ContinuousClock.now
        let late = await SecurityScopedBookmark.answer(within: 0.1) {
            Thread.sleep(forTimeInterval: 3)
            return "path"
        }
        #expect(late == nil)
        #expect(ContinuousClock.now - start < .seconds(2))
    }

    @Test func aSidebarRowFollowsItsSlot() async throws {
        try await withPicked("table.cin", bookmark: "CINExternal98_tableFile") {
            let engine = CINExternalEngine(engineID: "CINExternal98")
            try await expectRow(of: engine, bookmark: engine.fileBookmark, named: "CIN (測試)")
        }
        try await withPicked(bookmark: "JSExternal98_engineFolder") {
            let engine = JSExternalEngine(engineID: "JSExternal98")
            try await expectRow(of: engine, bookmark: engine.folderBookmark, named: "JS (Sample)")
        }
    }

    /// The row takes the source's name once read, and goes gray when the
    /// source is cleared.
    private func expectRow(
        of engine: InputEngine, bookmark: SecurityScopedBookmark, named name: String
    ) async throws {
        let sidebar = SidebarListViewController(items: [
            SettingsSidebarItem(icon: NSImage(), engine: engine)
        ])
        sidebar.select(id: nil)
        let table = try #require((sidebar.view as? NSScrollView)?.documentView as? NSTableView)
        let cell = try #require(table.view(atColumn: 0, row: 0, makeIfNecessary: true) as? NSTableCellView)
        let label = try #require(cell.textField)
        #expect(label.stringValue == engine.engineID)
        #expect(label.textColor == .labelColor)

        try await waitUntil { label.stringValue == name }
        #expect(cell.imageView?.contentTintColor == nil)

        bookmark.clear()
        try await waitUntil { label.stringValue == engine.engineID }
        #expect(label.textColor == .secondaryLabelColor)
        #expect(cell.imageView?.contentTintColor == .secondaryLabelColor)
    }

    private func waitUntil(_ condition: () -> Bool) async throws {
        for _ in 0..<200 where !condition() {
            try await Task.sleep(for: .milliseconds(10))
        }
        #expect(condition())
    }

    @Test func aWindowTitleShowsTheSourceNameInPlaceOfTheNumber() {
        #expect(InputEngine.windowTitle(modeName: "JS 1", slotKindName: "JS", sourceName: nil) == "JS 1")
        #expect(InputEngine.windowTitle(modeName: "JS 1", slotKindName: "JS", sourceName: "行列") == "JS (行列)")
        #expect(InputEngine.windowTitle(modeName: "CIN 3", slotKindName: "CIN", sourceName: "Dayi") == "CIN (Dayi)")
        // An engine that is not a slot keeps its input mode's name.
        #expect(InputEngine.windowTitle(modeName: "行列", slotKindName: nil, sourceName: nil) == "行列")
        #expect(InputEngine.windowTitle(modeName: "行列", slotKindName: nil, sourceName: "Array") == "行列")
    }
}
