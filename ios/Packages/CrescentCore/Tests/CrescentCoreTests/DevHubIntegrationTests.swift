import XCTest
@testable import CrescentCore

/// The phone's real transport against `crescent_dev_hub`, the desktop's headless Hub (native/core/sync/tools/dev_hub.cc), over
/// real sockets on 127.0.0.1. Build it first (`cmake -S native/core/sync -B build/sync -G Ninja && cmake --build build/sync
/// --target crescent_dev_hub`) or point CRESCENT_DEV_HUB at it; the tests skip without it.
final class DevHubIntegrationTests: XCTestCase {
    override class func setUp() { signal(SIGPIPE, SIG_IGN) }

    /// A running dev Hub: its output lines, and a way to type commands to it.
    final class DevHub: @unchecked Sendable {
        let process = Process()
        private let input = Pipe(), output = Pipe()
        private let lock = NSLock()
        private var text = ""
        let state: URL

        init(binary: URL, state: URL, autoApprove: Bool = true, extraArguments: [String] = []) throws {
            self.state = state
            process.executableURL = binary
            process.arguments = ["--state", state.path, "--host", "127.0.0.1", "--port", "0", "--no-bonjour"] + (autoApprove ? ["--auto-approve"] : []) + extraArguments
            process.standardInput = input
            process.standardOutput = output
            process.standardError = output
            output.fileHandleForReading.readabilityHandler = { [weak self] handle in
                let data = handle.availableData
                guard !data.isEmpty, let self else { return }
                self.lock.lock(); self.text += String(decoding: data, as: UTF8.self); self.lock.unlock()
            }
            try process.run()
        }

        var log: String { lock.lock(); defer { lock.unlock() }; return text }

        func send(_ command: String) {
            guard process.isRunning else { return }   // a write to a dead process is a SIGPIPE
            input.fileHandleForWriting.write(Data((command + "\n").utf8))
        }

        func wait(for needle: String, since: Int = 0, timeout: TimeInterval = 15) async -> String? {
            let deadline = Date().addingTimeInterval(timeout)
            while Date() < deadline {
                let current = log
                if let range = current.range(of: needle, range: current.index(current.startIndex, offsetBy: min(since, current.count))..<current.endIndex) {
                    let rest = current[range.upperBound...]
                    return String(rest.prefix(while: { $0 != "\n" }))
                }
                try? await Task.sleep(for: .milliseconds(50))
            }
            return nil
        }

        var pairingCode: String? {
            guard let range = log.range(of: "crescent-pair://v2?d=") else { return nil }
            return "crescent-pair://v2?d=" + log[range.upperBound...].prefix { !$0.isWhitespace }
        }

        var port: Int? {
            guard let range = log.range(of: "(route 127.0.0.1:") else { return nil }
            return Int(log[range.upperBound...].prefix { $0.isNumber })
        }

        func stop() {
            guard process.isRunning else { return }
            send("quit")
            let deadline = Date().addingTimeInterval(5)
            while process.isRunning && Date() < deadline { Thread.sleep(forTimeInterval: 0.05) }
            if process.isRunning { process.terminate() }
            output.fileHandleForReading.readabilityHandler = nil
        }
    }

    private func devHubBinary() throws -> URL {
        let candidates = [ProcessInfo.processInfo.environment["CRESCENT_DEV_HUB"],
                          TestSupport.repoRoot.appendingPathComponent("build/sync/crescent_dev_hub").path,
                          "/tmp/crescent-sync-build/crescent_dev_hub"].compactMap { $0 }
        guard let found = candidates.first(where: { FileManager.default.isExecutableFile(atPath: $0) }) else {
            throw XCTSkip("crescent_dev_hub is not built (see the class comment)")
        }
        return URL(fileURLWithPath: found)
    }

    private struct Phone {
        let core: SyncCore
        let crypto: CryptoProvider
        let client: HubClient
        let id: String
    }

