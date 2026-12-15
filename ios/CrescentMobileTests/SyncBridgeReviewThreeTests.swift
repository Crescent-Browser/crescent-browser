import CrescentCore
import XCTest
@testable import Crescent

/// The third review of the sync bridge (an Opus 5.5 pass over the revision that fixed the second): each test is one of the problems it
/// reproduced, asserting the correct behaviour.
@MainActor
final class SyncBridgeReviewThreeTests: XCTestCase {
    typealias Host = SyncBridgeSafetyTests.Host

    private func makeHost() async throws -> Host {
        let crypto = CryptoProvider()
        let key = crypto.generateSoftwareKey()
        let core = try await SyncCore.open(crypto: crypto, store: SQLiteStore(inMemory: MemorySealer()))
        _ = try await core.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
        let made = try await core.createVault()
        XCTAssertTrue(made.isOK, made.text)
        return Host(core: core, vault: made["vault"]!.string!)
    }

    private func desktop(_ ops: [JSON], _ host: Host) async throws {
        let made = try await host.core.command(["actor": ["type": "sync", "name": "desktop"], "ops": .array(ops)])
        XCTAssertTrue(made.isOK, made.text)
    }

    private func nodes(_ host: Host) async throws -> [JSON] { try await host.core.viewJSON()["state"]?["nodes"]?.array ?? [] }
    private func node(_ id: String, _ host: Host) async throws -> JSON? { try await nodes(host).first { $0["id"]?.string == id } }

    private let tree: [JSON] = [
        ["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
        ["op": "node.create", "id": "space-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Home", "icon": "house.fill", "theme": "aurora"]],
        ["op": "node.create", "id": "pin-100", "type": "pin", "parent": "space-1", "pos": "i", "content": ["url": "https://example.com/", "title": "Example"]],
        ["op": "node.create", "id": "pin-200", "type": "pin", "parent": "space-1", "pos": "j", "content": ["url": "https://example.org/", "title": "Org"]],
    ]
    private var extra: [JSON] { [
        ["op": "node.create", "id": "space-3", "type": "space", "parent": "prof-1", "pos": "j", "meta": ["name": "Extra", "icon": "star.fill", "theme": "aurora"]],
        ["op": "node.create", "id": "pin-300", "type": "pin", "parent": "space-3", "pos": "i", "content": ["url": "https://three.example/", "title": "Three"]],
    ] }

    /// Sets up Space "Extra" with a Today tab, then the desktop trashes it: Extra is an orphan on the phone.
    private func orphanedExtra(_ host: Host, _ store: TabStore, _ bridge: SyncBridge) async throws -> (Space, Node) {
        try await desktop(tree + extra, host)
        await bridge.run()
        let space = try XCTUnwrap(store.spaces.first { $0.name == "Extra" })
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://reading.example/"), title: "Reading", in: space.id))
        await bridge.run()
        try await desktop([["op": "node.trash", "id": "space-3"]], host)
        await bridge.run()
        XCTAssertTrue(store.syncCheckpoint.orphans.contains("space-3"), "setup: Extra should be an orphan")
        XCTAssertNotNil(store.space(space.id), "setup: Extra kept for its Today tab")
        return (space, tab)
    }

