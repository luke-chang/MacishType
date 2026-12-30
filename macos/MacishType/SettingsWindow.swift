import AppKit
import Combine
import SwiftUI

// AppKit shell + SwiftUI detail content for the Settings window. We use
// NSSplitViewController + NSToolbar (with `sidebarTrackingSeparator`)
// instead of SwiftUI's NavigationSplitView so we get the macOS 26 chrome
// SwiftUI can't fully provide (full-height sidebar, no toggle button,
// large rounded corners). The detail pane is a SwiftUI view hosted via
// NSHostingController; the sidebar swaps the host's rootView when
// selection changes.

// MARK: - Window

@MainActor
final class SettingsWindow: NSWindow {
    private let sidebar = SidebarListViewController(items: SettingsSidebarItem.all)
    private var titleObserver: AnyCancellable?

    init(initialEngineID: String? = nil) {
        let sidebarItem = NSSplitViewItem(sidebarWithViewController: sidebar)
        sidebarItem.minimumThickness = 180
        sidebarItem.maximumThickness = 180
        // Stops AppKit from auto-inserting the sidebar toggle button.
        sidebarItem.canCollapse = false

        let detailHost = NSHostingController(rootView: SettingsDetailContent(item: sidebar.items[0]))
        let detailItem = NSSplitViewItem(viewController: detailHost)

        let split = NSSplitViewController()
        split.addSplitViewItem(sidebarItem)
        split.addSplitViewItem(detailItem)

        super.init(
            contentRect: NSRect(x: 0, y: 0, width: 620, height: 420),
            styleMask: [.titled, .closable, .fullSizeContentView],
            backing: .buffered, defer: false
        )

        // Before the window lays the page out, which would build the stand-in.
        sidebar.onSelect = { [weak self] item in
            detailHost.rootView = SettingsDetailContent(item: item)
            self?.bindTitle(to: item)
        }
        sidebar.select(id: initialEngineID)

        contentViewController = split
        // contentViewController collapses the window to the split's fittingSize;
        // restore the intended size and pin a min so the user can't squash it.
        setContentSize(NSSize(width: 620, height: 420))
        contentMinSize = NSSize(width: 620, height: 420)
        toolbarStyle = .unified
        // macOS 14's `.automatic` draws the separator permanently here; 15+
        // shows it only on scroll. Suppress on 14 (loses the scroll-edge line).
        if #unavailable(macOS 15) {
            titlebarSeparatorStyle = .none
        }
        isReleasedWhenClosed = false
        // Skip the default entrance animation; otherwise the Tahoe rounded
        // corners + sidebar vibrant material visibly settle on first display.
        animationBehavior = .none

        // Attaching a toolbar with `sidebarTrackingSeparator` is what triggers
        // the macOS 26 large rounded corners + sidebar-extends-to-top look.
        let bar = NSToolbar(identifier: "settings")
        bar.delegate = SettingsToolbarDelegate.shared
        bar.displayMode = .iconOnly
        bar.allowsUserCustomization = false
        toolbar = bar
    }

    required init?(coder: NSCoder) { fatalError("Not supported") }

    func selectEngine(id: String?) {
        sidebar.select(id: id)
    }

    private func bindTitle(to item: SettingsSidebarItem) {
        titleObserver = item.observe { [weak self] in self?.title = item.title }
    }
}

// MARK: - Toolbar delegate

@MainActor
private final class SettingsToolbarDelegate: NSObject, NSToolbarDelegate {
    static let shared = SettingsToolbarDelegate()

    func toolbarDefaultItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        [.sidebarTrackingSeparator]
    }

    func toolbarAllowedItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        [.sidebarTrackingSeparator]
    }

    func toolbar(_ toolbar: NSToolbar,
                 itemForItemIdentifier itemIdentifier: NSToolbarItem.Identifier,
                 willBeInsertedIntoToolbar flag: Bool) -> NSToolbarItem? {
        nil
    }
}

// MARK: - Sidebar item

struct SettingsSidebarItem: Identifiable {
    let icon: NSImage
    /// nil for the General page.
    var engine: InputEngine?

    var id: String { engine?.engineID ?? "general" }

    /// Follows an engine's external source, as in "JS (Array)" for "JS 1".
    var title: String { engine?.windowTitle ?? String(localized: "General") }

    /// Calls `update` now and after every change of the engine.
    func observe(_ update: @escaping () -> Void) -> AnyCancellable? {
        update()
        // The publisher fires before the change is stored.
        return engine?.objectWillChange.receive(on: DispatchQueue.main).sink { update() }
    }
}

extension SettingsSidebarItem {
    // Cached for app lifetime. The initializer closure is @MainActor because
    // NSImage(named:) and `.isTemplate` are main-actor isolated under strict
    // concurrency.
    @MainActor
    static let all: [SettingsSidebarItem] = { @MainActor in
        let general = SettingsSidebarItem(icon: symbolImage("gearshape"))
        return [general] + InputEngine.engineIDs.map { id in
            let iconPath = InputEngine.inputModeEntry(forEngineID: id)?["tsInputModePaletteIconFileKey"] as? String
            return SettingsSidebarItem(
                icon: iconPath.flatMap(bundleTemplateImage(_:)) ?? symbolImage("character.cursor.ibeam"),
                engine: InputEngine.engine(forSuffix: id))
        }
    }()

    private static func symbolImage(_ name: String) -> NSImage {
        NSImage(systemSymbolName: name, accessibilityDescription: nil) ?? NSImage()
    }

    // Resolves Info.plist icon paths (which may include subdirs) relative
    // to the bundle's Resources/. NSImage(named:) only looks at the flat root.
    private static func bundleTemplateImage(_ relativePath: String) -> NSImage? {
        guard let resources = Bundle.main.resourceURL else { return nil }
        let url = resources.appendingPathComponent(relativePath)
        guard let image = NSImage(contentsOf: url) else { return nil }
        image.isTemplate = true
        return image
    }
}

// MARK: - Detail content (SwiftUI)

struct SettingsDetailContent: View {
    let item: SettingsSidebarItem

    var body: some View {
        Group {
            if let engine = item.engine {
                engine.settingsView
            } else {
                GeneralSettingsView()
            }
        }
        // Force the SwiftUI content to fill its allotted space. Without this,
        // a page's intrinsic size propagates back through NSHostingController
        // and resizes the window.
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        // Force a full subtree rebuild when selection changes, otherwise
        // SwiftUI diffs between two engines' toggles/pickers and animates
        // the swap (visible reuse + transition between tabs).
        .id(item.id)
    }
}