    /// The same phone every time it is opened with the same `scalar` and `sealer` (the device key, and the key that seals the database).
    private func makePhone(directory: URL, port: Int = 0, scalar: Data = Data((1...32).map { UInt8($0) }), sealer: MemorySealer = MemorySealer(),
                           makeHTTP: (@Sendable (HubEndpoint) -> (any HubHTTP)?)? = nil) async throws -> Phone {
        let crypto = CryptoProvider()
        let key = try crypto.importScalar(scalar)
        let core = try await SyncCore.open(crypto: crypto, store: SQLiteStore(url: directory.appendingPathComponent("phone.sqlite"), sealer: sealer))
        let set = try await core.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
        let id = set["device"]!.string!
        let client = makeHTTP.map { HubClient(core: core, crypto: crypto, keyHandle: key.handle, deviceID: id, makeHTTP: $0) }
            ?? HubClient(core: core, crypto: crypto, keyHandle: key.handle, deviceID: id)   // routes come from the pairing code
        try await client.restore()
        return Phone(core: core, crypto: crypto, client: client, id: id)
    }

    private func pair(_ phone: Phone, hub: DevHub) async throws {
        let code = try XCTUnwrap(hub.pairingCode, hub.log)
        let started = try await phone.client.pairStart(code: code, deviceName: "Test iPhone")
        guard case .pending(let checkNumber) = started else { return XCTFail("pairStart: \(started)") }
        let shown = await hub.wait(for: "check number ")
        XCTAssertEqual(shown?.trimmingCharacters(in: .whitespaces).prefix(7).description, checkNumber, "the desktop shows the phone's check number\n\(hub.log)")
        var progress = try await phone.client.pairPoll()
        for _ in 0..<40 { if progress == .approved { break }; try await Task.sleep(for: .milliseconds(100)); progress = try await phone.client.pairPoll() }
        XCTAssertEqual(progress, .approved, hub.log)
    }

    private func nodes(_ phone: Phone) async throws -> [JSON] {
        let view = try await phone.core.viewJSON()
        return view["state"]?["nodes"]?.array ?? []
    }

    /// A snapshot's file against the desktop's own Hub (SPEC 8.8): sealed on the phone, put, fetched back whatever its size (a file over 1 MiB too, which a
    /// pull's limit would have cut off), opened, and named by a pin's capture that the Hub holds.
    func testASnapshotsFileGoesUpAndComesBackWhateverItsSize() async throws {
        let binary = try devHubBinary()
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-devhub-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let hub = try DevHub(binary: binary, state: directory.appendingPathComponent("hub"))
        defer { hub.stop() }
        _ = await hub.wait(for: "PAIRING CODE")
        let phone = try await makePhone(directory: directory, port: try XCTUnwrap(hub.port))
        try await pair(phone, hub: hub)
        _ = try await phone.client.sync()
        hub.send("pin https://example.com/ Example")
        _ = await hub.wait(for: "https://example.com/", since: 0, timeout: 5)
        _ = try await phone.client.sync()
        let all = try await nodes(phone)
        let space = try XCTUnwrap(all.first { $0["type"]?.string == "space" }?["id"]?.string)
        let status = try await phone.core.status()
        let vault = try XCTUnwrap(status["vault"]?.string)

        // a page of about 1.3 MiB (an incompressible tail, so the size is real)
        var big = Data("<!doctype html><html><body><p>big</p><!--".utf8)
        big.append(Data((0..<((1 << 20) + (300 << 10))).map { UInt8(truncatingIfNeeded: $0 &* 2_654_435_761 >> 7) }))
        big.append(Data("--></body></html>".utf8))
        let sealed = try SnapshotSeal.seal(big, vault: vault, crypto: phone.crypto)
        XCTAssertGreaterThan(sealed.bytes, 1 << 20)
        let put = await phone.client.putFile(hash: sealed.hash, sealed: sealed.sealed)
        XCTAssertEqual(put, .stored(true))
        let again = await phone.client.putFile(hash: sealed.hash, sealed: sealed.sealed)
        XCTAssertEqual(again, .stored(false), "putting it again is acknowledged, not stored twice")
        // the Hub checks the bytes are their hash
        var wrong = sealed.sealed; wrong[5] ^= 1
        let mismatch = await phone.client.putFile(hash: sealed.hash, sealed: wrong)
        XCTAssertEqual(mismatch, .failed(.mismatch))

        // the pin that names it, the way the phone will make it
        let reference = SnapshotReference(hash: sealed.hash, bytes: sealed.bytes, key: sealed.key, capturedAt: TestSupport.now(), mode: "page")
        let id = UUID().uuidString
        let made = try await phone.core.command(["id": .string(id), "actor": ["type": "user"], "cause": .string(id), "ops": [
            ["op": "node.create", "id": .string(id), "type": "pin", "parent": .string(space), "pos": "zz",
             "content": ["url": "https://example.org/big", "title": "Big"], "capture": reference.json]]])
        XCTAssertTrue(made.isOK, made.text)
        let sent = try await phone.client.sync()
        XCTAssertTrue(sent.complete && sent.sent == 1, "\(sent)")
        hub.send("tree")
        let onHub = await hub.wait(for: "https://example.org/big")
        XCTAssertNotNil(onHub, "the Hub holds the pin with its capture\n\(hub.log)")

        let fetched = await phone.client.getFile(hash: sealed.hash)
        guard case .bytes(let back) = fetched else { return XCTFail("\(fetched)") }
        XCTAssertEqual(back, sealed.sealed)
        XCTAssertEqual(try SnapshotSeal.open(back, vault: vault, reference: reference, crypto: phone.crypto), big)
        let listed = try await phone.client.listFiles().get()
        XCTAssertEqual(listed, [FileEntry(hash: sealed.hash, bytes: sealed.bytes)])
        // two more files, listed a page at a time: the Hub's pages and the phone's loop agree
        let extra = try (0..<2).map { n in try SnapshotSeal.seal(Data("extra \(n)".utf8), vault: vault, crypto: phone.crypto) }
        for file in extra { let stored = await phone.client.putFile(hash: file.hash, sealed: file.sealed); XCTAssertEqual(stored, .stored(true)) }
        let paged = try await phone.client.listFiles(page: 1).get()
        XCTAssertEqual(paged.map(\.hash), ([sealed.hash] + extra.map(\.hash)).sorted(), "one file per page, in hash order, all of them")
        for file in extra { _ = try await phone.client.deleteFile(hash: file.hash).get() }
        let missing = await phone.client.getFile(hash: String(repeating: "0", count: 64))
        XCTAssertEqual(missing, .failed(.notFound))
        let deleted = try await phone.client.deleteFile(hash: sealed.hash).get()
        XCTAssertTrue(deleted)
        let gone = await phone.client.getFile(hash: sealed.hash)
        XCTAssertEqual(gone, .failed(.notFound))
    }

