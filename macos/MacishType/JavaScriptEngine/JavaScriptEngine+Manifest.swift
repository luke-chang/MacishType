import Foundation
import OSLog

// Each top-level type is marked `nonisolated` so its Decodable conformance
// is callable from `nonisolated static` parsers like `parseManifest(in:)`.
// Without it, Swift 6 infers main-actor isolation from the enclosing
// `JavaScriptEngine` and parsers can't decode without actor hops. Pure
// data types don't touch UI state, so opting out is safe.
extension JavaScriptEngine {

    // MARK: Manifest

    nonisolated struct Manifest: Decodable {
        let entry: String
        let name: Localizable?
        let label: String?
        let icon: String?
        // Overrides the plist `TISIntendedLanguage` as the engine's resolved
        // language. Apple/in-bundle localization style (e.g. "zh-Hant"),
        // matching Localizable map keys and dictionary filenames — NOT the
        // navigator.language region style ("zh-TW"). Exact-matched downstream.
        let intendedLanguage: String?
        let candidateWindow: CandidateWindowOverrides?
        let modules: Modules?
        let capabilities: Capabilities?
        let settings: [SettingsSection]?
        // The engine's custom menu section (toggles / dividers) only.
        // Capability-derived entries are composed by the host and are not
        // controlled here; nil and [] are equivalent (no custom items).
        let menu: [MenuItem]?
        let credits: [Credit]

        private enum CodingKeys: String, CodingKey {
            case entry, name, label, icon, intendedLanguage, candidateWindow, modules, capabilities, settings, menu
            case credits
        }

        init(from decoder: Decoder) throws {
            let c = try decoder.container(keyedBy: CodingKeys.self)
            // entry is required: missing / type-mismatch fails the manifest.
            entry = try c.decode(String.self, forKey: .entry)
            // name type-mismatch (e.g. a number) drops to nil but keeps entry.
            name = try? c.decodeIfPresent(Localizable.self, forKey: .name)
            label = Self.nonBlankString(c, .label)
            icon = Self.nonBlankString(c, .icon)
            // An empty tag would silently disable the locale-gated features
            // instead of falling back to the plist value.
            intendedLanguage = Self.nonBlankString(c, .intendedLanguage)
            // candidateWindow wrapper type-mismatch (e.g. user wrote a
            // string) drops the sub-tree but lets entry still load.
            do {
                candidateWindow = try c.decodeIfPresent(
                    CandidateWindowOverrides.self, forKey: .candidateWindow)
            } catch {
                Logger.javaScriptEngine.error(
                    "manifest candidateWindow ignored: \(String(describing: error), privacy: .public)"
                )
                candidateWindow = nil
            }
            // modules wrapper type-mismatch drops the sub-tree but keeps entry.
            do {
                modules = try c.decodeIfPresent(Modules.self, forKey: .modules)
            } catch {
                Logger.javaScriptEngine.error(
                    "manifest modules ignored: \(String(describing: error), privacy: .public)"
                )
                modules = nil
            }
            // capabilities wrapper type-mismatch drops the sub-tree but keeps entry.
            do {
                capabilities = try c.decodeIfPresent(Capabilities.self, forKey: .capabilities)
            } catch {
                Logger.javaScriptEngine.error(
                    "manifest capabilities ignored: \(String(describing: error), privacy: .public)"
                )
                capabilities = nil
            }
            settings = Self.decodeTolerantSettings(from: c)
            menu = Self.decodeTolerantMenu(from: c)
            credits = Self.tolerantArray(c, .credits, of: Credit.self) ?? []
        }

        /// Trimmed; nil when blank or not a string, as if undeclared.
        private static func nonBlankString(
            _ container: KeyedDecodingContainer<CodingKeys>, _ key: CodingKeys
        ) -> String? {
            InputEngine.normalizedDisplayName(try? container.decodeIfPresent(String.self, forKey: key))
        }

        /// Per-element tolerant decode: wrapper mismatch → nil + log, broken
        /// element → drop + log.
        private static func tolerantArray<T: Decodable>(
            _ container: KeyedDecodingContainer<CodingKeys>, _ key: CodingKeys, of type: T.Type
        ) -> [T]? {
            guard container.contains(key) else { return nil }
            var elements: UnkeyedDecodingContainer
            do {
                elements = try container.nestedUnkeyedContainer(forKey: key)
            } catch {
                Logger.javaScriptEngine.error(
                    "manifest \(key.stringValue, privacy: .public) ignored: \(String(describing: error), privacy: .public)"
                )
                return nil
            }
            var collected: [T] = []
            while !elements.isAtEnd {
                do {
                    collected.append(try elements.decode(T.self))
                } catch {
                    // Consume the bad slot so the decoder's currentIndex
                    // advances; AnyDecodable's empty init always succeeds.
                    _ = try? elements.decode(AnyDecodable.self)
                    Logger.javaScriptEngine.error(
                        "manifest \(key.stringValue, privacy: .public) item dropped: \(String(describing: error), privacy: .public)"
                    )
                }
            }
            return collected
        }

        /// Section internals (per-field tolerance) live in
        /// `SettingsSection.init`.
        private static func decodeTolerantSettings(
            from c: KeyedDecodingContainer<CodingKeys>
        ) -> [SettingsSection]? {
            guard let collected = tolerantArray(c, .settings, of: SettingsSection.self) else { return nil }
            // Cross-section key dedupe: keep the first declaration so the
            // UI, the settings store, and JS all see one field per key.
            var seenKeys = Set<String>()
            return collected.map { section in
                var section = section
                section.fields = section.fields.filter { field in
                    if seenKeys.insert(field.key).inserted { return true }
                    Logger.javaScriptEngine.error(
                        "manifest settings field '\(field.key, privacy: .public)' duplicated — keeping the first declaration"
                    )
                    return false
                }
                return section
            }
        }

        /// Duplicate keys keep the first. Menu and settings keys are separate
        /// namespaces — conditions reach settings via the `settings.` prefix,
        /// hence the reserved-prefix rejection.
        private static func decodeTolerantMenu(
            from c: KeyedDecodingContainer<CodingKeys>
        ) -> [MenuItem]? {
            var seenKeys = Set<String>()
            return tolerantArray(c, .menu, of: MenuItem.self)?.filter { item in
                guard let key = item.key else { return true }
                guard !key.isEmpty else {
                    Logger.javaScriptEngine.error(
                        "manifest menu item dropped — key must not be empty"
                    )
                    return false
                }
                guard !key.hasPrefix("settings.") else {
                    Logger.javaScriptEngine.error(
                        "manifest menu item '\(key, privacy: .public)' dropped — 'settings.' prefix is reserved for condition references"
                    )
                    return false
                }
                guard seenKeys.insert(key).inserted else {
                    Logger.javaScriptEngine.error(
                        "manifest menu item '\(key, privacy: .public)' duplicated — keeping the first declaration"
                    )
                    return false
                }
                return true
            }
        }

        /// Third-party data or software in the engine folder, its texts
        /// already locale-resolved.
        struct Credit: Decodable {
            let name: String
            let description: String?
            let license: String
            /// As declared; `target(in:)` checks it.
            let url: String?

            private enum CodingKeys: String, CodingKey {
                case name, description, license, url
            }

            init(from decoder: Decoder) throws {
                let c = try decoder.container(keyedBy: CodingKeys.self)
                func text(_ key: CodingKeys) -> String? {
                    let localizable = try? c.decodeIfPresent(Localizable.self, forKey: key)
                    return InputEngine.normalizedDisplayName(localizable?.resolved())
                }
                guard let name = text(.name), let license = text(.license) else {
                    throw DecodingError.dataCorrupted(.init(
                        codingPath: c.codingPath, debugDescription: "requires name and license"))
                }
                self.name = name
                self.license = license
                description = text(.description)
                url = Manifest.tolerant(c, .url, as: String.self)
            }
        }

        /// Per-field defensive decode: type mismatches AND value-level
        /// violations (range, charset) are dropped + logged ONCE at decode
        /// time. Keeps the hot-path `candidateWindowConfiguration` getter
        /// free of validation work and per-keystroke log spam.
        struct CandidateWindowOverrides: Decodable {
            var layoutDirection: CandidateWindow.LayoutDirection?
            var fontSize: Int?
            var indexLabels: String?
            var pageSize: Int?
            var widerExpandedColumns: Bool?
            var moveOnExpand: Bool?
            var horizontalMaxVisibleRows: Int?
            var verticalMinVisibleRows: Int?
            var expandable: Bool?
            var handleNavigationKeys: Bool?
            var handleIndexLabelKeys: Bool?
            var indexLabelDigitsRequireShift: Bool?
            var associatedModeIndexLabels: InputEngine.AssociatedModeIndexLabels?
            /// The `macish` section as declared; `flattened(for:)` folds it
            /// into the fields above before the cache is seeded.
            var macish: MacishSection?

            private enum CodingKeys: String, CodingKey {
                case layoutDirection, fontSize, indexLabels, pageSize
                case widerExpandedColumns, moveOnExpand
                case horizontalMaxVisibleRows, verticalMinVisibleRows, expandable
                case handleNavigationKeys, handleIndexLabelKeys
                case indexLabelDigitsRequireShift
                case associatedModeIndexLabels
                case macish
            }

            init() {}

            init(from decoder: Decoder) throws {
                let c = try decoder.container(keyedBy: CodingKeys.self)
                layoutDirection = Manifest.tolerant(c, .layoutDirection, as: CandidateWindow.LayoutDirection.self)
                fontSize = Manifest.tolerant(
                    c, .fontSize, as: Int.self, where: CandidateWindowConfiguration.isValidFontSize)
                widerExpandedColumns = Manifest.tolerant(c, .widerExpandedColumns, as: Bool.self)
                moveOnExpand = Manifest.tolerant(c, .moveOnExpand, as: Bool.self)
                horizontalMaxVisibleRows = Manifest.tolerant(
                    c, .horizontalMaxVisibleRows, as: Int.self,
                    where: CandidateWindowConfiguration.isValidHorizontalMaxVisibleRows)
                verticalMinVisibleRows = Manifest.tolerant(
                    c, .verticalMinVisibleRows, as: Int.self,
                    where: CandidateWindowConfiguration.isValidVerticalMinVisibleRows)
                expandable = Manifest.tolerant(c, .expandable, as: Bool.self)
                handleNavigationKeys = Manifest.tolerant(c, .handleNavigationKeys, as: Bool.self)
                handleIndexLabelKeys = Manifest.tolerant(c, .handleIndexLabelKeys, as: Bool.self)
                indexLabelDigitsRequireShift = Manifest.tolerant(
                    c, .indexLabelDigitsRequireShift, as: Bool.self)
                associatedModeIndexLabels = Manifest.tolerant(
                    c, .associatedModeIndexLabels, as: InputEngine.AssociatedModeIndexLabels.self)
                macish = Manifest.tolerant(c, .macish, as: MacishSection.self)

                // CandidateWindowConfiguration has didSet preconditions on
                // these two (always-on, not stripped in release). Validate
                // here so out-of-range manifest values don't crash later.
                indexLabels = Manifest.tolerant(
                    c, .indexLabels, as: String.self, where: CandidateWindowConfiguration.isValidIndexLabels)
                pageSize = Manifest.tolerant(
                    c, .pageSize, as: Int.self, where: CandidateWindowConfiguration.isValidPageSize)
            }

            /// What the host seeds its cache with: the section the given
            /// implementation reads overrides the flat fields, and no section
            /// survives — the runtime `manifest.candidateWindow` view has no
            /// per-implementation vocabulary.
            func flattened(for implementation: CandidateWindow.Implementation) -> CandidateWindowOverrides {
                var flat = self
                flat.macish = nil
                switch implementation {
                case .macish:
                    if let section = macish {
                        if let v = section.expandable { flat.expandable = v }
                        if let v = section.horizontalMaxVisibleRows { flat.horizontalMaxVisibleRows = v }
                        if let v = section.widerExpandedColumns { flat.widerExpandedColumns = v }
                        if let v = section.moveOnExpand { flat.moveOnExpand = v }
                        if let v = section.verticalMinVisibleRows { flat.verticalMinVisibleRows = v }
                    }
                }
                return flat
            }

            /// Fields only the Macish candidate window reads.
            struct MacishSection: Decodable {
                var expandable: Bool?
                var horizontalMaxVisibleRows: Int?
                var widerExpandedColumns: Bool?
                var moveOnExpand: Bool?
                var verticalMinVisibleRows: Int?

                private enum CodingKeys: String, CodingKey {
                    case expandable, horizontalMaxVisibleRows, widerExpandedColumns
                    case moveOnExpand, verticalMinVisibleRows
                }

                init(from decoder: Decoder) throws {
                    let c = try decoder.container(keyedBy: CodingKeys.self)
                    expandable = Manifest.tolerant(c, .expandable, as: Bool.self)
                    horizontalMaxVisibleRows = Manifest.tolerant(
                        c, .horizontalMaxVisibleRows, as: Int.self,
                        where: CandidateWindowConfiguration.isValidHorizontalMaxVisibleRows)
                    widerExpandedColumns = Manifest.tolerant(c, .widerExpandedColumns, as: Bool.self)
                    moveOnExpand = Manifest.tolerant(c, .moveOnExpand, as: Bool.self)
                    verticalMinVisibleRows = Manifest.tolerant(
                        c, .verticalMinVisibleRows, as: Int.self,
                        where: CandidateWindowConfiguration.isValidVerticalMinVisibleRows)
                }
            }
        }

        /// Per-field tolerant decode: a mismatched value is logged under its
        /// coding path and dropped, so the siblings still apply.
        private static func tolerant<K: CodingKey, T: Decodable>(
            _ container: KeyedDecodingContainer<K>, _ key: K, as type: T.Type
        ) -> T? {
            do {
                return try container.decodeIfPresent(T.self, forKey: key)
            } catch {
                let path = container.codingPath.map(\.stringValue).joined(separator: ".")
                Logger.javaScriptEngine.error(
                    "manifest \(path, privacy: .public).\(key.stringValue, privacy: .public) ignored: \(String(describing: error), privacy: .public)"
                )
                return nil
            }
        }

        /// `tolerant` plus a value check: a decoded value `isValid` rejects
        /// is logged and dropped the same way.
        private static func tolerant<K: CodingKey, T: Decodable>(
            _ container: KeyedDecodingContainer<K>, _ key: K, as type: T.Type,
            where isValid: (T) -> Bool
        ) -> T? {
            guard let value = tolerant(container, key, as: type) else { return nil }
            if isValid(value) { return value }
            let path = container.codingPath.map(\.stringValue).joined(separator: ".")
            Logger.javaScriptEngine.error(
                "manifest \(path, privacy: .public).\(key.stringValue, privacy: .public) ignored: \(String(describing: value), privacy: .public) is not a valid value"
            )
            return nil
        }

        // MARK: Modules

        /// Opt-in host-provided data, read by engine code via
        /// `manifest.modules.<name>`. Each flag is a Bool; `true` requests the
        /// module.
        ///
        /// Known-keys only: a misspelled flag in the manifest is silently
        /// dropped here at decode (no warning).
        struct Modules: Decodable {
            enum Name: String, CodingKey, CaseIterable {
                case fontCoverage, symbolNames, wordFrequency, associatedWords
            }

            /// The modules requested (`true`).
            let enabled: [Name]

            init(from decoder: Decoder) throws {
                let c = try decoder.container(keyedBy: Name.self)
                enabled = Name.allCases.filter {
                    Manifest.tolerant(c, $0, as: Bool.self) == true
                }
            }
        }

        // MARK: Capabilities

        /// Host-side feature declarations. Unlike `modules` (data injected
        /// into JS), these flags tell the host which optional host features
        /// the engine's class implements. Not exposed to the JS global
        /// `manifest`. Per-key tolerant decoding (mirroring `Modules`): a
        /// malformed flag drops only itself; `Manifest.init`'s wrapper still
        /// drops a non-object subtree.
        struct Capabilities: Decodable {
            var reverseLookup: Bool?
            var fullwidthInput: Bool?
            // Tri-state: true force-enables, false force-disables, and
            // nil — absent or malformed — falls back to the language gate.
            var outputToSimplified: Bool?

            private enum CodingKeys: String, CodingKey {
                case reverseLookup, fullwidthInput, outputToSimplified
            }

            init(from decoder: Decoder) throws {
                let c = try decoder.container(keyedBy: CodingKeys.self)
                reverseLookup = Manifest.tolerant(c, .reverseLookup, as: Bool.self)
                fullwidthInput = Manifest.tolerant(c, .fullwidthInput, as: Bool.self)
                outputToSimplified = Manifest.tolerant(c, .outputToSimplified, as: Bool.self)
            }
        }

        // MARK: Settings schema

        struct SettingsSection: Decodable {
            let title: Localizable
            let description: Localizable?
            var fields: [SettingsField]

            private enum CodingKeys: String, CodingKey { case title, description, fields }

            init(from decoder: Decoder) throws {
                let c = try decoder.container(keyedBy: CodingKeys.self)
                // title required: throw bubbles up so Manifest drops this
                // entire section (and logs which one died).
                title = try c.decode(Localizable.self, forKey: .title)
                // description tolerant: missing OK, type-mismatch silent nil
                // (the section content is more valuable than its caption).
                description = try? c.decode(Localizable.self, forKey: .description)
                // Per-field tolerance: broken field dropped + logged; section
                // still renders with the remaining fields.
                var arr = try c.nestedUnkeyedContainer(forKey: .fields)
                var collected: [SettingsField] = []
                while !arr.isAtEnd {
                    do {
                        collected.append(try arr.decode(SettingsField.self))
                    } catch {
                        _ = try? arr.decode(AnyDecodable.self)
                        Logger.javaScriptEngine.error(
                            "manifest settings field dropped: \(String(describing: error), privacy: .public)"
                        )
                    }
                }
                fields = collected
            }
        }

        enum SettingsField: Decodable {
            case picker(PickerField)
            case toggle(ToggleField)
            case textField(TextFieldField)
            case number(NumberField)
            case multiSelect(MultiSelectField)
            case system(SystemField)

            var key: String {
                switch self {
                case .picker(let f):      return f.key
                case .toggle(let f):      return f.key
                case .textField(let f):   return f.key
                case .number(let f):      return f.key
                case .multiSelect(let f): return f.key
                case .system(let f):      return f.key
                }
            }

            private enum TypeKey: String, CodingKey { case type, key }

            init(from decoder: Decoder) throws {
                let c = try decoder.container(keyedBy: TypeKey.self)
                let type = try c.decode(String.self, forKey: .type)
                guard try !c.decode(String.self, forKey: .key).isEmpty else {
                    throw DecodingError.dataCorruptedError(
                        forKey: TypeKey.key, in: c,
                        debugDescription: "settings field key must not be empty"
                    )
                }
                switch type {
                case "picker":      self = .picker(try PickerField(from: decoder))
                case "toggle":      self = .toggle(try ToggleField(from: decoder))
                case "textField":   self = .textField(try TextFieldField(from: decoder))
                case "number":      self = .number(try NumberField(from: decoder))
                case "multiSelect": self = .multiSelect(try MultiSelectField(from: decoder))
                case "system":      self = .system(try SystemField(from: decoder))
                default:
                    throw DecodingError.dataCorruptedError(
                        forKey: TypeKey.type, in: c,
                        debugDescription: "unknown settings field type: \(type)"
                    )
                }
            }
        }

        /// Borrows a host-provided UI / label / storage. `key` picks the
        /// feature (currently only `"enableAssociatedMode"`); unknown keys
        /// throw at decode.
        struct SystemField: Decodable {
            static let supportedKeys: Set<String> = ["enableAssociatedMode"]

            let key: String
            let defaultValue: Bool?

            private enum CodingKeys: String, CodingKey {
                case key, defaultValue = "default"
            }

            init(from decoder: Decoder) throws {
                let c = try decoder.container(keyedBy: CodingKeys.self)
                let parsedKey = try c.decode(String.self, forKey: .key)
                guard Self.supportedKeys.contains(parsedKey) else {
                    throw DecodingError.dataCorruptedError(
                        forKey: CodingKeys.key, in: c,
                        debugDescription: "unknown system field key: \(parsedKey)"
                    )
                }
                self.key = parsedKey
                self.defaultValue = try c.decodeIfPresent(Bool.self, forKey: .defaultValue)
            }
        }

        struct PickerField: Decodable {
            let key: String
            let label: Localizable
            let description: Localizable?
            let options: [PickerOption]
            let style: PickerStyle?
            let `default`: PickerDefault?
            let disabledWhen: Condition?
            let hiddenWhen: Condition?
        }

        struct ToggleField: Decodable {
            let key: String
            let label: Localizable
            let description: Localizable?
            let `default`: Bool
            let disabledWhen: Condition?
            let hiddenWhen: Condition?
        }

        struct TextFieldField: Decodable {
            let key: String
            let label: Localizable
            let description: Localizable?
            let placeholder: Localizable?
            let `default`: String?
            let disabledWhen: Condition?
            let hiddenWhen: Condition?
        }

        struct NumberField: Decodable {
            let key: String
            let label: Localizable
            let description: Localizable?
            let min: Double?
            let max: Double?
            let step: Double?
            let `default`: Double
            let disabledWhen: Condition?
            let hiddenWhen: Condition?
        }

        struct MultiSelectField: Decodable {
            let key: String
            let label: Localizable
            let description: Localizable?
            let options: [PickerOption]
            let `default`: [PickerDefault]?
            let disabledWhen: Condition?
            let hiddenWhen: Condition?
        }

        struct PickerOption: Decodable {
            let text: Localizable
            let value: JSONValue
            let tag: String?

            private enum CodingKeys: String, CodingKey { case text, value, tag }

            init(from decoder: Decoder) throws {
                // Shorthand: `"foo"` → text/value/tag all become "foo".
                if let s = try? decoder.singleValueContainer().decode(String.self) {
                    self.text = .literal(s)
                    self.value = .string(s)
                    self.tag = s
                    return
                }
                let c = try decoder.container(keyedBy: CodingKeys.self)
                let text = try c.decode(Localizable.self, forKey: .text)

                // When text is a localized map, value MUST be explicit (otherwise
                // throw — the parent picker / multiSelect is dropped wholesale by
                // SettingsSection's tolerant decode). tag stays optional even
                // there: a missing tag just means the option can't be referenced
                // by tag-based `default`.
                let textLiteral: String? = {
                    if case .literal(let s) = text { return s } else { return nil }
                }()

                let value: JSONValue
                if let v = try? c.decode(JSONValue.self, forKey: .value) {
                    value = v
                } else if let s = textLiteral {
                    value = .string(s)
                } else {
                    throw DecodingError.dataCorruptedError(
                        forKey: .value, in: c,
                        debugDescription: "value required when text is localized")
                }

                let tag: String?
                if let t = try? c.decode(String.self, forKey: .tag) {
                    tag = t
                } else if let s = textLiteral {
                    tag = s
                } else {
                    tag = nil
                }

                self.text = text
                self.value = value
                self.tag = tag
            }
        }

        /// Top-level `default` for picker / multiSelect fields. Manifest
        /// authors reference an option by index (Int) or tag (String). The
        /// referenced option's `value` is resolved at use time (see
        /// `PickerField.defaultValue` / `MultiSelectField.defaultValues`).
        ///
        /// A String default ONLY matches against option `tag`, never `value`.
        /// `value` may be an object/array/number/bool — string equality won't
        /// generalize. Authors who want to reference by value must give the
        /// option an explicit `tag` matching that name.
        enum PickerDefault: Decodable {
            case index(Int)
            case tag(String)

            init(from decoder: Decoder) throws {
                let c = try decoder.singleValueContainer()
                // Int first; otherwise a numeric JSON literal would decode as String.
                if let i = try? c.decode(Int.self) { self = .index(i); return }
                if let s = try? c.decode(String.self) { self = .tag(s); return }
                throw DecodingError.typeMismatch(
                    PickerDefault.self,
                    DecodingError.Context(
                        codingPath: decoder.codingPath,
                        debugDescription: "expected Int (index) or String (tag)"
                    )
                )
            }
        }

        /// Cases align with SwiftUI `.pickerStyle(.menu)` / `.radioGroup`
        /// so manifest authors who know SwiftUI aren't surprised by a
        /// different name. `auto` resolves at render time by options count.
        enum PickerStyle: String, Decodable { case auto, menu, radioGroup }

        /// Recursive boolean condition for `disabledWhen` / `hiddenWhen`.
        /// Bad structure throws (not silently treated as "no condition") so
        /// `SettingsSection`'s per-field tolerant decode drops the offending
        /// field — a broken rule should surface as a missing UI, not as a
        /// field that quietly ignores its own constraint.
        indirect enum Condition: Decodable {
            case leaf(key: String, op: Operator)
            case allOf([Condition])
            case anyOf([Condition])
            case not(Condition)

            enum Operator {
                case equals(JSONValue)
                case notEquals(JSONValue)
                case `in`([JSONValue])
                case notIn([JSONValue])
            }

            private enum CodingKeys: String, CodingKey {
                case key, equals, notEquals, `in`, notIn, allOf, anyOf, not
            }

            init(from decoder: Decoder) throws {
                if let arr = try? decoder.singleValueContainer().decode([Condition].self) {
                    self = .allOf(arr); return
                }
                let c = try decoder.container(keyedBy: CodingKeys.self)
                if let inner = try? c.decode([Condition].self, forKey: .allOf) {
                    self = .allOf(inner); return
                }
                if let inner = try? c.decode([Condition].self, forKey: .anyOf) {
                    self = .anyOf(inner); return
                }
                if let inner = try? c.decode(Condition.self, forKey: .not) {
                    self = .not(inner); return
                }
                let key = try c.decode(String.self, forKey: .key)
                if let v = try? c.decode(JSONValue.self, forKey: .equals) {
                    self = .leaf(key: key, op: .equals(v)); return
                }
                if let v = try? c.decode(JSONValue.self, forKey: .notEquals) {
                    self = .leaf(key: key, op: .notEquals(v)); return
                }
                if let vs = try? c.decode([JSONValue].self, forKey: .in) {
                    self = .leaf(key: key, op: .in(vs)); return
                }
                if let vs = try? c.decode([JSONValue].self, forKey: .notIn) {
                    self = .leaf(key: key, op: .notIn(vs)); return
                }
                throw DecodingError.dataCorruptedError(
                    forKey: .key, in: c,
                    debugDescription: "leaf condition needs one of: equals, notEquals, in, notIn"
                )
            }
        }

        // MARK: Menu schema

        /// One manifest-declared IME-menu entry.
        enum MenuItem: Decodable {
            case toggle(ToggleField)
            case divider(DividerMenuItem)

            /// nil for dividers — they carry no value.
            var key: String? {
                switch self {
                case .toggle(let field): return field.key
                case .divider:           return nil
                }
            }

            var hiddenWhen: Condition? {
                switch self {
                case .toggle(let field): return field.hiddenWhen
                case .divider(let item): return item.hiddenWhen
                }
            }

            var disabledWhen: Condition? {
                switch self {
                case .toggle(let field): return field.disabledWhen
                case .divider:           return nil
                }
            }

            private enum TypeKey: String, CodingKey { case type }

            init(from decoder: Decoder) throws {
                let c = try decoder.container(keyedBy: TypeKey.self)
                let type = try c.decode(String.self, forKey: .type)
                switch type {
                case "toggle":  self = .toggle(try ToggleField(from: decoder))
                case "divider": self = .divider(try DividerMenuItem(from: decoder))
                default:
                    throw DecodingError.dataCorruptedError(
                        forKey: TypeKey.type, in: c,
                        debugDescription: "unknown menu item type: \(type)"
                    )
                }
            }
        }

        /// Separator. `hiddenWhen` lets it disappear with its group.
        struct DividerMenuItem: Decodable {
            let hiddenWhen: Condition?
        }
    }

