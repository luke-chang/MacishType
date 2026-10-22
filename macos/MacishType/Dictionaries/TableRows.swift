extension String {
    /// Rows of a prepared data table: a line starting with "#" is a comment
    /// unless a TAB follows the "#" (a row whose key is "#"), every other line
    /// splits on its first TAB, and a line with no TAB is dropped. A trailing
    /// CR is dropped so a CRLF table reads like an LF one; lines split on
    /// unicode scalars because Swift reads "\r\n" as a single Character.
    nonisolated var tableRows: [(key: Substring, value: Substring)] {
        unicodeScalars.split(separator: "\n").compactMap { line in
            let scalars = line.last == "\r" ? line.dropLast() : line
            if scalars.first == "#", scalars.dropFirst().first != "\t" { return nil }
            guard let tab = scalars.firstIndex(of: "\t") else { return nil }
            return (Substring(scalars[..<tab]), Substring(scalars[scalars.index(after: tab)...]))
        }
    }
}