    /// The Hub's room for files is a setting of its host: a phone that puts more is told so, and the file stays on the phone.
    func testAFullHubSaysStorageFull() async throws {
        let binary = try devHubBinary()
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-devhub-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let hub = try DevHub(binary: binary, state: directory.appendingPathComponent("hub"), extraArguments: ["--files-limit-mb", "1"])
        defer { hub.stop() }
        _ = await hub.wait(for: "PAIRING CODE")
        let phone = try await makePhone(directory: directory, port: try XCTUnwrap(hub.port))
        try await pair(phone, hub: hub)
        _ = try await phone.client.sync()
        let status = try await phone.core.status()
        let vault = try XCTUnwrap(status["vault"]?.string)
        let small = try SnapshotSeal.seal(Data("<p>fits</p>".utf8), vault: vault, crypto: phone.crypto)
        let big = try SnapshotSeal.seal(Data((0..<(2 << 20)).map { UInt8(truncatingIfNeeded: $0 &* 2_654_435_761 >> 7) }), vault: vault, crypto: phone.crypto)
        let first = await phone.client.putFile(hash: small.hash, sealed: small.sealed)
        XCTAssertEqual(first, .stored(true))
        let second = await phone.client.putFile(hash: big.hash, sealed: big.sealed)
        XCTAssertEqual(second, .failed(.storageFull))
    }

