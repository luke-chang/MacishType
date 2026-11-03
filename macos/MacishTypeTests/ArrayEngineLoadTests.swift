import Testing

/// The test bundle stages no code tables, so Array's main table can't be read.
@MainActor
struct ArrayEngineLoadTests {
    @Test func anUnreadableMainTableLeavesTheEngineUnloaded() {
        let engine = ArrayEngine()
        engine.load()
        defer { engine.unload() }
        #expect(!engine.isLoaded)
    }

    @Test func anUnreadableMainTableFailsTheCodeLookup() async {
        let engine = ArrayEngine()
        defer { engine.endReverseLookup() }
        #expect(await engine.prepareReverseLookup() == false)
        #expect(engine.reverseLookupFailed)
    }
}