    // MARK: Manifest helper types

    /// Manifest-resolved localized string: a literal `String` or a
    /// `{ <locale>: <String> }` map. Map resolution follows the contract's
    /// Localizable rules; the final fallback sorts keys because
    /// `Dictionary.first` would flicker between launches.
    nonisolated enum Localizable: Decodable {
        case literal(String)
        case map([String: String])

        init(from decoder: Decoder) throws {
            let c = try decoder.singleValueContainer()
            if let s = try? c.decode(String.self) { self = .literal(s); return }
            self = .map(try c.decode([String: String].self))
        }

        func resolved(languages: [String] = Locale.preferredLanguages) -> String {
            switch self {
            case .literal(let text): return text
            case .map(let dict):
                var seen = Set<String>()
                for language in languages {
                    // A redundant script ahead of a region goes, leaving the
                    // shape a POSIX locale yields (zh-TW) so every host probes
                    // the map in the same order. A bare script tag is itself a
                    // map key and stays.
                    let tag = language.split(separator: "-").count > 2
                        ? JavaScriptEngine.normalizeBCP47(language) : language
                    guard seen.insert(tag).inserted else { continue }
                    for key in Self.lookupKeysForLanguage(tag) {
                        if let value = dict[key] { return value }
                    }
                }
                if let value = dict["en"] { return value }
                return dict.keys.sorted().first.flatMap { dict[$0] } ?? ""
            }
        }

        /// A Chinese preference also probes the script key its tag implies
        /// and that script's representative region, so a zh-TW preference
        /// can pick a zh-Hant manifest value and vice versa.
        private static func lookupKeysForLanguage(_ language: String) -> [String] {
            var keys = [language]
            if language.split(separator: "-").first?.lowercased() == "zh" {
                switch Locale.Language(identifier: language).script?.identifier {
                case "Hant": keys += ["zh-Hant", "zh-TW"]
                case "Hans": keys += ["zh-Hans", "zh-CN"]
                default: break
                }
            }
            if let dash = language.firstIndex(of: "-") {
                keys.append(String(language[..<dash]))
            }
            return keys
        }
    }

