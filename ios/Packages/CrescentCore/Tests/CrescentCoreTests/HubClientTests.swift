import CryptoKit
import XCTest
@testable import CrescentCore

/// The phone's transport against a scripted Hub: what it believes, what it refuses, and what it must never do.
final class HubClientTests: XCTestCase {
    /// The loopback servers below write to sockets the client may already have closed.
    override class func setUp() { signal(SIGPIPE, SIG_IGN) }

    private func client(_ fixture: PairedFixture, hub: ScriptedHub, pinned: Data? = nil) async -> HubClient {
        let client = HubClient(core: fixture.phone, crypto: fixture.phoneCrypto, keyHandle: fixture.phoneHandle, deviceID: fixture.phoneID, http: hub)
        await client.pinHubKey(pinned ?? fixture.desktopPublicKey)
        return client
    }

    // MARK: Answers are believed only when signed by the pinned key (SPEC 10.2)

    func testAnAnswerSignedByAnotherKeyIsNotBelievedAndTheCoreIsUntouched() async throws {
        let fixture = try await PairedFixture.make()
        let before = try await fixture.phone.status()
        let stranger = CryptoProvider(), key = stranger.generateSoftwareKey()
        let forged = ScriptedHub(signing: .by(stranger, key.handle)) { _ in (200, #"{"head":0,"compactedThrough":0,"entries":[]}"#) }
        let answer = await client(fixture, hub: forged).call("GET", "/v2/ops?after=0&limit=1000")
        XCTAssertTrue(answer.unavailable, "a 200 signed by a different key is no answer")
        XCTAssertNil(answer.body)
        let report = try await client(fixture, hub: forged).sync()
        XCTAssertFalse(report.ok); XCTAssertEqual(report.error, "UNAVAILABLE"); XCTAssertFalse(report.verified)
        let after = try await fixture.phone.status()
        XCTAssertEqual(after, before, "nothing the forged Hub said reached the core")
    }

    func testAnAnswerSignedByThePinnedKeyIsBelieved() async throws {
        let fixture = try await PairedFixture.make()
        let genuine = ScriptedHub(signing: .by(fixture.desktopCrypto, fixture.desktopHandle)) { _ in (200, #"{"head":0,"compactedThrough":0,"entries":[]}"#) }
        let answer = await client(fixture, hub: genuine).call("GET", "/v2/ops?after=0&limit=1000")
        XCTAssertTrue(answer.authenticated)
        XCTAssertEqual(answer.status, 200)
    }

    func testAMissingSignatureOrAnUnpinnedKeyIsNoAnswer() async throws {
        let fixture = try await PairedFixture.make()
        let unsigned = ScriptedHub(signing: .unsigned) { _ in (200, "{}") }
        let a = await client(fixture, hub: unsigned).call("GET", "/v2/ops?after=0&limit=1000")
        XCTAssertTrue(a.unavailable)
        let tooLate = ScriptedHub(signing: .unsigned) { _ in (401, #"{"error":"UNAUTHORIZED"}"#) }
        let b = await client(fixture, hub: tooLate).call("GET", "/v2/ops?after=0&limit=1000")
        XCTAssertTrue(b.unsigned, "a 401 the Hub could not sign is shown, not believed")
        XCTAssertNil(b.body)
        let noKey = HubClient(core: fixture.phone, crypto: fixture.phoneCrypto, keyHandle: fixture.phoneHandle, deviceID: fixture.phoneID,
                              http: ScriptedHub(signing: .by(fixture.desktopCrypto, fixture.desktopHandle)) { _ in (200, "{}") })
        let c = await noKey.call("GET", "/v2/ops?after=0&limit=1000")
        XCTAssertTrue(c.unavailable, "no pinned key, no believed answer")
    }

    // MARK: What the loop must never do with a Hub that lies

    func testAnEmptyPageBeforeTheHeadSendsNothing() async throws {
        let fixture = try await PairedFixture.make()
        _ = try await fixture.phone.command(["actor": ["type": "user"], "ops": [["op": "node.create", "id": "p", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "P"]]]])
        let hub = ScriptedHub(signing: .by(fixture.desktopCrypto, fixture.desktopHandle)) { _ in (200, #"{"head":9,"compactedThrough":0,"entries":[]}"#) }
        let report = try await client(fixture, hub: hub).sync()
        XCTAssertFalse(report.ok)
        XCTAssertEqual(report.sent, 0, "nothing is sent while the Hub says it has entries it did not give")
        XCTAssertFalse(hub.requests.contains { $0.method == "POST" && $0.path == "/v2/ops" })
    }

    func testAnAnswerThatIsNotAReceiptDoesNotMarkTheCommandDelivered() async throws {
        let fixture = try await PairedFixture.make()
        _ = try await fixture.phone.command(["actor": ["type": "user"], "ops": [["op": "node.create", "id": "p", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "P"]]]])
        for malformed in [#"{"ok":true}"#, #"{"seq":-1,"duplicate":false}"#, #"{"seq":5}"#, "[]", "{}"] {
            let hub = ScriptedHub(signing: .by(fixture.desktopCrypto, fixture.desktopHandle)) { request in
                request.path.hasPrefix("/v2/ops?") ? (200, #"{"head":0,"compactedThrough":0,"entries":[]}"#) : (200, malformed)
            }
            let report = try await client(fixture, hub: hub).sync()
            XCTAssertFalse(report.ok, malformed)
            let status = try await fixture.phone.status()
            XCTAssertEqual(status["outbox"]?.int, 1, "\(malformed) must not leave the outbox: \(status.text)")
        }
        // a genuine receipt, including the one for a command already inside a snapshot, does
        for good in [#"{"seq":2,"duplicate":false}"#, #"{"seq":0,"duplicate":true}"#] {
            let hub = ScriptedHub(signing: .by(fixture.desktopCrypto, fixture.desktopHandle)) { request in
                request.path.hasPrefix("/v2/ops?") ? (200, #"{"head":0,"compactedThrough":0,"entries":[]}"#) : (200, good)
            }
            let fresh = try await PairedFixture.make()
            _ = try await fresh.phone.command(["actor": ["type": "user"], "ops": [["op": "node.create", "id": "p", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "P"]]]])
            let genuine = ScriptedHub(signing: .by(fresh.desktopCrypto, fresh.desktopHandle)) { request in
                request.path.hasPrefix("/v2/ops?") ? (200, #"{"head":0,"compactedThrough":0,"entries":[]}"#) : (200, good)
            }
            _ = hub
            _ = try await client(fresh, hub: genuine).sync()
            let status = try await fresh.phone.status()
            XCTAssertEqual(status["outbox"]?.int, 0, "\(good) is a receipt")
        }
    }

    func testARevocationHeardDuringTheBootstrapIsRecordedInTheCore() async throws {
        let fixture = try await PairedFixture.make(bootstrap: false)
        let hub = ScriptedHub(signing: .by(fixture.desktopCrypto, fixture.desktopHandle)) { _ in (403, #"{"error":"DEVICE_REVOKED"}"#) }
        let report = try await client(fixture, hub: hub).sync()
        XCTAssertEqual(report.error, "DEVICE_REVOKED")
        XCTAssertTrue(report.revoked)
        let status = try await fixture.phone.status()
        XCTAssertEqual(status["role"]?.string, "revoked", "the core stops accepting edits whichever call heard it")
    }

    // MARK: Routes

    func testOnlyLocalAddressesAreRoutesAndEveryRouteMakesAURLOrIsRefused() {
        for good in ["10.0.0.5", "192.168.1.20", "172.16.0.9", "172.31.255.1", "100.64.0.1", "100.127.1.1", "169.254.3.4", "127.0.0.1", "fd7a:115c:a1e0::1", "fd00::1", "fe80::1", "::1", "[fd00::1]"] {
            let e = HubEndpoint(host: good, port: 7443)
            XCTAssertTrue(e.isLocalAddress, good)
            XCTAssertNotNil(e.baseURL, "\(good) must make a URL (an IPv6 literal is bracketed)")
            XCTAssertNotNil(URLSessionHubHTTP(endpoint: e), good)
        }
        for bad in ["8.8.8.8", "172.32.0.1", "100.128.0.1", "192.169.0.1", "2001:db8::1", "example.com", "my-mac.local", "", "10.0.0.1/evil", "user@10.0.0.1", "fe80::1%en0"] {
            let e = HubEndpoint(host: bad, port: 7443)
            XCTAssertFalse(e.isLocalAddress && e.baseURL != nil, "\(bad) must not be used")
        }
        XCTAssertNil(HubEndpoint(host: "10.0.0.1", port: 0).baseURL)
        XCTAssertNil(HubEndpoint(host: "10.0.0.1", port: 70000).baseURL)
    }

    // MARK: A Hub cannot make the phone buffer more than SPEC 10 allows

    func testTheLimitsAreThoseOfSpec10() {
        XCTAssertEqual(HubLimits.responseLimit(forPath: "/v2/ops?after=1&limit=1000"), 1 << 20)
        XCTAssertEqual(HubLimits.responseLimit(forPath: "/v2/bootstrap"), 48 << 20)
        XCTAssertEqual(HubLimits.responseLimit(forPath: "/v2/snapshot"), 48 << 20)
        XCTAssertEqual(HubLimits.responseLimit(forPath: "/v2/pair/status?id=abc"), 48 << 20)
        XCTAssertEqual(HubLimits.responseLimit(forPath: "/v2/pair/request"), 1 << 20)
        XCTAssertEqual(HubLimits.responseLimit(forPath: "/v2/ack"), 1 << 20)
    }

    /// A small call and a file's answer at the same time, on the two sessions of one transport: each task's number is only unique within its own session, so
    /// both are task number 1. They must not be taken for each other (one hung, the other's bytes were mixed with it).
    func testACallAndAFileAtTheSameTimeAreNotTakenForEachOther() async throws {
        let server = try SlowServer(delay: 0.4)
        defer { server.stop() }
        let http = try XCTUnwrap(URLSessionHubHTTP(endpoint: HubEndpoint(host: "127.0.0.1", port: server.port), timeout: 10))
        let hash = String(repeating: "a", count: 64)
        async let call = http.send(HTTPRequest(method: "GET", path: "/v2/ops?after=0&limit=1000"))
        async let file = http.send(HTTPRequest(method: "GET", path: "/v2/blob/\(hash)"))
        let (a, b) = await (call, file)
        XCTAssertEqual(String(decoding: a.body, as: UTF8.self), "answer for /v2/ops?after=0&limit=1000")
        XCTAssertEqual(String(decoding: b.body, as: UTF8.self), "answer for /v2/blob/\(hash)")
        XCTAssertEqual(a.status, 200); XCTAssertEqual(b.status, 200)
    }

    /// A phone that comes out of airplane mode has cellular first and Wi-Fi a moment later. A request made in between goes nowhere, and without this it
    /// waited out its 40-second timeout, with everything behind it. A change of path gives up on what is in flight, a call and a file alike, at once.
    func testWhatIsInFlightIsGivenUpOnWhenThePathChangesAndTheTransportCarriesOn() async throws {
        let server = try SlowServer(delay: 1.5)
        defer { server.stop() }
        let http = try XCTUnwrap(URLSessionHubHTTP(endpoint: HubEndpoint(host: "127.0.0.1", port: server.port), timeout: 40))
        let hash = String(repeating: "b", count: 64)
        let started = Date()
        async let call = http.send(HTTPRequest(method: "GET", path: "/v2/ops?after=0&limit=1000"))
        async let file = http.send(HTTPRequest(method: "GET", path: "/v2/blob/\(hash)"))
        try await Task.sleep(for: .milliseconds(300))
        http.cancelInFlight()
        let (a, b) = await (call, file)
        XCTAssertEqual(a.status, 0); XCTAssertEqual(a.failure, .cancelled)
        XCTAssertEqual(b.status, 0); XCTAssertEqual(b.failure, .cancelled)
        XCTAssertLessThan(Date().timeIntervalSince(started), 1.2, "given up on at the change, not answered 1.5 seconds later")
        let again = await http.send(HTTPRequest(method: "GET", path: "/v2/ops?after=0&limit=1000"))
        XCTAssertEqual(again.status, 200, "a request made after the change is not touched")
    }

    func testTheClientPassesAPathChangeToItsTransport() async throws {
        let fixture = try await PairedFixture.make()
        let hub = ScriptedHub(signing: .by(fixture.desktopCrypto, fixture.desktopHandle)) { _ in (200, "{}") }
        let phone = await client(fixture, hub: hub)
        await phone.pathChanged()
        XCTAssertEqual(hub.cancelledInFlight, 1)
    }

    /// `setEndpoint` makes a new transport on every sync pass, and a request still waiting on the one it replaced is the one that is stuck.
    func testAPathChangeReachesATransportThatSetEndpointHasReplaced() async throws {
        let fixture = try await PairedFixture.make()
        let made = MadeTransports(signing: .by(fixture.desktopCrypto, fixture.desktopHandle))
        let phone = HubClient(core: fixture.phone, crypto: fixture.phoneCrypto, keyHandle: fixture.phoneHandle, deviceID: fixture.phoneID,
                              makeHTTP: { made.make(for: $0) })
        await phone.setEndpoint(HubEndpoint(host: "192.168.1.5", port: 7443))
        await phone.setEndpoint(HubEndpoint(host: "192.168.1.5", port: 7443))          // the next pass: a new transport for the same address
        await phone.setEndpoint(HubEndpoint(host: "192.168.1.6", port: 7443))
        await phone.pathChanged()
        XCTAssertEqual(made.hubs.count, 3)
        XCTAssertEqual(made.hubs.map(\.cancelledInFlight), [1, 1, 1], "the replaced ones too")
    }

    /// The address in use is only the last one tried. Where the Hub last answered is kept apart, so a failed pass does not make a dead address the first
    /// one to try next time.
    func testTheAddressThatLastAnsweredIsKeptApartFromTheLastOneTried() async throws {
        let fixture = try await PairedFixture.make()
        let made = MadeTransports(signing: .by(fixture.desktopCrypto, fixture.desktopHandle))
        let phone = HubClient(core: fixture.phone, crypto: fixture.phoneCrypto, keyHandle: fixture.phoneHandle, deviceID: fixture.phoneID, makeHTTP: { made.make(for: $0) })
        let first = await phone.verifiedEndpoint()
        XCTAssertNil(first, "nothing has answered yet")
        let lan = HubEndpoint(host: "192.168.1.5", port: 8788), tailnet = HubEndpoint(host: "100.64.0.9", port: 8787)
        await phone.setEndpoint(lan)
        await phone.rememberEndpoint()
        await phone.setEndpoint(tailnet)          // tried, did not answer
        let verified = await phone.verifiedEndpoint()
        XCTAssertEqual(verified, lan)
        let current = await phone.endpoint
        XCTAssertEqual(current, tailnet)
    }

    /// A server that streams for ever, with no Content-Length, and one that promises too much: both give "no answer" quickly.
    func testAnOversizedAnswerIsCutOffWhileItArrives() async throws {
        let streaming = try RawServer(streaming: true)
        let promising = try RawServer(streaming: false)
        defer { streaming.stop(); promising.stop() }
        for server in [streaming, promising] {
            let http = try XCTUnwrap(URLSessionHubHTTP(endpoint: HubEndpoint(host: "127.0.0.1", port: server.port), timeout: 10))
            let started = Date()
            let response = await http.send(HTTPRequest(method: "GET", path: "/v2/ops?after=0&limit=1000"))
            XCTAssertEqual(response.status, 0, "a 1 MiB limit applies to a pull")
            XCTAssertLessThan(Date().timeIntervalSince(started), 8, "cut off, not read to the end")
        }
        XCTAssertLessThan(streaming.bytesSent(), 48 << 20, "the client hung up before the server had sent 48 MiB (the rest of what it sent sat in socket buffers)")
    }
}

/// A loopback HTTP server that answers every request, each on its own thread, after a pause, with its own path as the body.
final class SlowServer: @unchecked Sendable {
    let port: Int
    private let descriptor: Int32
    private let running = NSLock()
    private var stopped = false

    init(delay: TimeInterval) throws {
        let fd = socket(AF_INET, SOCK_STREAM, 0)
        var yes: Int32 = 1
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, socklen_t(MemoryLayout<Int32>.size))
        var address = sockaddr_in()
        address.sin_family = sa_family_t(AF_INET); address.sin_addr.s_addr = inet_addr("127.0.0.1"); address.sin_port = 0
        let bound = withUnsafePointer(to: &address) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { bind(fd, $0, socklen_t(MemoryLayout<sockaddr_in>.size)) } }
        guard bound == 0, listen(fd, 8) == 0 else { throw NSError(domain: "SlowServer", code: 1) }
        var length = socklen_t(MemoryLayout<sockaddr_in>.size)
        _ = withUnsafeMutablePointer(to: &address) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { getsockname(fd, $0, &length) } }
        descriptor = fd
        port = Int(UInt16(bigEndian: address.sin_port))
        Thread.detachNewThread {
            while true {
                let client = accept(fd, nil, nil)
                if client < 0 { return }
                Thread.detachNewThread {
                    var buffer = [UInt8](repeating: 0, count: 4096)
                    let n = read(client, &buffer, buffer.count)
                    let request = String(decoding: buffer.prefix(max(n, 0)), as: UTF8.self)
                    let path = request.split(separator: " ").dropFirst().first.map(String.init) ?? "?"
                    Thread.sleep(forTimeInterval: delay)
                    let body = "answer for \(path)"
                    let head = "HTTP/1.1 200 OK\r\nContent-Length: \(body.utf8.count)\r\nConnection: close\r\n\r\n"
                    _ = (head + body).withCString { write(client, $0, strlen($0)) }
                    close(client)
                }
            }
        }
    }

    func stop() { close(descriptor) }
}

/// A tiny loopback HTTP server that sends too much.
final class RawServer: @unchecked Sendable {
    private final class State: @unchecked Sendable {
        let lock = NSLock()
        var sent = 0
        var running = true
        func add(_ total: Int) { lock.lock(); sent = total; lock.unlock() }
        var isRunning: Bool { lock.lock(); defer { lock.unlock() }; return running }
    }
    let port: Int
    private let descriptor: Int32
    private let state = State()

    init(streaming: Bool) throws {
        let fd = socket(AF_INET, SOCK_STREAM, 0)
        var yes: Int32 = 1
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, socklen_t(MemoryLayout<Int32>.size))
        var address = sockaddr_in()
        address.sin_family = sa_family_t(AF_INET); address.sin_addr.s_addr = inet_addr("127.0.0.1"); address.sin_port = 0
        let bound = withUnsafePointer(to: &address) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { bind(fd, $0, socklen_t(MemoryLayout<sockaddr_in>.size)) } }
        guard bound == 0, listen(fd, 4) == 0 else { throw NSError(domain: "RawServer", code: 1) }
        var length = socklen_t(MemoryLayout<sockaddr_in>.size)
        _ = withUnsafeMutablePointer(to: &address) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { getsockname(fd, $0, &length) } }
        descriptor = fd
        port = Int(UInt16(bigEndian: address.sin_port))
        let state = self.state
        Thread.detachNewThread {
            while state.isRunning {
                let client = accept(fd, nil, nil)
                if client < 0 { return }
                var buffer = [UInt8](repeating: 0, count: 4096)
                _ = read(client, &buffer, buffer.count)
                let head = streaming ? "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n" : "HTTP/1.1 200 OK\r\nContent-Length: \(60 << 20)\r\nConnection: close\r\n\r\n"
                _ = head.withCString { write(client, $0, strlen($0)) }
                if streaming {
                    let chunk = [UInt8](repeating: 0x20, count: 64 * 1024)
                    var total = 0
                    while total < 48 << 20 {
                        let n = write(client, chunk, chunk.count)
                        if n <= 0 { break }
                        total += n
                        state.add(total)
                    }
                }
                close(client)
            }
        }
    }

    func bytesSent() -> Int { state.lock.lock(); defer { state.lock.unlock() }; return state.sent }
    func stop() { state.lock.lock(); state.running = false; state.lock.unlock(); close(descriptor) }
}

/// Hands out a new scripted Hub for every endpoint it is asked about, and keeps them.
final class MadeTransports: @unchecked Sendable {
    private let lock = NSLock()
    private var all: [ScriptedHub] = []
    private let signing: ScriptedHub.Signing
    init(signing: ScriptedHub.Signing) { self.signing = signing }
    var hubs: [ScriptedHub] { lock.lock(); defer { lock.unlock() }; return all }
    func make(for endpoint: HubEndpoint) -> (any HubHTTP)? {
        let hub = ScriptedHub(signing: signing) { _ in (200, "{}") }
        lock.lock(); all.append(hub); lock.unlock()
        return hub
    }
}

/// Finding the Hub among the addresses the phone knows (SyncEngine asks `reach` at the start of every pass). Before the race, a pass tried each address in turn
/// and waited out the 40-second timeout of every one that was not there (a tailnet address with Tailscale off, the Wi-Fi address over cellular): a Snapshot
/// tab said "Loading…" for minutes on the owner's iPhone with the computer's Crescent closed, and coming out of airplane mode took 50 seconds.
final class HubReachTests: XCTestCase {
    /// One address of the race, doing what the test says.
    final class Address: HubHTTP, @unchecked Sendable {
        enum Behaviour { case hub(TimeInterval), stranger(TimeInterval), unsigned(TimeInterval), hang, fail(HTTPFailure) }
        let behaviour: Behaviour
        private let genuine: ScriptedHub, impostor: ScriptedHub, refusing: ScriptedHub
        private let lock = NSLock()
        private var hung: [CheckedContinuation<HTTPResponse, Never>] = []
        private var givenUp = false
        private var seen: [HTTPRequest] = []
        var requests: [HTTPRequest] { lock.lock(); defer { lock.unlock() }; return seen }

        init(_ behaviour: Behaviour, fixture: PairedFixture) {
            self.behaviour = behaviour
            let empty = #"{"head":12,"compactedThrough":0,"entries":[]}"#
            genuine = ScriptedHub(signing: .by(fixture.desktopCrypto, fixture.desktopHandle)) { _ in (200, empty) }
            let stranger = CryptoProvider(), key = stranger.generateSoftwareKey()
            impostor = ScriptedHub(signing: .by(stranger, key.handle)) { _ in (200, empty) }
            refusing = ScriptedHub(signing: .unsigned) { _ in (401, #"{"error":"UNAUTHORIZED"}"#) }
        }

        private func record(_ request: HTTPRequest) { lock.lock(); seen.append(request); lock.unlock() }
        private func park(_ continuation: CheckedContinuation<HTTPResponse, Never>) {
            lock.lock()
            if givenUp { lock.unlock(); continuation.resume(returning: .failed(.cancelled)); return }
            hung.append(continuation); lock.unlock()
        }

        func send(_ request: HTTPRequest) async -> HTTPResponse {
            record(request)
            func after(_ delay: TimeInterval, _ hub: ScriptedHub) async -> HTTPResponse {
                try? await Task.sleep(for: .seconds(delay))
                return Task.isCancelled ? .failed(.cancelled) : await hub.send(request)
            }
            switch behaviour {
            case .hub(let delay): return await after(delay, genuine)
            case .stranger(let delay): return await after(delay, impostor)
            case .unsigned(let delay): return await after(delay, refusing)
            case .fail(let failure): return .failed(failure)
            case .hang:
                return await withTaskCancellationHandler {
                    await withCheckedContinuation { continuation in self.park(continuation) }
                } onCancel: { self.giveUp() }
            }
        }

        func cancelInFlight() { giveUp() }
        private func giveUp() {
            lock.lock(); givenUp = true; let waiting = hung; hung = []; lock.unlock()
            waiting.forEach { $0.resume(returning: .failed(.cancelled)) }
        }
    }

    private let lan = HubEndpoint(host: "192.168.1.20", port: 8788), tailnet = HubEndpoint(host: "100.101.200.7", port: 8787), other = HubEndpoint(host: "10.0.0.7", port: 8788)

    private func phone(_ fixture: PairedFixture, _ behaviours: [HubEndpoint: Address.Behaviour]) async -> (HubClient, [HubEndpoint: Address]) {
        var made: [HubEndpoint: Address] = [:]
        for (endpoint, behaviour) in behaviours { made[endpoint] = Address(behaviour, fixture: fixture) }
        let addresses = made
        let client = HubClient(core: fixture.phone, crypto: fixture.phoneCrypto, keyHandle: fixture.phoneHandle, deviceID: fixture.phoneID,
                               makeHTTP: { addresses[$0] })
        await client.pinHubKey(fixture.desktopPublicKey)
        return (client, made)
    }

    func testTheFirstAddressToAnswerAsTheHubIsUsedAndOnesThatHangAreNotWaitedFor() async throws {
        let fixture = try await PairedFixture.make()
        let (client, made) = await phone(fixture, [tailnet: .hang, lan: .hub(0.05)])
        let started = Date()
        let reach = await client.reach([tailnet, lan], window: 5)
        XCTAssertEqual(reach, .answered(lan))
        XCTAssertLessThan(Date().timeIntervalSince(started), 1, "the dead tailnet address is not waited out")
        let inUse = await client.endpoint
        XCTAssertEqual(inUse, lan, "and the one that answered is the one in use")
        let probe = try XCTUnwrap(made[lan]?.requests.first)
        XCTAssertEqual(probe.method, "GET"); XCTAssertEqual(probe.path, HubClient.probeTarget)
        XCTAssertNotNil(probe.headers["Crescent-Signature"], "signed: only the paired Hub can answer it as itself")
        // the file call that follows goes where the Hub answered
        _ = await client.getFile(hash: String(repeating: "c", count: 64))
        XCTAssertEqual(made[lan]?.requests.count, 2)
        XCTAssertEqual(made[tailnet]?.requests.count, 1)
    }

    func testAnAddressThatAnswersButNotAsThePairedHubLoses() async throws {
        let fixture = try await PairedFixture.make()
        let (client, _) = await phone(fixture, [other: .stranger(0), lan: .hub(0.2)])
        let reach = await client.reach([other, lan], window: 5)
        XCTAssertEqual(reach, .answered(lan), "a stranger on a reused address answered first, signed by another key")
        let (lonely, _) = await phone(fixture, [other: .stranger(0)])
        let none = await lonely.reach([other], window: 5)
        XCTAssertEqual(none, .none(nil), "an answer that is not the Hub's is no answer")
        let inUse = await lonely.endpoint
        XCTAssertNil(inUse, "and nothing is switched to it")
    }

    /// A 401 the Hub could not sign (this phone's clock is off) is still the computer answering: used when nothing answers as the Hub, so the sync can say
    /// "is the clock right?" instead of "not reachable"; never over an address that does answer as the Hub.
    func testAnAnswerTheHubCouldNotSignIsUsedOnlyWhenNoAddressAnswersAsTheHub() async throws {
        let fixture = try await PairedFixture.make()
        let (client, _) = await phone(fixture, [other: .unsigned(0), lan: .hub(0.2)])
        let both = await client.reach([other, lan], window: 5)
        XCTAssertEqual(both, .answered(lan))
        let (clock, _) = await phone(fixture, [other: .unsigned(0), tailnet: .fail(.connection)])
        let only = await clock.reach([tailnet, other], window: 5)
        XCTAssertEqual(only, .unverified(other), "told apart, so the sync can still ask Bonjour for the Hub before it settles for it")
        let inUse = await clock.endpoint
        XCTAssertEqual(inUse, other, "and it is the one in use, so the sync says what it said")
    }

    func testNothingAnsweringEndsAtTheWindowAndEveryoneRefusingEndsAtOnce() async throws {
        let fixture = try await PairedFixture.make()
        let (hanging, _) = await phone(fixture, [tailnet: .hang, lan: .hang])
        var started = Date()
        let silent = await hanging.reach([lan, tailnet], window: 0.4, grace: 0.4)
        XCTAssertEqual(silent, .none(.timedOut))
        XCTAssertLessThan(Date().timeIntervalSince(started), 2)
        XCTAssertGreaterThanOrEqual(Date().timeIntervalSince(started), 0.75, "nothing said anything at all: every address got the grace too")

        // one refused: the computer is there and its Hub is not, so the one that hangs gets no grace
        let (oneRefused, _) = await phone(fixture, [tailnet: .hang, lan: .fail(.connection)])
        started = Date()
        let hubOff = await oneRefused.reach([lan, tailnet], window: 0.4, grace: 5)
        XCTAssertEqual(hubOff, .none(.timedOut))
        XCTAssertLessThan(Date().timeIntervalSince(started), 1.5)

        // a slow route that answers within the grace is used
        let (slow, _) = await phone(fixture, [tailnet: .hub(0.6), lan: .hang])
        let late = await slow.reach([lan, tailnet], window: 0.3, grace: 2)
        XCTAssertEqual(late, .answered(tailnet))

        let (refusing, _) = await phone(fixture, [tailnet: .fail(.connection), lan: .fail(.connection)])
        started = Date()
        let refused = await refusing.reach([lan, tailnet], window: 5)
        XCTAssertEqual(refused, .none(.connection), "the computer is there and its Hub is not: said at once, not after the window")
        XCTAssertLessThan(Date().timeIntervalSince(started), 1)

        let (mixed, _) = await phone(fixture, [tailnet: .hang, lan: .fail(.localNetworkDenied), other: .fail(.offline)])
        let told = await mixed.reach([lan, tailnet, other], window: 0.3, grace: 5)
        XCTAssertEqual(told, .none(.localNetworkDenied), "the system's own refusal says the most")

        let (nothing, _) = await phone(fixture, [:])
        let empty = await nothing.reach([], window: 5)
        XCTAssertEqual(empty, .none(nil))
    }

    func testAPathChangeWhileTheAddressesAreAskedSaysSo() async throws {
        let fixture = try await PairedFixture.make()
        let (client, _) = await phone(fixture, [tailnet: .hang, lan: .hang])
        let started = Date()
        let candidates = [lan, tailnet]
        async let reach = client.reach(candidates, window: 10)
        try await Task.sleep(for: .milliseconds(150))
        await client.pathChanged()
        let got = await reach
        XCTAssertEqual(got, .none(.cancelled), "the network changed: the caller starts over on the new one")
        XCTAssertLessThan(Date().timeIntervalSince(started), 2)
    }

    func testTheMostTellingReason() {
        XCTAssertEqual(HTTPFailure.mostTelling(.connection, .timedOut), .timedOut)
        XCTAssertEqual(HTTPFailure.mostTelling(.offline, .timedOut), .offline)
        XCTAssertEqual(HTTPFailure.mostTelling(.offline, .localNetworkDenied), .localNetworkDenied)
        XCTAssertEqual(HTTPFailure.mostTelling(.localNetworkDenied, .cancelled), .cancelled)
        XCTAssertEqual(HTTPFailure.mostTelling(nil, .connection), .connection)
        XCTAssertEqual(HTTPFailure.mostTelling(.tooLarge, nil), .tooLarge)
        XCTAssertNil(HTTPFailure.mostTelling(nil, nil))
    }

    func testAnAddressOnThisNetworkIsToldApartFromATailnetsAndThisDevices() {
        for host in ["192.168.1.20", "10.1.2.3", "172.20.0.4", "169.254.1.1", "fe80::1", "fd12:3456::1"] {
            XCTAssertTrue(HubEndpoint(host: host, port: 1).isOnLocalNetwork, host)
        }
        for host in ["100.101.200.7", "fd7a:115c:a1e0::1", "127.0.0.1", "::1", "8.8.8.8", "hub.local"] {
            XCTAssertFalse(HubEndpoint(host: host, port: 1).isOnLocalNetwork, host)
        }
    }

    /// With the Local Network switch off, URLSession fails a request to an address on this network as if there were no network; only the path in the error
    /// says why. Told apart, so the tab says "Local Network access is off", not "You're offline".
    func testARefusalForTheLocalNetworkSwitchIsToldApartFromNoNetwork() {
        let denied = NSError(domain: NSURLErrorDomain, code: NSURLErrorNotConnectedToInternet,
                             userInfo: ["_NSURLErrorNWPathKey": "unsatisfied (Local network prohibited), interface: en0[802.11], ipv4, uses wifi"])
        XCTAssertEqual(URLSessionHubHTTP.failure(of: denied), .localNetworkDenied)
        let offline = NSError(domain: NSURLErrorDomain, code: NSURLErrorNotConnectedToInternet, userInfo: ["_NSURLErrorNWPathKey": "unsatisfied (No network route)"])
        XCTAssertEqual(URLSessionHubHTTP.failure(of: offline), .offline)
        XCTAssertEqual(URLSessionHubHTTP.failure(of: URLError(.notConnectedToInternet)), .offline)
        XCTAssertEqual(URLSessionHubHTTP.failure(of: URLError(.timedOut)), .timedOut)
    }
}
