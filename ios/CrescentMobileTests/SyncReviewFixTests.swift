import CrescentCore
import Network
import XCTest
@testable import Crescent

/// A server that answers every request with a redirect to another address (what a device on the way, or a stale address, could do).
private final class RedirectServer: @unchecked Sendable {
    private let listener = try! NWListener(using: .tcp, on: .any)
    private let queue = DispatchQueue(label: "crescent.tests.redirect")
    private(set) var port: UInt16 = 0
    let target: URL

    init(to target: URL) { self.target = target }

    func start() async throws {
        let queue = self.queue
        listener.newConnectionHandler = { [target] connection in
            connection.start(queue: queue)
            connection.receive(minimumIncompleteLength: 1, maximumLength: 16384) { _, _, _, _ in
                let response = "HTTP/1.1 307 Temporary Redirect\r\nLocation: \(target.absoluteString)\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                connection.send(content: Data(response.utf8), completion: .contentProcessed { _ in connection.cancel() })
            }
        }
        try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Void, Error>) in
            nonisolated(unsafe) var resumed = false
            listener.stateUpdateHandler = { [weak self] state in
                guard let self, !resumed else { return }
                switch state {
                case .ready: resumed = true; self.port = self.listener.port?.rawValue ?? 0; cont.resume()
                case .failed(let error): resumed = true; cont.resume(throwing: error)
                default: break
                }
            }
            listener.start(queue: queue)
        }
    }

    func stop() { listener.cancel() }
}

/// A stand-in for the Hub: answers each request from `answer` (given the request line, e.g. `GET /v2/pair/status?id=a HTTP/1.1`) and keeps what it was asked.
private final class StubHubServer: @unchecked Sendable {
    private let listener = try! NWListener(using: .tcp, on: .any)
    private let queue = DispatchQueue(label: "crescent.tests.stubhub")
    private let lock = NSLock()
    private var asked: [String] = []
    private(set) var port: UInt16 = 0
    private let answer: @Sendable (_ requestLine: String, _ count: Int) -> (status: Int, body: String)

    init(answer: @escaping @Sendable (_ requestLine: String, _ count: Int) -> (status: Int, body: String)) { self.answer = answer }

    /// The request lines so far, in order.
    var requests: [String] { lock.withLock { asked } }

    func start() async throws {
        let queue = self.queue
        listener.newConnectionHandler = { [weak self] connection in
            connection.start(queue: queue)
            connection.receive(minimumIncompleteLength: 1, maximumLength: 16384) { data, _, _, _ in
                guard let self, let data else { connection.cancel(); return }
                let line = String(decoding: data, as: UTF8.self).components(separatedBy: "\r\n").first ?? ""
                let count = self.lock.withLock { () -> Int in self.asked.append(line); return self.asked.count }
                let (status, body) = self.answer(line, count)
                let head = "HTTP/1.1 \(status) Stub\r\nContent-Type: application/json\r\nContent-Length: \(body.utf8.count)\r\nConnection: close\r\n\r\n"
                connection.send(content: Data((head + body).utf8), completion: .contentProcessed { _ in connection.cancel() })
            }
        }
        try await withCheckedThrowingContinuation { (cont: CheckedContinuation<Void, Error>) in
            nonisolated(unsafe) var resumed = false
            listener.stateUpdateHandler = { [weak self] state in
                guard let self, !resumed else { return }
                switch state {
                case .ready: resumed = true; self.port = self.listener.port?.rawValue ?? 0; cont.resume()
                case .failed(let error): resumed = true; cont.resume(throwing: error)
                default: break
                }
            }
            listener.start(queue: queue)
        }
    }

    func stop() { listener.cancel() }
}

/// What the static review of the sync code found (2026-11-28), each as the failure it described.
@MainActor
final class SyncReviewFixTests: XCTestCase {
    // MARK: A Hub never redirects

    func testARedirectFromAHubAddressIsNotFollowed() async throws {
        let elsewhere = try LocalServer()
        try await elsewhere.start()
        defer { elsewhere.stop() }
        let hub = RedirectServer(to: elsewhere.url("/stolen"))
        try await hub.start()
        defer { hub.stop() }
        let transport = URLSessionHubHTTP(base: URL(string: "http://127.0.0.1:\(hub.port)")!)
        defer { transport.invalidate() }
        // a signed call: its headers and body would go along with a followed redirect
        let answer = await transport.send(HTTPRequest(method: "POST", path: "/v2/pair/request", headers: ["x-crescent-signature": "signed"], body: Data("the phone's name".utf8)))
        XCTAssertEqual(answer.status, 307, "the redirect itself is the answer: nothing vouches for it, and the caller fails it")
        try await Task.sleep(for: .milliseconds(300))
        XCTAssertTrue(elsewhere.hits.isEmpty, "nothing was sent on to the address it named: \(elsewhere.hits)")
    }

    // MARK: A pairing left waiting is picked up after a relaunch

