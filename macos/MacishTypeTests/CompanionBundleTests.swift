import Foundation
import Testing

struct CompanionBundleTests {
    private let hostID = "net.example.inputmethod.Host"
    private let engines = [
        CompanionEngine(suffix: "JSExternalB2", name: "注音", label: "注", folder: "/Users/me/b"),
        CompanionEngine(suffix: "JSExternalA1", name: "Array", label: "Ar", folder: "/Users/me/a"),
    ]

    private func hostInfo() -> [String: Any] {
        [
            "CFBundleIdentifier": hostID,
            "CFBundleName": "Host",
            "CFBundleVersion": "7",
            "ComponentInputModeDict": [
                "tsVisibleInputModeOrderedArrayKey": ["\(hostID).Array", "\(hostID).JSExternal"],
                "tsInputModeListKey": [
                    "\(hostID).Array": ["TISIntendedLanguage": "zh-Hant"],
                    "\(hostID).JSExternal": ["TISIntendedLanguage": "zh-Hant"],
                ],
            ],
        ]
    }

    @Test func onlyTheListedEnginesAreDeclaredInTheirOrder() throws {
        let info = try #require(CompanionBundle.info(from: hostInfo(), engines: engines))
        let modes = try #require(info["ComponentInputModeDict"] as? [String: Any])
        let ids = ["\(hostID)JS.JSExternalB2", "\(hostID)JS.JSExternalA1"]
        #expect(modes["tsVisibleInputModeOrderedArrayKey"] as? [String] == ids)

        let list = try #require(modes["tsInputModeListKey"] as? [String: [String: Any]])
        #expect(Set(list.keys) == Set(ids))
        let first = try #require(list[ids[0]])
        #expect(first["TISInputSourceID"] as? String == ids[0])
        #expect(first["TISIntendedLanguage"] as? String == "zh-Hant")
        #expect(first["TISIconLabels"] as? [String: String] == ["Primary": "注"])
        #expect(first["tsInputModeMenuIconFileKey"] as? String == "JSExternal/JSExternalB2.tiff")
        #expect(CompanionBundle.modeNames(bundleID: "\(hostID)JS", engines: engines)
            == [ids[0]: "注音", ids[1]: "Array"])
    }

    /// Two apps sharing an ID or a connection name would take each other's keys,
    /// and the host claims every source below its own ID.
    @Test func identityDiffersFromTheHost() throws {
        let info = try #require(CompanionBundle.info(from: hostInfo(), engines: engines))
        let bundleID = try #require(info["CFBundleIdentifier"] as? String)
        #expect(bundleID.contains(".inputmethod."))
        #expect(bundleID != hostID && !bundleID.hasPrefix(hostID + "."))
        #expect(info["TISInputSourceID"] as? String == bundleID)
        #expect(info["InputMethodConnectionName"] as? String == "\(bundleID)_Connection")
        #expect(info["CFBundleVersion"] as? String == "7")
    }

    @Test func aHostWithoutTheJavaScriptModeIsRefused() {
        var info = hostInfo()
        info["ComponentInputModeDict"] = nil
        #expect(CompanionBundle.info(from: info, engines: engines) == nil)
    }

    @Test func entitlementsReachOnlyTheEngineFolders() {
        let entitlements = CompanionBundle.entitlements(
            from: ["com.apple.security.app-sandbox": true], bundleID: "id", engines: engines)
        #expect(entitlements["com.apple.security.app-sandbox"] as? Bool == true)
        #expect(entitlements["com.apple.security.temporary-exception.files.absolute-path.read-write"]
            as? [String] == ["/Users/me/b/", "/Users/me/a/"])
        #expect(entitlements["com.apple.security.temporary-exception.mach-register.global-name"]
            as? String == "id_Connection")
    }

    @Test func aFolderHoldingTheUserLibraryIsRefused() {
        for folder in ["/", "/Users", "/Users/me", "/Users/me/Library", "relative"] {
            #expect(!CompanionBundle.allowsAccess(to: folder, home: "/Users/me"))
        }
        for folder in [
            "/Users/me/engine", "/Users/me/Documents/engine", "/Users/meta", "/Volumes/USB/engine",
            "/Users/me/Library/Mobile Documents/com~apple~CloudDocs/engine",
        ] {
            #expect(CompanionBundle.allowsAccess(to: folder, home: "/Users/me"))
        }
    }
}
