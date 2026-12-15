import CryptoKit
import CrescentCore
import XCTest
@testable import Crescent

/// What the phone takes goes to the computer (docs/page-snapshots-ios.md, sections 2 and 6): sealed, put on the Hub, and only then named by its pin. The desktop's
/// core, Hub and the phone's core are real; the Hub's files are a dictionary (the in-process Hub keeps none: `DevHubIntegrationTests` runs the real calls).
@MainActor
final class SnapshotUploadTests: XCTestCase {
    /// A Hub's files, as the phone's calls see them.
    final class Files: SnapshotHubConnection {
        let vault: String
        var kept: [String: Data] = [:]
        var puts: [(hash: String, bytes: Data)] = []
        var answers: [FilePut] = []          // in order; empty: stored
        var onPut: (() -> Void)?
        init(vault: String) { self.vault = vault }
        func fetch(hash: String, progress: @escaping @Sendable (Int64, Int64?) -> Void) async -> FileFetch { kept[hash].map { .bytes($0) } ?? .failed(.notFound) }
        func listFiles() async -> Result<[FileEntry], FileFailureError> { .success(kept.map { FileEntry(hash: $0.key, bytes: $0.value.count) }) }
        func putFile(hash: String, sealed: Data) async -> FilePut {
            puts.append((hash, sealed))
            onPut?()
            let answer = answers.isEmpty ? FilePut.stored(true) : answers.removeFirst()
            if case .stored = answer { kept[hash] = sealed }
            return answer
        }
    }

    private struct Phone {
        let env: PairedPhone
        let store: TabStore
        let files: SnapshotStore
        let world: SnapshotLoaderTests.World
        let hub: Files
        let bridge: SyncBridge
        let clock: Clock
        let uploader: SnapshotUploader
        let uploaded: Counter
    }

    @MainActor final class Counter { var count = 0 }
    @MainActor final class Clock { var now: Date; init(_ now: Date) { self.now = now } }

    private func page(_ text: String = "the copy") throws -> Data { try makeSnapshotFile(text: text) }

    private func phone(on: Bool = true, paired: Bool = true) async throws -> Phone {
        let env = try await PairedPhone.make(bootstrap: true)
        try await env.desktopMakes([
            ["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
            ["op": "node.create", "id": "space-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Home", "icon": "🏠"]]])
        let host = SyncBridgeSafetyTests.Host(core: env.phone, vault: env.vault)
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await env.sync(env.phone)
        await bridge.run()
        let files = SnapshotStore(directory: makeTempDirectory())
        let world = SnapshotLoaderTests.World()
        world.syncState = paired ? .paired : .unpaired
        world.vaultID = env.vault
        let hub = Files(vault: env.vault)
        world.connection = nil
        let counter = Counter()
        let clock = Clock(Date(timeIntervalSince1970: 1_800_000_000))
        let uploader = SnapshotUploader(store: store, files: files, world: world, isOn: { on }, now: { clock.now })
        uploader.onUploaded = { counter.count += 1 }
        return Phone(env: env, store: store, files: files, world: world, hub: hub, bridge: bridge, clock: clock, uploader: uploader, uploaded: counter)
    }

    /// The phone takes a snapshot (the file written as the writer does, the tab pinned in the Space).
    private func take(_ p: Phone, _ url: String = "https://news.example/story", at: Date = Date(timeIntervalSince1970: 1_799_999_000)) throws -> Node {
        let capture = SnapshotCapture(id: UUID(), capturedAt: at, mode: .page, bytes: 900, site: "news.example")
        try p.files.write(try page(), id: capture.id)
        return try XCTUnwrap(p.store.addSnapshot(of: nil, url: URL(string: url)!, title: "A story", capture: capture, in: p.store.spaces[0].id))
    }

    private func hubReachable(_ p: Phone) {
        p.world.connection = nil
        // the loader tests' stand-in connection is a fetch stub; the uploader needs the files one
        p.world.filesConnection = p.hub
    }

    private func round(_ p: Phone) async throws {
        try await p.env.sync(p.env.phone)
        await p.bridge.run()
        try await p.env.sync(p.env.phone)
        await p.bridge.run()
    }

    // MARK: Off

