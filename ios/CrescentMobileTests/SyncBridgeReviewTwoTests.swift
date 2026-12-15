import CrescentCore
import XCTest
@testable import Crescent

/// The second review of the sync bridge (an Opus 5.5 pass over the revision that fixed the first): each test is one of the problems it
/// reproduced, asserting the correct behaviour.
@MainActor
final class SyncBridgeReviewTwoTests: XCTestCase {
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
    private func outboxOps(_ host: Host) async throws -> [String] {
        let out = try await host.core.outboxNext(max: 500)
        return (out["envelopes"]?.array ?? []).map(\.text)
    }

    private let tree: [JSON] = [
        ["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
        ["op": "node.create", "id": "space-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Home", "icon": "house.fill", "theme": "aurora"]],
        ["op": "node.create", "id": "pin-100", "type": "pin", "parent": "space-1", "pos": "i", "content": ["url": "https://example.com/", "title": "Example"]],
        ["op": "node.create", "id": "pin-200", "type": "pin", "parent": "space-1", "pos": "j", "content": ["url": "https://example.org/", "title": "Org"]],
    ]

    // F1: re-pairing with the SAME desktop (same vault, new core database => new bridge.session)
    func testPairingAgainWithTheSameDesktopDoesNotMakeEverythingTwice() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree, host)
        await bridge.run()
        XCTAssertEqual(store.profiles.count, 1)
        // a fresh core database has no bridge.session: the bridge makes a new token
        try await host.core.setAppValue(nil, for: "bridge.session")
        await bridge.run()
        await bridge.run()
        let hub = try await nodes(host)
        let hubProfiles = hub.filter { $0["type"]?.string == "profile" && $0["parent"]?.string == "root" }
        let hubPins = hub.filter { $0["type"]?.string == "pin" && $0["parent"]?.string != "trash" }
        XCTAssertEqual(hubProfiles.count, 1, "Hub profiles duplicated")
        XCTAssertEqual(store.profiles.count, 1, "phone profiles duplicated")
        XCTAssertEqual(store.nodes.filter { $0.section == .pinned }.count, 2, "phone pins duplicated")
    }

    // F2: desktop trashes a Space the phone has a Today tab in
    func testASpaceTheDesktopDeletedIsNotRevivedBecauseATodayTabIsOpenInIt() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree + [
            ["op": "node.create", "id": "space-3", "type": "space", "parent": "prof-1", "pos": "j", "meta": ["name": "Extra", "icon": "star.fill", "theme": "aurora"]],
            ["op": "node.create", "id": "pin-300", "type": "pin", "parent": "space-3", "pos": "i", "content": ["url": "https://three.example/", "title": "Three"]],
        ], host)
        await bridge.run()
        let extra = try XCTUnwrap(store.spaces.first { $0.name == "Extra" })
        _ = store.addTab(url: URL(string: "https://reading.example/"), title: "Reading", in: extra.id)
        await bridge.run()
        try await desktop([["op": "node.trash", "id": "space-3"]], host)
        await bridge.run()
        await bridge.run()
        await bridge.run()
        let space = try await node("space-3", host)
        let pin = try await node("pin-300", host)
        XCTAssertEqual(space?["parent"]?.string, "trash", "the desktop's deletion of the Space was reverted on the Hub")
        XCTAssertFalse(store.pinned(in: extra.id).contains { $0.displayTitle == "Three" }, "the trashed Space's pin came back on the phone")
        _ = pin
    }

    // F3: the phone's display fallbacks are written back to the desktop
    func testTheDisplayFallbacksOfThePhoneAreNotWrittenBackAsTheDesktopsValues() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree + [
            ["op": "node.create", "id": "space-4", "type": "space", "parent": "prof-1", "pos": "k", "meta": ["name": "Plain"]],
            ["op": "node.create", "id": "pin-400", "type": "pin", "parent": "space-1", "pos": "k", "content": ["url": "https://untitled.example/", "title": ""]],
            ["op": "node.create", "id": "pin-500", "type": "pin", "parent": "space-1", "pos": "l", "content": ["url": "https://x.example/?q=a|b", "title": "Pipe"]],
        ], host)
        await bridge.run()
        await bridge.run()
        let space = try await node("space-4", host)
        let untitled = try await node("pin-400", host)
        let pipe = try await node("pin-500", host)
        XCTAssertNil(space?["meta"]?["icon"], "icon fallback written back")
        XCTAssertNil(space?["meta"]?["theme"], "theme fallback written back")
        XCTAssertEqual(untitled?["content"]?["title"]?.string, "", "title fallback written back")
        XCTAssertEqual(pipe?["content"]?["url"]?.string, "https://x.example/?q=a|b", "URL rewritten by URL(string:)")
    }

    // F4: browsing inside a pinned page renames the pin on the desktop
    func testBrowsingInsideAPinnedPageDoesNotRenameThePin() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree, host)
        await bridge.run()
        let pin = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first { $0.displayTitle == "Example" })
        store.recordNavigation(pin.id, url: URL(string: "https://example.com/inbox/3"), title: "(3) Inbox")
        await bridge.run()
        let hub = try await node("pin-100", host)
        XCTAssertEqual(hub?["content"]?["title"]?.string, "Example", "a live page title was written to the desktop's pin")
    }

    // F5: a refused command reverts the person's rename on the phone and is never retried
    func testARefusedRenameIsKeptHereAndSentAgain() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree, host)
        await bridge.run()
        let space = store.spaces[0]
        let pin = try XCTUnwrap(store.pinned(in: space.id).first { $0.displayTitle == "Example" })
        store.rename(pin.id, to: "Mine")
        for index in 0..<19 {
            _ = store.addPin(url: URL(string: "https://big.example/\(index)/" + String(repeating: "a", count: 7_800))!, title: "Big \(index)", in: space.id)
        }
        let oldLimit = TreePlanner.maxBytes
        TreePlanner.maxBytes = 50_000_000
        TreePlanner.maxOps = 256
        await bridge.run()
        TreePlanner.maxBytes = oldLimit
        TreePlanner.maxOps = 200
        XCTAssertNotNil(bridge.lastError)
        await bridge.run()
        let hub = try await node("pin-100", host)
        XCTAssertEqual(store.node(pin.id)?.displayTitle, "Mine", "the rename was undone on the phone")
        XCTAssertEqual(hub?["content"]?["title"]?.string, "Mine", "the rename never reached the Hub")
    }

    // F6: the desktop deletes a Profile: the phone's open Today tabs and Archive in it are dropped
    func testAProfileTheDesktopDeletesKeepsTheOpenTabsAndTheArchiveInIt() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree + [
            ["op": "node.create", "id": "prof-2", "type": "profile", "parent": "root", "pos": "j", "meta": ["name": "Work"]],
            ["op": "node.create", "id": "space-2", "type": "space", "parent": "prof-2", "pos": "i", "meta": ["name": "Desk", "icon": "briefcase.fill", "theme": "aurora"]],
        ], host)
        await bridge.run()
        let desk = try XCTUnwrap(store.spaces.first { $0.name == "Desk" })
        let open = try XCTUnwrap(store.addTab(url: URL(string: "https://open.example/"), title: "Open", in: desk.id))
        let closed = try XCTUnwrap(store.addTab(url: URL(string: "https://closed.example/"), title: "Closed", in: desk.id))
        store.close(closed.id)
        XCTAssertEqual(store.archive.filter { $0.spaceID == desk.id }.count, 1)
        await bridge.run()
        try await desktop([["op": "node.trash", "id": "prof-2"]], host)
        await bridge.run()
        XCTAssertNotNil(store.node(open.id), "an open Today tab was closed without being archived")
        XCTAssertGreaterThan(store.archive.count, 0, "the Archive was discarded")
    }

    // F7: the desktop trashes one pane of a phone split: the split is left with one pane
    func testASplitThatLosesAPaneToTheDesktopOpensUp() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree, host)
        await bridge.run()
        let pins = store.pinned(in: store.spaces[0].id)
        let split = try XCTUnwrap(store.makeSplit(pins.map(\.id)))
        await bridge.run()
        try await desktop([["op": "node.trash", "id": "pin-100"]], host)
        await bridge.run()
        let splitNode = store.node(split.id)
        XCTAssertTrue(splitNode == nil || store.children(of: split.id).count >= 2, "a split with fewer than two panes is left")
    }

    // F8: a desktop rename (or move) of a pin that is a pane of a phone split is reverted when the split is dissolved
    func testADesktopRenameOfAPaneSurvivesUnsplittingIt() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree, host)
        await bridge.run()
        let pins = store.pinned(in: store.spaces[0].id)
        let split = try XCTUnwrap(store.makeSplit(pins.map(\.id)))
        await bridge.run()
        try await desktop([["op": "node.setContent", "id": "pin-100", "content": ["url": "https://example.com/", "title": "Desktop label"]]], host)
        await bridge.run()
        store.dissolveSplit(split.id)
        await bridge.run()
        let hub = try await node("pin-100", host)
        XCTAssertEqual(hub?["content"]?["title"]?.string, "Desktop label", "the phone wrote its stale title back over the desktop's rename")
    }

    // F9: a Space delete the core refuses is undone on the phone and never retried
    func testARefusedSpaceDeletionIsSentAgain() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree + [["op": "node.create", "id": "space-3", "type": "space", "parent": "prof-1", "pos": "j", "meta": ["name": "Extra", "icon": "star.fill", "theme": "aurora"]]], host)
        await bridge.run()
        let extra = try XCTUnwrap(store.spaces.first { $0.name == "Extra" })
        XCTAssertTrue(store.deleteSpace(extra.id))
        let space = store.spaces[0]
        for index in 0..<19 {
            _ = store.addPin(url: URL(string: "https://big.example/\(index)/" + String(repeating: "a", count: 7_800))!, title: "Big \(index)", in: space.id)
        }
        let oldLimit = TreePlanner.maxBytes
        TreePlanner.maxBytes = 50_000_000
        TreePlanner.maxOps = 256
        await bridge.run()
        TreePlanner.maxBytes = oldLimit
        TreePlanner.maxOps = 200
        await bridge.run()
        let hub = try await node("space-3", host)
        XCTAssertEqual(hub?["parent"]?.string, "trash", "the person's Space deletion never reached the Hub")
    }


    // F10: when the Hub's state is full the core accepts a command (ok) but drops its ops: the bridge re-sends the create on every pass,
    // and a rename is silently undone on the phone
    func testAFullHubStateDoesNotMakeTheBridgeLoopOrUndoTheRename() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktop(tree, host)
        var n = 0
        var full = false
        var last = "j"
        for batch in 0..<260 where !full {
            var ops: [JSON] = []
            for _ in 0..<12 {
                n += 1
                let key = "y"
                _ = last
                ops.append(["op": "node.create", "id": .string("fill-\(n)"), "type": "pin", "parent": "space-1", "pos": .string(key),
                            "content": ["url": .string("https://fill.example/" + String(repeating: "f", count: 7_900)), "title": "F"]])
            }
            let made = try await host.core.command(["actor": ["type": "sync", "name": "desktop"], "ops": .array(ops)])
            if batch % 20 == 0 { print("F10 fill batch", batch, String(made.text.prefix(300))) }
            if made.text.contains("STATE_FULL") { full = true; print("F10 full at", n, String(made.text.prefix(400))) }
        }
        for batch in 0..<10 {
            var ops: [JSON] = []
            for i in 0..<200 {
                ops.append(["op": "node.create", "id": .string("small-\(batch)-\(i)"), "type": "pin", "parent": "space-1", "pos": "y", "content": ["url": "https://s.example/x", "title": "S"]])
            }
            _ = try await host.core.command(["actor": ["type": "sync", "name": "desktop"], "ops": .array(ops)])
        }
        await bridge.run()
        let pin = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first { $0.displayTitle == "Example" })
        let added = try XCTUnwrap(store.addPin(url: URL(string: "https://new.example/" + String(repeating: "n", count: 3000))!, title: "New", in: store.spaces[0].id))
        store.rename(pin.id, to: "A much longer name than before, so that the node grows" + String(repeating: "!", count: 1500))
        let before = host.queuedCalls
        await bridge.run()
        await bridge.run()
        await bridge.run()
        let status = try await host.core.status()
        let all = try await nodes(host)
        XCTAssertLessThanOrEqual(host.queuedCalls - before, 1, "the bridge re-queues the same create on every pass")
        XCTAssertEqual(store.node(pin.id)?.displayTitle.hasPrefix("A much longer"), true, "the rename was undone with no error")
    }
}
