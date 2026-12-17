import CryptoKit
import Darwin
import Foundation
import Network

/// One HTTP/1.1 request to the Hub (SPEC 10). The route is never trusted: every answer that matters is signed.
public struct HTTPRequest: Sendable {
    public var method: String
    /// Path and query, as signed.
    public var path: String
    public var headers: [String: String]
    public var body: Data
    /// How long the request may go without a byte arriving (the transport's own default when `nil`). A file the phone is waiting for must not
    /// hang for ever when the Hub stops sending, so a file call sets it short.
    public var idleTimeout: TimeInterval?
    /// Told as the answer arrives: the bytes so far and the length the Hub declared (`nil` when it did not say).
    public var progress: (@Sendable (_ received: Int64, _ expected: Int64?) -> Void)?

    public init(method: String, path: String, headers: [String: String] = [:], body: Data = Data(), idleTimeout: TimeInterval? = nil,
                progress: (@Sendable (_ received: Int64, _ expected: Int64?) -> Void)? = nil) {
        self.method = method; self.path = path; self.headers = headers; self.body = body; self.idleTimeout = idleTimeout; self.progress = progress
    }
}

/// Why a request got no answer at all, as far as the system can tell. Only what a person can act on is told apart.
public enum HTTPFailure: Sendable, Equatable {
    /// No byte arrived for as long as the request allowed (a Hub that stopped sending, a route that is gone).
    case timedOut
    /// The system says there is no network for this request (offline, airplane mode, no data allowed).
    case offline
    /// The connection was refused, dropped or never made (nothing listens at that address, or something is in the way).
    case connection
    /// The answer was larger than SPEC 10 allows for that call, and was cut off.
    case tooLarge
    /// The caller gave up.
    case cancelled
    /// The system refused to connect to an address on this network because the phone's Local Network switch for this app is off.
    case localNetworkDenied

    /// Of two reasons nothing answered, the one that says more: the system's own refusals first (the Local Network switch, no network), then an
    /// address that hung, then one that refused. A path that changed while they were tried says nothing about the new one, and wins over all of them.
    public static func mostTelling(_ a: HTTPFailure?, _ b: HTTPFailure?) -> HTTPFailure? {
        let order: [HTTPFailure] = [.cancelled, .localNetworkDenied, .offline, .timedOut, .connection, .tooLarge]
        func rank(_ f: HTTPFailure?) -> Int { f.flatMap { order.firstIndex(of: $0) } ?? order.count }
        return rank(a) <= rank(b) ? a : b
    }
}

public struct HTTPResponse: Sendable {
    /// 0 when the network failed, or the answer was larger than SPEC 10 allows for that call (no answer at all).
    public var status: Int
    /// Header names in lower case.
    public var headers: [String: String]
    public var body: Data
    /// When `status` is 0: why, if the transport could tell.
    public var failure: HTTPFailure?

    public init(status: Int, headers: [String: String] = [:], body: Data = Data(), failure: HTTPFailure? = nil) {
        self.status = status; self.headers = headers; self.body = body; self.failure = failure
    }

    public static let unreachable = HTTPResponse(status: 0)
    public static func failed(_ failure: HTTPFailure) -> HTTPResponse { HTTPResponse(status: 0, failure: failure) }
}

/// Sends a request and returns the answer. A function, so any network stack (and any route) fits.
public protocol HubHTTP: Sendable {
    func send(_ request: HTTPRequest) async -> HTTPResponse
    /// Gives up on every request that is waiting for an answer, each of which then answers `.cancelled`. Called when the phone's network path
    /// changes (airplane mode off, a different Wi-Fi, cellular giving way to Wi-Fi): a request made on the old path may never be answered, and
    /// nothing else would end it before its timeout (40 seconds), so everything waiting on it would wait as long.
    func cancelInFlight()
}

public extension HubHTTP {
    func cancelInFlight() {}
}

