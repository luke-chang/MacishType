import Foundation
import Testing

struct SettingsURLRequestTests {
    private func request(_ string: String) throws -> SettingsURLRequest? {
        SettingsURLRequest(url: try #require(URL(string: string)))
    }

    @Test func pageIsOptional() throws {
        let general = try #require(try request("macishtype://settings"))
        #expect(general.pageID == nil)
        #expect(general.folder == nil)

        let page = try #require(try request("macishtype://settings/JSExternal"))
        #expect(page.pageID == "JSExternal")
    }

    @Test func schemeAndHostIgnoreCaseAndATrailingSlashIsFine() throws {
        let page = try #require(try request("MacishType://Settings/JSExternal/"))
        #expect(page.pageID == "JSExternal")
    }

    @Test func folderIsPercentDecodedAndStandardized() throws {
        let page = try #require(
            try request("macishtype://settings/JSExternal?folder=/Users/me/Library/Application%20Support/My%20Engine/./")
        )
        #expect(page.folder?.path == "/Users/me/Library/Application Support/My Engine")
    }

    @Test func relativeFolderRejectsTheURL() throws {
        #expect(try request("macishtype://settings/JSExternal?folder=Engines/Mine") == nil)
        #expect(try request("macishtype://settings/JSExternal?folder=~/Engines/Mine") == nil)
        #expect(try request("macishtype://settings/JSExternal?folder=") == nil)
    }

    @Test func otherRequestsAreRejected() throws {
        #expect(try request("macishtype://about") == nil)
        #expect(try request("macishtype://settings/JSExternal/extra") == nil)
        #expect(try request("https://settings/JSExternal") == nil)
        #expect(try request("macishtype:settings/JSExternal") == nil)
    }
}
