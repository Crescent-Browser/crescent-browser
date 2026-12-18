import Foundation

/// One call to the accounts service: a method, a path under `/api/auth` (or, starting with `/`, from the origin: `/api/link`), a JSON body
/// and, once signed in, the Bearer token.
struct AccountRequest: Sendable, Equatable {
    var method: String
    var path: String
    var body: Data?
    var token: String?
    /// Extra headers (none today; the iOS-only Apple revoke header would go here).
    var headers: [String: String] = [:]
}

/// `status` is 0 when no response arrived (offline, timed out, refused redirect, oversized body).
struct AccountResponse: Sendable, Equatable {
    var status: Int
    var body: Data
    static let none = AccountResponse(status: 0, body: Data())
}

protocol AccountTransport: Sendable {
    func send(_ request: AccountRequest) async -> AccountResponse
}

/// The accounts service over `URLSession`, as `docs/device-sign-in.md` asks of native clients: no cookies (an ephemeral session that stores
/// none and sends none), no `Origin` header, no redirects followed (the token must never follow one elsewhere), no cache, bodies capped
/// (`AccountRules.responseLimit`: 64 KiB but for a ready enrollment), and nothing logged.
final class URLSessionAccountTransport: AccountTransport, @unchecked Sendable {
    let origin: URL
    private let session: URLSession

    /// `protocolClasses` is for tests, which answer from a stub.
    init(origin: URL, timeout: TimeInterval = 20, protocolClasses: [AnyClass]? = nil) {
        self.origin = origin
        let configuration = URLSessionConfiguration.ephemeral
        if let protocolClasses { configuration.protocolClasses = protocolClasses }
        configuration.httpCookieStorage = nil
        configuration.httpShouldSetCookies = false
        configuration.httpCookieAcceptPolicy = .never
        configuration.urlCache = nil
        configuration.requestCachePolicy = .reloadIgnoringLocalAndRemoteCacheData
        configuration.timeoutIntervalForRequest = timeout
        configuration.timeoutIntervalForResource = timeout * 2
        configuration.waitsForConnectivity = false
        let queue = OperationQueue()
        queue.maxConcurrentOperationCount = 1
        // The delegate refuses redirects; URLSession keeps a strong reference to it until invalidated, which is the app's lifetime here.
        self.session = URLSession(configuration: configuration, delegate: RedirectRefuser(), delegateQueue: queue)
    }

    func send(_ request: AccountRequest) async -> AccountResponse {
        // (a query is not part of the path: appended as a path component its `?` would be escaped)
        let parts = request.path.split(separator: "?", maxSplits: 1).map(String.init)
        let path = parts.first ?? ""
        var target = path.hasPrefix("/") ? origin.appendingPathComponent(String(path.dropFirst())) : AccountRules.endpoint(origin, path)
        if parts.count == 2, var components = URLComponents(url: target, resolvingAgainstBaseURL: false) {
            components.percentEncodedQuery = parts[1]
            target = components.url ?? target
        }
        var url = URLRequest(url: target)
        url.httpMethod = request.method
        url.httpShouldHandleCookies = false
        if let body = request.body {
            url.httpBody = body
            url.setValue("application/json", forHTTPHeaderField: "Content-Type")
        }
        url.setValue("application/json", forHTTPHeaderField: "Accept")
        if let token = request.token { url.setValue("Bearer \(token)", forHTTPHeaderField: "Authorization") }
        for (name, value) in request.headers { url.setValue(value, forHTTPHeaderField: name) }
        let limit = AccountRules.responseLimit(method: request.method, path: request.path)
        do {
            // The cap is kept while the body arrives, not after it is all in memory: a longer body is cut off at the cap.
            let (bytes, response) = try await session.bytes(for: url)
            guard let http = response as? HTTPURLResponse, response.expectedContentLength <= Int64(limit) else { bytes.task.cancel(); return .none }
            var data = Data()
            for try await byte in bytes {
                data.append(byte)
                if data.count > limit { bytes.task.cancel(); return .none }
            }
            // A redirect that was refused arrives as the 3xx itself: treat it as no answer.
            if (300..<400).contains(http.statusCode) { return .none }
            return AccountResponse(status: http.statusCode, body: data)
        } catch {
            return .none
        }
    }

    private final class RedirectRefuser: NSObject, URLSessionTaskDelegate {
        func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                        newRequest request: URLRequest) async -> URLRequest? { nil }
    }
}
