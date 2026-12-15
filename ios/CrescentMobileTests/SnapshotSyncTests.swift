import CrescentCore
import XCTest
@testable import Crescent

/// A pin's snapshot (SPEC 6.9, reader version 3) goes through sync with the real desktop core, Hub and phone core: what the desktop makes shows on the phone as a
/// Snapshot tab, what the phone has only for itself stays on the phone, and nothing the phone does not understand is ever written back.
@MainActor
final class SnapshotSyncTests: XCTestCase {
    private let ms: Int64 = 1_764_151_200_000
    private func reference(_ n: Int, mode: String = "page", at: Int64 = 1_764_151_200_000) -> SnapshotReference {
        SnapshotReference(hash: String(format: "%064x", n), bytes: 4096 + n, key: Data((0..<32).map { UInt8(($0 + n) & 0xFF) }).base64EncodedString(), capturedAt: at, mode: mode)
    }

    private func tree(capture: SnapshotReference) -> [JSON] {
        [["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
         ["op": "node.create", "id": "space-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Home", "icon": "🏠"]],
         ["op": "node.create", "id": "live", "type": "pin", "parent": "space-1", "pos": "i", "content": ["url": "https://live.example/", "title": "Live"]],
         ["op": "node.create", "id": "snap", "type": "pin", "parent": "space-1", "pos": "j", "content": ["url": "https://news.example/story", "title": "A story"],
          "capture": capture.json]]
    }

    private func syncedPhone(capture: SnapshotReference) async throws -> (PairedPhone, TabStore, SyncBridge) {
        let env = try await PairedPhone.make(bootstrap: true)
        try await env.desktopMakes(tree(capture: capture))
        let host = SyncBridgeSafetyTests.Host(core: env.phone, vault: env.vault)
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await round(env, bridge)
        return (env, store, bridge)
    }

    private func round(_ env: PairedPhone, _ bridge: SyncBridge) async throws {
        try await env.sync(env.phone)
        await bridge.run()
        try await env.sync(env.phone)
        await bridge.run()
    }

    private func node(_ store: TabStore, _ url: String) throws -> Node { try XCTUnwrap(store.nodes.first { $0.savedURL?.absoluteString == url }) }

    // MARK: The desktop's snapshot is the phone's

    func testASnapshotPinFromTheDesktopIsASnapshotTabHere() async throws {
        let ref = reference(1, mode: "reader")
        let (env, store, _) = try await syncedPhone(capture: ref)
        let snap = try node(store, "https://news.example/story")
        let capture = try XCTUnwrap(snap.capture, "the pin carries its snapshot")
        let remote = try XCTUnwrap(capture.remote)
        XCTAssertEqual(remote.hash, ref.hash); XCTAssertEqual(remote.key, ref.key); XCTAssertEqual(remote.bytes, ref.bytes)
        XCTAssertEqual(remote.vault, env.vault, "it opens only in the vault it was sealed for")
        XCTAssertTrue(remote.onHub, "it came from there")
        XCTAssertEqual(capture.mode, .reader)
        XCTAssertEqual(capture.capturedAt.timeIntervalSince1970, Double(ms) / 1000, accuracy: 0.001)
        XCTAssertEqual(capture.bytes, ref.bytes, "before the file arrives, the size is the reference's (for \"2.4 of 8.1 MB\")")
        XCTAssertEqual(capture.site, "news.example")
        XCTAssertEqual(snap.section, .pinned, "an ordinary pin, in the Space, where the desktop put it")
        XCTAssertNil(try node(store, "https://live.example/").capture, "the other pin is a page")
        XCTAssertTrue(store.captureIDs.contains(capture.id))
    }

    func testTheSnapshotIsKeptThroughLaterSyncsAndNothingIsSentBackForIt() async throws {
        let (env, store, bridge) = try await syncedPhone(capture: reference(2))
        let before = try node(store, "https://news.example/story").capture
        try await round(env, bridge)
        try await round(env, bridge)
        XCTAssertEqual(try node(store, "https://news.example/story").capture, before, "the same snapshot, the same file name")
        let status = try await env.phone.status()
        XCTAssertEqual(status["outbox"]?.int, 0, "the phone changed nothing, so it sent nothing")
        let hub = try await env.hubNode("snap")
        XCTAssertEqual(hub?["capture"]?["hash"]?.string, reference(2).hash, "and the desktop's snapshot is as it was")
        XCTAssertEqual(hub?["content"]?["title"]?.string, "A story")
    }