    func testWhilePublishingIsOffASnapshotStaysAPageOnThePhone() async throws {
        let p = try await phone(on: false)
        hubReachable(p)
        let node = try take(p)
        await p.uploader.nudge()
        XCTAssertNil(p.store.node(node.id)?.capture?.remote, "not sealed")
        XCTAssertNotNil(p.files.read(try XCTUnwrap(p.store.node(node.id)?.capture?.id)), "the page as written is still the copy")
        XCTAssertTrue(p.hub.puts.isEmpty, "nothing went up")
        try await round(p)
        let hub = try await p.env.hubNode(node.id.uuidString)
        XCTAssertNil(hub, "and the pin was not published either")
        XCTAssertNil(p.uploader.waitingStatus(of: node), "no wait is claimed")
    }

    func testAPhoneWithNoComputerKeepsItsSnapshotsAsPages() async throws {
        let p = try await phone(paired: false)
        hubReachable(p)
        let node = try take(p)
        await p.uploader.nudge()
        XCTAssertNil(p.store.node(node.id)?.capture?.remote)
        XCTAssertTrue(p.hub.puts.isEmpty)
    }

    // MARK: Seal, upload, then publish

    func testTheFileGoesUpFirstAndOnlyThenDoesThePinNameIt() async throws {
        let p = try await phone()
        hubReachable(p)
        let node = try take(p)
        let id = try XCTUnwrap(p.store.node(node.id)?.capture?.id)
        let written = try XCTUnwrap(p.files.read(id))

        // the computer is not there: sealed and kept, not published
        p.world.filesConnection = nil
        await p.uploader.nudge()
        let sealedRef = try XCTUnwrap(p.store.node(node.id)?.capture?.remote, "sealed for this vault")
        XCTAssertFalse(sealedRef.onHub)
        XCTAssertEqual(sealedRef.vault, p.env.vault)
        XCTAssertNil(p.files.read(id), "the page as written has given way to the sealed file")
        let sealed = try XCTUnwrap(p.files.readSealed(id))
        XCTAssertEqual(sealed.count, sealedRef.bytes)
        XCTAssertEqual(try SnapshotSeal.open(sealed, vault: p.env.vault, reference: SnapshotLoader.reference(of: try XCTUnwrap(p.store.node(node.id)?.capture), sealedRef), crypto: CryptoProvider()), written, "and opens to the very page")
        try await round(p)
        let before = try await p.env.hubNode(node.id.uuidString)
        XCTAssertNil(before, "no pin on the computer for a snapshot whose file is not there: no device is told of a capture it cannot open")
        XCTAssertEqual(p.uploader.waitingStatus(of: try XCTUnwrap(p.store.node(node.id))), .waiting)

        // the computer is there
        hubReachable(p)
        await p.uploader.nudge()
        XCTAssertEqual(p.hub.puts.map(\.hash), [sealedRef.hash])
        XCTAssertEqual(p.hub.puts.first?.bytes, sealed, "the sealed file itself")
        XCTAssertTrue(try XCTUnwrap(p.store.node(node.id)?.capture).isOnHub)
        XCTAssertEqual(p.uploaded.count, 1, "the bridge is told the pin can be published")
        try await round(p)
        let hubNode = try await p.env.hubNode(node.id.uuidString)
        XCTAssertEqual(hubNode?["capture"]?["hash"]?.string, sealedRef.hash, "the pin names the file that went up")
        XCTAssertEqual(hubNode?["capture"]?["key"]?.string, sealedRef.key)
        XCTAssertEqual(hubNode?["capture"]?["bytes"]?.int, Int64(sealedRef.bytes))
        XCTAssertEqual(hubNode?["capture"]?["mode"]?.string, "page")
        XCTAssertEqual(hubNode?["content"]?["url"]?.string, "https://news.example/story")
        XCTAssertEqual(hubNode?["parent"]?.string, "space-1", "in the Space it was taken to")
        XCTAssertNil(p.uploader.waitingStatus(of: try XCTUnwrap(p.store.node(node.id))), "no longer waiting")
        // and it still opens here, from the sealed copy
        let loader = SnapshotLoader(world: p.world, store: p.files)
        let reopened = await loader.page(for: try XCTUnwrap(p.store.node(node.id)?.capture))
        XCTAssertEqual(reopened, .page(written))
    }