    func testPairsBootstrapsSyncsBothWaysAndSurvivesTheHubRestarting() async throws {
        let binary = try devHubBinary()
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-devhub-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let hub = try DevHub(binary: binary, state: directory.appendingPathComponent("hub"))
        defer { hub.stop() }
        _ = await hub.wait(for: "PAIRING CODE")
        let port = try XCTUnwrap(hub.port, hub.log)
        let phone = try await makePhone(directory: directory, port: port)
        try await pair(phone, hub: hub)

        // The first sync is the bootstrap; the phone ends up paired and caught up.
        let first = try await phone.client.sync()
        XCTAssertTrue(first.ok && first.complete, "\(first)")
        let status = try await phone.core.status()
        XCTAssertEqual(status["role"]?.string, "member")
        XCTAssertEqual(status["needsBootstrap"]?.bool, false)

        // Desktop to phone: the Hub's `pin` command (it makes a Profile and a Space first in an empty vault).
        hub.send("pin https://example.com/ Example")
        _ = await hub.wait(for: "journal")
        let second = try await phone.client.sync()
        XCTAssertTrue(second.complete, "\(second)")
        let all = try await nodes(phone)
        XCTAssertTrue(all.contains { $0["content"]?["url"]?.string == "https://example.com/" }, "the pin arrived: \(all.map(\.text))")
        let space = try XCTUnwrap(all.first { $0["type"]?.string == "space" }, "a Space came with it")
        let spaceID = try XCTUnwrap(space["id"]?.string)

        // Phone to desktop: a pin the way the Share extension queues it.
        let shared = UUID().uuidString
        let made = try await phone.core.command(["id": .string(shared), "actor": ["type": "user", "name": "share-extension"], "cause": .string(shared), "ops": [
            ["op": "node.create", "id": .string(shared), "type": "pin", "parent": .string(spaceID), "pos": "z",
             "content": ["url": "https://example.org/from-phone", "title": "From phone"]]]])
        XCTAssertTrue(made.isOK, made.text)
        let third = try await phone.client.sync()
        XCTAssertTrue(third.complete && third.sent == 1, "\(third)")
        hub.send("tree")
        let seenOnHub = await hub.wait(for: "https://example.org/from-phone")
        XCTAssertNotNil(seenOnHub, "the Hub's tree holds the phone's pin\n\(hub.log)")
        var afterStatus = try await phone.core.status()
        XCTAssertEqual(afterStatus["outbox"]?.int, 0)
        XCTAssertEqual(afterStatus["pending"]?.int, 0)

        // The Hub goes away; two pins queue on the phone; the Hub comes back (same state, a new port) and the queue drains.
        hub.stop()
        for n in 1...2 {
            let id = UUID().uuidString
            _ = try await phone.core.command(["id": .string(id), "actor": ["type": "user"], "cause": .string(id), "ops": [
                ["op": "node.create", "id": .string(id), "type": "pin", "parent": .string(spaceID), "pos": .string("zz\(n)"),
                 "content": ["url": .string("https://example.net/queued-\(n)"), "title": .string("Queued \(n)")]]]])
        }
        let offline = try await phone.client.sync()
        XCTAssertFalse(offline.complete)
        XCTAssertEqual(offline.error, "UNAVAILABLE", "\(offline)")
        afterStatus = try await phone.core.status()
        XCTAssertEqual(afterStatus["outbox"]?.int, 2, "the commands wait, sealed, in the outbox")

        let again = try DevHub(binary: binary, state: hub.state, autoApprove: false)
        defer { again.stop() }
        _ = await again.wait(for: "serving transport v2")
        let newPort = try XCTUnwrap(again.port, again.log)
        // The old address refuses, the new one answers: the race finds it at once, whatever order they are in (a real Hub answers the probe as itself).
        let found = await phone.client.reach([HubEndpoint(host: "127.0.0.1", port: port), HubEndpoint(host: "127.0.0.1", port: newPort)])
        XCTAssertEqual(found, .answered(HubEndpoint(host: "127.0.0.1", port: newPort)))
        let drained = try await phone.client.sync()
        XCTAssertTrue(drained.complete && drained.sent == 2, "\(drained)")
        again.send("tree")
        let queuedSeen = await again.wait(for: "https://example.net/queued-2")
        XCTAssertNotNil(queuedSeen, "both queued pins arrived after the Hub restarted\n\(again.log)")
        XCTAssertTrue(again.log.contains("https://example.com/") || again.log.contains("Example"), "and the Hub still has what it had")
    }

