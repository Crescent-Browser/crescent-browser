import CrescentCore
import XCTest
@testable import Crescent

/// Pairing again with the same desktop, with a real desktop core, an in-process Hub and a phone whose outbox drains the way it does for real: the
/// new core database has the Hub's state and none of what only the old one's outbox held.
@MainActor
final class SyncBridgeRepairTests: XCTestCase {
    typealias Host = SyncBridgeSafetyTests.Host

    private let tree: [JSON] = [
        ["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
        ["op": "node.create", "id": "space-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Home", "icon": "house.fill", "theme": "aurora"]],
        ["op": "node.create", "id": "pin-100", "type": "pin", "parent": "space-1", "pos": "i", "content": ["url": "https://example.com/", "title": "Example"]],
        ["op": "node.create", "id": "pin-200", "type": "pin", "parent": "space-1", "pos": "j", "content": ["url": "https://example.org/", "title": "Org"]],
        ["op": "node.create", "id": "pin-300", "type": "pin", "parent": "space-1", "pos": "k", "content": ["url": "https://three.example/", "title": "Three"]],
        ["op": "node.create", "id": "pin-400", "type": "pin", "parent": "space-1", "pos": "l", "content": ["url": "https://four.example/", "title": "Four"]],
    ]

    /// A phone that has synced the desktop's tree and is up to date, with the bridge that took it into the tabs.
    private func syncedPhone() async throws -> (PairedPhone, Host, TabStore, SyncBridge) {
        let env = try await PairedPhone.make(bootstrap: true)
        try await env.desktopMakes(tree)
        let host = Host(core: env.phone, vault: env.vault)
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await env.sync(env.phone)
        await bridge.run()
        try await env.sync(env.phone)
        await bridge.run()
        XCTAssertEqual(store.pinned(in: store.spaces[0].id).count, 4, "setup: the desktop's pins are on the phone")
        return (env, host, store, bridge)
    }

    func testPairingAgainKeepsWhatOnlyTheOldOutboxHeldAndTakesWhatTheDesktopDidMeanwhile() async throws {
        let (env, host, store, bridge) = try await syncedPhone()
        let space = store.spaces[0]
        let pins = store.pinned(in: space.id)
        let example = try XCTUnwrap(pins.first { $0.displayTitle == "Example" }), org = try XCTUnwrap(pins.first { $0.displayTitle == "Org" })
        // the Hub cannot be reached: the person pins a page, renames one pin and deletes another; the bridge queues them in the phone's core
        let offline = try XCTUnwrap(store.addPin(url: URL(string: "https://offline.example/")!, title: "Offline", in: space.id))
        let shared = try XCTUnwrap(store.addPin(url: URL(string: "https://shared.example/")!, title: "Shared", in: space.id, origin: .share))
        store.rename(org.id, to: "Mine")
        store.remove(example.id)
        await bridge.run()
        let queued = try await env.phone.status()["outbox"]?.int ?? 0
        XCTAssertGreaterThan(queued, 0, "setup: the changes are only in the outbox")
        // meanwhile the desktop trashes a pin and renames another
        try await env.desktopMakes([["op": "node.trash", "id": "pin-300"],
                                    ["op": "node.setContent", "id": "pin-400", "content": ["url": "https://four.example/", "title": "Desk name"]]])
        // the phone is disconnected and paired again: a new core database for the same vault, with none of the old outbox
        let fresh = try await env.pairedAgain()
        host.core = fresh
        await bridge.run(); await bridge.run()
        try await env.sync(fresh)
        func pin(_ url: String) -> Node? { store.nodes.first { $0.savedURL?.absoluteString == url } }
        XCTAssertNotNil(store.node(offline.id), "the pin made while unreachable is still here")
        XCTAssertNotNil(store.node(shared.id), "and so is the Share pin")
        XCTAssertEqual(store.node(org.id)?.displayTitle, "Mine", "the rename is kept")
        XCTAssertNil(store.node(example.id), "the deletion is not undone")
        XCTAssertNil(pin("https://three.example/"), "what the desktop deleted meanwhile is deleted here")
        XCTAssertEqual(pin("https://four.example/")?.displayTitle, "Desk name", "what the desktop renamed meanwhile is renamed here")
        // and the Hub has what the old outbox never delivered
        let hubOffline = try await env.hubNode(offline.id.uuidString)
        XCTAssertEqual(hubOffline?["parent"]?.string, "space-1")
        let hubShared = try await env.hubNode(shared.id.uuidString)
        XCTAssertEqual(hubShared?["parent"]?.string, "space-1")
        let hubOrg = try await env.hubNode("pin-200")
        XCTAssertEqual(hubOrg?["content"]?["title"]?.string, "Mine")
        let hubExample = try await env.hubNode("pin-100")
        XCTAssertEqual(hubExample?["parent"]?.string, "trash")
        let hubFour = try await env.hubNode("pin-400")
        XCTAssertEqual(hubFour?["content"]?["title"]?.string, "Desk name", "the phone did not write its old title over the desktop's")
        let hubThree = try await env.hubNode("pin-300")
        XCTAssertEqual(hubThree?["parent"]?.string, "trash", "nor revive what the desktop deleted")
    }

