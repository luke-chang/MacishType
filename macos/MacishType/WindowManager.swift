import Cocoa
import SwiftUI
import OSLog

@MainActor
class WindowManager {
    static let shared = WindowManager()

    enum Identifier: String {
        case about
        case licenses
        case settings
        case codeLookup
    }

    /// Open windows, hidden ones included: entries leave on close.
    private var windows: [Identifier: NSWindow] = [:]
    private var closeObservers: [Identifier: any NSObjectProtocol] = [:]

    private init() {}

    var hasOpenWindows: Bool { !windows.isEmpty }

    /// Generic window-lifecycle path. Caller supplies a factory that builds
    /// the NSWindow however it likes, but already at its size: it is centered
    /// before its first layout. We handle activation policy,
    /// activation, de-duplication (bring existing to front instead of
    /// opening a duplicate), close observers, and bookkeeping.
    @discardableResult
    func showWindow(_ id: Identifier, factory: () -> NSWindow) -> NSWindow {
        // While any of our windows is open the app runs as a regular app, in
        // the Dock and Cmd+Tab. Besides giving the window a way back to the
        // front, this keeps the input menu working: any click in the menu bar
        // deactivates an accessory app, ending its text input session before
        // the input menu can load this input method's section.
        NSApp.setActivationPolicy(.regular)
        // The app may be hidden (Hide, Hide Others) with this window open.
        NSApp.unhide(nil)

        // Activate before showing the window. For LSUIElement input methods,
        // the host app reclaims focus after the IMKit menu dismisses. Calling
        // activate early wins the race so the window receives focus reliably.
        // ignoringOtherApps is required despite being documented as no-op on
        // macOS 14+; without it the window fails to gain focus.
        NSApp.activate(ignoringOtherApps: true)

        if let existing = windows[id] {
            Self.raise(existing)
            Logger.windowManager.info("Brought \(id.rawValue, privacy: .public) window to front")
            return existing
        }

        let window = factory()
        window.isReleasedWhenClosed = false
        centerOnMouseScreen(window)

        if let observer = closeObservers[id] { NotificationCenter.default.removeObserver(observer) }
        closeObservers[id] = NotificationCenter.default.addObserver(
            forName: NSWindow.willCloseNotification,
            object: window,
            queue: .main
        ) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self else { return }
                if let observer = self.closeObservers.removeValue(forKey: id) {
                    NotificationCenter.default.removeObserver(observer)
                }
                self.windows.removeValue(forKey: id)
                Logger.windowManager.info("Closed \(id.rawValue, privacy: .public) window")
                self.restoreAccessoryPolicyIfIdle()
            }
        }

        windows[id] = window
        Self.raise(window)
        Logger.windowManager.info("Opened \(id.rawValue, privacy: .public) window")
        return window
    }

    /// Leaves a window showing a sheet open, as `performClose` would: `close()`
    /// alone would strand the sheet, whose completion handler then never runs.
    func closeAll() {
        for window in windows.values where window.attachedSheet == nil {
            window.close()
        }
    }

    /// Deferred so the closing window is gone before the Dock icon goes.
    /// Unhidden first: an accessory app has no Dock icon to unhide it with.
    private func restoreAccessoryPolicyIfIdle() {
        DispatchQueue.main.async { [weak self] in
            guard let self, !self.hasOpenWindows else { return }
            NSApp.unhideWithoutActivation()
            NSApp.setActivationPolicy(.accessory)
        }
    }

    /// `makeKeyAndOrderFront` only orders within this app's own layer when
    /// activation is denied — which it is when the opening interaction happened
    /// in another process (a notification tap). `orderFrontRegardless` covers
    /// that.
    private static func raise(_ window: NSWindow) {
        window.makeKeyAndOrderFront(nil)
        window.orderFrontRegardless()
    }

    private func centerOnMouseScreen(_ window: NSWindow) {
        let mouseLocation = NSEvent.mouseLocation
        let screen = NSScreen.screens.first { $0.frame.contains(mouseLocation) }
            ?? NSScreen.main
        guard let visibleFrame = screen?.visibleFrame else { return }
        let windowSize = window.frame.size
        let x = visibleFrame.midX - windowSize.width / 2
        let y = visibleFrame.midY - windowSize.height / 2
        window.setFrameOrigin(NSPoint(x: x, y: y))
    }
}

extension WindowManager {
    func openAbout() {
        showWindow(.about) {
            let controller = NSHostingController(rootView: AboutView())
            let panel = NSPanel(contentViewController: controller)
            panel.title = "MacishType"
            panel.titlebarAppearsTransparent = true
            panel.titleVisibility = .hidden
            panel.styleMask = [.titled, .closable, .fullSizeContentView]
            panel.isMovableByWindowBackground = true
            panel.hidesOnDeactivate = false
            panel.setContentSize(controller.view.fittingSize)
            return panel
        }
    }

    func openLicenses() {
        showWindow(.licenses) {
            let controller = NSHostingController(rootView: LicensesView())
            let window = NSWindow(contentViewController: controller)
            window.title = String(localized: "Licenses")
            window.styleMask = [.titled, .closable]
            window.setContentSize(controller.view.fittingSize)
            return window
        }
    }

    /// Leaves the page as it is, and a closed window closed.
    func bringSettingsForward() {
        guard let window = windows[.settings] else { return }
        showWindow(.settings) { window }
    }

    @discardableResult
    func openSettings(initialEngineID: String? = nil) -> NSWindow {
        if let existing = windows[.settings] as? SettingsWindow {
            existing.selectEngine(id: initialEngineID)
        }
        return showWindow(.settings) { SettingsWindow(initialEngineID: initialEngineID) }
    }

    func openCodeLookup(seedText: String? = nil, initialEngineID: String? = nil) {
        if let existing = windows[.codeLookup] as? CodeLookupWindow {
            existing.update(seedText: seedText, initialEngineID: initialEngineID)
        }
        showWindow(.codeLookup) {
            CodeLookupWindow(seedText: seedText, initialEngineID: initialEngineID)
        }
    }
}