    func testARetryPutsTheSameFileUnderTheSameHash() async throws {
        let p = try await phone()
        hubReachable(p)
        let node = try take(p)
        p.hub.answers = [.failed(.unreachable(.connection)), .failed(.busy), .stored(true)]
        var hashes: [String] = []
        for step in 0..<3 {
            p.clock.now = Date(timeIntervalSince1970: 1_800_000_000 + Double(step) * 1000)
            await p.uploader.nudge()
            hashes.append(try XCTUnwrap(p.store.node(node.id)?.capture?.remote?.hash))
        }
        XCTAssertEqual(Set(hashes).count, 1, "sealed once, so a retry cannot be a second file")
        XCTAssertEqual(Set(p.hub.puts.map(\.hash)).count, 1)
        XCTAssertEqual(p.hub.puts.count, 3)
        XCTAssertEqual(Set(p.hub.puts.map(\.bytes)).count, 1, "the very same bytes")
        XCTAssertTrue(try XCTUnwrap(p.store.node(node.id)?.capture).isOnHub)
    }

    func testAFullComputerKeepsTheSnapshotHereSaysSoAndIsNotAskedAgainAtEverySync() async throws {
        let p = try await phone()
        hubReachable(p)
        let first = try take(p, "https://one.example/", at: Date(timeIntervalSince1970: 1_799_999_000))
        let second = try take(p, "https://two.example/", at: Date(timeIntervalSince1970: 1_799_999_100))
        p.hub.answers = [.failed(.storageFull)]
        await p.uploader.nudge(.fresh)
        XCTAssertEqual(p.hub.puts.count, 1, "the same computer would say the same to the file behind it: one try")
        for node in [first, second] { XCTAssertEqual(p.uploader.waitingStatus(of: try XCTUnwrap(p.store.node(node.id))), .storageFull) }
        XCTAssertFalse(try XCTUnwrap(p.store.node(first.id)?.capture).isOnHub, "it stays on the phone")
        try await round(p)
        let none = try await p.env.hubNode(first.id.uuidString)
        XCTAssertNil(none, "and is not published")
        // a sync every fifteen seconds says nothing about room
        for step in 1...5 {
            p.clock.now = Date(timeIntervalSince1970: 1_800_000_000 + Double(step) * 15)
            await p.uploader.nudge(.reachable)
        }
        XCTAssertEqual(p.hub.puts.count, 1, "not offered again")
        p.clock.now = Date(timeIntervalSince1970: 1_800_000_000 + SnapshotUploader.storageFullRetry + 60)
        await p.uploader.nudge(.reachable)
        XCTAssertEqual(p.hub.puts.count, 3, "half an hour on it is offered again: both files, now that there is room")
        XCTAssertTrue(try XCTUnwrap(p.store.node(first.id)?.capture).isOnHub)
        XCTAssertTrue(try XCTUnwrap(p.store.node(second.id)?.capture).isOnHub)
    }

    func testAComputerThatIsBusyIsLeftAloneForAWhileButOneThatWasAwayIsTriedWhenItIsBack() async throws {
        let p = try await phone()
        hubReachable(p)
        _ = try take(p)
        p.hub.answers = [.failed(.busy)]
        await p.uploader.nudge(.fresh)
        XCTAssertEqual(p.hub.puts.count, 1)
        for _ in 0..<4 { await p.uploader.nudge(.reachable) }
        XCTAssertEqual(p.hub.puts.count, 1, "busy: a sync reaching it is no reason to ask again at once")
        p.clock.now = Date(timeIntervalSince1970: 1_800_000_000 + 600)
        await p.uploader.nudge(.reachable)
        XCTAssertEqual(p.hub.puts.count, 2, "after its back-off")
        // away: the first sync that reaches it ends the wait
        let q = try await phone()
        hubReachable(q)
        _ = try take(q)
        q.hub.answers = [.failed(.unreachable(.connection))]
        await q.uploader.nudge(.fresh)
        await q.uploader.nudge(.reachable)
        XCTAssertEqual(q.hub.puts.count, 2, "it was away, and now a sync has reached it")
    }