    func testTheAgreementIsTheHubsOwnStateWhenTheOutboxIsEmpty() async throws {
        let (env, _, store, bridge) = try await syncedPhone()
        XCTAssertEqual(store.syncCheckpoint.confirmed, store.syncCheckpoint.baseline, "nothing is pending: what is agreed is confirmed")
        let pin = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first)
        store.rename(pin.id, to: "Pending")
        await bridge.run()
        XCTAssertNotEqual(store.syncCheckpoint.confirmed, store.syncCheckpoint.baseline, "the baseline includes the rename the Hub has not acknowledged; the confirmed agreement does not")
        try await env.sync(env.phone)
        await bridge.run()
        await bridge.run()
        XCTAssertEqual(store.syncCheckpoint.confirmed, store.syncCheckpoint.baseline, "acknowledged: they are one again")
    }

    // attempt 1 queues the create and goes stale (an open tab's title loads); attempt 2 sends nothing and promotes it into `confirmed`
    func testAStaleRetryDoesNotConfirmCommandsTheHubNeverGot() async throws {
        let (env, host, store, bridge) = try await syncedPhone()
        let space = store.spaces[0]
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://reading.example/"), title: "Reading", in: space.id))
        await bridge.run()
        let before = try await env.phone.status()["outbox"]?.int ?? -1
        XCTAssertEqual(before, 0, "setup: nothing pending")
        XCTAssertEqual(store.syncCheckpoint.confirmed, store.syncCheckpoint.baseline, "setup")
        let offline = try XCTUnwrap(store.addPin(url: URL(string: "https://offline.example/")!, title: "Offline", in: space.id))
        host.accesses = 0
        host.onAccess = { [unowned store] n in if n == 2 { store.recordNavigation(tab.id, url: URL(string: "https://reading.example/2"), title: "Reading 2") } }
        await bridge.run()
        host.onAccess = nil
        let queued = try await env.phone.status()["outbox"]?.int ?? 0
        XCTAssertGreaterThan(queued, 0, "setup: the create is only in the outbox")
        XCTAssertNil(store.syncCheckpoint.confirmed.entities[offline.id.uuidString], "confirmed includes a create the Hub never received")
        let fresh = try await env.pairedAgain()
        host.core = fresh
        await bridge.run(); await bridge.run()
        try await env.sync(fresh)
        XCTAssertNotNil(store.node(offline.id), "the pin made while unreachable was deleted from the phone")
        let onHub = try await env.hubNode(offline.id.uuidString)
        XCTAssertEqual(onHub?["parent"]?.string, "space-1", "and it never reached the Hub")
    }

    // a pass that both receives a desktop pin and sends a rename leaves the received pin out of `confirmed`; the desktop then trashes it while
    // the phone cannot reach the Hub; the phone pairs again with the same desktop
    func testPairingAgainAfterAPassThatReceivedAndSentDoesNotReviveWhatTheDesktopTrashed() async throws {
        let (env, host, store, bridge) = try await syncedPhone()
        let pin100 = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first { $0.displayTitle == "Example" })
        try await env.desktopMakes([["op": "node.create", "id": "pin-500", "type": "pin", "parent": "space-1", "pos": "m", "content": ["url": "https://five.example/", "title": "Five"]]])
        store.rename(pin100.id, to: "Mine")
        try await env.sync(env.phone)          // pulls pin-500 (nothing queued yet)
        await bridge.run()                     // applies pin-500 and queues the rename
        XCTAssertTrue(store.nodes.contains { $0.savedURL?.absoluteString == "https://five.example/" }, "setup: pin-500 on the phone")
        // the Hub cannot be reached; the desktop trashes pin-500 and renames pin-400 is not needed
        try await env.desktopMakes([["op": "node.trash", "id": "pin-500"]])
        let fresh = try await env.pairedAgain()
        host.core = fresh
        await bridge.run(); await bridge.run()
        try await env.sync(fresh)
        let hub500 = try await env.hubNode("pin-500")
        XCTAssertEqual(hub500?["parent"]?.string, "trash", "the desktop's deletion was revived")
        XCTAssertFalse(store.nodes.contains { $0.savedURL?.absoluteString == "https://five.example/" }, "still on the phone")
        let hub100 = try await env.hubNode("pin-100")
        XCTAssertEqual(hub100?["content"]?["title"]?.string, "Mine", "the rename was kept")
    }

    // the phone has pins of its own when it first pairs; its first push never gets through; the desktop renames and trashes; pair again
    func testPairingAgainBeforeTheFirstPushEverGotThroughDoesNotRevertTheDesktop() async throws {
        let env = try await PairedPhone.make(bootstrap: true)
        try await env.desktopMakes(tree)
        let host = Host(core: env.phone, vault: env.vault)
        let store = TabStore()
        let mine = try XCTUnwrap(store.addPin(url: URL(string: "https://mine.example/")!, title: "Mine", in: store.spaces[0].id))
        let bridge = SyncBridge(store: store, engine: host)
        try await env.sync(env.phone)
        await bridge.run()
        XCTAssertTrue(store.nodes.contains { $0.savedURL?.absoluteString == "https://three.example/" }, "setup")
        try await env.desktopMakes([["op": "node.trash", "id": "pin-300"],
                                    ["op": "node.setContent", "id": "pin-400", "content": ["url": "https://four.example/", "title": "Desk name"]]])
        let fresh = try await env.pairedAgain()
        host.core = fresh
        await bridge.run(); await bridge.run()
        try await env.sync(fresh)
        let hub300 = try await env.hubNode("pin-300")
        let hub400 = try await env.hubNode("pin-400")
        XCTAssertEqual(hub300?["parent"]?.string, "trash", "the desktop's deletion was revived")
        XCTAssertEqual(hub400?["content"]?["title"]?.string, "Desk name", "the desktop's rename was overwritten")
        XCTAssertNotNil(store.node(mine.id))
    }
}
