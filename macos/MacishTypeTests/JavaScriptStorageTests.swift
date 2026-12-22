import Foundation
import Testing

struct JavaScriptStorageTests {
    private func makeRoot() -> URL {
        FileManager.default.temporaryDirectory
            .appendingPathComponent("storage-test-\(UUID().uuidString)")
    }

    private func makeStorage() -> (storage: JavaScriptStorage, root: URL) {
        let root = makeRoot()
        return (JavaScriptStorage(rootURL: root), root)
    }

    // MARK: Filename encoding

    @Test func encodedKeysRoundTripThroughFilenames() throws {
        for key in ["simple", "UPPER", "中文鍵", "a b/c?d#e", "under_dash-.0"] {
            let encoded = try #require(JavaScriptStorage.encodeKey(key))
            let filename = JavaScriptStorage.filenamePrefix + encoded
            #expect(JavaScriptStorage.decodeFilename(filename) == key)
        }
    }

    /// Keys are case-sensitive but the default APFS volume is not, so
    /// uppercase must leave the safe set and percent-encode.
    @Test func caseDistinctKeysMapToCaseDistinctFilenames() throws {
        let upper = try #require(JavaScriptStorage.encodeKey("Key"))
        let lower = try #require(JavaScriptStorage.encodeKey("key"))
        #expect(upper.lowercased() != lower.lowercased())
        #expect(upper.contains("%"))
    }

    @Test func foreignFilenamesDecodeToNothing() {
        #expect(JavaScriptStorage.decodeFilename("other.txt") == nil)
        #expect(JavaScriptStorage.decodeFilename(".localStorage_x") == nil)
        #expect(JavaScriptStorage.decodeFilename("localStorage_%41") == "A")
    }

    // MARK: CRUD

    @Test func setThenGetRoundTripsValues() throws {
        let (storage, root) = makeStorage()
        defer { try? FileManager.default.removeItem(at: root) }
        guard case .written(let url) = try storage.setItem("鍵 A/B", "值\n二行") else {
            Issue.record("expected the write to land")
            return
        }
        #expect(url.lastPathComponent.hasPrefix(JavaScriptStorage.filenamePrefix))
        #expect(FileManager.default.fileExists(atPath: url.path))
        #expect(try storage.getItem("鍵 A/B") == "值\n二行")
    }

    @Test func missingKeyReadsAsNilWithoutCreatingTheRoot() throws {
        let (storage, root) = makeStorage()
        #expect(try storage.getItem("absent") == nil)
        #expect(!FileManager.default.fileExists(atPath: root.path))
    }

    @Test func removeItemReportsWhetherAnythingWasRemoved() throws {
        let (storage, root) = makeStorage()
        defer { try? FileManager.default.removeItem(at: root) }
        try storage.setItem("k", "v")
        #expect(try storage.removeItem("k") != nil)
        #expect(try storage.getItem("k") == nil)
        #expect(try storage.removeItem("k") == nil)
    }

    @Test func filesHoldingNoKeyAreNeitherListedNorCleared() throws {
        let (storage, root) = makeStorage()
        defer { try? FileManager.default.removeItem(at: root) }
        try storage.setItem("a", "1")
        try storage.setItem("b", "2")
        // Under the prefix but not as a key encodes: a byte left raw, one
        // escaped for no reason, lowercase hex, an escape cut short, and bytes
        // that are not UTF-8.
        let foreign = [
            "localStorage_userName", "localStorage_%6Fwn", "localStorage_cache%2ev1",
            "localStorage_%4", "localStorage_%FF", "other.txt",
        ]
        for name in foreign {
            try Data("keep".utf8).write(to: root.appendingPathComponent(name))
        }

        #expect(storage.keys() == ["a", "b"])
        #expect(storage.clear().count == 2)
        #expect(storage.keys().isEmpty)
        let left = try FileManager.default.contentsOfDirectory(atPath: root.path)
        #expect(Set(left) == Set(foreign))
    }

    @Test func keysAreSortedAndDecodedFromFilenames() throws {
        let (storage, root) = makeStorage()
        defer { try? FileManager.default.removeItem(at: root) }
        for key in ["b", "a", "C"] { try storage.setItem(key, "x") }
        #expect(storage.keys() == ["C", "a", "b"])
    }

    @Test func emptyDirectoryBehavesAsEmptyStorage() {
        let (storage, _) = makeStorage()
        #expect(storage.keys().isEmpty)
        #expect(storage.clear().isEmpty)
    }

    // MARK: Root creation

    @Test func hostNamedRootIsMadeWithItsParents() throws {
        let base = makeRoot()
        defer { try? FileManager.default.removeItem(at: base) }
        let storage = JavaScriptStorage(
            rootURL: base.appendingPathComponent("support/engine"))
        try storage.setItem("k", "v")
        #expect(try storage.getItem("k") == "v")
    }

    @Test func rootInEngineFolderIsMadeAloneAndReused() throws {
        let engineFolder = makeRoot()
        defer { try? FileManager.default.removeItem(at: engineFolder) }
        try FileManager.default.createDirectory(
            at: engineFolder, withIntermediateDirectories: false)
        let storage = JavaScriptStorage(
            rootURL: engineFolder.appendingPathComponent("_storage"),
            isInEngineFolder: true)
        try storage.setItem("a", "1")
        try storage.setItem("b", "2")
        #expect(storage.keys() == ["a", "b"])
    }

    @Test func writeDoesNotBringBackARemovedEngineFolder() throws {
        let engineFolder = makeRoot()
        defer { try? FileManager.default.removeItem(at: engineFolder) }
        let storage = JavaScriptStorage(
            rootURL: engineFolder.appendingPathComponent("_storage"),
            isInEngineFolder: true)
        #expect(try storage.setItem("k", "v") == .engineFolderGone)
        #expect(!FileManager.default.fileExists(atPath: engineFolder.path))
    }

    // MARK: Limits

    @Test func emptyKeyThrows() {
        let (storage, _) = makeStorage()
        let error = #expect(throws: JavaScriptStorageError.self) {
            try storage.getItem("")
        }
        guard case .emptyKey = error else {
            Issue.record("expected emptyKey, got \(String(describing: error))")
            return
        }
    }

    @Test func encodedKeyLengthIsCappedAtTheLimit() throws {
        let (storage, root) = makeStorage()
        defer { try? FileManager.default.removeItem(at: root) }
        let limit = JavaScriptStorage.maxEncodedKeyByteCount
        try storage.setItem(String(repeating: "k", count: limit), "ok")

        let error = #expect(throws: JavaScriptStorageError.self) {
            try storage.setItem(String(repeating: "k", count: limit + 1), "x")
        }
        guard case .keyTooLong = error else {
            Issue.record("expected keyTooLong, got \(String(describing: error))")
            return
        }
    }

    @Test func oversizedValuesAreRejected() {
        let (storage, _) = makeStorage()
        let oversized = String(repeating: "v", count: JavaScriptStorage.maxValueByteCount + 1)
        let error = #expect(throws: JavaScriptStorageError.self) {
            try storage.setItem("k", oversized)
        }
        guard case .valueTooLarge = error else {
            Issue.record("expected valueTooLarge, got \(String(describing: error))")
            return
        }
    }
}