/// Where a computer's Hub can be reached: an IP address and a port (a local address or a tailnet address). Never trusted: the Hub is
/// recognised by its pinned key, not by where it answers. A vault on Crescent Cloud is a `HostedHub`.
public struct HubEndpoint: Hashable, Sendable, Codable {
    public var host: String
    public var port: Int
    public init(host: String, port: Int) { self.host = host; self.port = port }

    /// `http://host:port` with an IPv6 literal bracketed; `nil` for anything that is not a usable address.
    public var baseURL: URL? {
        guard (1...65535).contains(port), !host.isEmpty, !host.contains("%"), !host.contains("/"), !host.contains("@") else { return nil }
        var components = URLComponents()
        components.scheme = "http"
        components.host = host.contains(":") && !host.hasPrefix("[") ? "[\(host)]" : host
        components.port = port
        return components.url
    }

    /// The addresses a Crescent Hub is reached on: this device (tests, the Simulator), a private network, a link-local address or a tailnet (all
    /// of which are private, CGNAT or unique-local). A pairing code is untrusted input: it must not make the phone send its identity to an
    /// address on the internet or to a name it has to resolve. The desktop only ever puts such addresses in a code.
    public var isLocalAddress: Bool {
        let bare = host.hasPrefix("[") && host.hasSuffix("]") ? String(host.dropFirst().dropLast()) : host
        var v4 = in_addr()
        if inet_pton(AF_INET, bare, &v4) == 1 {
            let a = UInt32(bigEndian: v4.s_addr)
            let b0 = Int(a >> 24), b1 = Int((a >> 16) & 0xFF)
            return b0 == 10 || b0 == 127 || (b0 == 172 && (16...31).contains(b1)) || (b0 == 192 && b1 == 168) || (b0 == 100 && (64...127).contains(b1)) || (b0 == 169 && b1 == 254)
        }
        var v6 = in6_addr()
        if inet_pton(AF_INET6, bare, &v6) == 1 {
            let bytes = withUnsafeBytes(of: &v6) { Array($0) }
            if bytes == [UInt8](repeating: 0, count: 15) + [1] { return true }       // ::1
            if bytes[0] & 0xFE == 0xFC { return true }                                // fc00::/7: unique local, which includes a tailnet's fd7a:115c:a1e0::/48
            if bytes[0] == 0xFE && bytes[1] & 0xC0 == 0x80 { return true }            // fe80::/10: link-local
        }
        return false
    }

    /// An address on the network the phone is joined to (a private or link-local one), which is what the Local Network switch governs; not this device,
    /// and not a tailnet's (100.64.0.0/10, fd7a:115c:a1e0::/48), which a VPN carries.
    public var isOnLocalNetwork: Bool {
        let bare = host.hasPrefix("[") && host.hasSuffix("]") ? String(host.dropFirst().dropLast()) : host
        var v4 = in_addr()
        if inet_pton(AF_INET, bare, &v4) == 1 {
            let a = UInt32(bigEndian: v4.s_addr)
            let b0 = Int(a >> 24), b1 = Int((a >> 16) & 0xFF)
            return b0 == 10 || (b0 == 172 && (16...31).contains(b1)) || (b0 == 192 && b1 == 168) || (b0 == 169 && b1 == 254)
        }
        var v6 = in6_addr()
        if inet_pton(AF_INET6, bare, &v6) == 1 {
            let bytes = withUnsafeBytes(of: &v6) { Array($0) }
            if bytes.starts(with: [0xFD, 0x7A, 0x11, 0x5C, 0xA1, 0xE0]) { return false }       // a tailnet's
            return bytes[0] & 0xFE == 0xFC || (bytes[0] == 0xFE && bytes[1] & 0xC0 == 0x80)
        }
        return false
    }
}

/// The largest answer SPEC 10 allows for a call: 1 MiB in general; the bootstrap and snapshot answers and a pairing approval (which carries
/// the whole chain) 48 MiB; a snapshot's file (`GET /v2/blob/<hash>`, SPEC 8.8) 12 MiB, raw bytes (transport.json `bodyLimits.blobGet`).
public enum HubLimits {
    public static let general = 1 << 20
    public static let large = 48 << 20
    public static let file = 12 << 20
    static let filePrefix = "/v2/blob/"

