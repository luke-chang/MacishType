import AppKit
import Combine
import OSLog
import SwiftUI

/// Gives each engine on its list an input method of its own. macOS only takes
/// input modes from an app's signed Info.plist, so MacishType can't add them to
/// itself; the helper generates a second app that declares them instead.
@MainActor
final class CompanionApp: ObservableObject {
    static let shared = CompanionApp()

    static let enabledKey = "companionAppEnabled"
    private static let suffixesKey = "companionAppEngines"
    private static let buildKey = "companionAppBuild"

    /// Never loaded here: they hold the picked folders and read the manifests.
    @Published private(set) var engines: [JSExternalEngine]
    @Published private(set) var isUpdating = false
    @Published private(set) var result = CompanionResult.applied

    private init() {
        engines = (UserDefaults.standard.stringArray(forKey: Self.suffixesKey) ?? [])
            .compactMap(JSExternalEngine.instance(forSuffix:))
            .filter { $0.folderBookmark.url != nil }
    }

    func add(parent: NSWindow?) async {
        // Random rather than numbered: macOS remembers which modes the user has
        // allowed, so a reused ID would hand that on to a different engine.
        let suffix = JSExternalEngine.baseSuffix + UUID().uuidString.prefix(8)
        guard let engine = JSExternalEngine.instance(forSuffix: suffix),
              await engine.folderBookmark.pick(
                parent: parent,
                configure: { panel in
                    panel.canChooseDirectories = true
                    panel.canChooseFiles = false
                },
                validate: validationError
              ) else { return }
        await setEngines(engines + [engine])
    }

    func remove(_ engine: JSExternalEngine) async {
        await setEngines(engines.filter { $0 !== engine })
        engine.folderBookmark.clear()
    }

    private func setEngines(_ newEngines: [JSExternalEngine]) async {
        engines = newEngines
        UserDefaults.standard.set(engines.map(\.engineID), forKey: Self.suffixesKey)
        await update()
    }

    private func validationError(_ folder: URL) -> (title: String, message: String)? {
        let path = InputEngine.canonicalPath(for: folder)
        if engines.contains(where: { $0.engineFolderURL.map(InputEngine.canonicalPath(for:)) == path }) {
            return (
                title: String(localized: "Engine already added"),
                message: String(localized: "Each folder can only be added once.")
            )
        }
        return JSExternalEngine.manifestValidationError(folder)
    }

    // MARK: - Helper

    /// The companion app is a copy of this build, so an update replaces it too.
    func updateIfOutdated() {
        let defaults = UserDefaults.standard
        guard defaults.bool(forKey: Self.enabledKey),
              defaults.string(forKey: Self.buildKey) != Self.currentBuild else { return }
        Task { await update() }
    }

    /// Brings the installed companion app in line with the toggle and the list.
    func update() async {
        isUpdating = true
        defer { isUpdating = false }
        engines.forEach { $0.reloadManifest() }
        let entries = engines.compactMap(\.companionEntry)
        guard UserDefaults.standard.bool(forKey: Self.enabledKey), !entries.isEmpty,
              let data = try? JSONEncoder().encode(entries) else {
            result = await request { $0.remove(reply: $1) }
            return
        }
        result = await request { $0.apply(data, reply: $1) }
        if result != .failed {
            UserDefaults.standard.set(Self.currentBuild, forKey: Self.buildKey)
        }
    }

    private static var currentBuild: String {
        let info = Bundle.main.infoDictionary
        return "\(info?["CFBundleVersion"] ?? "?") \(info?["GitCommitHash"] ?? "?")"
    }

    private func request(
        _ send: (CompanionHelperProtocol, @escaping @Sendable (CompanionResult) -> Void) -> Void
    ) async -> CompanionResult {
        let connection = NSXPCConnection(
            serviceName: "\(Bundle.main.bundleIdentifier!).CompanionHelper")
        connection.remoteObjectInterface = NSXPCInterface(with: CompanionHelperProtocol.self)
        connection.resume()
        defer { connection.invalidate() }
        return await withCheckedContinuation { continuation in
            let helper = connection.remoteObjectProxyWithErrorHandler { @Sendable error in
                Logger.javaScriptEngine.error(
                    "companion helper unreachable: \(error.localizedDescription, privacy: .public)"
                )
                continuation.resume(returning: .failed)
            } as! CompanionHelperProtocol
            send(helper) { continuation.resume(returning: $0) }
        }
    }
}

extension JSExternalEngine {
    fileprivate var companionEntry: CompanionEngine? {
        guard let folder = engineFolderURL else { return nil }
        // Entitlement paths are matched after links (/tmp, /var) are resolved.
        let path = try? folder.resourceValues(forKeys: [.canonicalPathKey]).canonicalPath
        return CompanionEngine(
            suffix: engineID, name: companionName,
            label: Self.shortLabel(manifest?.label, name: companionName),
            folder: path ?? folder.path)
    }

    fileprivate var companionName: String {
        externalDisplayName ?? engineFolderURL?.lastPathComponent ?? engineID
    }

    /// The declared label, else the name, cut to the one CJK glyph or two Latin
    /// letters that fit a menu icon.
    nonisolated static func shortLabel(_ label: String?, name: String) -> String {
        let text = normalizedDisplayName(label) ?? name
        return String(text.prefix(text.first?.isASCII == true ? 2 : 1))
    }
}

// MARK: - Settings UI

struct CompanionAppSection: View {
    @ObservedObject private var companion = CompanionApp.shared
    @AppStorage(CompanionApp.enabledKey) private var isEnabled = false

    var body: some View {
        Section("Separate input methods") {
            VStack(alignment: .leading, spacing: 2) {
                Toggle("Add engines as input methods of their own", isOn: $isEnabled)
                    .onChange(of: isEnabled) { Task { await companion.update() } }
                Text("Each engine appears in the input menu under its own name. MacishType generates a companion app for them, and macOS asks you to allow each new one; System Settings may close and reopen meanwhile.")
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
            }
            if isEnabled {
                ForEach(companion.engines, id: \.engineID) { engine in
                    EngineRow(engine: engine)
                }
                HStack {
                    Spacer()
                    if !companion.engines.isEmpty {
                        Button("Update Names") { Task { await companion.update() } }
                    }
                    Button("Add Engine…") {
                        let parent = NSApp.keyWindow
                        Task { await companion.add(parent: parent) }
                    }
                }
            }
            switch companion.result {
            case .applied:
                EmptyView()
            case .needsLogin:
                InputEngine.InlineNoticeRow(
                    systemImage: "exclamationmark.triangle.fill",
                    message: "Log out and back in, then add the new input methods in System Settings.",
                    actionTitle: "Open System Settings"
                ) {
                    if let url = URL(string: "x-apple.systempreferences:com.apple.Keyboard-Settings.extension") {
                        NSWorkspace.shared.open(url)
                    }
                }
            case .failed:
                InputEngine.InlineNoticeRow(
                    systemImage: "exclamationmark.triangle.fill",
                    message: "The input methods couldn't be updated.",
                    actionTitle: "Try Again"
                ) {
                    Task { await companion.update() }
                }
            }
        }
        .disabled(companion.isUpdating)
    }

    private struct EngineRow: View {
        @ObservedObject var engine: JSExternalEngine

        var body: some View {
            HStack {
                Text(verbatim: engine.companionName)
                    .help(engine.engineFolderURL?.path ?? "")
                Spacer()
                Button("Remove") { Task { await CompanionApp.shared.remove(engine) } }
            }
            .onAppear { engine.reloadManifest() }
        }
    }
}