    func testRenamingASnapshotOnThePhoneChangesItsTitleAndLeavesItsSnapshotAlone() async throws {
        let (env, store, bridge) = try await syncedPhone(capture: reference(3))
        let snap = try node(store, "https://news.example/story")
        store.rename(snap.id, to: "Read later")
        try await round(env, bridge)
        let hub = try await env.hubNode("snap")
        XCTAssertEqual(hub?["content"]?["title"]?.string, "Read later")
        XCTAssertEqual(hub?["capture"]?["hash"]?.string, reference(3).hash, "the capture group is its own: a rename does not touch it")
        XCTAssertEqual(try node(store, "https://news.example/story").capture?.remote?.hash, reference(3).hash)
    }

    func testAnotherSnapshotOnTheDesktopIsANewCopyHereAndNoneMakesItAPlainPin() async throws {
        let (env, store, bridge) = try await syncedPhone(capture: reference(4))
        let first = try XCTUnwrap(try node(store, "https://news.example/story").capture)
        try await env.desktopMakes([["op": "node.setCapture", "id": "snap", "capture": reference(5, mode: "reader").json]])
        try await round(env, bridge)
        let second = try XCTUnwrap(try node(store, "https://news.example/story").capture)
        XCTAssertNotEqual(second.id, first.id, "another file is another copy")
        XCTAssertEqual(second.remote?.hash, reference(5).hash)
        XCTAssertEqual(second.mode, .reader)
        XCTAssertFalse(store.captureIDs.contains(first.id), "the old copy is no longer referred to, so it is pruned")

        try await env.desktopMakes([["op": "node.setCapture", "id": "snap", "capture": .null]])
        try await round(env, bridge)
        let plain = try node(store, "https://news.example/story")
        XCTAssertNil(plain.capture, "the desktop removed it: the pin is the plain pin of its address again")
        XCTAssertEqual(plain.section, .pinned)
        XCTAssertFalse(store.captureIDs.contains(second.id))
    }

    func testASnapshotTheDesktopTrashesGoesFromThePhoneToo() async throws {
        let (env, store, bridge) = try await syncedPhone(capture: reference(6))
        try await env.desktopMakes([["op": "node.trash", "id": "snap"]])
        try await round(env, bridge)
        XCTAssertNil(store.nodes.first { $0.savedURL?.absoluteString == "https://news.example/story" })
        XCTAssertTrue(store.captureIDs.isEmpty)
    }

    // MARK: What only the phone has

    func testASnapshotOnlyThePhoneHasStaysThereAndIsNotPublished() async throws {
        let (env, store, bridge) = try await syncedPhone(capture: reference(7))
        let space = store.spaces[0].id
        let local = SnapshotCapture(id: UUID(), capturedAt: Date(), mode: .page, bytes: 900, site: "mine.example")
        let made = try XCTUnwrap(store.addSnapshot(of: nil, url: URL(string: "https://mine.example/")!, title: "Mine", capture: local, in: space))
        try await round(env, bridge)
        XCTAssertEqual(store.node(made.id)?.capture, local, "still the phone's own")
        let hubNodes = try await env.phone.viewJSON()["state"]?["nodes"]?.array ?? []
        XCTAssertFalse(hubNodes.contains { $0["content"]?["url"]?.string == "https://mine.example/" }, "nothing of it reached the Hub: not even its pin")
        let status = try await env.phone.status()
        XCTAssertEqual(status["outbox"]?.int, 0)
    }