    /// Full JSON value tree — string / number / bool / null / array / object.
    /// Used for option values (`PickerOption.value`) and stored settings
    /// (`<engineID>_manifestSettings` blob). Hashable so SwiftUI Picker tags
    /// work for object cases via Swift-synthesized deep equality.
    nonisolated indirect enum JSONValue: Hashable, Codable {
        case null
        case bool(Bool)
        case number(Double)
        case string(String)
        case array([JSONValue])
        case object([String: JSONValue])

        init(from decoder: Decoder) throws {
            let c = try decoder.singleValueContainer()
            if c.decodeNil() { self = .null; return }
            // Bool first: some JSONDecoder versions accept `true` as Double 1.0.
            if let v = try? c.decode(Bool.self) { self = .bool(v); return }
            if let v = try? c.decode(Double.self) { self = .number(v); return }
            if let v = try? c.decode(String.self) { self = .string(v); return }
            if let v = try? c.decode([JSONValue].self) { self = .array(v); return }
            if let v = try? c.decode([String: JSONValue].self) { self = .object(v); return }
            throw DecodingError.typeMismatch(
                JSONValue.self,
                DecodingError.Context(
                    codingPath: decoder.codingPath,
                    debugDescription: "invalid JSON value"
                )
            )
        }

        func encode(to encoder: Encoder) throws {
            var c = encoder.singleValueContainer()
            switch self {
            case .null:           try c.encodeNil()
            case .bool(let v):    try c.encode(v)
            case .number(let v):  try c.encode(v)
            case .string(let v):  try c.encode(v)
            case .array(let v):   try c.encode(v)
            case .object(let v):  try c.encode(v)
            }
        }
    }

