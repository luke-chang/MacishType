import AppKit

/// The windows on screen, as the window server lists them.
enum OnScreenWindows {
    /// Their frames, front to back, of every process or only of `pids`.
    static func frames(of pids: Set<pid_t>? = nil) -> [NSRect] {
        guard let windows = CGWindowListCopyWindowInfo(
                  [.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [NSDictionary],
              let primaryHeight = NSScreen.screens.first?.frame.height else { return [] }
        return windows.compactMap { info in
            guard let pid = info[kCGWindowOwnerPID as String] as? pid_t, pids?.contains(pid) ?? true,
                  let boundsInfo = info[kCGWindowBounds as String] as? NSDictionary,
                  let bounds = CGRect(dictionaryRepresentation: boundsInfo as CFDictionary)
            else { return nil }
            // Window-server bounds have a top-left origin on the primary screen.
            return NSRect(x: bounds.minX, y: primaryHeight - bounds.maxY,
                          width: bounds.width, height: bounds.height)
        }
    }
}
