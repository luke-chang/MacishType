import SwiftUI

struct AboutView: View {
    @State private var showBuildNumber = false

    private let version: String
    private let gitHash: String
    private let buildNumber: String
    private let copyright: String

    init() {
        let info = Bundle.main.infoDictionary
        let shortVersion = info?["CFBundleShortVersionString"] as? String ?? "?"
        #if DEBUG
        version = "\(shortVersion)d"
        #else
        version = shortVersion
        #endif
        gitHash = info?["GitCommitHash"] as? String ?? "?"
        buildNumber = info?["CFBundleVersion"] as? String ?? "?"
        copyright = info?["NSHumanReadableCopyright"] as? String ?? ""
    }

    var body: some View {
        VStack(spacing: 16) {
            Image(nsImage: NSApp.applicationIconImage)
                .resizable()
                .frame(width: 96, height: 96)

            Text(verbatim: "MacishType")
                .font(.title)
                .bold()

            Grid(alignment: .leading, verticalSpacing: 8) {
                GridRow {
                    Text("Version")
                        .foregroundStyle(.secondary)
                        .gridColumnAlignment(.trailing)
                    Text(verbatim: "\(version) (\(showBuildNumber ? buildNumber : gitHash))")
                        .onTapGesture { showBuildNumber.toggle() }
                }
                GridRow {
                    Text("Author")
                        .foregroundStyle(.secondary)
                    Text(verbatim: "Luke Chang")
                }
            }

            Button("Licenses") { WindowManager.shared.openLicenses() }

            Text(copyright)
                .font(.caption)
                .foregroundStyle(.secondary)
        }
        .padding(EdgeInsets(top: 0, leading: 24, bottom: 24, trailing: 24))
        .frame(width: 300)
    }
}

#Preview {
    AboutView()
}