    /// One file the computer will not take must not hold the ones behind it.
    func testAFileTheComputerWillNotTakeDoesNotHoldTheOthersBack() async throws {
        let p = try await phone()
        hubReachable(p)
        let bad = try take(p, "https://bad.example/", at: Date(timeIntervalSince1970: 1_799_999_000))
        let good = try take(p, "https://good.example/", at: Date(timeIntervalSince1970: 1_799_999_100))
        p.hub.answers = [.failed(.mismatch)]
        await p.uploader.nudge(.fresh)
        XCTAssertEqual(p.uploader.waitingStatus(of: try XCTUnwrap(p.store.node(bad.id))), .failed)
        XCTAssertTrue(try XCTUnwrap(p.store.node(good.id)?.capture).isOnHub, "the one behind it went up")
        let putsBefore = p.hub.puts.count
        await p.uploader.nudge(.fresh)
        XCTAssertEqual(p.hub.puts.count, putsBefore, "and the refused one is not offered again")
    }

    // MARK: A stop at the wrong moment

    /// The reference's key is nowhere else: the model is saved before the page it replaces is dropped.
    func testThePageIsNotDroppedBeforeTheModelThatHoldsTheKeyIsSaved() async throws {
        let p = try await phone()
        hubReachable(p)
        let node = try take(p)
        let id = try XCTUnwrap(p.store.node(node.id)?.capture?.id)
        var pageStillThereWhenSaved: [Bool] = []
        var saved: ModelSnapshot?
        let uploader = SnapshotUploader(store: p.store, files: p.files, world: p.world, isOn: { true }, now: { p.clock.now })
        uploader.persist = {
            pageStillThereWhenSaved.append(p.files.read(id) != nil)
            saved = p.store.snapshot
            return true
        }
        p.world.filesConnection = nil                       // sealed, not sent
        await uploader.nudge(.fresh)
        XCTAssertEqual(pageStillThereWhenSaved, [true], "the model was saved while the page was still there")
        XCTAssertNil(p.files.read(id), "and only then dropped")
        // killed right after: what was saved holds the reference to the sealed file that is on disk
        let reopened = TabStore(snapshot: saved)
        let ref = try XCTUnwrap(reopened.node(node.id)?.capture?.remote, "the saved model has the key")
        let sealed = try XCTUnwrap(p.files.readSealed(id))
        XCTAssertNotNil(try? SnapshotSeal.open(sealed, vault: p.env.vault, reference: SnapshotLoader.reference(of: try XCTUnwrap(reopened.node(node.id)?.capture), ref), crypto: CryptoProvider()), "and it opens")

        // a save that did not happen leaves the page: nothing is lost, it is sealed again next time
        let q = try await phone()
        let other = try take(q, "https://other.example/")
        let qid = try XCTUnwrap(q.store.node(other.id)?.capture?.id)
        let failing = SnapshotUploader(store: q.store, files: q.files, world: q.world, isOn: { true }, now: { q.clock.now })
        failing.persist = { false }
        await failing.nudge(.fresh)
        XCTAssertNotNil(q.files.read(qid), "the page stays while the model is not saved")
    }

