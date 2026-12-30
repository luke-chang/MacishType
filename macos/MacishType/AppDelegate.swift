import Cocoa
import InputMethodKit
import OSLog

// Sets up the app delegate manually since there is no MainMenu.nib.
class App: NSApplication {
    private let appDelegate = AppDelegate()

    override init() {
        super.init()
        self.delegate = appDelegate
    }

    // Required by NSCoding (via NSResponder), but unused since the app has no nib.
    required init?(coder: NSCoder) {
        fatalError("This app does not use nib-based initialization")
    }
}

@main
class AppDelegate: NSObject, NSApplicationDelegate {
    private var server: IMKServer?
    /// URLs that arrive before launch finishes: a launching copy may yet
    /// exit (`isInstalledCopy`), and nothing is set up before that check.
    private var launchFinished = false
    private var pendingURLs: [URL] = []

    static func main() {
        // Inside the App Sandbox, JSC's default signal-based VM traps
        // cannot interrupt JIT'd code, leaving the JS watchdog unable
        // to stop runaway loops. Polling traps embed the check in the
        // code instead; must be set before JSC first reads its options.
        setenv("JSC_usePollingTraps", "1", 1)
        _ = NSApplicationMain(CommandLine.argc, CommandLine.unsafeArgv)
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        guard isInstalledCopy else {
            Logger.app.fault(
                "launched from \(Bundle.main.bundleURL.path, privacy: .public), which is not an Input Methods directory — exiting rather than competing with the installed copy"
            )
            exit(0)
        }

        // Connect to the input method server
        let info = Bundle.main.infoDictionary
        server = IMKServer(
            name: info?["InputMethodConnectionName"] as? String,
            bundleIdentifier: Bundle.main.bundleIdentifier
        )
        if server == nil {
            Logger.app.fault("IMKServer creation failed — this process receives no key events")
        }
        reportRivalInstances()

        // Log version info
        let version = info?["CFBundleShortVersionString"] as? String ?? "?"
        let build = info?["CFBundleVersion"] as? String ?? "?"
        let hash = info?["GitCommitHash"] as? String ?? "?"
        #if DEBUG
        Logger.app.info("Started (debug:v\(version, privacy: .public):\(build, privacy: .public):\(hash, privacy: .public))")
        #else
        Logger.app.info("Started (v\(version, privacy: .public):\(build, privacy: .public):\(hash, privacy: .public))")
        #endif

        InputEngine.observeEnabledEngines()
        EngineSwitchNotice.shared.startObserving()

        // Warm the font-coverage union off-main so the first query doesn't stall.
        FontCoverage.shared.preheat()

        // Before launch completes, so notification taps route from a cold start.
        NotificationManager.shared.registerDelegate()

        setupMainMenu()

        launchFinished = true
        pendingURLs.forEach(handleURL)
        pendingURLs = []
    }

    func application(_ application: NSApplication, open urls: [URL]) {
        guard launchFinished else {
            pendingURLs += urls
            return
        }
        urls.forEach(handleURL)
    }

    private func handleURL(_ url: URL) {
        guard let request = SettingsURLRequest(url: url) else {
            Logger.app.notice("Ignored URL \(url.absoluteString, privacy: .public)")
            return
        }
        Logger.app.info("Opening Settings for URL \(url.absoluteString, privacy: .public)")
        guard let folder = request.folder else {
            openSettings(pageID: request.pageID)
            return
        }
        // The slot is chosen by the folders the slots hold, which a picker
        // still open is about to change; the user has to see that one first.
        WindowManager.shared.bringSettingsForward()
        SecurityScopedBookmark.queuePick { [self] in
            await suggestFolder(folder, pageID: request.pageID)
        }
    }

    /// Opens Settings on a page. The JS slots' common prefix stands for the
    /// first of them.
    @discardableResult
    private func openSettings(pageID: String?) -> NSWindow {
        let pageID = pageID == JSExternalEngine.idPrefix
            ? JSExternalEngine.slots.first?.engineID : pageID
        if let pageID, !SettingsSidebarItem.all.contains(where: { $0.id == pageID }) {
            Logger.app.notice("No Settings page \(pageID, privacy: .public)")
        }
        return WindowManager.shared.openSettings(initialEngineID: pageID)
    }

    /// Suggests a folder on a JS slot's page. The slots' common prefix stands
    /// for the one that suits the folder.
    private func suggestFolder(_ folder: URL, pageID: String?) async {
        let slot = pageID == JSExternalEngine.idPrefix
            ? JSExternalEngine.slot(forSuggestedFolder: folder)
            : pageID.flatMap { InputEngine.engine(forSuffix: $0) } as? JSExternalEngine
        let window = openSettings(pageID: slot?.engineID ?? pageID)
        guard let slot else {
            Logger.app.notice("Ignored the URL's folder: it applies to the JS pages only")
            return
        }
        await slot.suggestFolder(folder, parent: window)
    }

    /// An input method is only ever meant to run from an Input Methods directory.
    /// A build product carries the same bundle ID, so LaunchServices can resolve
    /// to it and start the wrong copy — which then fights the installed one for
    /// the single IMKServer connection name. Matching the parent directory name
    /// covers both ~/Library and /Library, and sidesteps the sandbox's
    /// `NSHomeDirectory()` pointing at the container rather than the real home.
    private var isInstalledCopy: Bool {
        Bundle.main.bundleURL.deletingLastPathComponent().lastPathComponent == "Input Methods"
    }

