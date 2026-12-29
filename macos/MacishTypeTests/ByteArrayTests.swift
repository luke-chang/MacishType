import Foundation
import Testing

struct ByteArrayTests {
    private func temporaryURL() -> URL {
        FileManager.default.temporaryDirectory.appendingPathComponent("bytes-test-\(UUID().uuidString)")
    }

    @Test func readsTheWholeFile() throws {
        let url = temporaryURL()
        let content = Array("一\nab\n".utf8)
        try Data(content).write(to: url)
        defer { try? FileManager.default.removeItem(at: url) }
        #expect(try [UInt8](contentsOf: url) == content)
    }

    @Test func readsAnEmptyFile() throws {
        let url = temporaryURL()
        try Data().write(to: url)
        defer { try? FileManager.default.removeItem(at: url) }
        #expect(try [UInt8](contentsOf: url).isEmpty)
    }

    @Test func aMissingFileThrowsTheReason() {
        let error = #expect(throws: FileReadError.self) { _ = try [UInt8](contentsOf: temporaryURL()) }
        #expect(error?.description == String(cString: strerror(ENOENT)))
    }

    @Test func aFileOverTheLimitThrows() throws {
        let url = temporaryURL()
        try Data("abc".utf8).write(to: url)
        defer { try? FileManager.default.removeItem(at: url) }
        #expect(try [UInt8](contentsOf: url, maxSize: 3).count == 3)
        #expect(throws: FileReadError.self) { try [UInt8](contentsOf: url, maxSize: 2) }
    }

    /// The time limit catches an open that waits for the FIFO's writer.
    @Test(.timeLimit(.minutes(1)))
    func onlyRegularFilesAreRead() throws {
        let fifo = temporaryURL()
        try #require(mkfifo(fifo.path, 0o600) == 0)
        defer { try? FileManager.default.removeItem(at: fifo) }
        let device = URL(fileURLWithPath: "/dev/zero")
        for url in [fifo, device, FileManager.default.temporaryDirectory] {
            let error = #expect(throws: FileReadError.self) { _ = try [UInt8](contentsOf: url) }
            #expect(error?.description == "not a regular file")
        }
    }

    @Test func lineCountIsOneMoreThanTheNewlines() {
        #expect([UInt8]().lineCount == 1)
        #expect(Array("a".utf8).lineCount == 1)
        #expect(Array("a\nb".utf8).lineCount == 2)
        #expect(Array("a\nb\n".utf8).lineCount == 3)
    }
}
