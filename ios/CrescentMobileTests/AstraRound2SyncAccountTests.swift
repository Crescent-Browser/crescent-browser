import CrescentCore
import XCTest
@testable import Crescent

/// A canned answer for `URLSession`, delivered in chunks so a test can see how much of a body was taken.
final class ChunkedStub: URLProtocol, @unchecked Sendable {
    nonisolated(unsafe) static var chunks = 0
    nonisolated(unsafe) static var chunkSize = 1_024
    nonisolated(unsafe) static var sent = 0
    nonisolated(unsafe) static var declaredLength: Int?
    private let lock = NSLock()
    private var stopped = false

    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }

    override func startLoading() {
        var headers = ["Content-Type": "application/json"]
        if let declared = Self.declaredLength { headers["Content-Length"] = String(declared) }
        let response = HTTPURLResponse(url: request.url!, statusCode: 200, httpVersion: "HTTP/1.1", headerFields: headers)!
        client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
        DispatchQueue.global().async { [self] in
            for _ in 0..<Self.chunks {
                if lock.withLock({ stopped }) { return }
                client?.urlProtocol(self, didLoad: Data(repeating: 0x20, count: Self.chunkSize))
                Self.sent += 1
                Thread.sleep(forTimeInterval: 0.002)
            }
            if !lock.withLock({ stopped }) { client?.urlProtocolDidFinishLoading(self) }
        }
    }

    override func stopLoading() { lock.withLock { stopped = true } }
}

/// What the second Astra review found in the account and sync code.
@MainActor
final class AstraRound2SyncAccountTests: XCTestCase {
    private let origin = URL(string: "https://accounts.example")!

    // MARK: The account service's response cap

    func testAnAnswerLongerThanTheCapIsCutOffWhileItArrivesNotAfterItIsAllInMemory() async {
        ChunkedStub.chunks = 400; ChunkedStub.chunkSize = 1_024; ChunkedStub.sent = 0; ChunkedStub.declaredLength = nil          // 400 KB, no length announced
        let transport = URLSessionAccountTransport(origin: origin, protocolClasses: [ChunkedStub.self])
        let answer = await transport.send(AccountRequest(method: "GET", path: "get-session", body: nil, token: "t"))
        XCTAssertEqual(answer.status, 0, "no answer")
        // (the cap is 64 chunks: it stops there, and a few more may already have been on their way)
        XCTAssertLessThan(ChunkedStub.sent, 200, "the rest of the body was never taken: \(ChunkedStub.sent) of 400 chunks")
    }

    func testAnAnswerThatAnnouncesALengthOverTheCapIsRefusedBeforeItsBody() async {
        ChunkedStub.chunks = 400; ChunkedStub.chunkSize = 1_024; ChunkedStub.sent = 0; ChunkedStub.declaredLength = 400 * 1_024
        let transport = URLSessionAccountTransport(origin: origin, protocolClasses: [ChunkedStub.self])
        let answer = await transport.send(AccountRequest(method: "GET", path: "get-session", body: nil, token: "t"))
        XCTAssertEqual(answer.status, 0)
        XCTAssertLessThan(ChunkedStub.sent, 30, "refused at the headers: \(ChunkedStub.sent) chunks were taken")
    }

    func testAnAnswerUnderTheCapIsDeliveredWhole() async {
        ChunkedStub.chunks = 10; ChunkedStub.chunkSize = 1_024; ChunkedStub.sent = 0; ChunkedStub.declaredLength = 10 * 1_024
        let transport = URLSessionAccountTransport(origin: origin, protocolClasses: [ChunkedStub.self])
        let answer = await transport.send(AccountRequest(method: "GET", path: "get-session", body: nil, token: "t"))
        XCTAssertEqual(answer.status, 200)
        XCTAssertEqual(answer.body.count, 10 * 1_024)
    }

    // MARK: A background refresh that did not finish its work

    func testABackgroundRefreshIsToldItFailedWhenTheDesktopWasBusyOrTheSyncWasStopped() throws {
        XCTAssertTrue(SyncReport().finishedCleanly)
        var busy = SyncReport(); busy.retry = true
        XCTAssertFalse(busy.finishedCleanly, "the desktop asked to try again")
        var blocked = SyncReport(); blocked.blocked = try JSON(parsing: #"{"code":"UPDATE_REQUIRED"}"#)
        XCTAssertFalse(blocked.finishedCleanly)
        var stopped = SyncReport(); stopped.stopped = try JSON(parsing: #"{"error":"COMMAND_REUSED"}"#)
        XCTAssertFalse(stopped.finishedCleanly)
        var revoked = SyncReport(); revoked.error = "DEVICE_REVOKED"
        XCTAssertFalse(revoked.finishedCleanly)
        var failed = SyncReport(); failed.ok = false
        XCTAssertFalse(failed.finishedCleanly)
        var more = SyncReport(); more.more = true
        XCTAssertTrue(more.finishedCleanly, "cut off by its budget is not a failure")
    }

    // MARK: Disconnect

    func testDisconnectSaysSoWhenTheDatabaseCouldNotBeRemoved() async throws {
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-disconnect-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let service = "com.crescentbrowser.ios.tests.\(UUID().uuidString)"
        let database = directory.appendingPathComponent("core.sqlite")
        try Data("x".utf8).write(to: database)
        try FileManager.default.setAttributes([.immutable: true], ofItemAtPath: database.path)
        defer {
            try? FileManager.default.setAttributes([.immutable: false], ofItemAtPath: database.path)
            try? FileManager.default.removeItem(at: directory)
            DeviceKeyStore(service: service, allowSecureEnclave: false).delete()
            KeychainSealerCleanup.delete(service: service + ".seal")
        }
        let engine = SyncEngine(configuration: .init(directory: directory, keyService: service, sealService: service + ".seal", allowSecureEnclave: false))
        let first = await engine.disconnect()
        XCTAssertFalse(first, "the database is still there")
        XCTAssertTrue(engine.lastError?.contains("sync database") == true, "\(engine.lastError ?? "no message")")
        XCTAssertTrue(FileManager.default.fileExists(atPath: database.path))
        try FileManager.default.setAttributes([.immutable: false], ofItemAtPath: database.path)
        let second = await engine.disconnect()
        XCTAssertTrue(second, "Disconnect again, with nothing in the way, finishes")
        XCTAssertFalse(FileManager.default.fileExists(atPath: database.path))
        XCTAssertNil(engine.lastError)
    }
}