    /// Sentinel for advancing an UnkeyedDecodingContainer past a slot
    /// that failed to decode as the target type. Without consuming the
    /// slot, the decoder's currentIndex doesn't move and the loop spins.
    fileprivate nonisolated struct AnyDecodable: Decodable {
        init(from decoder: Decoder) throws {}
    }
}

// MARK: - PickerDefault resolution

extension JavaScriptEngine.Manifest.PickerDefault {
    /// nil for unresolvable index (out of range) or tag (no matching option).
    func resolve(
        against options: [JavaScriptEngine.Manifest.PickerOption]
    ) -> JavaScriptEngine.JSONValue? {
        switch self {
        case .index(let i):
            return options.indices.contains(i) ? options[i].value : nil
        case .tag(let t):
            return options.first { $0.tag == t }?.value
        }
    }
}

extension JavaScriptEngine.Manifest.PickerField {
    /// Resolved value of `default`. Falls back to options[0]'s value when
    /// `default` is missing or unresolvable; `.null` only when `options` is
    /// empty (manifest schema bug — picker with no options).
    var defaultValue: JavaScriptEngine.JSONValue {
        self.default?.resolve(against: options) ?? options.first?.value ?? .null
    }

    /// A stored value one of the options holds; nil for anything else.
    func sanitized(_ v: JavaScriptEngine.JSONValue) -> JavaScriptEngine.JSONValue? {
        options.contains { $0.value == v } ? v : nil
    }
}

