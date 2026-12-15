import CryptoKit
import XCTest
@testable import CrescentCore

/// A snapshot's file (SPEC 6.9, 8.8): sealing and opening with the shared core, the reference, and the phone's calls to the Hub's file routes.
final class SnapshotFilesTests: XCTestCase {
    private let page = Data("<!doctype html><html><head><meta charset=\"utf-8\"><title>Saved</title></head><body><p>A page saved on the phone.</p></body></html>".utf8)

    private func reference(_ sealed: SealedFile, mode: String = "page", at: Int64 = 1_800_000_000_000) -> SnapshotReference {
        SnapshotReference(hash: sealed.hash, bytes: sealed.bytes, key: sealed.key, capturedAt: at, mode: mode)
    }

    private func vault(_ fixture: PairedFixture) async throws -> String { try await fixture.phone.status()["vault"]!.string! }

    // MARK: Sealing

    func testASealedFileOpensToTheSamePageAndNamesItselfByItsHash() async throws {
        let fixture = try await PairedFixture.make()
        let vault = try await vault(fixture)
        let sealed = try SnapshotSeal.seal(page, vault: vault, crypto: fixture.phoneCrypto)
        XCTAssertEqual(sealed.hash, TestSupport.hex(Data(SHA256.hash(data: sealed.sealed))), "the hash is of the sealed bytes")
        XCTAssertEqual(sealed.bytes, sealed.sealed.count)
        XCTAssertEqual(sealed.sealed.count, 12 + page.count + 16, "nonce, the page, the tag")
        XCTAssertEqual(Data(base64Encoded: sealed.key)?.count, 32)
        XCTAssertNil(sealed.sealed.range(of: Data("A page saved".utf8)), "the page is not readable in what the Hub keeps")
        let opened = try SnapshotSeal.open(sealed.sealed, vault: vault, reference: reference(sealed), crypto: fixture.phoneCrypto)
        XCTAssertEqual(opened, page)
        // another phone of the same vault (any member that can read the tree) opens it too: the key travels in the reference
        let other = try SnapshotSeal.open(sealed.sealed, vault: vault, reference: reference(sealed), crypto: fixture.desktopCrypto)
        XCTAssertEqual(other, page)
    }

    func testEachSealingUsesItsOwnKeyAndNonce() async throws {
        let fixture = try await PairedFixture.make()
        let vault = try await vault(fixture)
        let a = try SnapshotSeal.seal(page, vault: vault, crypto: fixture.phoneCrypto)
        let b = try SnapshotSeal.seal(page, vault: vault, crypto: fixture.phoneCrypto)
        XCTAssertNotEqual(a.key, b.key)
        XCTAssertNotEqual(a.hash, b.hash)
    }

    func testAFileThatIsNotTheOneNamedOrDoesNotOpenIsRefusedForTheRightReason() async throws {
        let fixture = try await PairedFixture.make()
        let vault = try await vault(fixture)
        let sealed = try SnapshotSeal.seal(page, vault: vault, crypto: fixture.phoneCrypto)
        let ref = reference(sealed)
        // a flipped byte: not the file the hash names (the hash is checked before anything is decrypted)
        var flipped = sealed.sealed; flipped[flipped.count - 1] ^= 1
        XCTAssertThrowsError(try SnapshotSeal.open(flipped, vault: vault, reference: ref, crypto: fixture.phoneCrypto)) { XCTAssertEqual($0 as? FileSealError, .mismatch) }
        // another file's bytes
        let other = try SnapshotSeal.seal(Data("something else".utf8), vault: vault, crypto: fixture.phoneCrypto)
        XCTAssertThrowsError(try SnapshotSeal.open(other.sealed, vault: vault, reference: ref, crypto: fixture.phoneCrypto)) { XCTAssertEqual($0 as? FileSealError, .mismatch) }
        // the right bytes with another file's key, and the right key in another vault: they do not open
        var wrongKey = ref; wrongKey.key = other.key
        XCTAssertThrowsError(try SnapshotSeal.open(sealed.sealed, vault: vault, reference: wrongKey, crypto: fixture.phoneCrypto)) { XCTAssertEqual($0 as? FileSealError, .damaged) }
        let elsewhere = try await PairedFixture.make()
        let otherVault = try await self.vault(elsewhere)
        XCTAssertNotEqual(otherVault, vault)
        XCTAssertThrowsError(try SnapshotSeal.open(sealed.sealed, vault: otherVault, reference: ref, crypto: fixture.phoneCrypto)) { XCTAssertEqual($0 as? FileSealError, .damaged) }
        XCTAssertThrowsError(try SnapshotSeal.open(sealed.sealed, vault: "not a vault id", reference: ref, crypto: fixture.phoneCrypto)) { XCTAssertEqual($0 as? FileSealError, .badRequest) }
        // a length that is not the reference's
        var wrongLength = ref; wrongLength.bytes += 1
        XCTAssertThrowsError(try SnapshotSeal.open(sealed.sealed, vault: vault, reference: wrongLength, crypto: fixture.phoneCrypto)) { XCTAssertEqual($0 as? FileSealError, .mismatch) }
    }

