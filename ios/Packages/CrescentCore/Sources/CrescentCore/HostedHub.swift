import CryptoKit
import Foundation

/// Which Crescent Cloud an account belongs to. The two are separate services, each with its own origin, vaults and service keys: what the phone
/// saved for one is never used with the other.
public enum HostedRealm: String, Codable, CaseIterable, Sendable {
    case production, development

    var host: String {
        switch self {
        case .production: "sync.crescentbrowser.com"
        case .development: "sync-dev.crescentbrowser.com"
        }
    }
}

/// A vault on Crescent Cloud: which service, which vault, and the service key that signs every answer about it. The signed-in account says both
/// (`GET /api/hosted-hub`); as with a pairing code's, the key is pinned when the phone joins and no other is believed afterwards. The address is
/// built from these, so nothing the account answers can send the phone anywhere but the two service origins.
public struct HostedHub: Equatable, Sendable {
    public let realm: HostedRealm
    public let vault: String
    public let publicKey: Data

    /// `publicKey` is base64 of the 65-byte point, written the one canonical way; `nil` for anything else.
    public init?(realm: HostedRealm, vault: String, publicKey: String) {
        guard Self.isVault(vault), let key = Data(base64Encoded: publicKey), key.base64EncodedString() == publicKey,
              CryptoProvider.isValidPublicKey(key) else { return nil }
        self.realm = realm
        self.vault = vault
        self.publicKey = key
    }

    /// `https://<host>`. The vault is part of the path.
    public var origin: URL { URL(string: "https://\(realm.host)")! }

    /// The path and query that are sent, and signed (SPEC 10.1), for one of the calls of SPEC 10.
    public func target(_ call: String) -> String { "/v2/vaults/\(vault)\(call)" }

    /// The change socket (`wss`), for a request whose path is already the signed one.
    func socketURL(path: String) -> URL? { URL(string: "wss://\(realm.host)\(path)") }

    /// A vault id: 16 bytes in unpadded base64url, written the one canonical way. It goes into a URL path.
    static func isVault(_ vault: String) -> Bool {
        guard vault.utf8.count == 22,
              vault.utf8.allSatisfy({ (65...90).contains($0) || (97...122).contains($0) || (48...57).contains($0) || $0 == 45 || $0 == 95 }),
              let bytes = Data(base64Encoded: vault.replacingOccurrences(of: "-", with: "+").replacingOccurrences(of: "_", with: "/") + "==")
        else { return false }
        return bytes.base64EncodedString().replacingOccurrences(of: "+", with: "-").replacingOccurrences(of: "/", with: "_") == vault + "=="
    }
}

/// The short code a waiting device and the computer that approves it both show. It comes from the key being approved, so a service that put another
/// key into the request would change the code (the desktop's `HostedDeviceCode`, which hashes the key as it is written).
public enum HostedDeviceCode {
    public static func code(publicKey base64: String) -> String {
        let hex = Array(SHA256.hash(data: Data(base64.utf8)).prefix(6).map { String(format: "%02X", $0) }.joined())
        return stride(from: 0, to: 12, by: 4).map { String(hex[$0..<$0 + 4]) }.joined(separator: "-")
    }
}

/// What became of an approval.
public enum HostedJoin: Equatable, Sendable {
    /// The phone has the vault and its key. The next sync fetches what is in it.
    case joined
    /// The approval ran out before it could be used.
    case expired
    /// The approval, or the service's own answer about it, did not check out. Nothing was installed.
    case unverified(String)
    /// The service, with its signature, refused (a code of SPEC 10.5), or would not take the request (`UNAUTHORIZED`: usually the clock).
    case refused(String)
    /// No answer: try again.
    case unreachable
}

// MARK: - The change socket

public enum HubSocketEvent: Sendable, Equatable {
    /// The upgrade was answered. The signature is what the caller checks before it believes anything on this connection.
    case opened(status: Int, signature: String?)
    /// Something arrived. It carries nothing that is believed: the caller syncs.
    case message
    case closed
}

/// One WebSocket connection, as a stream of what happens on it (a stand-in in tests).
public protocol HubSocket: Sendable {
    /// Connects, once. The stream ends after `closed`.
    func connect() -> AsyncStream<HubSocketEvent>
    func close()
}