extension JavaScriptEngine.Manifest.NumberField {
    /// nil when `min` is above `max`, so no value fits.
    var bounds: ClosedRange<Double>? {
        let lower = min ?? -.greatestFiniteMagnitude
        let upper = max ?? .greatestFiniteMagnitude
        return lower <= upper ? lower...upper : nil
    }

    /// A stored number within `bounds`; nil for anything else.
    func sanitized(_ v: JavaScriptEngine.JSONValue) -> Double? {
        guard case .number(let n) = v, let bounds, bounds.contains(n) else { return nil }
        return n
    }

    /// `value` with the decimals it takes to show every number stepping can
    /// reach.
    func formatted(_ value: Double) -> String {
        let numbers = [step, min, max, self.default].compactMap { $0 }
        let decimals = (0..<15).first { count in
            numbers.allSatisfy { Double(String(format: "%.\(count)f", $0)) == $0 }
        } ?? 15
        return String(format: "%.\(decimals)f", value)
    }
}

extension JavaScriptEngine.Manifest.MultiSelectField {
    /// Unresolvable entries silently skipped; empty array when `default` is nil.
    var defaultValues: [JavaScriptEngine.JSONValue] {
        (self.default ?? []).compactMap { $0.resolve(against: options) }
    }

    /// The elements of a stored array that an option holds; nil when the
    /// value is no array, or has elements but none of those.
    func sanitized(_ v: JavaScriptEngine.JSONValue) -> [JavaScriptEngine.JSONValue]? {
        guard case .array(let arr) = v else { return nil }
        let kept = arr.filter { stored in options.contains { $0.value == stored } }
        return arr.isEmpty || !kept.isEmpty ? kept : nil
    }
}