    /// A snapshot sealed again for a new vault replaces the old sealed file only once the model naming the new one is saved.
    func testASealedFileIsReplacedOnlyOnceTheModelNamingTheNewOneIsSaved() async throws {
        let p = try await phone()
        let node = try take(p)
        let id = try XCTUnwrap(p.store.node(node.id)?.capture?.id)
        let written = try XCTUnwrap(p.files.read(id))
        let other = try await PairedPhone.make(bootstrap: true).vault
        let old = try SnapshotSeal.seal(written, vault: other, crypto: CryptoProvider())
        try p.files.writeSealed(old.sealed, id: id); p.files.removeWritten(id)
        p.store.updateCapture(node.id) { $0.remote = .init(hash: old.hash, bytes: old.bytes, key: old.key, vault: other, capturedAtMS: 1, onHub: false) }
        let uploader = SnapshotUploader(store: p.store, files: p.files, world: p.world, isOn: { true }, now: { p.clock.now })
        p.world.filesConnection = nil
        var saves = 0
        uploader.persist = { saves += 1; return saves > 1 }            // the first save fails (killed before it happened)
        await uploader.nudge(.fresh)
        XCTAssertEqual(p.files.readSealed(id), old.sealed, "the old file is still in place: the model that names the new one was not saved")
        XCTAssertNotNil(p.files.readPendingSealed(id), "and the new one waits beside it")
        // the next run: the model is saved, so the new file takes its place
        p.clock.now = Date(timeIntervalSince1970: 1_800_100_000)
        await uploader.nudge(.fresh)
        XCTAssertNil(p.files.readPendingSealed(id))
        let remote = try XCTUnwrap(p.store.node(node.id)?.capture?.remote)
        XCTAssertEqual(remote.vault, p.env.vault)
        XCTAssertEqual(SHA256Hex.of(try XCTUnwrap(p.files.readSealed(id))), remote.hash, "the file in place is the one the reference names")
        // a pending file that is not the one the saved reference names (the save never happened) is dropped, never promoted
        try p.files.writePendingSealed(Data("stale".utf8), id: id)
        await uploader.nudge(.fresh)
        XCTAssertNil(p.files.readPendingSealed(id))
        XCTAssertEqual(SHA256Hex.of(try XCTUnwrap(p.files.readSealed(id))), remote.hash)
    }

    // MARK: Another vault

    func testAnUploadThatFinishesAfterTheVaultChangedDoesNotNameAFileThisHubLacks() async throws {
        let p = try await phone()
        hubReachable(p)
        let node = try take(p)
        p.hub.onPut = { p.world.vaultID = "another-vault-id-22chars" }          // the phone moved to another vault while the file went up
        await p.uploader.nudge(.fresh)
        XCTAssertFalse(try XCTUnwrap(p.store.node(node.id)?.capture).isOnHub, "it went to the old Hub: the new one does not have it")
    }

    func testAnArchivedSnapshotOfAnotherHubComesBackAsThePhonesOwnOrAsAPage() throws {
        let store = TabStore()
        let space = store.spaces[0].id
        func capture(_ n: Int) -> SnapshotCapture {
            SnapshotCapture(id: UUID(), capturedAt: Date(), mode: .page, bytes: 10, site: "x",
                            remote: .init(hash: String(format: "%064x", n), bytes: 10, key: Data(count: 32).base64EncodedString(), vault: "an-older-vault-id-22ch", capturedAtMS: 5, onHub: true))
        }
        let kept = capture(1), lost = capture(2)
        for (name, c) in [("kept", kept), ("lost", lost)] {
            let tab = try! XCTUnwrap(store.addTab(url: URL(string: "https://\(name).example/")!, title: name, in: space, capture: c))
            store.close(tab.id)
        }
        store.resetSyncCheckpoint(session: "s", vault: "the-new-vault-id-22chrs", hasCopy: { $0.id == kept.id })
        XCTAssertEqual(store.archive.first { $0.url.host == "kept.example" }?.capture?.isOnHub, false, "no longer says the new Hub has it")
        XCTAssertNil(store.archive.first { $0.url.host == "lost.example" }?.capture, "one this phone has no copy of is a plain page")
    }

    func testASnapshotFromAnotherHubThatThisPhoneHasNoCopyOfIsAPlainPinAgain() async throws {
        let p = try await phone()
        let space = p.store.spaces[0].id
        let c = SnapshotCapture(id: UUID(), capturedAt: Date(), mode: .page, bytes: 10, site: "x",
                                remote: .init(hash: String(format: "%064x", 9), bytes: 10, key: Data(count: 32).base64EncodedString(), vault: "an-older-vault-id-22ch", capturedAtMS: 5, onHub: true))
        let node = try XCTUnwrap(p.store.addSnapshot(of: nil, url: URL(string: "https://never-opened.example/")!, title: "Never opened", capture: c, in: space))
        p.store.resetSyncCheckpoint(session: "s2", vault: p.env.vault, hasCopy: { _ in false })
        XCTAssertNil(p.store.node(node.id)?.capture, "nothing to keep or to send: it is a pin of its page")
        var map = SyncIDMap()
        let projection = p.store.syncedProjection(map: &map)
        XCTAssertNotNil(projection.tree.entities[map.sync(for: node.id)], "and it is published as one")
    }