    /// An engine whose database holds an attempt the app left when it stopped with the request at the desktop.
    private func engineWithAPairingLeftWaiting(hubPort: UInt16? = nil) async throws -> (engine: SyncEngine, cleanup: () -> Void) {
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-pairing-relaunch-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let service = "com.crescentbrowser.ios.tests.\(UUID().uuidString)"
        let cleanup = {
            try? FileManager.default.removeItem(at: directory)
            DeviceKeyStore(service: service, allowSecureEnclave: false).delete()
            KeychainSealerCleanup.delete(service: service + ".seal")
        }
        let core = try await SyncCore.open(crypto: CryptoProvider(),
                                           store: SQLiteStore(url: directory.appendingPathComponent("core.sqlite"), sealer: KeychainSealer(service: service + ".seal")))
        var attempt: [String: Any] = ["id": "attempt-1", "hubKey": Data(repeating: 4, count: 65).base64EncodedString(), "endpoints": [],
                                      "checkNumber": "123 456", "expires": Int64(Date().timeIntervalSince1970 * 1000) + 600_000]
        if let hubPort { attempt["endpoint"] = ["host": "127.0.0.1", "port": Int(hubPort)] }          // where the desktop answered, when the attempt was made
        try await core.setAppValue(try JSONSerialization.data(withJSONObject: attempt), for: "pair.attempt")
        await core.close()
        return (SyncEngine(configuration: .init(directory: directory, keyService: service, sealService: service + ".seal", allowSecureEnclave: false)), cleanup)
    }

    /// The number is on the screen again, and the phone goes on asking the desktop for its answer: it is not left waiting for a reply it never asks for. The desktop here
    /// does not answer twice, then says the code is spent: only a phone that asks again and again reaches that end.
    func testARelaunchDuringPairingShowsTheNumberAndKeepsWaiting() async throws {
        let hub = StubHubServer { line, count in
            count <= 2 ? (503, #"{"error":"UNAVAILABLE","message":"busy"}"#) : (404, #"{"error":"NOT_FOUND","message":"no such attempt"}"#)
        }
        try await hub.start()
        defer { hub.stop() }
        let (engine, cleanup) = try await engineWithAPairingLeftWaiting(hubPort: hub.port)
        defer { cleanup() }
        await engine.start()
        XCTAssertEqual(engine.state, .pairing(checkNumber: "123 456"), "the number to compare is on the screen again, not a blank")
        let deadline = Date().addingTimeInterval(15)
        while engine.state != .unpaired, Date() < deadline { try await Task.sleep(for: .milliseconds(100)) }
        XCTAssertEqual(engine.state, .unpaired, "the desktop's last answer ended the attempt: the phone was asking")
        XCTAssertEqual(hub.requests.count, 3, "it asked again after each answer it could not use: \(hub.requests)")
        XCTAssertTrue(hub.requests.allSatisfy { $0.hasPrefix("GET /v2/pair/status?id=attempt-1 ") }, "\(hub.requests)")
        XCTAssertEqual(engine.pairingError, SyncEngine.friendly("NOT_FOUND", ""), "and says why, so the person can start again")
    }

    /// An attempt the person cancels is not asked about any more.
    func testACancelledRelaunchedPairingStopsAskingTheDesktop() async throws {
        let hub = StubHubServer { _, _ in (503, #"{"error":"UNAVAILABLE","message":"busy"}"#) }
        try await hub.start()
        defer { hub.stop() }
        let (engine, cleanup) = try await engineWithAPairingLeftWaiting(hubPort: hub.port)
        defer { cleanup() }
        await engine.start()
        let deadline = Date().addingTimeInterval(10)
        while hub.requests.isEmpty, Date() < deadline { try await Task.sleep(for: .milliseconds(50)) }
        XCTAssertFalse(hub.requests.isEmpty, "it was asking")
        await engine.cancelPairing()
        XCTAssertEqual(engine.state, .unpaired)
        try await Task.sleep(for: .milliseconds(300))
        let asked = hub.requests.count
        try await Task.sleep(for: .milliseconds(1_500))
        XCTAssertEqual(hub.requests.count, asked, "no more questions after the person cancelled")
    }

    /// A code scanned while the session is still opening (the first thing a cold launch does) must not start a second attempt beside the one that was restored.
    func testACodeScannedWhileAnAttemptWaitsDoesNotReplaceIt() async throws {
        let (engine, cleanup) = try await engineWithAPairingLeftWaiting()
        defer { cleanup() }
        let started = await engine.startPairing(code: "crescent-pair://v2?d=NOTACODE")
        XCTAssertFalse(started, "that call did not start an attempt: one is waiting")
        XCTAssertEqual(engine.state, .pairing(checkNumber: "123 456"))
        XCTAssertNil(engine.pairingError, "and the waiting one was not failed by it: \(engine.pairingError ?? "")")
        await engine.cancelPairing()
    }
}