    func testAFileOverTwelveMiBIsNotSealed() async throws {
        let fixture = try await PairedFixture.make()
        let vault = try await vault(fixture)
        XCTAssertThrowsError(try SnapshotSeal.seal(Data(count: (12 << 20) - 20), vault: vault, crypto: fixture.phoneCrypto)) { XCTAssertEqual($0 as? FileSealError, .tooLarge) }
        XCTAssertNoThrow(try SnapshotSeal.seal(Data(count: (12 << 20) - 28), vault: vault, crypto: fixture.phoneCrypto), "the largest a file may be is 12 MiB sealed")
    }

    // MARK: The reference

    func testAReferenceIsReadOnlyFromAWellFormedCaptureGroup() throws {
        let hash = String(repeating: "ab", count: 32)
        let key = Data((0..<32).map { UInt8($0) }).base64EncodedString()
        let good: JSON = ["hash": .string(hash), "bytes": 4096, "key": .string(key), "capturedAt": 1_800_000_000_000, "mode": "reader"]
        let parsed = try XCTUnwrap(SnapshotReference(json: good))
        XCTAssertEqual(parsed, SnapshotReference(hash: hash, bytes: 4096, key: key, capturedAt: 1_800_000_000_000, mode: "reader"))
        XCTAssertEqual(SnapshotReference(json: parsed.json), parsed, "what is sent is what is read")
        for (name, bad) in [("upper-case hash", JSON.object(good.object!.merging(["hash": .string(hash.uppercased())]) { $1 })),
                            ("short hash", .object(good.object!.merging(["hash": "abcd"]) { $1 })),
                            ("no bytes", .object(good.object!.merging(["bytes": 0]) { $1 })),
                            ("over 12 MiB", .object(good.object!.merging(["bytes": .int(Int64(12 << 20) + 1)]) { $1 })),
                            ("short key", .object(good.object!.merging(["key": "AAAA"]) { $1 })),
                            ("no time", .object(good.object!.merging(["capturedAt": 0]) { $1 })),
                            ("other mode", .object(good.object!.merging(["mode": "full"]) { $1 })),
                            ("not an object", JSON.string("x"))] {
            XCTAssertNil(SnapshotReference(json: bad), name)
        }
    }

    // MARK: The phone's file calls

    private func client(_ fixture: PairedFixture, hub: ScriptedHub) async -> HubClient {
        let client = HubClient(core: fixture.phone, crypto: fixture.phoneCrypto, keyHandle: fixture.phoneHandle, deviceID: fixture.phoneID, http: hub)
        await client.pinHubKey(fixture.desktopPublicKey)
        return client
    }

    private func genuine(_ fixture: PairedFixture, _ outcome: @escaping @Sendable (HTTPRequest) -> ScriptedHub.Outcome) -> ScriptedHub {
        ScriptedHub(signing: .by(fixture.desktopCrypto, fixture.desktopHandle), outcome: outcome)
    }

    private func sealedFile(_ fixture: PairedFixture) async throws -> SealedFile { try SnapshotSeal.seal(page, vault: try await vault(fixture), crypto: fixture.phoneCrypto) }