    /// The call of SPEC 10 in a path that was sent: the same path, or the part after `/v2/vaults/<vault>` (Crescent Cloud).
    static func call(in path: String) -> String {
        let prefix = "/v2/vaults/"
        guard path.hasPrefix(prefix), let slash = path.dropFirst(prefix.count).firstIndex(of: "/") else { return path }
        return String(path[slash...])
    }

    public static func responseLimit(forPath path: String) -> Int {
        let call = call(in: path)
        let bare = call.split(separator: "?", maxSplits: 1).first.map(String.init) ?? call
        if bare.hasPrefix(filePrefix) { return file }
        return ["/v2/bootstrap", "/v2/snapshot", "/v2/pair/status"].contains(bare) ? large : general
    }
}

/// `URLSession` to one Hub address. Ephemeral: no cookies, no cache, no credentials. The answer is collected as it arrives and the request
/// is cancelled as soon as it passes the limit for that call, so an oversized answer from a stale or hostile address cannot fill memory before
/// its signature is looked at. Plain HTTP to a local or tailnet address is allowed by `NSAllowsLocalNetworking` (the content is end-to-end
/// encrypted and every message is signed, SPEC 10.6).
public final class URLSessionHubHTTP: HubHTTP, @unchecked Sendable {
    public let base: URL
    private let session: URLSession
    /// For a snapshot's file: the same, but the whole transfer may take longer than a small call (a 12 MiB file over a slow route).
    private let bulk: URLSession
    private let collector = Collector()

    /// - Parameter timeout: per request; a long poll (`wait` up to 30 s) needs more than that.
    public init(base: URL, timeout: TimeInterval = 40) {
        self.base = base
        func configuration(resource: TimeInterval) -> URLSessionConfiguration {
            let configuration = URLSessionConfiguration.ephemeral
            configuration.requestCachePolicy = .reloadIgnoringLocalAndRemoteCacheData
            configuration.urlCache = nil
            configuration.httpShouldSetCookies = false
            configuration.httpCookieStorage = nil
            configuration.urlCredentialStorage = nil
            configuration.timeoutIntervalForRequest = timeout
            configuration.timeoutIntervalForResource = resource
            configuration.waitsForConnectivity = false
            configuration.httpMaximumConnectionsPerHost = 2
            return configuration
        }
        session = URLSession(configuration: configuration(resource: timeout + 20), delegate: collector, delegateQueue: nil)
        bulk = URLSession(configuration: configuration(resource: 600), delegate: collector, delegateQueue: nil)
    }

    public convenience init?(endpoint: HubEndpoint, timeout: TimeInterval = 40) {
        guard let url = endpoint.baseURL else { return nil }
        self.init(base: url, timeout: timeout)
    }

    deinit { session.invalidateAndCancel(); bulk.invalidateAndCancel() }

    public func send(_ request: HTTPRequest) async -> HTTPResponse {
        guard let url = URL(string: request.path, relativeTo: base)?.absoluteURL else { return .unreachable }
        var urlRequest = URLRequest(url: url)
        urlRequest.httpMethod = request.method
        for (name, value) in request.headers { urlRequest.setValue(value, forHTTPHeaderField: name) }
        if !request.body.isEmpty { urlRequest.httpBody = request.body }
        if let idle = request.idleTimeout { urlRequest.timeoutInterval = idle }
        let limit = HubLimits.responseLimit(forPath: request.path)
        let transfer = HubLimits.call(in: request.path).hasPrefix(HubLimits.filePrefix) ? bulk : session
        let box = TaskBox()
        return await withTaskCancellationHandler {
            await withCheckedContinuation { (continuation: CheckedContinuation<HTTPResponse, Never>) in
                let task = transfer.dataTask(with: urlRequest)
                box.set(task)
                collector.register(task, limit: limit, progress: request.progress, continuation: continuation)
                task.resume()
            }
        } onCancel: { box.cancel() }
    }