// MARK: - SettingsField schema introspection

extension JavaScriptEngine.Manifest.SettingsField {
    /// What a stored `JSONValue` becomes under the schema this field
    /// declares, or nil when it does not fit.
    func sanitized(_ v: JavaScriptEngine.JSONValue) -> JavaScriptEngine.JSONValue? {
        switch self {
        case .toggle:
            if case .bool = v { return v }
        case .textField:
            if case .string = v { return v }
        case .number(let f):
            if let n = f.sanitized(v) { return .number(n) }
        case .picker(let f):
            return f.sanitized(v)
        case .multiSelect(let f):
            if let kept = f.sanitized(v) { return .array(kept) }
        case .system:
            break  // intercepted in sanitizedSettings
        }
        return nil
    }

    /// Field-declared default expressed as `JSONValue`. For picker / multiSelect
    /// this routes through `PickerDefault.resolve`; scalar fields wrap their
    /// typed `default` property.
    var defaultJSONValue: JavaScriptEngine.JSONValue {
        switch self {
        case .toggle(let f):      return .bool(f.default)
        case .textField(let f):   return .string(f.default ?? "")
        case .number(let f):      return .number(f.default)
        case .picker(let f):      return f.defaultValue
        case .multiSelect(let f): return .array(f.defaultValues)
        case .system(let f):      return .bool(f.defaultValue ?? false)
        }
    }