    func testAFileIsFetchedFromItsRouteCheckedAgainstItsHashAndReportedAsItArrives() async throws {
        let fixture = try await PairedFixture.make()
        let sealed = try await sealedFile(fixture)
        let hub = genuine(fixture) { _ in .answer(200, sealed.sealed) }
        let heard = Heard()
        let fetched = await client(fixture, hub: hub).getFile(hash: sealed.hash, progress: { got, total in heard.add(got, total) })
        XCTAssertEqual(fetched, .bytes(sealed.sealed))
        XCTAssertEqual(hub.requests.first?.method, "GET")
        XCTAssertEqual(hub.requests.first?.path, "/v2/blob/\(sealed.hash)")
        XCTAssertEqual(hub.requests.first?.idleTimeout, 20, "a Hub that stops sending is given up on after 20 seconds")
        XCTAssertEqual(heard.last?.1, Int64(sealed.sealed.count), "the size is known from the first progress")
        XCTAssertEqual(heard.last?.0, Int64(sealed.sealed.count))
    }

    func testAFileThatIsNotTheOneAskedForIsNeverHandedOn() async throws {
        let fixture = try await PairedFixture.make()
        let sealed = try await sealedFile(fixture)
        let other = try SnapshotSeal.seal(Data("another".utf8), vault: try await vault(fixture), crypto: fixture.phoneCrypto)
        for body in [other.sealed, Data(), Data(count: (12 << 20) + 1)] {
            let hub = genuine(fixture) { _ in .answer(200, body) }
            let result = await client(fixture, hub: hub).getFile(hash: sealed.hash)
            XCTAssertEqual(result, .failed(.mismatch), "\(body.count) bytes under that hash")
        }
    }