    public func invalidate() { session.invalidateAndCancel(); bulk.invalidateAndCancel() }

    public func cancelInFlight() {
        for urlSession in [session, bulk] { urlSession.getAllTasks { tasks in tasks.forEach { $0.cancel() } } }
    }

    /// What a failed task's error means to the caller (for tests: the table is the collector's).
    static func failure(of error: Error) -> HTTPFailure { Collector.failure(of: error) }

    private final class TaskBox: @unchecked Sendable {
        private let lock = NSLock()
        private var task: URLSessionTask?
        private var cancelled = false
        func set(_ task: URLSessionTask) { lock.lock(); self.task = task; let c = cancelled; lock.unlock(); if c { task.cancel() } }
        func cancel() { lock.lock(); cancelled = true; let t = task; lock.unlock(); t?.cancel() }
    }

    /// Collects each task's answer under its limit and resumes its caller exactly once.
    private final class Collector: NSObject, URLSessionDataDelegate, @unchecked Sendable {
        static func failure(of error: Error) -> HTTPFailure {
            if localNetworkRefused(error) { return .localNetworkDenied }
            switch (error as? URLError)?.code {
            case .timedOut?: return .timedOut
            case .notConnectedToInternet?, .dataNotAllowed?, .internationalRoamingOff?, .callIsActive?: return .offline
            case .cancelled?: return .cancelled
            default: return .connection
            }
        }

        /// Whether the system turned the request down because Local Network access is off. URLSession tells it only through the path it gave up on
        /// (the error's `_NSURLErrorNWPathKey`, whose unsatisfied reason is "local network denied"); without that key, nothing is assumed.
        static func localNetworkRefused(_ error: Error) -> Bool {
            guard let value = (error as NSError).userInfo["_NSURLErrorNWPathKey"] else { return false }
            if let path = value as AnyObject as? nw_path_t { return nw_path_get_unsatisfied_reason(path) == nw_path_unsatisfied_reason_local_network_denied }
            return String(describing: value).localizedCaseInsensitiveContains("local network prohibited")
        }

        private struct State {
            var limit: Int
            var data = Data()
            var status = 0
            var headers: [String: String] = [:]
            var exceeded = false
            var expected: Int64?
            var progress: (@Sendable (Int64, Int64?) -> Void)?
            var continuation: CheckedContinuation<HTTPResponse, Never>?
        }
        private let lock = NSLock()
        /// By the task itself: a task's number is only unique within its own session, and the two sessions of one `URLSessionHubHTTP` share this table.
        private var states: [ObjectIdentifier: State] = [:]

        func register(_ task: URLSessionTask, limit: Int, progress: (@Sendable (Int64, Int64?) -> Void)?, continuation: CheckedContinuation<HTTPResponse, Never>) {
            lock.lock(); states[ObjectIdentifier(task)] = State(limit: limit, progress: progress, continuation: continuation); lock.unlock()
        }

        /// Neither Hub implementation ever redirects: a redirect is a device on the way sending the phone's signed request, its body and its headers, somewhere else (a public address,
        /// say). It is not followed: the answer is the redirect itself, which no signature vouches for, and the call fails like any other bad answer.
        func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse, newRequest request: URLRequest,
                        completionHandler: @escaping (URLRequest?) -> Void) {
            completionHandler(nil)
        }

