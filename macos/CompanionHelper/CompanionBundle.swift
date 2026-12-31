import Foundation

/// An engine as the companion app declares it.
nonisolated struct CompanionEngine: Codable, Equatable {
    /// Names the engine's input mode, so it must never change.
    let suffix: String
    let name: String
    /// Drawn as the menu icon.
    let label: String
    let folder: String

    /// Relative to the bundle's Resources.
    var iconPath: String { "JSExternal/\(suffix).tiff" }
}

@objc nonisolated enum CompanionResult: Int {
    case applied
    /// Installed, but System Settings won't offer the new modes this session.
    case needsLogin
    case failed
}

/// The XPC interface between MacishType and its helper. It carries no paths
/// or bundle IDs to act on: the helper derives those from where it is embedded.
@objc nonisolated protocol CompanionHelperProtocol {
    /// `engines` is a JSON array of `CompanionEngine`.
    func apply(_ engines: Data, reply: @escaping @Sendable (CompanionResult) -> Void)
    func remove(reply: @escaping @Sendable (CompanionResult) -> Void)
}

/// What sets the companion app apart from the MacishType it is copied from.
nonisolated enum CompanionBundle {
    /// Info.plist key mapping each mode's suffix to its engine folder. Present
    /// only in the companion app.
    static let foldersKey = "MacishCompanionFolders"

    /// Not a dotted child of the host's ID: the host takes every input source
    /// below its own ID for one of its engines.
    static func bundleID(forHost hostID: String) -> String { hostID + "JS" }

    static func info(from host: [String: Any], engines: [CompanionEngine]) -> [String: Any]? {
        guard let hostID = host["CFBundleIdentifier"] as? String,
              let modes = host["ComponentInputModeDict"] as? [String: Any],
              let list = modes["tsInputModeListKey"] as? [String: [String: Any]],
              let template = list["\(hostID).JSExternal"] else { return nil }
        let bundleID = bundleID(forHost: hostID)
        var info = host
        info["CFBundleIdentifier"] = bundleID
        info["CFBundleName"] = "\(host["CFBundleName"] as? String ?? "MacishType") JS"
        info["InputMethodConnectionName"] = "\(bundleID)_Connection"
        info["TISInputSourceID"] = bundleID
        info["ComponentInputModeDict"] = [
            "tsVisibleInputModeOrderedArrayKey": engines.map { "\(bundleID).\($0.suffix)" },
            "tsInputModeListKey": Dictionary(uniqueKeysWithValues: engines.map { engine in
                var mode = template
                mode["TISInputSourceID"] = "\(bundleID).\(engine.suffix)"
                mode["TISIconLabels"] = ["Primary": engine.label]
                mode["tsInputModeMenuIconFileKey"] = engine.iconPath
                mode["tsInputModePaletteIconFileKey"] = engine.iconPath
                return ("\(bundleID).\(engine.suffix)", mode)
            }),
        ]
        info[foldersKey] = Dictionary(uniqueKeysWithValues: engines.map { ($0.suffix, $0.folder) })
        return info
    }

    /// The InfoPlist.strings content that names each mode.
    static func modeNames(bundleID: String, engines: [CompanionEngine]) -> [String: String] {
        Dictionary(uniqueKeysWithValues: engines.map { ("\(bundleID).\($0.suffix)", $0.name) })
    }

    static func entitlements(
        from host: [String: Any], bundleID: String, engines: [CompanionEngine]
    ) -> [String: Any] {
        var entitlements = host
        entitlements["com.apple.security.temporary-exception.mach-register.global-name"] =
            "\(bundleID)_Connection"
        // The trailing slash is what extends the exception to the folder's content.
        entitlements["com.apple.security.temporary-exception.files.absolute-path.read-write"] =
            engines.map { "\($0.folder)/" }
        return entitlements
    }

    /// The entitlement covers everything below a folder, so one that holds the
    /// user's Library is refused, however it came to be picked.
    static func allowsAccess(to folder: String, home: String) -> Bool {
        folder.hasPrefix("/") && folder != "/" && !"\(home)/Library/".hasPrefix("\(folder)/")
    }
}