    func testASnapshotTheHubHasIsNotRetainedAndOneTheHubLacksIs() async throws {
        let (env, store, _) = try await syncedPhone(capture: reference(8))
        var map = SyncIDMap()
        let projection = store.syncedProjection(map: &map)
        let theirs = try node(store, "https://news.example/story")
        let id = map.sync(for: theirs.id)
        XCTAssertFalse(projection.retained.contains(id), "it is in the tree")
        let entity = try XCTUnwrap(projection.tree.entities[id])
        XCTAssertEqual(entity.capture, SyncedCapture(reference(8)), "and carries its capture, so the phone's tree says what the Hub says")
        _ = env
        let space = store.spaces[0].id
        let own = try XCTUnwrap(store.addSnapshot(of: nil, url: URL(string: "https://own.example/")!, title: "Own",
                                                  capture: SnapshotCapture(id: UUID(), capturedAt: Date(), mode: .page, bytes: 1, site: "own.example"), in: space))
        let again = store.syncedProjection(map: &map)
        XCTAssertTrue(again.retained.contains(map.sync(for: own.id)))
        XCTAssertNil(again.tree.entities[map.sync(for: own.id)])
    }

    // MARK: Delete all snapshots

    func testDeleteAllSnapshotsTakesTheOnesTakenBeforeItAndKeepsLaterOnes() async throws {
        let before = reference(9, at: ms - 10_000), after = reference(10, at: ms + 10_000)
        let env = try await PairedPhone.make(bootstrap: true)
        var ops = tree(capture: before)
        ops.append(["op": "node.create", "id": "late", "type": "pin", "parent": "space-1", "pos": "k", "content": ["url": "https://late.example/", "title": "Late"], "capture": after.json])
        try await env.desktopMakes(ops)
        let host = SyncBridgeSafetyTests.Host(core: env.phone, vault: env.vault)
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await round(env, bridge)
        let space = store.spaces[0].id
        let oldOwn = try XCTUnwrap(store.addSnapshot(of: nil, url: URL(string: "https://old-own.example/")!, title: "Old",
                                                     capture: SnapshotCapture(id: UUID(), capturedAt: Date(timeIntervalSince1970: Double(ms - 20_000) / 1000), mode: .page, bytes: 1, site: "x"), in: space))
        let newOwn = try XCTUnwrap(store.addSnapshot(of: nil, url: URL(string: "https://new-own.example/")!, title: "New",
                                                     capture: SnapshotCapture(id: UUID(), capturedAt: Date(timeIntervalSince1970: Double(ms + 20_000) / 1000), mode: .page, bytes: 1, site: "x"), in: space))
        try await env.desktopMakes([["op": "collection.put", "collection": "settings", "key": "snapshots.deleteBefore", "value": .int(ms), "scope": "all"]])
        try await round(env, bridge)
        XCTAssertNil(try node(store, "https://news.example/story").capture, "taken before: no longer a snapshot")
        XCTAssertNotNil(try node(store, "https://late.example/").capture, "taken after, by a device that had not heard of it: stays")
        XCTAssertNil(store.node(oldOwn.id), "the phone's own, older and never sent: goes with the rest")
        XCTAssertNotNil(store.node(newOwn.id)?.capture, "the phone's own, newer: kept (and to be uploaded)")
        try await round(env, bridge)
        XCTAssertNil(try node(store, "https://news.example/story").capture, "and not brought back by the next sync, though the Hub's pin still names it")
        let status = try await env.phone.status()
        XCTAssertEqual(status["outbox"]?.int, 0, "never sent back")
    }