    func testEveryWayAFileCallCanFailIsToldApart() async throws {
        let fixture = try await PairedFixture.make()
        let hash = String(repeating: "0", count: 64)
        func fetch(_ outcome: @escaping @Sendable (HTTPRequest) -> ScriptedHub.Outcome, signing: ScriptedHub? = nil) async -> FileFetch {
            await client(fixture, hub: signing ?? genuine(fixture, outcome)).getFile(hash: hash)
        }
        func error(_ status: Int, _ code: String) -> @Sendable (HTTPRequest) -> ScriptedHub.Outcome {
            { _ in .answer(status, Data(#"{"error":"\#(code)"}"#.utf8)) }
        }
        let notFound = await fetch(error(404, "NOT_FOUND"))
        XCTAssertEqual(notFound, .failed(.notFound))
        let revoked = await fetch(error(403, "DEVICE_REVOKED"))
        XCTAssertEqual(revoked, .failed(.revoked))
        let busy = await fetch(error(503, "UNAVAILABLE"))
        XCTAssertEqual(busy, .failed(.busy))
        let limited = await fetch(error(429, "RATE_LIMITED"))
        XCTAssertEqual(limited, .failed(.busy))
        let broken = await fetch({ _ in .answer(500, Data("oops".utf8)) })
        XCTAssertEqual(broken, .failed(.busy), "a signed server error is a busy Hub")
        let refused = await fetch(error(400, "BAD_REQUEST"))
        XCTAssertEqual(refused, .failed(.refused("BAD_REQUEST")))
        let slow = await fetch({ _ in .failed(.timedOut) })
        XCTAssertEqual(slow, .failed(.unreachable(.timedOut)))
        let offline = await fetch({ _ in .failed(.offline) })
        XCTAssertEqual(offline, .failed(.unreachable(.offline)))
        let refusedConnection = await fetch({ _ in .failed(.connection) })
        XCTAssertEqual(refusedConnection, .failed(.unreachable(.connection)))
        // an answer nobody signed is not the Hub's; a 401 it could not sign is the clock, not the file
        let unsigned = ScriptedHub(signing: .unsigned) { _ in (200, "x") }
        let stranger = await fetch({ _ in .answer(200, Data()) }, signing: unsigned)
        XCTAssertEqual(stranger, .failed(.unreachable(nil)))
        let clock = await fetch({ _ in .answer(401, Data()) }, signing: ScriptedHub(signing: .unsigned) { _ in (401, #"{"error":"UNAUTHORIZED"}"#) })
        XCTAssertEqual(clock, .failed(.rejected))
        // a hash that is not a hash is never sent
        let hub = genuine(fixture) { _ in .answer(200, Data()) }
        let notAHash = await client(fixture, hub: hub).getFile(hash: "../ops")
        XCTAssertEqual(notAHash, .failed(.refused("BAD_REQUEST")))
        XCTAssertTrue(hub.requests.isEmpty)
    }

    func testAFileIsPutRawWithItsHashAndTheAnswersAreTold() async throws {
        let fixture = try await PairedFixture.make()
        let sealed = try await sealedFile(fixture)
        let hub = genuine(fixture) { _ in .answer(200, Data(#"{"stored":true}"#.utf8)) }
        let put = await client(fixture, hub: hub).putFile(hash: sealed.hash, sealed: sealed.sealed)
        XCTAssertEqual(put, .stored(true))
        let request = try XCTUnwrap(hub.requests.first)
        XCTAssertEqual(request.method, "PUT"); XCTAssertEqual(request.path, "/v2/blob/\(sealed.hash)")
        XCTAssertEqual(request.body, sealed.sealed, "the body is the sealed file itself")
        XCTAssertEqual(request.headers["Content-Type"], "application/octet-stream")
        let again = await client(fixture, hub: genuine(fixture) { _ in .answer(200, Data(#"{"stored":false}"#.utf8)) }).putFile(hash: sealed.hash, sealed: sealed.sealed)
        XCTAssertEqual(again, .stored(false), "already there")
        let full = await client(fixture, hub: genuine(fixture) { _ in .answer(507, Data(#"{"error":"STORAGE_FULL"}"#.utf8)) }).putFile(hash: sealed.hash, sealed: sealed.sealed)
        XCTAssertEqual(full, .failed(.storageFull))
        let wrong = await client(fixture, hub: genuine(fixture) { _ in .answer(400, Data(#"{"error":"BLOB_MISMATCH"}"#.utf8)) }).putFile(hash: sealed.hash, sealed: sealed.sealed)
        XCTAssertEqual(wrong, .failed(.mismatch))
        let nothing = await client(fixture, hub: genuine(fixture) { _ in .answer(200, Data("{}".utf8)) }).putFile(hash: sealed.hash, sealed: sealed.sealed)
        XCTAssertEqual(nothing, .failed(.busy), "a 200 that does not say the file is kept is not taken for it")
        let oversized = await client(fixture, hub: hub).putFile(hash: sealed.hash, sealed: Data(count: (12 << 20) + 1))
        XCTAssertEqual(oversized, .failed(.refused("BAD_REQUEST")), "never sent")
        XCTAssertEqual(hub.requests.count, 1)
    }

    func testDeletingFiles() async throws {
        let fixture = try await PairedFixture.make()
        let hub = genuine(fixture) { _ in .answer(200, Data(#"{"deleted":true}"#.utf8)) }
        let c = await client(fixture, hub: hub)
        let deleted = await c.deleteFile(hash: String(repeating: "1", count: 64))
        XCTAssertEqual(try deleted.get(), true)
        XCTAssertEqual(hub.requests.last?.method, "DELETE")
    }

    /// The list comes a page at a time, in hash order, and a Hub that gets it wrong is not believed.
    func testTheListOfFilesIsReadAPageAtATimeAndCheckedForOrder() async throws {
        let fixture = try await PairedFixture.make()
        @Sendable func hash(_ n: Int) -> String { String(format: "%064x", n) }
        @Sendable func page(_ entries: [Int], more: Bool) -> Data {
            Data(#"{"blobs":[\#(entries.map { #"{"hash":"\#(hash($0))","bytes":\#($0)}"# }.joined(separator: ","))],"more":\#(more)}"#.utf8)
        }
        // three pages of two, then the last
        let hub = genuine(fixture) { request in
            let after = request.path.components(separatedBy: "after=").last?.components(separatedBy: "&").first ?? ""
            switch after {
            case "": return .answer(200, page([1, 2], more: true))
            case hash(2): return .answer(200, page([3, 4], more: true))
            case hash(4): return .answer(200, page([5], more: false))
            default: return .answer(200, page([], more: false))
            }
        }
        let c = await client(fixture, hub: hub)
        let listed = try await c.listFiles(page: 2).get()
        XCTAssertEqual(listed.map(\.bytes), [1, 2, 3, 4, 5])
        XCTAssertEqual(hub.requests.map(\.path), ["/v2/blobs?after=&limit=2", "/v2/blobs?after=\(hash(2))&limit=2", "/v2/blobs?after=\(hash(4))&limit=2"])

        func fails(_ pages: [Data]) async -> FileFailure? {
            let queue = Queue(pages)
            let liar = genuine(fixture) { _ in .answer(200, queue.next()) }
            if case .failure(let error) = await client(fixture, hub: liar).listFiles(page: 2) { return error.failure }
            return nil
        }
        let outOfOrder = await fails([page([2, 1], more: false)])
        XCTAssertEqual(outOfOrder, .busy, "hashes must rise")
        let repeating = await fails([page([1, 2], more: true), page([2, 3], more: false)])
        XCTAssertEqual(repeating, .busy, "a page that starts at or before the last hash is refused")
        let empty = await fails([page([], more: true)])
        XCTAssertEqual(empty, .busy, "nothing listed but more to come would loop for ever")
        let tooLong = await fails([page([1, 2, 3], more: false)])
        XCTAssertEqual(tooLong, .busy, "more than the page asked for")
        let notAHash = await fails([Data(#"{"blobs":[{"hash":"nope","bytes":1}],"more":false}"#.utf8)])
        XCTAssertEqual(notAHash, .busy)
        let noMore = await fails([Data(#"{"blobs":[]}"#.utf8)])
        XCTAssertEqual(noMore, .busy, "a list that does not say whether it ends is not taken for the whole list")
        let bad = await c.listFiles(page: 0)
        XCTAssertEqual(bad, .failure(FileFailureError(.refused("BAD_REQUEST"))))
        // a Hub that lists more than the most that is read is not read to its end
        let capped = await c.listFiles(page: 2, maxEntries: 4)
        XCTAssertEqual(capped, .failure(FileFailureError(.busy)), "five files listed, four is the most taken")
        let whole = try await c.listFiles(page: 2, maxEntries: 5).get()
        XCTAssertEqual(whole.count, 5, "(control) exactly the most is read whole")
    }

    /// The in-process Hub of the Swift package keeps no files (`crescent_hub_call`, by design): the desktop's Hub does, and `DevHubIntegrationTests` runs against that.
    func testTheInProcessHubSaysItKeepsNoFiles() async throws {
        let fixture = try await PairedFixture.make()
        let hash = String(repeating: "a", count: 64)
        for (call, args) in [("getBlob", JSON.array([.string(fixture.phoneID), .string(hash)])), ("deleteBlob", [.string(fixture.phoneID), .string(hash)]), ("listBlobs", [.string(fixture.phoneID), "", 1000])] {
            let answer = try await fixture.hub.call(call, args: args, now: 1_000_000)
            XCTAssertEqual(answer.errorCode, "UNAVAILABLE", "\(call): \(answer.text)")
        }
    }

    func testAFileMayBeUpToTwelveMiBToCome() {
        let hash = String(repeating: "a", count: 64)
        XCTAssertEqual(HubLimits.responseLimit(forPath: "/v2/blob/\(hash)"), 12 << 20, "transport.json bodyLimits.blobGet: 12 MiB, not the 1 MiB of a pull")
        XCTAssertEqual(HubLimits.responseLimit(forPath: "/v2/blobs?after=&limit=1000"), 1 << 20, "a page of the list is small")
    }
}

/// Answers in turn (the last repeats).
final class Queue: @unchecked Sendable {
    private let lock = NSLock()
    private var items: [Data]
    init(_ items: [Data]) { self.items = items }
    func next() -> Data { lock.lock(); defer { lock.unlock() }; return items.count > 1 ? items.removeFirst() : items[0] }
}

/// Progress as a stand-in transport reports it.
final class Heard: @unchecked Sendable {
    private let lock = NSLock()
    private var events: [(Int64, Int64?)] = []
    func add(_ got: Int64, _ total: Int64?) { lock.lock(); events.append((got, total)); lock.unlock() }
    var last: (Int64, Int64?)? { lock.lock(); defer { lock.unlock() }; return events.last }
}
