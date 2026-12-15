// Copyright 2026 Crescent Authors. MIT License.
import XCTest
@testable import Crescent

@MainActor
final class SuggestionClientTests: XCTestCase {
    private actor Trace {
        var delays: [Duration] = []
        var requests: [URLRequest] = []
        var allowed = true
        func wait(_ duration: Duration) { delays.append(duration) }
        func record(_ request: URLRequest) { requests.append(request) }
        func disable() { allowed = false }
    }

    func testAdapterRequestsUseOnlyTheFixedOriginAndEncodedTerms() async throws {
        let trace = Trace()
        let client = SuggestionClient(transport: { request in
            await trace.record(request)
            return Data(#"["red & blue",["red & blue sky","red & blue sky","red & blue https://example.com/path"]]"#.utf8)
        }, delay: { await trace.wait($0) })
        for engine in SearchEngine.all {
            let response = await client.suggestions(for: "  red & blue  ", engine: engine)
            XCTAssertEqual(response, ["red & blue sky"])
        }
        let requests = await trace.requests
        let delays = await trace.delays
        XCTAssertEqual(delays, Array(repeating: .milliseconds(300), count: 6))
        XCTAssertEqual(Set(requests.compactMap { $0.url?.host }).count, 6)
        for request in requests {
            let parts = URLComponents(url: try XCTUnwrap(request.url), resolvingAgainstBaseURL: false)
            XCTAssertEqual(parts?.scheme, "https")
            XCTAssertEqual(parts?.queryItems?.last?.value, "red & blue")
            XCTAssertEqual(request.httpMethod, "GET")
            XCTAssertFalse(request.httpShouldHandleCookies)
            for name in ["Cookie", "Authorization", "Referer"] { XCTAssertNil(request.value(forHTTPHeaderField: name)) }
            XCTAssertEqual(request.value(forHTTPHeaderField: "Accept-Language"), "*")
            XCTAssertEqual(request.cachePolicy, .reloadIgnoringLocalCacheData)
            XCTAssertEqual(request.timeoutInterval, 2)
        }
    }

    func testSensitiveTextAndUnrecognizedEngineNeverReachTransport() async {
        let client = SuggestionClient(transport: { _ in
            XCTFail("Sensitive text or an unapproved engine reached the transport")
            return Data()
        }, delay: { _ in XCTFail("Sensitive input must be gated before starting the debounce") })
        for input in ["", "x", "example.com", "https://example.com/", "maps example.com/path", "check user%40example.com",
                      "use crescent-pair://sample", "maps [::1]", "line%0abreak", "maps office.local"] {
            let response = await client.suggestions(for: input, engine: .engine("google"))
            XCTAssertEqual(response, [], input)
        }
        let fake = SearchEngine(id: "google", name: "Google", template: "https://example.com/search?q=%s")
        let response = await client.suggestions(for: "maps", engine: fake)
        XCTAssertEqual(response, [])
    }

    func testDisablingBetweenSendAndReplyDiscardsResponse() async {
        let trace = Trace()
        let client = SuggestionClient(transport: { _ in
            await trace.disable()
            return Data(#"["maps",["maps routes"]]"#.utf8)
        }, delay: { _ in })
        let values = await client.suggestions(for: "maps", engine: .engine("google")) { await trace.allowed }
        XCTAssertEqual(values, [])
    }

    func testDecoderRejectsWrongEchoMalformedAndOversizeBodies() {
        for data in [Data(#"["map",["maps routes"]]"#.utf8), Data("invalid JSON".utf8),
                     Data(repeating: 32, count: SuggestionClient.maxBytes + 1)] {
            XCTAssertEqual(SuggestionClient.decode(data, query: "maps"), [])
        }
    }
}
