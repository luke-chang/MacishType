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
    }
}