        func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive response: URLResponse, completionHandler: @escaping (URLSession.ResponseDisposition) -> Void) {
            lock.lock(); defer { lock.unlock() }
            guard var state = states[ObjectIdentifier(dataTask)], let http = response as? HTTPURLResponse else { completionHandler(.cancel); return }
            state.status = http.statusCode
            for (key, value) in http.allHeaderFields { if let key = key as? String, let value = value as? String { state.headers[key.lowercased()] = value } }
            if response.expectedContentLength > Int64(state.limit) { state.exceeded = true; states[ObjectIdentifier(dataTask)] = state; completionHandler(.cancel); return }
            if response.expectedContentLength > 0 { state.expected = response.expectedContentLength }
            states[ObjectIdentifier(dataTask)] = state
            completionHandler(.allow)
        }

        func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive data: Data) {
            lock.lock()
            guard var state = states[ObjectIdentifier(dataTask)] else { lock.unlock(); dataTask.cancel(); return }
            state.data.append(data)
            let over = state.data.count > state.limit
            let (received, expected, progress) = (Int64(state.data.count), state.expected, state.progress)
            if over { state.exceeded = true; state.data = Data() }
            states[ObjectIdentifier(dataTask)] = state
            lock.unlock()
            if over { dataTask.cancel() } else { progress?(received, expected) }
        }

        func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
            lock.lock()
            let state = states.removeValue(forKey: ObjectIdentifier(task))
            lock.unlock()
            guard let state, let continuation = state.continuation else { return }
            if state.exceeded { continuation.resume(returning: .failed(.tooLarge)) }
            else if let error { continuation.resume(returning: .failed(Self.failure(of: error))) }
            else if state.status == 0 { continuation.resume(returning: .unreachable) }
            else { continuation.resume(returning: HTTPResponse(status: state.status, headers: state.headers, body: state.data)) }
        }
    }
}

/// What a pairing code names, read without trusting it (the core verifies it again): the vault and Hub it is for, and how to reach the Hub.
public struct PairingCodeInfo: Sendable, Equatable {
    public var vault: String
    public var hubDevice: String
    public var hasBonjourRoute: Bool
    public var hasIPRoute: Bool
    public var hubKey: Data
    /// The code's `ip` routes that are addresses a Hub is reached on.
    public var addresses: [HubEndpoint]

    public init?(code: String) {
        guard let range = code.range(of: "d=") else { return nil }
        var text = String(code[range.upperBound...]).replacingOccurrences(of: "-", with: "+").replacingOccurrences(of: "_", with: "/")
        while text.count % 4 != 0 { text += "=" }
        guard let data = Data(base64Encoded: text), let json = try? JSON(parsing: data), let vault = json["vault"]?.string,
              let hub = json["hub"]?.string, let key = Data(base64Encoded: hub), key.count == 65 else { return nil }
        self.vault = vault
        hubDevice = DeviceID.of(publicKey: key)
        let routes = json["routes"]?.array ?? []
        hasBonjourRoute = routes.contains { $0["k"]?.string == "bonjour" }
        hasIPRoute = routes.contains { $0["k"]?.string == "ip" }
        hubKey = key
        addresses = routes.compactMap { route in
            guard route["k"]?.string == "ip", let host = route["host"]?.string, let port = route["port"]?.int else { return nil }
            let endpoint = HubEndpoint(host: host, port: Int(clamping: port))
            return endpoint.baseURL != nil && endpoint.isLocalAddress ? endpoint : nil
        }
    }
}

/// `deviceId` = base64url(first 16 bytes of SHA-256(public key)), 22 characters (SPEC 2.3).
public enum DeviceID {
    public static func of(publicKey: Data) -> String {
        Data(SHA256.hash(data: publicKey).prefix(16)).base64EncodedString()
            .replacingOccurrences(of: "+", with: "-").replacingOccurrences(of: "/", with: "_").replacingOccurrences(of: "=", with: "")
    }
}

/// What Bonjour advertises for a vault (SPEC 10.4): `vh` is the first 8 bytes of SHA-256("crescent/v2/bonjour" 0x00 ‖ vault) in hex,
/// so a paired phone recognises its Hub without the vault id on the air.
public enum BonjourHint {
    public static func hint(vault: String) -> String {
        var data = Data("crescent/v2/bonjour".utf8)
        data.append(0)
        data.append(Data(vault.utf8))
        return SHA256.hash(data: data).prefix(8).map { String(format: "%02x", $0) }.joined()
    }
}
