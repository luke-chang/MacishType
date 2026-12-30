import Foundation

/// `macishtype://settings[/<page>][?folder=<absolute path>]`, which opens the
/// Settings window. `<page>` is a sidebar item ID (the input mode ID's last
/// component, e.g. `JSExternal2`), or `JSExternal` for whichever JS slot suits
/// `folder`; without it the window opens on General.
/// `folder` arrives percent-decoded; a relative one rejects the whole URL,
/// since `~` would resolve inside the sandbox container. It is standardized
/// without touching the file system: the path comes from outside, and a
/// lookup on an unresponsive volume would stall typing.
nonisolated struct SettingsURLRequest {
    let pageID: String?
    let folder: URL?

    init?(url: URL) {
        guard url.scheme?.lowercased() == "macishtype",
              url.host?.lowercased() == "settings",
              let components = URLComponents(url: url, resolvingAgainstBaseURL: false)
        else { return nil }
        let segments = url.pathComponents.filter { $0 != "/" }
        guard segments.count <= 1 else { return nil }
        pageID = segments.first

        if let path = components.queryItems?.last(where: { $0.name == "folder" })?.value {
            guard path.hasPrefix("/") else { return nil }
            folder = URL(fileURLWithPath: path, isDirectory: true).standardized
        } else {
            folder = nil
        }
    }
}