    func testDeletingASnapshotBeforeItGoesUpSendsNothing() async throws {
        let p = try await phone()
        hubReachable(p)
        let node = try take(p)
        p.world.filesConnection = nil
        await p.uploader.nudge()                  // sealed, waiting
        p.store.remove(node.id)                    // the person deletes it
        hubReachable(p)
        await p.uploader.nudge()
        XCTAssertTrue(p.hub.puts.isEmpty, "removed from the wait, never sent")
        try await round(p)
        XCTAssertTrue(p.hub.kept.isEmpty)
    }

    func testOnlyPagesThatWillBePublishedAreSent() async throws {
        let p = try await phone()
        hubReachable(p)
        let node = try take(p)
        p.store.unpin(node.id)                      // a Today tab: Today tabs are not synced
        await p.uploader.nudge()
        XCTAssertTrue(p.hub.puts.isEmpty, "a copy that will never be named by a pin is not sent")
    }

    // MARK: Another vault

    func testASnapshotSealedForAnotherVaultIsSealedAgainForThisOne() async throws {
        let p = try await phone()
        hubReachable(p)
        let node = try take(p)
        let other = try await PairedPhone.make(bootstrap: true).vault
        // as if it had been sealed while this phone was in another vault
        let id = try XCTUnwrap(p.store.node(node.id)?.capture?.id)
        let written = try XCTUnwrap(p.files.read(id))
        let old = try SnapshotSeal.seal(written, vault: other, crypto: CryptoProvider())
        try p.files.writeSealed(old.sealed, id: id)
        p.files.removeWritten(id)
        p.store.updateCapture(node.id) { $0.remote = .init(hash: old.hash, bytes: old.bytes, key: old.key, vault: other, capturedAtMS: 1, onHub: false) }
        await p.uploader.nudge()
        let now = try XCTUnwrap(p.store.node(node.id)?.capture?.remote)
        XCTAssertEqual(now.vault, p.env.vault)
        XCTAssertNotEqual(now.hash, old.hash, "a file sealed for this vault, which this vault's devices can open")
        XCTAssertEqual(p.hub.puts.map(\.hash), [now.hash])
        XCTAssertTrue(try XCTUnwrap(p.store.node(node.id)?.capture).isOnHub)
    }

    func testASnapshotFromAnotherHubStaysTheSnapshotsOwnAndIsNotNamedToThisOne() async throws {
        let p = try await phone()
        let space = p.store.spaces[0].id
        let kept = SnapshotCapture(id: UUID(), capturedAt: Date(), mode: .page, bytes: 10, site: "x",
                                   remote: .init(hash: String(format: "%064x", 9), bytes: 10, key: Data(count: 32).base64EncodedString(), vault: "an-older-vault-id-22ch", capturedAtMS: 5, onHub: true))
        let node = try XCTUnwrap(p.store.addSnapshot(of: nil, url: URL(string: "https://old.example/")!, title: "Old", capture: kept, in: space))
        p.store.resetSyncCheckpoint(session: "s2", vault: p.env.vault)
        XCTAssertFalse(try XCTUnwrap(p.store.node(node.id)?.capture).isOnHub, "the old Hub's file is not on this one")
        var map = SyncIDMap()
        let projection = p.store.syncedProjection(map: &map)
        XCTAssertTrue(projection.retained.contains(map.sync(for: node.id)), "so it is not published")
        XCTAssertNil(projection.tree.entities[map.sync(for: node.id)])
        // and a sync that finds this Hub's own pin without it does not make it a plain pin
        var tree = projection.tree
        tree.add(SyncedEntity(id: map.sync(for: node.id), kind: .pin, parent: map.sync(for: space), url: "https://old.example/", title: "Old"))
        p.store.applySyncedTree(tree, map: &map, vault: p.env.vault, removed: [])
        XCTAssertNotNil(p.store.node(node.id)?.capture, "its copy is still there")
    }
}

enum SHA256Hex {
    static func of(_ data: Data) -> String { SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined() }
}
