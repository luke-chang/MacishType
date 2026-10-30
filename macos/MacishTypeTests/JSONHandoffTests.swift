import JavaScriptCore
import Testing

private typealias JSONValue = JavaScriptEngine.JSONValue

@MainActor
struct JSONHandoffTests {
    private let context = JSContext()!

    private func evaluate(_ object: JSValue, _ script: String) -> String? {
        context.setObject(object, forKeyedSubscript: "value" as NSString)
        return context.evaluateScript(script)?.toString()
    }

    private func evaluate(_ dictionary: [String: some Encodable], _ script: String) -> String? {
        evaluate(JavaScriptEngine.jsObject(dictionary, in: context), script)
    }

    @Test func protoKeysStayOwnProperties() {
        let settings: [String: JSONValue] = [
            "__proto__": .object(["leaked": .bool(true)]),
            "nested": .object(["__proto__": .number(1)]),
        ]
        #expect(evaluate(settings, "Object.keys(value).sort().join()") == "__proto__,nested")
        #expect(evaluate(settings, """
            Object.getPrototypeOf(value) === Object.prototype && value.leaked === undefined
              && Object.getPrototypeOf(value.nested) === Object.prototype
              && Object.hasOwn(value.nested, '__proto__')
            """) == "true")
    }

    @Test func keysArriveSorted() {
        let settings: [String: JSONValue] = [
            "b": .number(1), "c": .number(2), "a": .object(["z": .null, "y": .null]),
        ]
        #expect(evaluate(settings, "Object.keys(value).join() + '|' + Object.keys(value.a).join()")
            == "a,b,c|y,z")
    }

    /// Settings are pushed again after engine code has run.
    @Test func ignoresAnEngineReplacingJSONParse() {
        context.evaluateScript("JSON.parse = () => ({})")
        #expect(evaluate(["key": "value"], "value.key") == "value")
    }

    /// Lookup tables keep canonically equivalent keys apart, and a
    /// `__proto__` key stays an own property there too.
    @Test func exactKeysStayDistinct() {
        let table: [ExactString: Int] = [
            ExactString("\u{5140}"): 1, ExactString("\u{FA0C}"): 2, ExactString("__proto__"): 3,
        ]
        #expect(evaluate(JavaScriptEngine.jsObject(table, in: context), """
            Object.keys(value).length === 3 && value['\\u5140'] === 1 && value['\\uFA0C'] === 2
              && Object.hasOwn(value, '__proto__') && Object.getPrototypeOf(value) === Object.prototype
            """) == "true")
    }

    /// JSONSerialization raises on a value it can't encode; the handoff
    /// yields an empty object instead.
    @Test func unencodableTableValueYieldsAnEmptyObject() {
        let table: [ExactString: Date] = [ExactString("a"): Date()]
        #expect(evaluate(JavaScriptEngine.jsObject(table, in: context), "Object.keys(value).length") == "0")
    }
}