    /// Backstop for two copies in the install location itself (an install racing
    /// a still-dying process). Only one owns the IMKServer connection name; the
    /// loser looks healthy while receiving no key events, so name the rival.
    private func reportRivalInstances() {
        guard let bundleID = Bundle.main.bundleIdentifier else { return }
        let mine = ProcessInfo.processInfo.processIdentifier
        for other in NSRunningApplication.runningApplications(withBundleIdentifier: bundleID)
        where other.processIdentifier != mine {
            Logger.app.fault(
                "another instance is running (pid \(other.processIdentifier, privacy: .public)) from \(other.bundleURL?.path ?? "unknown", privacy: .public)"
            )
        }
    }

    /// Shown in the menu bar while a Dock window is open. Key equivalents
    /// (Cmd+V and friends) dispatch through it in every mode, so without the
    /// Edit menu text fields in our windows can't cut/copy/paste.
    private func setupMainMenu() {
        let mainMenu = NSMenu()

        let appMenu = NSMenu()
        appMenu.addItem(withTitle: String(localized: "Hide MacishType"), action: #selector(NSApplication.hide(_:)), keyEquivalent: "h")
        appMenu.addItem(withTitle: String(localized: "Hide Others"), action: #selector(NSApplication.hideOtherApplications(_:)), keyEquivalent: "h")
            .keyEquivalentModifierMask = [.command, .option]
        appMenu.addItem(withTitle: String(localized: "Show All"), action: #selector(NSApplication.unhideAllApplications(_:)), keyEquivalent: "")
        appMenu.addItem(.separator())
        appMenu.addItem(withTitle: String(localized: "Quit MacishType"), action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        let appMenuItem = NSMenuItem()
        appMenuItem.submenu = appMenu
        mainMenu.addItem(appMenuItem)

        let editMenu = NSMenu(title: String(localized: "Edit"))
        editMenu.addItem(withTitle: String(localized: "Undo"), action: Selector(("undo:")), keyEquivalent: "z")
        editMenu.addItem(withTitle: String(localized: "Redo"), action: Selector(("redo:")), keyEquivalent: "Z")
        editMenu.addItem(.separator())
        editMenu.addItem(withTitle: String(localized: "Cut"), action: #selector(NSText.cut(_:)), keyEquivalent: "x")
        editMenu.addItem(withTitle: String(localized: "Copy"), action: #selector(NSText.copy(_:)), keyEquivalent: "c")
        editMenu.addItem(withTitle: String(localized: "Paste"), action: #selector(NSText.paste(_:)), keyEquivalent: "v")
        editMenu.addItem(withTitle: String(localized: "Select All"), action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")
        let editMenuItem = NSMenuItem()
        editMenuItem.submenu = editMenu
        mainMenu.addItem(editMenuItem)

        let windowMenu = NSMenu(title: String(localized: "Window"))
        windowMenu.addItem(withTitle: String(localized: "Close"), action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")
        let closeAllItem = windowMenu.addItem(withTitle: String(localized: "Close All"), action: #selector(closeAllWindows(_:)), keyEquivalent: "w")
        closeAllItem.keyEquivalentModifierMask = [.command, .option]
        closeAllItem.isAlternate = true
        let windowMenuItem = NSMenuItem()
        windowMenuItem.submenu = windowMenu
        mainMenu.addItem(windowMenuItem)

        NSApp.mainMenu = mainMenu
    }

    @objc private func closeAllWindows(_ sender: Any?) {
        WindowManager.shared.closeAll()
    }

    /// Quit (Cmd+Q, the Dock's Quit, any other quit request) closes our windows
    /// instead: this process is the input method, and quitting it drops its
    /// state and makes the next keystroke anywhere wait for a cold start. Only
    /// the end of the session quits: logout, restart and shutdown send their
    /// quit event with a reason attribute (a logout's is `rlgo`).
    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        let reason = NSAppleEventManager.shared().currentAppleEvent?
            .attributeDescriptor(forKeyword: AEKeyword(kAEQuitReason))
        if reason != nil {
            return .terminateNow
        }
        WindowManager.shared.closeAll()
        return .terminateCancel
    }

    /// A click on the icon kept in the Dock, with none of our windows open,
    /// opens Settings. Other launch requests (a login item, `open`) also
    /// arrive as a reopen, so only the Dock's counts.
    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        let senderID = Self.senderBundleIdentifier(NSAppleEventManager.shared().currentAppleEvent)
        Logger.app.info("Reopen requested by \(senderID ?? "unknown", privacy: .public)")
        if senderID == "com.apple.dock", !WindowManager.shared.hasOpenWindows {
            WindowManager.shared.openSettings()
        }
        return true
    }

    private static func senderBundleIdentifier(_ event: NSAppleEventDescriptor?) -> String? {
        guard let pid = event?.attributeDescriptor(forKeyword: AEKeyword(keySenderPIDAttr))?.int32Value
        else { return nil }
        return NSRunningApplication(processIdentifier: pid)?.bundleIdentifier
    }
}
