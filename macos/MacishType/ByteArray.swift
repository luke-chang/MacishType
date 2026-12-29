import Foundation

/// Why a file was not read whole.
nonisolated struct FileReadError: Error, CustomStringConvertible {
    let description: String
}

extension Array where Element == UInt8 {
    /// A regular file's bytes, read straight into the array so they are held
    /// once. Anything else, or a file larger than `maxSize`, throws without
    /// being read.
    nonisolated init(contentsOf url: URL, maxSize: Int = .max) throws {
        // Without O_NONBLOCK, opening a FIFO waits for a writer.
        let descriptor = open(url.path, O_RDONLY | O_NONBLOCK | O_CLOEXEC)
        guard descriptor >= 0 else { throw FileReadError(description: String(cString: strerror(errno))) }
        defer { close(descriptor) }
        var info = stat()
        guard fstat(descriptor, &info) == 0 else { throw FileReadError(description: String(cString: strerror(errno))) }
        guard info.st_mode & S_IFMT == S_IFREG else { throw FileReadError(description: "not a regular file") }
        let size = Int(info.st_size)
        guard size <= maxSize else {
            throw FileReadError(description: "\(size) bytes is over the limit of \(maxSize)")
        }
        try self.init(unsafeUninitializedCapacity: size) { buffer, count in
            guard let start = buffer.baseAddress else { return }
            while count < size {
                let bytesRead = read(descriptor, start + count, size - count)
                if bytesRead > 0 { count += bytesRead; continue }
                if bytesRead < 0, errno == EINTR { continue }
                let reason = bytesRead < 0 ? String(cString: strerror(errno)) : "end of file"
                throw FileReadError(description: "\(reason) after \(count) of \(size) bytes")
            }
        }
    }

    /// One more than the newlines, counted by a scan of the bytes: an upper
    /// bound on a table's rows to reserve its entries from, since storage
    /// outgrown and copied leaves its pages in the footprint.
    nonisolated var lineCount: Int {
        withUnsafeBufferPointer { buffer in
            guard let base = buffer.baseAddress else { return 1 }
            var lines = 1
            var cursor = UnsafeRawPointer(base)
            let end = cursor + buffer.count
            while cursor < end, let hit = memchr(cursor, Int32(UInt8(ascii: "\n")), end - cursor) {
                lines += 1
                cursor = UnsafeRawPointer(hit) + 1
            }
            return lines
        }
    }
}