    /// An answer signed by anyone but the pinned Hub is not believed.
    func testAnAnswerFromADifferentHubIsRefused() async throws {
        let binary = try devHubBinary()
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-devhub-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let real = try DevHub(binary: binary, state: directory.appendingPathComponent("real"))
        let impostor = try DevHub(binary: binary, state: directory.appendingPathComponent("impostor"))
        defer { real.stop(); impostor.stop() }
        _ = await real.wait(for: "PAIRING CODE"); _ = await impostor.wait(for: "PAIRING CODE")
        let phone = try await makePhone(directory: directory, port: try XCTUnwrap(real.port))
        try await pair(phone, hub: real)
        _ = try await phone.client.sync()
        // Both answer the race; only the paired one answers as itself (the other cannot even tell who this phone is: its 401 is unsigned).
        let realEndpoint = HubEndpoint(host: "127.0.0.1", port: try XCTUnwrap(real.port)), otherEndpoint = HubEndpoint(host: "127.0.0.1", port: try XCTUnwrap(impostor.port))
        let raced = await phone.client.reach([otherEndpoint, realEndpoint])
        XCTAssertEqual(raced, .answered(realEndpoint))
        let alone = await phone.client.reach([otherEndpoint])
        XCTAssertEqual(alone, .unverified(otherEndpoint), "another vault's Hub answers 401 for a device it does not know, unsigned: never taken for the paired one")
        // the phone is now pinned to `real`; point it at the other Hub (same machine, another vault and key)
        await phone.client.setEndpoint(otherEndpoint)
        let report = try await phone.client.sync()
        XCTAssertFalse(report.complete)
        XCTAssertTrue(report.error == "UNAUTHORIZED" || report.error == "UNAVAILABLE", "\(report)")
    }

    /// The desktop revokes the phone: its next sync says so and it is not allowed to write.
    func testARevokedPhoneIsToldSo() async throws {
        let binary = try devHubBinary()
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-devhub-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let hub = try DevHub(binary: binary, state: directory.appendingPathComponent("hub"))
        defer { hub.stop() }
        _ = await hub.wait(for: "PAIRING CODE")
        let phone = try await makePhone(directory: directory, port: try XCTUnwrap(hub.port))
        try await pair(phone, hub: hub)
        _ = try await phone.client.sync()
        hub.send("revoke \(phone.id.prefix(8))")
        _ = await hub.wait(for: "revoked")
        let report = try await phone.client.sync()
        XCTAssertTrue(report.revoked, "\(report)")
        XCTAssertFalse(report.complete)
    }

    // MARK: Pairing across a relaunch and a cancel (review findings)

    /// The app is killed while the desktop is still deciding: the next launch picks the pairing up (same check number) and finishes it.
    func testAPairingLeftWaitingFinishesAfterTheAppIsRelaunched() async throws {
        let binary = try devHubBinary()
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-devhub-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let hub = try DevHub(binary: binary, state: directory.appendingPathComponent("hub"), autoApprove: false)
        defer { hub.stop() }
        _ = await hub.wait(for: "PAIRING CODE")
        let sealer = MemorySealer()
        var phone = try await makePhone(directory: directory, sealer: sealer)
        let started = try await phone.client.pairStart(code: try XCTUnwrap(hub.pairingCode), deviceName: "Test iPhone")
        guard case .pending(let number) = started else { return XCTFail("\(started)") }
        await phone.core.close()                        // the app is killed
        phone = try await makePhone(directory: directory, sealer: sealer)
        let pending = await phone.client.pendingPairing
        XCTAssertEqual(pending?.checkNumber, number, "the pairing is still there, with the number the person is comparing")
        let progress = try await phone.client.pairPoll()
        XCTAssertEqual(progress, .pending(checkNumber: number), "the Hub is still waiting")
        _ = await hub.wait(for: "PAIRING REQUEST")
        hub.send("y")
        var result = try await phone.client.pairPoll()
        for _ in 0..<40 where result != .approved { try await Task.sleep(for: .milliseconds(100)); result = try await phone.client.pairPoll() }
        XCTAssertEqual(result, .approved, hub.log)
        let report = try await phone.client.sync()
        XCTAssertTrue(report.complete, "\(report)")
        // and it stays paired across another launch, with the Hub key pinned
        await phone.core.close()
        phone = try await makePhone(directory: directory, sealer: sealer)
        let pinned = await phone.client.hubKey
        XCTAssertEqual(pinned?.count, 65)
        let again = try await phone.client.sync()
        XCTAssertTrue(again.complete, "\(again)")
    }

