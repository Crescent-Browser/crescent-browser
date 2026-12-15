import CrescentCore
import XCTest
@testable import Crescent

/// The fourth review of the sync bridge (an Opus 5.5 pass over the revision that fixed the third): each test is one of the problems it
/// reproduced, asserting the correct behaviour.
@MainActor
final class SyncBridgeReviewFourTests: XCTestCase {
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
    private func desktopRaw(_ ops: [JSON], _ host: Host) async throws -> JSON {
        try await host.core.command(["actor": ["type": "sync", "name": "desktop"], "ops": .array(ops)])
    }

    private func nodes(_ host: Host) async throws -> [JSON] { try await host.core.viewJSON()["state"]?["nodes"]?.array ?? [] }
    private func node(_ id: String, _ host: Host) async throws -> JSON? { try await nodes(host).first { $0["id"]?.string == id } }
    private func outboxCount(_ host: Host) async throws -> Int { (try await host.core.outboxNext(max: 500)["envelopes"]?.array ?? []).count }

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

    private func orphanedExtra(_ host: Host, _ store: TabStore, _ bridge: SyncBridge, more: [JSON] = []) async throws -> (Space, Node) {
        try await desktop(tree + extra + more, host)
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

    // the desktop trashes a Space that has only pins: it should go from the phone in that pass
    func testASpaceWithOnlyHubPinsGoesWhenTheDesktopTrashesIt() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree + extra, host)
        await bridge.run()
        XCTAssertNotNil(store.spaces.first { $0.name == "Extra" })
        try await desktop([["op": "node.trash", "id": "space-3"]], host)
        await bridge.run()
        XCTAssertNil(store.spaces.first { $0.name == "Extra" }, "the deleted Space is still shown on the phone after the pass")
        XCTAssertFalse(store.syncCheckpoint.orphans.contains("space-3"), "an empty deleted Space recorded as an orphan")
    }

    // the desktop deletes a Profile with only pins and favorites
    func testAProfileWithOnlyHubPinsGoes() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree + [
            ["op": "node.create", "id": "prof-2", "type": "profile", "parent": "root", "pos": "j", "meta": ["name": "Work"]],
            ["op": "node.create", "id": "space-2", "type": "space", "parent": "prof-2", "pos": "i", "meta": ["name": "Desk", "icon": "star.fill", "theme": "aurora"]],
            ["op": "node.create", "id": "pin-900", "type": "pin", "parent": "space-2", "pos": "i", "content": ["url": "https://work.example/", "title": "Work"]],
        ], host)
        await bridge.run()
        XCTAssertEqual(store.profiles.count, 2)
        try await desktop([["op": "node.trash", "id": "prof-2"]], host)
        await bridge.run()
        XCTAssertEqual(store.profiles.count, 1, "the deleted Profile is still shown after the pass")
    }

    // browsing inside a desktop pin whose title is empty
    func testBrowsingInsideAnUntitledDesktopPinDoesNotRenameIt() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree + [["op": "node.create", "id": "pin-400", "type": "pin", "parent": "space-1", "pos": "k", "content": ["url": "https://untitled.example/", "title": ""]]], host)
        await bridge.run()
        let pin = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first { $0.savedURL?.absoluteString == "https://untitled.example/" })
        XCTAssertEqual(pin.savedTitle, "", "an untitled pin the Hub made keeps its (empty) title as its own, apart from the live page title")
        store.recordNavigation(pin.id, url: URL(string: "https://untitled.example/inbox/3"), title: "(3) Inbox")
        await bridge.run(); await bridge.run()
        let hub = try await node("pin-400", host)
        XCTAssertEqual(hub?["content"]?["title"]?.string, "", "a live page title was written to the desktop's untitled pin")
    }

    // a phone-made pin inside a desktop folder the person moved into an orphan Space; the desktop then trashes the folder
    func testPinInsideASetAsideFolderSurvivesTheFolderBeingTrashed() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        let (orphan, _) = try await orphanedExtra(host, store, bridge, more: [["op": "node.create", "id": "fold-1", "type": "folder", "parent": "space-1", "pos": "z", "meta": ["name": "Reading"]]])
        let folder = try XCTUnwrap(store.nodes.first { $0.kind == .folder && $0.displayTitle == "Reading" })
        XCTAssertTrue(store.move(folder.id, to: Placement(section: .pinned, spaceID: orphan.id, parentID: nil, index: nil)))
        let q = try XCTUnwrap(store.addPin(url: URL(string: "https://q.example/")!, title: "Q", in: orphan.id, parentID: folder.id))
        await bridge.run()
        XCTAssertNotNil(store.node(q.id), "setup")
        try await desktop([["op": "node.trash", "id": "fold-1"]], host)
        await bridge.run(); await bridge.run()
        let onHub = try await node(q.id.uuidString, host)
        XCTAssertTrue(store.node(q.id) != nil || onHub != nil, "the person's never-sent pin is gone from both the phone and the Hub")
    }

    // the person moves a desktop pin into an orphan Space and unpins it there
    func testUnpinningASetAsidePinDoesNotSendItIntoTheTrashedSpace() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        let (orphan, _) = try await orphanedExtra(host, store, bridge)
        let home = try XCTUnwrap(store.spaces.first { $0.name == "Home" })
        let pin = try XCTUnwrap(store.pinned(in: home.id).first { $0.displayTitle == "Org" })
        XCTAssertTrue(store.move(pin.id, to: Placement(section: .pinned, spaceID: orphan.id, parentID: nil, index: nil)))
        await bridge.run()
        store.unpin(pin.id)
        await bridge.run(); await bridge.run(); await bridge.run()
        let hub = try await node("pin-200", host)
        XCTAssertNil(bridge.lastError, "persistent error")
        XCTAssertNotEqual(hub?["parent"]?.string, "today:space-3", "the desktop's pin was moved into the trashed Space")
        XCTAssertNotEqual(hub?["parent"]?.string, "trash", "nor trashed (which is where a pin in a trashed Space ends up)")
        XCTAssertEqual(store.node(pin.id)?.section, .today, "the person's open tab is still open")
    }

    // a pin the person moved into an orphan Space that the desktop then renames, then the desktop restores the Space
    func testRestoreAfterSetAsideMoveSendsTheMove() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        let (orphan, _) = try await orphanedExtra(host, store, bridge)
        let home = try XCTUnwrap(store.spaces.first { $0.name == "Home" })
        let pin = try XCTUnwrap(store.pinned(in: home.id).first { $0.displayTitle == "Org" })
        XCTAssertTrue(store.move(pin.id, to: Placement(section: .pinned, spaceID: orphan.id, parentID: nil, index: nil)))
        let local = try XCTUnwrap(store.addPin(url: URL(string: "https://local.example/")!, title: "Local", in: orphan.id))
        store.updateSpace(orphan.id, name: "Renamed while orphaned")
        await bridge.run()
        try await desktop([["op": "node.move", "id": "space-3", "parent": "prof-1", "pos": "k"]], host)
        await bridge.run(); await bridge.run(); await bridge.run()
        let moved = try await node("pin-200", host)
        let made = try await node(local.id.uuidString, host)
        let space = try await node("space-3", host)
        XCTAssertEqual(moved?["parent"]?.string, "space-3", "the person's move into the Space never reached the Hub")
        XCTAssertEqual(made?["parent"]?.string, "space-3", "the local-only pin never reached the Hub")
        XCTAssertEqual(store.node(pin.id)?.spaceID, orphan.id)
        XCTAssertNil(bridge.lastError)
    }

    // everything the phone has is deleted by the desktop (every Profile): never no Profile, and the phone's pins in it
    func testDesktopTrashesEveryProfile() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree, host)
        await bridge.run()
        let home = store.spaces[0]
        let mine = try XCTUnwrap(store.addPin(url: URL(string: "https://mine.example/")!, title: "Mine", in: home.id))
        await bridge.run()
        try await desktop([["op": "node.trash", "id": "prof-1"]], host)
        await bridge.run(); await bridge.run()
        XCTAssertFalse(store.profiles.isEmpty)
        // the person pins a page in the Profile the phone keeps (the desktop has no Profile at all now); then the desktop makes a new one
        let later = try XCTUnwrap(store.addPin(url: URL(string: "https://later.example/")!, title: "Later", in: store.spaces[0].id))
        await bridge.run()
        try await desktop([["op": "node.create", "id": "prof-9", "type": "profile", "parent": "root", "pos": "k", "meta": ["name": "Fresh"]],
                           ["op": "node.create", "id": "space-9", "type": "space", "parent": "prof-9", "pos": "i", "meta": ["name": "New", "icon": "star.fill", "theme": "aurora"]]], host)
        await bridge.run(); await bridge.run()
        XCTAssertNil(bridge.lastError)
        XCTAssertNil(store.node(mine.id), "the pin that went with the Profile the desktop deleted is gone with it")
        XCTAssertNotNil(store.node(later.id), "the pin the person made afterwards, in the Profile the phone keeps, is still here")
        XCTAssertEqual(store.profiles.count, 2, "the kept Profile (it still holds that pin) and the desktop's new one")
        let sent = try await node(later.id.uuidString, host)
        XCTAssertNil(sent, "and it was not put into the Profile the desktop deleted")
    }

    // a held (refused) rename while the desktop renames the same pin: the desktop's later value
    func testMergeDoesNotLoopWhenNothingIsRefused() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree, host)
        await bridge.run()
        let pin = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first { $0.displayTitle == "Example" })
        store.rename(pin.id, to: "Mine")
        try await desktop([["op": "node.setContent", "id": "pin-100", "content": ["url": "https://example.com/", "title": "Desk"]]], host)
        await bridge.run()
        let before = try await outboxCount(host)
        await bridge.run(); await bridge.run(); await bridge.run()
        let after = try await outboxCount(host)
        XCTAssertEqual(before, after, "the bridge keeps queueing commands")
        let hub = try await node("pin-100", host)
        XCTAssertEqual(hub?["content"]?["title"]?.string, "Mine", "the person's later change wins over the desktop's earlier one, on the Hub")
        XCTAssertEqual(store.node(pin.id)?.displayTitle, "Mine", "and on the phone")
    }

    // favoriting a navigated pin
    func testFavoritingANavigatedPinKeepsTheDesktopTitle() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree, host)
        await bridge.run()
        let pin = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first { $0.displayTitle == "Example" })
        store.recordNavigation(pin.id, url: URL(string: "https://example.com/inbox"), title: "(3) Inbox")
        store.setFavorite(pin.id, true)
        await bridge.run(); await bridge.run()
        let hub = try await node("pin-100", host)
        XCTAssertEqual(hub?["content"]?["title"]?.string, "Example", "making a navigated pin a Favorite renamed it to the live title")
    }

    // a refused change that the Hub later shows on its own: the error should clear
    // (needs a full Hub; constructed like X2)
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

    func testRefusedRenameThatTheDesktopThenMakesClearsTheError() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree + [["op": "node.create", "id": "bulk", "type": "folder", "parent": "space-1", "pos": "k", "meta": ["name": "Bulk"]]], host)
        try await fill(host, under: "bulk")
        await bridge.run()
        let pin = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first { $0.displayTitle == "Example" })
        let long = String(repeating: "L", count: 2000)
        store.rename(pin.id, to: long)
        await bridge.run()
        let dropped = try await node("pin-100", host)
        XCTAssertNotNil(bridge.lastError, "setup: the full Hub did not take the rename")
        // the desktop makes room and then itself sets the same title
        try await desktop([["op": "node.trash", "id": "bulk"]], host)
        try await desktop([["op": "node.purge", "id": "bulk"]], host)
        try await desktop([["op": "node.setContent", "id": "pin-100", "content": ["url": "https://example.com/", "title": .string(long)]]], host)
        await bridge.run(); await bridge.run()
        XCTAssertNil(bridge.lastError, "the refusal error stays although the Hub now shows the person's value")
    }

    // the desktop restores an orphaned Space and renames/restyles it; the phone did not touch it
    func testDesktopRenameOfARestoredOrphanIsNotOverwritten() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        let (orphan, _) = try await orphanedExtra(host, store, bridge)
        try await desktop([["op": "node.move", "id": "space-3", "parent": "prof-1", "pos": "k"],
                           ["op": "node.setMeta", "id": "space-3", "meta": ["name": "Projects", "icon": "folder.fill", "theme": "aurora"]]], host)
        await bridge.run(); await bridge.run()
        let space = try await node("space-3", host)
        XCTAssertEqual(space?["meta"]?["name"]?.string, "Projects", "the desktop's rename of the restored Space was overwritten by the phone's stale name")
        XCTAssertEqual(space?["meta"]?["icon"]?.string, "folder.fill", "the desktop's icon was overwritten")
        XCTAssertEqual(store.space(orphan.id)?.name, "Projects")
    }

    // same for an orphaned Profile
    func testDesktopRenameOfARestoredOrphanProfileIsNotOverwritten() async throws {
        let host = try await makeHost(); let store = TabStore(); let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree + [
            ["op": "node.create", "id": "prof-2", "type": "profile", "parent": "root", "pos": "j", "meta": ["name": "Work"]],
            ["op": "node.create", "id": "space-2", "type": "space", "parent": "prof-2", "pos": "i", "meta": ["name": "Desk", "icon": "star.fill", "theme": "aurora"]],
        ], host)
        await bridge.run()
        let desk = try XCTUnwrap(store.spaces.first { $0.name == "Desk" })
        _ = store.addTab(url: URL(string: "https://reading.example/"), title: "Reading", in: desk.id)
        await bridge.run()
        try await desktop([["op": "node.trash", "id": "prof-2"]], host)
        await bridge.run()
        XCTAssertTrue(store.syncCheckpoint.orphans.contains("prof-2"), "setup")
        try await desktop([["op": "node.move", "id": "prof-2", "parent": "root", "pos": "k"],
                           ["op": "node.setMeta", "id": "prof-2", "meta": ["name": "Job"]]], host)
        await bridge.run(); await bridge.run()
        let profile = try await node("prof-2", host)
        XCTAssertEqual(profile?["meta"]?["name"]?.string, "Job", "the desktop's rename of the restored Profile was overwritten")
    }
}