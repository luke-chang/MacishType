extension String {
    /// Lines of a table, split on LF with a trailing CR dropped so a CRLF table
    /// reads like an LF one; empty lines are omitted. The split runs on
    /// unicode scalars because Swift reads "\r\n" as a single Character.
    nonisolated var tableLines: [Substring] {
        unicodeScalars.split(separator: "\n").compactMap { line in
            let content = line.last == "\r" ? line.dropLast() : line
            return content.isEmpty ? nil : Substring(content)
        }
    }

    /// Rows of a prepared data table: a line starting with "#" is a comment
    /// unless a TAB follows the "#" (a row whose key is "#"), every other line
    /// splits on its first TAB, and a line with no TAB is dropped.
    nonisolated var tableRows: [(key: Substring, value: Substring)] {
        tableLines.compactMap { line in
            let scalars = line.unicodeScalars
            if scalars.first == "#", scalars.dropFirst().first != "\t" { return nil }
            guard let tab = scalars.firstIndex(of: "\t") else { return nil }
            return (line[..<tab], line[scalars.index(after: tab)...])
        }
    }
}
