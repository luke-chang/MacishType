import Foundation
import JavaScriptCore
import OSLog

// MARK: - Exception describing

extension JavaScriptEngine {

    /// `JSValue.toString()` on an undefined value returns the literal string
    /// "undefined" — treat it as absent alongside nil / isUndefined / isNull.
    static func stringIfDefined(_ value: JSValue?) -> String? {
        guard let v = resolved(value),
              let s = v.toString(), !s.isEmpty, s != "undefined" else { return nil }
        return s
    }

    /// JSC populates sourceURL/line/column even when `stack` is undefined
    /// (common for engine-internal throws), so the location line is the most
    /// reliable anchor for navigating back to the source.
    static func describeJSException(_ exception: JSValue?) -> String {
        guard let exception else { return "(nil)" }
        let prop: (String) -> String? = { stringIfDefined(exception.objectForKeyedSubscript($0)) }

        let name = prop("name") ?? "Error"
        let message = prop("message") ?? exception.toString() ?? "(no message)"

        var location = ""
        if let src = prop("sourceURL") { location = src }
        if let line = prop("line") {
            location += location.isEmpty ? "line \(line)" : ":\(line)"
            if let col = prop("column") { location += ":\(col)" }
        }

        var lines = ["\(name): \(message)"]
        if !location.isEmpty { lines.append("  at \(location)") }
        if let stack = prop("stack") { lines.append("stack:\n\(stack)") }
        return lines.joined(separator: "\n")
    }

    /// Resolves a `URL?` and reads its contents as UTF-8 text. Faults +
    /// returns nil on missing URL or read failure; `label` shows up in the
    /// fault log to disambiguate the call site (e.g. "globals.js" vs
    /// "entry script for 'JSExternal'").
    static func loadJSSource(_ url: URL?, label: String) -> (source: String, url: URL)? {
        guard let url else {
            Logger.javaScriptEngine.fault("\(label, privacy: .public): URL not provided")
            return nil
        }
        do {
            let source = try String(contentsOf: url, encoding: .utf8)
            #if DEBUG
            Logger.javaScriptEngine.debug(
                "loaded \(label, privacy: .public): \(url.path, privacy: .public)"
            )
            #endif
            return (source, url)
        } catch {
            Logger.javaScriptEngine.fault(
                "\(label, privacy: .public): failed to read — \(String(describing: error), privacy: .public)"
            )
            return nil
        }
    }
}

// MARK: - Module loader shim

/// NSObject shim that conforms to the `JSModuleLoaderDelegate` ObjC protocol
/// and forwards to its owning `JavaScriptEngine`. The engine itself can't
/// conform directly because the protocol requires `NSObjectProtocol` and
/// `InputEngine` (the base class) isn't NSObject-derived.
final class ModuleLoader: NSObject, JSModuleLoaderDelegate {
    private weak var owner: JavaScriptEngine?
    /// The static imports have all been fetched by the time any module runs,
    /// so a fetch after that comes from a dynamic `import()`.
    private var hasStartedEvaluation = false

    init(owner: JavaScriptEngine) {
        self.owner = owner
    }

    func willEvaluateModule(_ key: URL!) {
        hasStartedEvaluation = true
    }