    /// Delete all snapshots reaches the places the Hub's tree does not show: the Archive, and pages kept only on the phone (a pane of a split).
    func testDeleteAllSnapshotsReachesTheArchiveAndPagesKeptOnlyHere() throws {
        let store = TabStore()
        let space = store.spaces[0].id
        func capture(onHub: Bool, at: Int64) -> SnapshotCapture {
            SnapshotCapture(id: UUID(), capturedAt: Date(timeIntervalSince1970: Double(at) / 1000), mode: .page, bytes: 10, site: "x",
                            remote: .init(hash: String(format: "%064x", Int(at % 100_000)), bytes: 10, key: Data(count: 32).base64EncodedString(), vault: "v", capturedAtMS: at, onHub: onHub))
        }
        let old = ms - 5000, new = ms + 5000
        // archived: one the Hub had, one only this phone had, one newer
        var archived: [UUID: UUID] = [:]
        for (name, c) in [("hub-old", capture(onHub: true, at: old)), ("own-old", capture(onHub: false, at: old + 1)), ("hub-new", capture(onHub: true, at: new))] {
            let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://\(name).example/")!, title: name, in: space, capture: c))
            store.close(tab.id)
            archived[tab.id] = c.id
        }
        // two pages in a split, one with a snapshot the Hub had
        let a = try XCTUnwrap(store.addTab(url: URL(string: "https://pane-a.example/")!, title: "a", in: space, capture: capture(onHub: true, at: old + 2)))
        let b = try XCTUnwrap(store.addTab(url: URL(string: "https://pane-b.example/")!, title: "b", in: space))
        store.makeSplit([a.id, b.id])
        var map = SyncIDMap()
        let tree = store.syncedProjection(map: &map).tree
        store.applySyncedTree(tree, map: &map, vault: "v", removed: [], captureCutoff: ms)
        XCTAssertEqual(store.archive.count, 2, "the one only this phone had, and older, is gone")
        XCTAssertNil(store.archive.first { $0.url.host == "hub-old.example" }?.capture, "one the Hub had is a plain page again")
        XCTAssertNotNil(store.archive.first { $0.url.host == "hub-new.example" }?.capture, "a newer one stays")
        XCTAssertNil(store.archive.first { $0.url.host == "own-old.example" })
        XCTAssertNil(store.node(a.id)?.capture, "a pane kept only here is no snapshot any more")
        XCTAssertTrue(store.captureIDs.isSubset(of: Set(archived.values)) || store.captureIDs.count == 1, "only the newer snapshot is still referred to")
        XCTAssertEqual(store.captureIDs.count, 1)
    }

    /// A snapshot the Hub removed or replaced leaves its file behind until the next launch if only removals prune.
    func testTheFileOfASnapshotTheHubRemovedGoesAtOnce() async throws {
        let env = makeEnvironment()
        let space = env.store.spaces[0].id
        let c = SnapshotCapture(id: UUID(), capturedAt: Date(), mode: .page, bytes: 10, site: "x",
                                remote: .init(hash: String(format: "%064x", 5), bytes: 10, key: Data(count: 32).base64EncodedString(), vault: "v", capturedAtMS: 1_764_151_200_000, onHub: true))
        let pin = try XCTUnwrap(env.store.addSnapshot(of: nil, url: URL(string: "https://a.example/")!, title: "A", capture: c, in: space))
        try env.snapshotFiles.writeSealed(Data("sealed".utf8), id: c.id)
        XCTAssertTrue(env.snapshotFiles.contains(c.id))
        env.store.updateSyncCheckpoint { $0.vault = "v" }          // (this phone is in the vault the snapshot was sealed for)
        var map = SyncIDMap()
        var tree = env.store.syncedProjection(map: &map).tree
        let id = try XCTUnwrap(map.knownSync(for: pin.id))
        tree.entities[id]?.capture = nil                      // the desktop removed it
        env.store.applySyncedTree(tree, map: &map, vault: "v", removed: [])
        XCTAssertNil(env.store.node(pin.id)?.capture)
        XCTAssertFalse(env.snapshotFiles.contains(c.id), "its file is gone with it, not at the next launch")
    }

    func testOnlyAnIntegerMillisecondsValueIsACutoff() {
        func cutoff(_ value: JSON?) -> Int64? {
            var record: [String: JSON] = [:]
            if let value { record["value"] = value }
            return HubIndex.snapshotCutoff(view: ["state": ["collections": ["settings": ["snapshots.deleteBefore": .object(record)]]]])
        }
        XCTAssertEqual(cutoff(.int(1_764_151_200_000)), 1_764_151_200_000)
        for bad: JSON? in [nil, .int(0), .int(-5), .string("soon"), .bool(true), .int(4_102_444_800_000), .double(1.5)] { XCTAssertNil(cutoff(bad), "\(String(describing: bad))") }
        XCTAssertNil(HubIndex.snapshotCutoff(view: ["state": ["collections": [:]]]))
    }
}
