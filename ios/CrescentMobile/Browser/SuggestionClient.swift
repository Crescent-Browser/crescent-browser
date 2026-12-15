// Copyright 2026 Crescent Authors. MIT License.
import Foundation

enum SuggestionProviders {
    struct Endpoint: Sendable {
        let base: String
        let parameter: String
        var options: [String: String] = [:]

        func request(terms: String) -> URLRequest? {
            guard var parts = URLComponents(string: base) else { return nil }
            let allowed = CharacterSet.urlQueryAllowed.subtracting(CharacterSet(charactersIn: "&+=#%"))
            guard let encoded = terms.addingPercentEncoding(withAllowedCharacters: allowed) else { return nil }
            let fixed = options.sorted { $0.key < $1.key }.map { "\($0.key)=\($0.value)" }
            parts.percentEncodedQuery = (fixed + ["\(parameter)=\(encoded)"]).joined(separator: "&")
            guard let url = parts.url, url.scheme == "https" else { return nil }
            var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 2)
            request.httpMethod = "GET"
            request.httpShouldHandleCookies = false
            request.setValue("application/json", forHTTPHeaderField: "Accept")
            request.setValue("CrescentMobile", forHTTPHeaderField: "User-Agent")
            // Give CFNetwork a language-neutral value instead of exposing device languages.
            request.setValue("*", forHTTPHeaderField: "Accept-Language")
            return request
        }
    }

    // Only these built-in search engine identities may transmit suggestions.
    static let allowed: [String: Endpoint] = [
        "google": .init(base: "https://suggestqueries.google.com/complete/search", parameter: "q", options: ["client": "firefox"]),
        "duckduckgo": .init(base: "https://duckduckgo.com/ac/", parameter: "q", options: ["type": "list"]),
        "bing": .init(base: "https://www.bing.com/osjson.aspx", parameter: "query"),
        "brave": .init(base: "https://search.brave.com/api/suggest", parameter: "q"),
        "ecosia": .init(base: "https://ac.ecosia.org", parameter: "q", options: ["type": "list"]),
        "kagi": .init(base: "https://kagisuggest.com/api/autosuggest", parameter: "q"),
    ]

    static func endpoint(for engine: SearchEngine) -> Endpoint? {
        guard SearchEngine.all.contains(engine) else { return nil }
        return allowed[engine.id]
    }
}

struct SuggestionClient: Sendable {
    typealias Transport = @Sendable (URLRequest) async throws -> Data
    typealias Delay = @Sendable (Duration) async throws -> Void

    static let maxBytes = 32 * 1024
    private let transport: Transport
    private let delay: Delay

    init(transport: @escaping Transport = Self.fetch, delay: @escaping Delay = { try await Task.sleep(for: $0) }) {
        self.transport = transport
        self.delay = delay
    }

    func suggestions(for raw: String, engine: SearchEngine,
                     stillAllowed: @Sendable () async -> Bool = { true }) async -> [String] {
        let intent = AddressIntent.classify(raw)
        // The shared fixture describes lexical eligibility. The mobile request
        // policy additionally holds back complete addresses, including bare domains.
        guard intent.kind == .search, intent.lookup, let terms = intent.target,
              let request = SuggestionProviders.endpoint(for: engine)?.request(terms: terms) else { return [] }
        do {
            try await delay(.milliseconds(300))
            try Task.checkCancellation()
            guard await stillAllowed() else { return [] }
            try Task.checkCancellation()
            let data = try await transport(request)
            try Task.checkCancellation()
            guard await stillAllowed(), !Task.isCancelled else { return [] }
            return Self.decode(data, query: terms)
        } catch { return [] }
    }

    static func decode(_ data: Data, query: String) -> [String] {
        guard data.count <= maxBytes,
              let array = try? JSONSerialization.jsonObject(with: data) as? [Any], array.count >= 2,
              let echo = array[0] as? String, echo == query, let offered = array[1] as? [Any] else { return [] }
        var seen = Set([SearchTerms.key(query)])
        var accepted: [String] = []
        for item in offered.prefix(10) {
            guard let text = item as? String, SearchTerms.safe(text),
                  SearchTerms.match(query, in: text) != nil,
                  seen.insert(SearchTerms.key(text)).inserted else { continue }
            accepted.append(text)
        }
        return accepted
    }

    private final class Delegate: NSObject, URLSessionTaskDelegate {
        func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                        newRequest request: URLRequest) async -> URLRequest? { nil }

        func urlSession(_ session: URLSession, task: URLSessionTask,
                        didReceive challenge: URLAuthenticationChallenge) async -> (URLSession.AuthChallengeDisposition, URLCredential?) {
            challenge.protectionSpace.authenticationMethod == NSURLAuthenticationMethodServerTrust
                ? (.performDefaultHandling, nil) : (.cancelAuthenticationChallenge, nil)
        }
    }

    private static func fetch(_ request: URLRequest) async throws -> Data {
        let configuration = URLSessionConfiguration.ephemeral
        configuration.httpCookieStorage = nil
        configuration.httpShouldSetCookies = false
        configuration.urlCredentialStorage = nil
        configuration.urlCache = nil
        configuration.requestCachePolicy = .reloadIgnoringLocalCacheData
        configuration.timeoutIntervalForRequest = 2
        configuration.timeoutIntervalForResource = 2
        let session = URLSession(configuration: configuration, delegate: Delegate(), delegateQueue: nil)
        defer { session.invalidateAndCancel() }
        let (body, response) = try await session.bytes(for: request)
        guard let http = response as? HTTPURLResponse, (200..<300).contains(http.statusCode),
              http.expectedContentLength <= maxBytes, http.url == request.url else {
            throw URLError(.badServerResponse)
        }
        var data = Data()
        for try await byte in body {
            guard data.count < maxBytes else { throw URLError(.dataLengthExceedsMaximum) }
            data.append(byte)
        }
        return data
    }
}