/// The change socket over `URLSession`: ephemeral, no cookies, no credentials, no redirects, small messages only, and a ping so that a quiet
/// connection is not taken for a dead one (or kept when it is one).
public final class URLSessionHubSocket: NSObject, HubSocket, URLSessionWebSocketDelegate, @unchecked Sendable {
    private let request: URLRequest
    private let lock = NSLock()
    private var continuation: AsyncStream<HubSocketEvent>.Continuation?
    private var session: URLSession?
    private var task: URLSessionWebSocketTask?
    private var keeper: Task<Void, Never>?
    private var opened = false
    private var closed = false

    static let pingEvery: Duration = .seconds(30)
    static let openWithin: Duration = .seconds(20)

    public init(request: URLRequest) { self.request = request }

    public func connect() -> AsyncStream<HubSocketEvent> {
        AsyncStream { continuation in
            let configuration = URLSessionConfiguration.ephemeral
            configuration.urlCache = nil
            configuration.httpShouldSetCookies = false
            configuration.httpCookieStorage = nil
            configuration.urlCredentialStorage = nil
            let session = URLSession(configuration: configuration, delegate: self, delegateQueue: nil)
            var request = self.request
            request.timeoutInterval = 24 * 3600          // (quiet is normal: the pings say whether the connection is alive)
            let task = session.webSocketTask(with: request)
            task.maximumMessageSize = 4096
            lock.lock()
            let alreadyClosed = closed
            self.continuation = continuation; self.session = session; self.task = task
            lock.unlock()
            continuation.onTermination = { [weak self] _ in self?.close() }
            guard !alreadyClosed else { session.invalidateAndCancel(); continuation.finish(); return }
            task.resume()
            keep(task)
        }
    }

    public func close() {
        lock.lock()
        let first = !closed
        closed = true
        let (continuation, session, task, keeper) = (self.continuation, self.session, self.task, self.keeper)
        self.continuation = nil; self.session = nil; self.task = nil; self.keeper = nil
        lock.unlock()
        guard first else { return }
        keeper?.cancel()
        task?.cancel(with: .goingAway, reason: nil)
        session?.invalidateAndCancel()                   // (also lets go of this object, which the session holds as its delegate)
        continuation?.yield(.closed)
        continuation?.finish()
    }

    /// Gives up on a connection that did not open, then pings an open one.
    private func keep(_ task: URLSessionWebSocketTask) {
        let keeper = Task { [weak self, weak task] in
            try? await Task.sleep(for: Self.openWithin)
            guard !Task.isCancelled, let self else { return }
            if !self.isOpen { self.close(); return }
            while !Task.isCancelled, let task {
                task.sendPing { [weak self] error in if error != nil { self?.close() } }
                try? await Task.sleep(for: Self.pingEvery)
            }
        }
        lock.lock(); self.keeper = keeper; lock.unlock()
    }

    private var isOpen: Bool { lock.lock(); defer { lock.unlock() }; return opened }
    private var events: AsyncStream<HubSocketEvent>.Continuation? { lock.lock(); defer { lock.unlock() }; return continuation }

    private func receive(_ task: URLSessionWebSocketTask) {
        task.receive { [weak self, weak task] result in
            guard let self, let task else { return }
            switch result {
            case .success: self.events?.yield(.message); self.receive(task)
            case .failure: self.close()
            }
        }
    }

    public func urlSession(_ session: URLSession, webSocketTask: URLSessionWebSocketTask, didOpenWithProtocol protocol: String?) {
        lock.lock(); opened = true; lock.unlock()
        let response = webSocketTask.response as? HTTPURLResponse
        events?.yield(.opened(status: response?.statusCode ?? 0, signature: response?.value(forHTTPHeaderField: "Crescent-Hub-Signature")))
        receive(webSocketTask)
    }

    public func urlSession(_ session: URLSession, webSocketTask: URLSessionWebSocketTask, didCloseWith closeCode: URLSessionWebSocketTask.CloseCode, reason: Data?) {
        close()
    }

    public func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) { close() }

    public func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse, newRequest request: URLRequest,
                           completionHandler: @escaping (URLRequest?) -> Void) {
        completionHandler(nil)
    }
}
