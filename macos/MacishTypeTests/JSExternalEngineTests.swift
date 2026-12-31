import Foundation
import Testing

struct JSExternalEngineTests {
    @Test func onlyTheJavaScriptModesResolveToAnExternalEngine() {
        #expect(JSExternalEngine.isExternalSuffix("JSExternal"))
        #expect(JSExternalEngine.isExternalSuffix("JSExternal1A2B3C4D"))
        for suffix in ["Array", "JSExternal.x", "JSExternal_x", "JSExternal行", "XJSExternal"] {
            #expect(!JSExternalEngine.isExternalSuffix(suffix))
        }
    }

    @MainActor @Test func eachModeKeepsAnEngineOfItsOwn() {
        let first = JSExternalEngine.instance(forSuffix: "JSExternalTestA")
        let second = JSExternalEngine.instance(forSuffix: "JSExternalTestB")
        #expect(first != nil && first === JSExternalEngine.instance(forSuffix: "JSExternalTestA"))
        #expect(first !== second)
        #expect(first?.engineID == "JSExternalTestA")
    }

    /// Settings and the folder bookmark of the single JS slot are stored under
    /// this ID, from before there could be more than one engine.
    @MainActor @Test func theOriginalModeKeepsItsStorageKeys() throws {
        let engine = try #require(JSExternalEngine.instance(forSuffix: JSExternalEngine.baseSuffix))
        #expect(engine.engineID == "JSExternal")
        #expect(engine.folderBookmark.identifier == "JSExternal_engineFolder")
        #expect(!engine.folderBookmark.isFixed)
    }

    @Test func theLabelFitsAMenuIcon() {
        #expect(JSExternalEngine.shortLabel("行", name: "Array") == "行")
        #expect(JSExternalEngine.shortLabel("行列", name: "Array") == "行")
        #expect(JSExternalEngine.shortLabel("CIN", name: "Array") == "CI")
        #expect(JSExternalEngine.shortLabel(" ", name: "Array") == "Ar")
        #expect(JSExternalEngine.shortLabel(nil, name: "注音") == "注")
    }

    @MainActor @Test func aFixedFolderNeedsNoStoredBookmark() {
        let folder = URL(filePath: "/tmp/engine")
        let bookmark = SecurityScopedBookmark(identifier: "CompanionBundleTests", fixedURL: folder)
        #expect(bookmark.isFixed)
        #expect(bookmark.acquire() == folder)
        bookmark.release()
        #expect(!SecurityScopedBookmark(identifier: "CompanionBundleTests").isFixed)
    }
}
