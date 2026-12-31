import AppKit
import Carbon.HIToolbox
import OSLog
import Security

private let logger = Logger(subsystem: Bundle.main.bundleIdentifier!, category: "CompanionHelper")

/// Builds, installs and removes the companion app. A separate service because
/// MacishType's sandbox allows none of it. Text Input Sources is main-thread
/// only, so requests hop there and run one at a time.
final class CompanionHelper: NSObject, NSXPCListenerDelegate, CompanionHelperProtocol {
    private struct Failure: Error, CustomStringConvertible {
        let description: String
    }

    private let files = FileManager.default
    /// MacishType.app/Contents/XPCServices/CompanionHelper.xpc
    private let host = Bundle.main.bundleURL
        .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
    private lazy var bundleID = CompanionBundle.bundleID(
        forHost: Bundle(url: host)?.bundleIdentifier ?? "")
    private lazy var installed = URL.libraryDirectory
        .appending(path: "Input Methods/\(host.deletingPathExtension().lastPathComponent)JS.app")

    func listener(
        _ listener: NSXPCListener, shouldAcceptNewConnection connection: NSXPCConnection
    ) -> Bool {
        connection.exportedInterface = NSXPCInterface(with: CompanionHelperProtocol.self)
        connection.exportedObject = self
        connection.resume()
        return true
    }

    func apply(_ engines: Data, reply: @escaping @Sendable (CompanionResult) -> Void) {
        DispatchQueue.main.async {
            do {
                reply(try self.apply(JSONDecoder().decode([CompanionEngine].self, from: engines)))
            } catch {
                logger.error("apply failed: \(String(describing: error), privacy: .public)")
                reply(.failed)
            }
        }
    }

    func remove(reply: @escaping @Sendable (CompanionResult) -> Void) {
        DispatchQueue.main.async {
            do {
                if self.files.fileExists(atPath: self.installed.path) {
                    try self.files.removeItem(at: self.installed)
                }
                self.quit(self.bundleID)
                reply(.applied)
            } catch {
                logger.error("remove failed: \(String(describing: error), privacy: .public)")
                reply(.failed)
            }
        }
    }

    // MARK: - Install

    private func apply(_ engines: [CompanionEngine]) throws -> CompanionResult {
        for engine in engines
        where !CompanionBundle.allowsAccess(to: engine.folder, home: NSHomeDirectory()) {
            throw Failure(description: "engine folder is too broad to grant access to")
        }
        // Build beside the destination and swap at the end, so a failure leaves
        // the previous version in place.
        let staging = try files.url(
            for: .itemReplacementDirectory, in: .userDomainMask,
            appropriateFor: installed, create: true)
        defer { try? files.removeItem(at: staging) }
        let app = staging.appending(path: installed.lastPathComponent)
        try build(app, engines: engines, entitlementsFile: staging.appending(path: "App.entitlements"))

        let oldNames = installedModeNames()
        if files.fileExists(atPath: installed.path) {
            _ = try files.replaceItemAt(installed, withItemAt: app)
        } else {
            try files.moveItem(at: app, to: installed)
        }
        // Text Input Sources relaunches it on next use.
        quit(bundleID)
        let status = TISRegisterInputSource(installed as CFURL)
        guard status == noErr else {
            throw Failure(description: "TISRegisterInputSource returned \(status)")
        }

        // The input menu reads an app's modes once and lists later ones blank or
        // not at all; launchd restarts it.
        quit("com.apple.TextInputMenuAgent")
        // Modes the user has allowed before come back enabled.
        let pending = engines.map { "\(bundleID).\($0.suffix)" }
            .filter { oldNames[$0] == nil && inputSource($0, includingDisabled: false) == nil }
        guard !pending.isEmpty else { return .applied }
        guard refreshSettingsCache(for: pending) else { return .needsLogin }
        pending.forEach(requestEnabling)
        return .applied
    }

    private func build(_ app: URL, engines: [CompanionEngine], entitlementsFile: URL) throws {
        try files.copyItem(at: host, to: app)
        let contents = app.appending(path: "Contents")
        try files.removeItem(at: contents.appending(path: "XPCServices"))

        let infoFile = contents.appending(path: "Info.plist")
        guard let hostInfo = NSDictionary(contentsOf: infoFile) as? [String: Any],
              let info = CompanionBundle.info(from: hostInfo, engines: engines) else {
            throw Failure(description: "unexpected host Info.plist")
        }
        try write(info, to: infoFile)
        let resources = contents.appending(path: "Resources")
        for engine in engines {
            try menuIcon(engine.label)?.write(to: resources.appending(path: engine.iconPath))
        }
        let names = CompanionBundle.modeNames(bundleID: bundleID, engines: engines)
        // Every localization, or a user of the missed one sees raw mode IDs.
        for folder in try files.contentsOfDirectory(
            at: resources, includingPropertiesForKeys: nil)
        where folder.pathExtension == "lproj" {
            try write(names, to: folder.appending(path: "InfoPlist.strings"))
        }

        try write(
            CompanionBundle.entitlements(
                from: hostEntitlements(), bundleID: bundleID, engines: engines),
            to: entitlementsFile)
        // Part of macOS itself, unlike the developer tools it is known from.
        let codesign = Process()
        codesign.executableURL = URL(filePath: "/usr/bin/codesign")
        codesign.arguments = [
            "--force", "--sign", "-", "--options", "runtime",
            "--entitlements", entitlementsFile.path, app.path,
        ]
        let errors = Pipe()
        codesign.standardError = errors
        try codesign.run()
        let message = errors.fileHandleForReading.readDataToEndOfFile()
        codesign.waitUntilExit()
        guard codesign.terminationStatus == 0 else {
            throw Failure(description: "codesign: \(String(decoding: message, as: UTF8.self))")
        }
    }