    // A: the desktop restores an orphaned Space from the Trash
    func testARestoredOrphanSpaceIsNotTrashedAgain() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        _ = try await orphanedExtra(host, store, bridge)
        try await desktop([["op": "node.move", "id": "space-3", "parent": "prof-1", "pos": "k"]], host)
        await bridge.run(); await bridge.run(); await bridge.run()
        let space = try await node("space-3", host)
        XCTAssertEqual(space?["parent"]?.string, "prof-1", "the desktop's restore of the Space was undone by the phone")
    }

    // B1: the desktop changes a pin's URL and the phone renames the same pin before its next pass
    func testDifferentFieldsOfOnePinChangedOnBothSidesAreBothKept() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree, host)
        await bridge.run()
        let pin = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first { $0.displayTitle == "Example" })
        try await desktop([["op": "node.setContent", "id": "pin-100", "content": ["url": "https://example.com/moved", "title": "Example"]]], host)
        store.rename(pin.id, to: "Mine")
        await bridge.run(); await bridge.run()
        let hub = try await node("pin-100", host)
        XCTAssertEqual(store.node(pin.id)?.savedURL?.absoluteString, "https://example.com/moved", "the phone never takes the desktop's URL")
        XCTAssertNil(bridge.lastError, "a false 'desktop did not take some changes' error")
        // a later change on the desktop
        try await desktop([["op": "node.setContent", "id": "pin-100", "content": ["url": "https://example.com/third", "title": "Desk"]]], host)
        await bridge.run(); await bridge.run()
        XCTAssertEqual(store.node(pin.id)?.savedURL?.absoluteString, "https://example.com/third", "the desktop's later edits to the node are ignored for good")
    }

    // B2: the phone renames a Space while the desktop changes its icon
    func testASpaceRenamedHereAndRestyledThereKeepsBoth() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree, host)
        await bridge.run()
        let space = store.spaces[0]
        try await desktop([["op": "node.setMeta", "id": "space-1", "meta": ["name": "Home", "icon": "star.fill", "theme": "aurora"]]], host)
        store.updateSpace(space.id, name: "Mine")
        await bridge.run(); await bridge.run()
        XCTAssertEqual(store.space(space.id)?.symbol, "star.fill", "the desktop's icon never arrives")
        XCTAssertNil(bridge.lastError)
    }

    // C1: the person moves a synced pin into an orphaned Space
    func testMovingASyncedPinIntoAnOrphanSpaceDoesNotDeleteIt() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        let (orphan, _) = try await orphanedExtra(host, store, bridge)
        let home = try XCTUnwrap(store.spaces.first { $0.name == "Home" })
        let pin = try XCTUnwrap(store.pinned(in: home.id).first { $0.displayTitle == "Org" })
        XCTAssertTrue(store.move(pin.id, to: Placement(section: .pinned, spaceID: orphan.id, parentID: nil, index: nil)))
        await bridge.run(); await bridge.run()
        let hub = try await node("pin-200", host)
        XCTAssertNotNil(store.node(pin.id), "the pin the person moved was deleted from the phone")
        XCTAssertNotEqual(hub?["parent"]?.string, "trash", "the pin the person moved was trashed on the Hub")
    }

    // C2: the person pins into an orphaned Space, then clears its tabs and Archive
    func testPinsMadeInAnOrphanSpaceKeepItAlive() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        let (orphan, tab) = try await orphanedExtra(host, store, bridge)
        let made = try XCTUnwrap(store.addPin(url: URL(string: "https://kept.example/")!, title: "Kept", in: orphan.id))
        await bridge.run()
        let onHub = try await node(made.id.uuidString, host)
        store.close(tab.id)
        store.clearArchive(profileIDs: [orphan.profileID])
        await bridge.run(); await bridge.run()
        let onHubAfter = try await node(made.id.uuidString, host)
        XCTAssertTrue(store.node(made.id) != nil || onHubAfter != nil, "the person's pin is gone from both the phone and the Hub")
    }

    // D (pairing again after the desktop changed things while the phone was away) needs a phone whose outbox drains the way it does for real:
    // see SyncBridgeRepairTests.

    // E: the person removes their own name from a pin
    func testClearingACustomNameReachesTheHub() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree, host)
        await bridge.run()
        let pin = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first { $0.displayTitle == "Example" })
        store.rename(pin.id, to: "Mine")
        await bridge.run()
        let named = try await node("pin-100", host)
        XCTAssertEqual(named?["content"]?["title"]?.string, "Mine")
        store.rename(pin.id, to: "")
        await bridge.run(); await bridge.run()
        let hub = try await node("pin-100", host)
        XCTAssertEqual(hub?["content"]?["title"]?.string, store.node(pin.id)?.displayTitle, "phone and desktop disagree on the pin's name")
    }

    // F: an unpinned page that navigated and is then made a Favorite
    func testAFavoriteIsSentWithItsOwnTitle() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree, host)
        await bridge.run()
        let pin = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first { $0.displayTitle == "Example" })
        store.unpin(pin.id)
        await bridge.run()
        store.recordNavigation(pin.id, url: URL(string: "https://news.example/"), title: "News")
        store.setFavorite(pin.id, true)
        await bridge.run(); await bridge.run()
        let hub = try await node("pin-100", host)
        XCTAssertEqual(hub?["content"]?["url"]?.string, "https://news.example/")
        XCTAssertEqual(hub?["content"]?["title"]?.string, "News", "the news page is labelled with the old pin's title")
    }

    // G: a checkpoint written by 12529d1 (no shadowIcons, no orphans)
    func testACheckpointFromThePreviousBuildStillLoads() throws {
        var snapshot = ModelSnapshot(profiles: [Profile(id: UUID(), name: "P")], spaces: [], nodes: [])
        snapshot.sync = SyncCheckpoint(session: "s", vault: "v")
        let data = try JSONEncoder().encode(snapshot)
        var object = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        var sync = try XCTUnwrap(object["sync"] as? [String: Any])
        sync["shadowIcons"] = nil; sync["orphans"] = nil
        object["sync"] = sync
        let old = try JSONSerialization.data(withJSONObject: object)
        XCTAssertNoThrow(try JSONDecoder().decode(ModelSnapshot.self, from: old), "model.json from the previous build is unreadable")
    }

    // H: a pin made while its page is still loading
    func testAPinMadeBeforeItsTitleLoadedGetsTheTitle() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree, host)
        await bridge.run()
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://loading.example/"), title: "", in: store.spaces[0].id))
        store.pin(tab.id)
        await bridge.run()
        store.recordNavigation(tab.id, url: URL(string: "https://loading.example/"), title: "Loaded Title")
        await bridge.run(); await bridge.run()
        let hub = try await node(tab.id.uuidString, host)
        XCTAssertEqual(hub?["content"]?["title"]?.string, "Loaded Title")
    }

    /// Fills the Hub's state (as the round-2 F10 test does), all under `parent`, every key "y".
    private func fill(_ host: Host, under parent: String) async throws {
        var n = 0
        var full = false
        for _ in 0..<260 where !full {
            var ops: [JSON] = []
            for _ in 0..<12 {
                n += 1
                ops.append(["op": "node.create", "id": .string("fill-\(n)"), "type": "pin", "parent": .string(parent), "pos": "y",
                            "content": ["url": .string("https://fill.example/" + String(repeating: "f", count: 7_900)), "title": "F"]])
            }
            let made = try await host.core.command(["actor": ["type": "sync", "name": "desktop"], "ops": .array(ops)])
            if made.text.contains("STATE_FULL") { full = true }
        }
        for batch in 0..<10 {
            var ops: [JSON] = []
            for i in 0..<200 {
                ops.append(["op": "node.create", "id": .string("small-\(batch)-\(i)"), "type": "pin", "parent": .string(parent), "pos": "y", "content": ["url": "https://s.example/x", "title": "S"]])
            }
            _ = try await host.core.command(["actor": ["type": "sync", "name": "desktop"], "ops": .array(ops)])
        }
    }

    // X2: a change the full Hub dropped is not retried once the desktop has made room
    func testARefusedCreateIsSentAgainOnceAWhileHasPassedAndTheHubHasRoom() async throws {
        let clock = Clock()
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host, now: { clock.date })
        try await desktop(tree + [["op": "node.create", "id": "bulk", "type": "folder", "parent": "space-1", "pos": "k", "meta": ["name": "Bulk"]]], host)
        try await fill(host, under: "bulk")
        await bridge.run()
        let added = try XCTUnwrap(store.addPin(url: URL(string: "https://new.example/" + String(repeating: "n", count: 3000))!, title: "New", in: store.spaces[0].id))
        await bridge.run()
        let dropped = try await node(added.id.uuidString, host)
        // the desktop makes room
        try await desktop([["op": "node.trash", "id": "bulk"]], host)
        try await desktop([["op": "node.purge", "id": "bulk"]], host)
        await bridge.run(); await bridge.run()
        let tooSoon = try await node(added.id.uuidString, host)
        XCTAssertNil(tooSoon, "not at once: one repeat per interval, never a loop")
        clock.date = clock.date.addingTimeInterval(SyncBridge.refusalRetryInterval + 1)
        await bridge.run(); await bridge.run()
        let sent = try await node(added.id.uuidString, host)
        XCTAssertNotNil(sent, "the dropped create is tried again once a while has passed and the Hub has room")
    }
}

final class Clock: @unchecked Sendable {
    var date = Date(timeIntervalSince1970: 1_800_000_000)
}