    var disabledWhen: JavaScriptEngine.Manifest.Condition? {
        switch self {
        case .picker(let f):      return f.disabledWhen
        case .toggle(let f):      return f.disabledWhen
        case .textField(let f):   return f.disabledWhen
        case .number(let f):      return f.disabledWhen
        case .multiSelect(let f): return f.disabledWhen
        case .system:             return nil   // not supported on system fields
        }
    }

    var hiddenWhen: JavaScriptEngine.Manifest.Condition? {
        switch self {
        case .picker(let f):      return f.hiddenWhen
        case .toggle(let f):      return f.hiddenWhen
        case .textField(let f):   return f.hiddenWhen
        case .number(let f):      return f.hiddenWhen
        case .multiSelect(let f): return f.hiddenWhen
        case .system:             return nil
        }
    }
}

// MARK: - Condition evaluation

extension JavaScriptEngine.Manifest.Condition {
    /// Lookup missing key resolves to `.null`. Operator semantics against
    /// `.null` are well-defined (Hashable JSONValue): `equals: null` → true,
    /// `equals: x` (x ≠ null) → false, `notEquals: x` → true, `notIn: [...]`
    /// → true (assuming `.null` not in the list). A typo'd key therefore
    /// flips `notEquals` / `notIn` to permanently satisfied — manifest
    /// authors must diff-check before shipping a rename.
    func evaluate(_ values: [String: JavaScriptEngine.JSONValue]) -> Bool {
        switch self {
        case .leaf(let key, let op):
            let v = values[key] ?? .null
            switch op {
            case .equals(let x):    return v == x
            case .notEquals(let x): return v != x
            case .in(let xs):       return xs.contains(v)
            case .notIn(let xs):    return !xs.contains(v)
            }
        case .allOf(let cs): return cs.allSatisfy { $0.evaluate(values) }
        case .anyOf(let cs): return cs.contains   { $0.evaluate(values) }
        case .not(let c):    return !c.evaluate(values)
        }
    }
}