    /// XML, the only format codesign takes entitlements in.
    private func write(_ plist: [String: Any], to file: URL) throws {
        try PropertyListSerialization
            .data(fromPropertyList: plist, format: .xml, options: 0).write(to: file)
    }

    /// Matches the bundled icons that Scripts/GenerateIcon.swift draws: the text
    /// cut out of a rounded square.
    private func menuIcon(_ label: String) -> Data? {
        let bounds = NSRect(x: 0, y: 0, width: 16, height: 16)
        let reps = [1, 2].compactMap { scale -> NSBitmapImageRep? in
            guard let rep = NSBitmapImageRep(
                bitmapDataPlanes: nil, pixelsWide: 16 * scale, pixelsHigh: 16 * scale,
                bitsPerSample: 8, samplesPerPixel: 2, hasAlpha: true, isPlanar: false,
                colorSpaceName: .deviceWhite, bytesPerRow: 0, bitsPerPixel: 0) else { return nil }
            rep.size = bounds.size
            guard let context = NSGraphicsContext(bitmapImageRep: rep) else { return nil }
            NSGraphicsContext.saveGraphicsState()
            defer { NSGraphicsContext.restoreGraphicsState() }
            NSGraphicsContext.current = context
            NSColor.black.setFill()
            NSBezierPath(roundedRect: bounds, xRadius: 3.5, yRadius: 3.5).fill()
            context.cgContext.setBlendMode(.destinationOut)
            let text = NSAttributedString(string: label, attributes: [
                .font: NSFont.systemFont(ofSize: label.count > 1 ? 8.8 : 12, weight: .medium),
                .foregroundColor: NSColor.black,
            ])
            let size = text.size()
            text.draw(at: NSPoint(x: (16 - size.width) / 2, y: (16 - size.height) / 2))
            return rep
        }
        return NSBitmapImageRep.representationOfImageReps(in: reps, using: .tiff, properties: [:])
    }

    private func installedModeNames() -> [String: String] {
        let file = installed.appending(path: "Contents/Resources/en.lproj/InfoPlist.strings")
        return NSDictionary(contentsOf: file) as? [String: String] ?? [:]
    }

    private func hostEntitlements() throws -> [String: Any] {
        var code: SecStaticCode?
        var info: CFDictionary?
        guard SecStaticCodeCreateWithPath(host as CFURL, [], &code) == errSecSuccess, let code,
              SecCodeCopySigningInformation(
                code, SecCSFlags(rawValue: kSecCSRequirementInformation), &info) == errSecSuccess,
              let entitlements = (info as? [String: Any])?[kSecCodeInfoEntitlementsDict as String]
                as? [String: Any] else {
            throw Failure(description: "host entitlements unreadable")
        }
        return entitlements
    }

    // MARK: - System state

    private func quit(_ bundleID: String) {
        for app in NSRunningApplication.runningApplications(withBundleIdentifier: bundleID) {
            kill(app.processIdentifier, SIGTERM)
        }
    }

    /// System Settings lists input sources from its own cache, which outlives
    /// the process and is only rebuilt at login or once missing. Until it knows
    /// a mode, the request to enable it is dropped without a word. Returns
    /// false when the cache can't be dropped.
    private func refreshSettingsCache(for modeIDs: [String]) -> Bool {
        var path = [CChar](repeating: 0, count: Int(PATH_MAX))
        guard confstr(_CS_DARWIN_USER_CACHE_DIR, &path, path.count) > 0 else { return false }
        let folder = URL(filePath: String(cString: path))
            .appending(path: "com.apple.Keyboard-Settings.extension")
        let caches = ["com.apple.IntlDataCache.le", "com.apple.IntlDataCache.le.kbdx"]
            .map { folder.appending(path: $0) }.filter { files.fileExists(atPath: $0.path) }
        guard !caches.isEmpty else { return true }
        let known = caches.compactMap { try? Data(contentsOf: $0) }
        if modeIDs.allSatisfy({ id in known.contains { $0.range(of: Data(id.utf8)) != nil } }) {
            return true
        }

        // An open System Settings would write its copy back.
        let settings = NSRunningApplication
            .runningApplications(withBundleIdentifier: "com.apple.systempreferences")
        settings.forEach { $0.terminate() }
        let deadline = Date.now.addingTimeInterval(5)
        while settings.contains(where: { !$0.isTerminated }), Date.now < deadline {
            RunLoop.current.run(until: .now.addingTimeInterval(0.1))
        }
        do {
            for cache in caches { try files.removeItem(at: cache) }
            return settings.allSatisfy(\.isTerminated)
        } catch {
            logger.error("settings cache not dropped: \(String(describing: error), privacy: .public)")
            return false
        }
    }

    /// Only asks: System Settings opens and the user decides.
    private func requestEnabling(_ modeID: String) {
        guard let source = inputSource(modeID, includingDisabled: true) else {
            logger.error("\(modeID, privacy: .public) is missing after registration")
            return
        }
        let status = TISEnableInputSource(source)
        logger.info("asked to enable \(modeID, privacy: .public): \(status, privacy: .public)")
    }

    private func inputSource(_ modeID: String, includingDisabled: Bool) -> TISInputSource? {
        let conditions = [kTISPropertyInputSourceID as String: modeID] as CFDictionary
        return (TISCreateInputSourceList(conditions, includingDisabled)?.takeRetainedValue()
            as? [TISInputSource])?.first
    }
}

let helper = CompanionHelper()
let listener = NSXPCListener.service()
listener.delegate = helper
listener.resume()
