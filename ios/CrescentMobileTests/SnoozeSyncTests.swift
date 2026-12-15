import CrescentCore
import XCTest
@testable import Crescent

/// A pin's snooze goes through sync (SPEC 6.1 `content.snooze`), with the real desktop core, Hub and phone core: snoozed or woken on
/// either side, it is snoozed or woken on the other.
@MainActor
final class SnoozeSyncTests: XCTestCase {
    private let tree: [JSON] = [
        ["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
        ["op": "node.create", "id": "space-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Home", "icon": "🏠"]],
        ["op": "node.create", "id": "pin-a", "type": "pin", "parent": "space-1", "pos": "i", "content": ["url": "https://a.example/", "title": "A"]],
        ["op": "node.create", "id": "pin-b", "type": "pin", "parent": "space-1", "pos": "j", "content": ["url": "https://b.example/", "title": "B"]],
    ]

    private func syncedPhone() async throws -> (PairedPhone, TabStore, SyncBridge) {
        let env = try await PairedPhone.make(bootstrap: true)
        try await env.desktopMakes(tree)
        let host = SyncBridgeSafetyTests.Host(core: env.phone, vault: env.vault)
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await round(env, bridge)
        XCTAssertEqual(store.pinned(in: store.spaces[0].id).count, 2, "setup: the desktop's pins are on the phone")
        return (env, store, bridge)
    }

    /// Phone ↔ Hub, twice (what the app does on a sync).
    private func round(_ env: PairedPhone, _ bridge: SyncBridge) async throws {
        try await env.sync(env.phone)
        await bridge.run()
        try await env.sync(env.phone)
        await bridge.run()
    }

    private func pin(_ store: TabStore, _ url: String) throws -> Node {
        try XCTUnwrap(store.nodes.first { $0.savedURL?.absoluteString == url })
    }

    func testASnoozeSetOnThePhoneReachesTheDesktopAndWakingItToo() async throws {
        let (env, store, bridge) = try await syncedPhone()
        let a = try pin(store, "https://a.example/")
        let until = Date().addingTimeInterval(3 * 3600)
        store.setSnooze(a.id, until: until)
        try await round(env, bridge)
        let hubA = try await env.hubNode("pin-a")
        let ms = try XCTUnwrap(hubA?["content"]?["snooze"]?.int, "the desktop has the snooze")
        XCTAssertEqual(Double(ms) / 1000, until.timeIntervalSince1970, accuracy: 1)
        XCTAssertEqual(hubA?["content"]?["title"]?.string, "A", "the rest of the pin is as it was")

        store.setSnooze(a.id, until: nil)                  // opened (or Wake Now) on the phone
        try await round(env, bridge)
        let woken = try await env.hubNode("pin-a")
        XCTAssertNil(woken?["content"]?["snooze"], "the desktop sees it wake")
    }

    func testASnoozeSetOnTheDesktopPutsThePhonesPinToSleepAndWakesIt() async throws {
        let (env, store, bridge) = try await syncedPhone()
        let until = Int64((Date().timeIntervalSince1970 + 86_400) * 1000)
        try await env.desktopMakes([["op": "node.setContent", "id": "pin-b",
                                     "content": ["url": "https://b.example/", "title": "B", "snooze": .int(until)]]])
        try await round(env, bridge)
        let b = try pin(store, "https://b.example/")
        XCTAssertEqual(b.snoozeUntil?.timeIntervalSince1970 ?? 0, Double(until) / 1000, accuracy: 0.01)
        XCTAssertTrue(store.isAsleep(b), "asleep on the phone: in Snoozed, not among the pins")
        XCTAssertEqual(store.snoozed(in: store.spaces[0].id).map(\.id), [b.id])

        try await env.desktopMakes([["op": "node.setContent", "id": "pin-b", "content": ["url": "https://b.example/", "title": "B"]]])
        try await round(env, bridge)
        XCTAssertNil(try pin(store, "https://b.example/").snoozeUntil, "woken on the desktop, awake on the phone")
    }

    func testAPagePinnedWithRemindMeOnThePhoneArrivesSnoozed() async throws {
        let (env, store, bridge) = try await syncedPhone()
        let space = store.spaces[0]
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://later.example/"), title: "Later", in: space.id))
        XCTAssertTrue(store.move(tab.id, to: Placement(section: .pinned, spaceID: space.id, parentID: nil, index: nil)))
        store.setSnooze(tab.id, until: Date().addingTimeInterval(3600))
        try await round(env, bridge)
        let hubPin = try await env.hubNode(tab.id.uuidString)
        XCTAssertEqual(hubPin?["parent"]?.string, "space-1")
        XCTAssertNotNil(hubPin?["content"]?["snooze"]?.int, "pinned and snoozed in one go")
        XCTAssertEqual(try pin(store, "https://later.example/").snoozeUntil != nil, true, "and still snoozed here after the round trip")
    }

    func testBothSidesChangingTheSnoozeEndsWithTheHubsAndNoLoop() async throws {
        let (env, store, bridge) = try await syncedPhone()
        let a = try pin(store, "https://a.example/")
        // the desktop snoozes it for a day while the phone, not yet synced, snoozes it for an hour
        let desktopUntil = Int64((Date().timeIntervalSince1970 + 86_400) * 1000)
        try await env.desktopMakes([["op": "node.setContent", "id": "pin-a",
                                     "content": ["url": "https://a.example/", "title": "A", "snooze": .int(desktopUntil)]]])
        store.setSnooze(a.id, until: Date().addingTimeInterval(3600))
        try await round(env, bridge)
        try await round(env, bridge)
        let hubMs = try await env.hubNode("pin-a")?["content"]?["snooze"]?.int
        let phoneMs = try pin(store, "https://a.example/").snoozeUntil.map { Int64(($0.timeIntervalSince1970 * 1000).rounded()) }
        XCTAssertNotNil(hubMs)
        XCTAssertEqual(phoneMs, hubMs, "both sides end on one snooze")
        let outbox = try await env.phone.status()["outbox"]?.int ?? -1
        XCTAssertEqual(outbox, 0, "and nothing is left to send back and forth")
    }

    /// SPEC 6.1: a pin that becomes a tab loses its snooze, on the Hub too, so pinning it again later does not bring the old snooze back.
    func testUnpinningASnoozedPinClearsItsSnoozeOnTheHub() async throws {
        let (env, store, bridge) = try await syncedPhone()
        let a = try pin(store, "https://a.example/")
        store.setSnooze(a.id, until: Date().addingTimeInterval(3600))
        try await round(env, bridge)
        let snoozed = try await env.hubNode("pin-a")?["content"]?["snooze"]?.int
        XCTAssertNotNil(snoozed, "setup: the Hub has the snooze")

        store.unpin(a.id)
        try await round(env, bridge)
        let hubA = try await env.hubNode("pin-a")
        XCTAssertEqual(hubA?["parent"]?.string?.hasPrefix("today:"), true, "a tab now")
        XCTAssertNil(hubA?["content"]?["snooze"], "and without the snooze")
        XCTAssertEqual(hubA?["content"]?["url"]?.string, "https://a.example/", "the rest of its content as it was")
        let outbox = try await env.phone.status()["outbox"]?.int ?? -1
        XCTAssertEqual(outbox, 0)
    }
}