    func context(
        _ context: JSContext!,
        fetchModuleForIdentifier identifier: JSValue!,
        withResolveHandler resolve: JSValue!,
        andRejectHandler reject: JSValue!
    ) {
        guard let owner else {
            reject.call(withArguments: ["JavaScriptEngine deallocated"])
            return
        }
        let id = identifier.toString() ?? ""
        Logger.javaScriptEngine.debug(
            "module loader: fetch \(id, privacy: .public)"
        )

        guard !hasStartedEvaluation else {
            JavaScriptEngine.rejectWith(reject, message: "dynamic import() is not supported")
            return
        }

        // Re-fetch of an already-known module (entry script's own sourceURL).
        if let cached = owner.moduleSourceByIdentifier[id] {
            do {
                let script = try JSScript(
                    of: .module,
                    withSource: cached.source,
                    andSourceURL: cached.url,
                    andBytecodeCache: nil,
                    in: owner.virtualMachine
                )
                resolve.call(withArguments: [script])
            } catch {
                Logger.javaScriptEngine.fault(
                    "failed to rebuild cached JSScript for \(id, privacy: .public): \(String(describing: error), privacy: .public)"
                )
                reject.call(withArguments: ["script construction failed: \(error)"])
            }
            return
        }

        // JSC resolves `./X` against the importing module's engine:/// URL but
        // `/X` to file:///X, and wants each script under the URL it asked for.
        // The latter gets one that forwards to engine:///X, so both spellings
        // share one module. `/sub\X`, `/../X` and an explicit file:///X look
        // the same by now and can't be refused.
        let isRootImport = id.hasPrefix("file:///")
        let syntheticID = isRootImport ? "engine://" + id.dropFirst("file://".count) : id

        // Disk I/O needs the real file URL. The script keeps the identifier as
        // its sourceURL, so `import.meta.url` doesn't leak the user's
        // filesystem path.
        // Strict 3-slash prefix matches handleFetch — `engine://host/path`
        // forms fall through to "unknown module" reject, consistent with
        // realFileURL's empty-host requirement.
        if syntheticID.hasPrefix("engine:///"),
           let syntheticURL = URL(string: syntheticID), let sourceURL = URL(string: id) {
            guard let realURL = owner.realFileURL(forSyntheticURL: syntheticURL),
                  let rootPath = owner.engineFolderRootPath() else {
                Logger.javaScriptEngine.error(
                    "bad engine URL: \(id, privacy: .public)"
                )
                reject.call(withArguments: ["bad engine URL: \(id)"])
                return
            }
            guard !JavaScriptEngine.hasRefusedCharacter(syntheticURL.path) else {
                Logger.javaScriptEngine.error(
                    "import \(id, privacy: .public) holds a backslash or a colon"
                )
                reject.call(withArguments: ["backslash and colon not supported in import: \(id)"])
                return
            }
            // Defense-in-depth on top of the sandbox: containment check in
            // real-path space rejects symlinks that point out of the
            // engine folder before the read syscall runs.
            guard JavaScriptEngine.isContained(url: realURL, in: rootPath) else {
                Logger.javaScriptEngine.error(
                    "import \(id, privacy: .public) outside engine folder \(rootPath, privacy: .public)"
                )
                reject.call(withArguments: ["import outside engine folder: \(id)"])
                return
            }
            do {
                let source = try String(contentsOf: realURL, encoding: .utf8)
                owner.recordLoadedFile(realURL)
                let served = isRootImport
                    ? try Self.forwardingSource(
                        to: syntheticID, exportsDefault: ModuleSyntax.hasDefaultExport(source))
                    : source
                #if DEBUG
                Logger.javaScriptEngine.debug(
                    "loaded module: \(id, privacy: .public)"
                )
                #endif
                let script = try JSScript(
                    of: .module,
                    withSource: served,
                    andSourceURL: sourceURL,
                    andBytecodeCache: nil,
                    in: owner.virtualMachine
                )
                resolve.call(withArguments: [script])
            } catch {
                Logger.javaScriptEngine.error(
                    "failed to load file module \(id, privacy: .public): \(String(describing: error), privacy: .public)"
                )
                reject.call(withArguments: ["file module load failed: \(error)"])
            }
            return
        }

        Logger.javaScriptEngine.error(
            "module loader: unknown module \(id, privacy: .public)"
        )
        reject.call(withArguments: ["unknown module: \(id)"])
    }

    /// A module exporting all that `id` exports. `export *` leaves the default
    /// out, and naming one that isn't there fails the import.
    private static func forwardingSource(to id: String, exportsDefault: Bool) throws -> String {
        let specifier = String(decoding: try JSONEncoder().encode(id), as: UTF8.self)
        return "export * from \(specifier);"
            + (exportsDefault ? "export { default } from \(specifier);" : "")
    }
}

// MARK: - Module syntax

/// Finds out whether a module has a default export, which JSC has no API for.
/// The module is parsed in a virtual machine of its own, since the engine's is
/// in the middle of a load, and never runs: it gets an import that always fails.
final class ModuleSyntax: NSObject, JSModuleLoaderDelegate {
    private static let url = URL(string: "check:module")!
    private let script: JSScript

    private init(script: JSScript) {
        self.script = script
    }

    /// Gives the module a default export, which is a syntax error if it has one
    /// already. Also true for a broken module, whose import fails either way.
    static func hasDefaultExport(_ source: String) -> Bool {
        guard let virtualMachine = JSVirtualMachine(),
              let context = JSContext(virtualMachine: virtualMachine),
              let script = try? JSScript(
                  of: .module,
                  withSource: source + "\n;export default 0; import \"check:blocked\";",
                  andSourceURL: url,
                  andBytecodeCache: nil,
                  in: virtualMachine
              ) else { return false }
        var isSyntaxError = false
        let onRejected: @convention(block) (JSValue) -> Void = { reason in
            isSyntaxError = reason.objectForKeyedSubscript("name")?.toString() == "SyntaxError"
        }
        // The context holds its delegate weakly.
        let loader = ModuleSyntax(script: script)
        withExtendedLifetime(loader) {
            context.moduleLoaderDelegate = loader
            _ = context.evaluateJSScript(script)?.invokeMethod(
                "catch", withArguments: [JavaScriptEngine.jsFunction(onRejected, in: context)])
        }
        return isSyntaxError
    }

    /// JSC asks for the evaluated module as well as for its imports.
    func context(
        _ context: JSContext!,
        fetchModuleForIdentifier identifier: JSValue!,
        withResolveHandler resolve: JSValue!,
        andRejectHandler reject: JSValue!
    ) {
        if identifier.toString() == Self.url.absoluteString {
            resolve.call(withArguments: [script])
        } else {
            reject.call(withArguments: ["not loaded"])
        }
    }
}