    /// Cancelling before the approval ends the attempt; cancelling after it is too late and leaves the phone paired, with its keys.
    func testCancelBeforeApprovalForgetsAndCancelAfterApprovalKeepsThePairing() async throws {
        let binary = try devHubBinary()
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-devhub-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let waiting = try DevHub(binary: binary, state: directory.appendingPathComponent("a"), autoApprove: false)
        let approving = try DevHub(binary: binary, state: directory.appendingPathComponent("b"))
        defer { waiting.stop(); approving.stop() }
        _ = await waiting.wait(for: "PAIRING CODE"); _ = await approving.wait(for: "PAIRING CODE")

        let first = try await makePhone(directory: directory.appendingPathComponent("p1"))
        _ = try await first.client.pairStart(code: try XCTUnwrap(waiting.pairingCode), deviceName: "Test iPhone")
        let cancelled = try await first.client.cancelPairing()
        XCTAssertTrue(cancelled)
        let none = await first.client.pendingPairing
        XCTAssertNil(none)
        let stale = try await first.client.pairPoll()
        XCTAssertEqual(stale, .failed(code: "NOT_READY", message: "no pairing in progress"))

        let second = try await makePhone(directory: directory.appendingPathComponent("p2"), scalar: Data((101...132).map { UInt8($0) }))
        _ = try await second.client.pairStart(code: try XCTUnwrap(approving.pairingCode), deviceName: "Test iPhone")
        var progress = try await second.client.pairPoll()
        for _ in 0..<40 where progress != .approved { try await Task.sleep(for: .milliseconds(100)); progress = try await second.client.pairPoll() }
        XCTAssertEqual(progress, .approved)
        let late = try await second.client.cancelPairing()
        XCTAssertFalse(late, "the Hub had approved: too late to cancel")
        let key = await second.client.hubKey
        XCTAssertEqual(key?.count, 65, "the phone that is paired keeps the key it pinned")
        let report = try await second.client.sync()
        XCTAssertTrue(report.complete, "\(report)")
        let again = try await second.client.pairStart(code: try XCTUnwrap(approving.pairingCode), deviceName: "Test iPhone")
        guard case .failed(let code, _) = again else { return XCTFail("a paired phone must not pair again: \(again)") }
        XCTAssertEqual(code, "ALREADY_PAIRED")
    }

    /// The first address in the code now belongs to somebody else's Hub: its answer is not the pending answer under this code's secret,
    /// so the next candidate is tried and pairing finishes with the right Hub.
    func testAStrangersHubOnTheCodesAddressIsSkippedDuringPairing() async throws {
        let binary = try devHubBinary()
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-devhub-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let real = try DevHub(binary: binary, state: directory.appendingPathComponent("real"))
        let stranger = try DevHub(binary: binary, state: directory.appendingPathComponent("stranger"))
        defer { real.stop(); stranger.stop() }
        _ = await real.wait(for: "PAIRING CODE"); _ = await stranger.wait(for: "PAIRING CODE")
        let realPort = try XCTUnwrap(real.port), strangerPort = try XCTUnwrap(stranger.port)
        // the code names 127.0.0.1:realPort first; today that address leads to the stranger. The second candidate leads to the real Hub.
        let phone = try await makePhone(directory: directory, makeHTTP: { endpoint in
            if endpoint.port == realPort { return URLSessionHubHTTP(endpoint: HubEndpoint(host: "127.0.0.1", port: strangerPort)) }
            if endpoint.port == 1 { return URLSessionHubHTTP(endpoint: HubEndpoint(host: "127.0.0.1", port: realPort)) }
            return nil
        })
        let started = try await phone.client.pairStart(code: try XCTUnwrap(real.pairingCode), deviceName: "Test iPhone", findMore: { [HubEndpoint(host: "127.0.0.1", port: 1)] })
        guard case .pending = started else { return XCTFail("\(started)\nreal:\(real.log)\nstranger:\(stranger.log)") }
        let chosen = await phone.client.endpoint
        XCTAssertEqual(chosen?.port, 1, "the address that answered with the right Hub's MAC")
        var progress = try await phone.client.pairPoll()
        for _ in 0..<40 where progress != .approved { try await Task.sleep(for: .milliseconds(100)); progress = try await phone.client.pairPoll() }
        XCTAssertEqual(progress, .approved, "real:\(real.log)")
    }
}
