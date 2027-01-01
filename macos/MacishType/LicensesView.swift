import OSLog
import SwiftUI

/// MacishType's license, then what the app ships of others' work: the shared
/// data tables, and what each built-in engine credits. The user's own engines
/// are not part of MacishType, so they are not listed.
struct LicensesView: View {
    private let own = Work(
        name: "MacishType", license: "MIT", terms: bundledTerms("MacishType.LICENSE"))
    private let thirdParty = [
        Work(name: String(localized: "McBopomofo"),
             purpose: String(localized: "Predictive completions and word frequencies"),
             license: "MIT", terms: bundledTerms("McBopomofo.LICENSE")),
        Work(name: "Unicode CLDR", purpose: String(localized: "Symbol names"),
             license: "Unicode License v3", terms: bundledTerms("CLDR.LICENSE")),
    ] + builtInEngineCredits()

    var body: some View {
        Form {
            Section {
                WorkRow(work: own)
            }
            Section("Third-party data and software") {
                ForEach(thirdParty) { WorkRow(work: $0) }
            }
        }
        .formStyle(.grouped)
        .frame(width: 620, height: 420)
    }

    private struct Work: Identifiable {
        enum Terms {
            case text(String)
            case web(URL)
        }

        let id = UUID()
        let name: String
        var purpose: String?
        let license: String
        let terms: Terms?
    }

    /// Clicking anywhere on the row shows the terms, below it or in the browser.
    private struct WorkRow: View {
        let work: Work
        @State private var isExpanded = false
        @Environment(\.openURL) private var openURL

        var body: some View {
            switch work.terms {
            case .text(let text):
                VStack(alignment: .leading, spacing: 10) {
                    Button {
                        withAnimation { isExpanded.toggle() }
                    } label: {
                        summary(symbol: "chevron.down")
                    }
                    .buttonStyle(.plain)
                    if isExpanded {
                        Text(verbatim: text)
                            .font(.caption.monospaced())
                            .textSelection(.enabled)
                    }
                }
            case .web(let url):
                Button { openURL(url) } label: { summary(symbol: "arrow.up.right") }
                    .buttonStyle(.plain)
            case nil:
                summary(symbol: nil)
            }
        }

        private func summary(symbol: String?) -> some View {
            HStack {
                VStack(alignment: .leading, spacing: 2) {
                    Text(verbatim: work.name)
                    if let purpose = work.purpose {
                        Text(verbatim: purpose)
                            .font(.subheadline)
                            .foregroundStyle(.secondary)
                    }
                }
                Spacer()
                Text(verbatim: work.license)
                    .foregroundStyle(.secondary)
                Image(systemName: symbol ?? "chevron.down")
                    .font(.caption.weight(.semibold))
                    .foregroundStyle(.tertiary)
                    .rotationEffect(isExpanded ? .degrees(180) : .zero)
                    .frame(width: 12)
                    .opacity(symbol == nil ? 0 : 1)
                    .accessibilityHidden(true)
            }
            .contentShape(.rect)
        }
    }

    private static func builtInEngineCredits() -> [Work] {
        InputEngine.builtInEngineIDs
            .compactMap(BuiltInJavaScriptEngine.folderURL(forEngineID:))
            .flatMap { folder in
                (JavaScriptEngine.parseManifest(in: folder).manifest?.credits ?? []).map { credit in
                    let terms: Work.Terms? = switch credit.target(in: folder) {
                    case .web(let url): .web(url)
                    case .file(let url): Self.terms(at: url)
                    case nil: nil
                    }
                    return Work(name: credit.name, purpose: credit.description,
                                license: credit.license, terms: terms)
                }
            }
    }

    private static func bundledTerms(_ name: String) -> Work.Terms? {
        guard let url = Bundle.main.url(forResource: name, withExtension: "txt") else {
            Logger.app.fault("\(name, privacy: .public).txt is not in the bundle")
            return nil
        }
        return terms(at: url)
    }

    private static func terms(at url: URL) -> Work.Terms? {
        do {
            return .text(try String(contentsOf: url, encoding: .utf8)
                .trimmingCharacters(in: .whitespacesAndNewlines))
        } catch {
            Logger.app.error(
                "license unreadable: \(url.path, privacy: .public): \(String(describing: error), privacy: .public)")
            return nil
        }
    }
}

#Preview {
    LicensesView()
}
