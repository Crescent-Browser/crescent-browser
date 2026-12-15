import CrescentCore
import XCTest
@testable import Crescent

/// `SyncBridge` between a real tab model and a real core (a vault of its own stands for the Hub's state: what the desktop changes is a command on
/// the core, what the person changes in the tab model must show up in the core's view and outbox).
@MainActor
final class SyncBridgeTests: XCTestCase {
    final class Host: BridgeHost {
        var isPaired = true
        let bridgeCore: SyncCore?
        let bridgeVault: String?
        init(core: SyncCore, vault: String) { bridgeCore = core; bridgeVault = vault }
    }

    private func makeHost() async throws -> Host {
        let crypto = CryptoProvider()
        let key = crypto.generateSoftwareKey()
        let core = try await SyncCore.open(crypto: crypto, store: SQLiteStore(inMemory: MemorySealer()))
        _ = try await core.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
        let made = try await core.createVault()
        XCTAssertTrue(made.isOK, made.text)
        return Host(core: core, vault: made["vault"]!.string!)
    }

    private func desktopMakes(_ ops: [JSON], in host: Host) async throws {
        let made = try await host.bridgeCore!.command(["actor": ["type": "sync", "name": "desktop"], "ops": .array(ops)])
        XCTAssertTrue(made.isOK, made.text)
    }

    private let desktopTree: [JSON] = [
        ["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
        ["op": "node.create", "id": "space-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Home", "icon": "house.fill", "theme": "aurora"]],
        ["op": "node.create", "id": "pin-100", "type": "pin", "parent": "space-1", "pos": "i", "content": ["url": "https://example.com/", "title": "Example"]],
        ["op": "node.create", "id": "pin-200", "type": "pin", "parent": "space-1", "pos": "j", "content": ["url": "https://example.org/", "title": "Org"]],
        ["op": "node.create", "id": "fav-1", "type": "pin", "parent": "fav:prof-1", "pos": "i", "content": ["url": "https://fav.example/", "title": "Fav"]],
    ]

    func testTheDesktopsTreeReplacesTheBornWithSpaceAndShowsInTheTabs() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        XCTAssertNil(bridge.lastError)
        XCTAssertEqual(store.profiles.map(\.name), ["Personal"])
        XCTAssertEqual(store.spaces.map(\.name), ["Home"])
        XCTAssertEqual(store.pinned(in: store.spaces[0].id).map(\.displayTitle), ["Example", "Org"])
        XCTAssertEqual(store.favorites(in: store.profiles[0].id).map(\.displayTitle), ["Fav"])
        let status = try await host.bridgeCore!.status()
        XCTAssertEqual(status["outbox"]?.int, 1, "only the desktop's own command (made here) is in the outbox; the phone sent nothing of its own")
    }

    func testAPinMadeOnThePhoneBecomesACommandOnceAndIsIdempotent() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        let space = store.spaces[0]
        let node = try XCTUnwrap(store.addPin(url: URL(string: "https://phone.example/")!, title: "From phone", in: space.id, origin: .share))
        bridge.storeChanged(ChangeRecord(kind: .add, ids: [node.id], origin: .share))
        await bridge.run()
        let view = try await host.bridgeCore!.viewJSON()
        let nodes = view["state"]?["nodes"]?.array ?? []
        let created = try XCTUnwrap(nodes.first { $0["id"]?.string == node.id.uuidString })
        XCTAssertEqual(created["content"]?["url"]?.string, "https://phone.example/")
        XCTAssertEqual(created["parent"]?.string, "space-1", "under the Space the desktop named")
        let outbox = try await host.bridgeCore!.outboxNext(max: 10)
        let ours = (outbox["envelopes"]?.array ?? []).filter { $0["commandId"]?.string == node.id.uuidString }
        XCTAssertEqual(ours.count, 1, "the Share pin is a command whose id is the pin's id (SPEC 6.6a)")
        // running again, and again after a restart of the bridge, sends nothing more
        await bridge.run()
        // a new process reads the file the first one wrote
        let reopened = TabStore(snapshot: try JSONDecoder.crescent.decode(ModelSnapshot.self, from: try JSONEncoder.crescent.encode(store.snapshot)))
        let second = SyncBridge(store: reopened, engine: host)
        await second.run()
        let after = try await host.bridgeCore!.outboxNext(max: 20)
        XCTAssertEqual((after["envelopes"]?.array ?? []).count, (outbox["envelopes"]?.array ?? []).count)
        XCTAssertEqual(reopened.pinned(in: space.id).filter { $0.id == node.id }.count, 1)
    }

    func testAChangeMadeBeforeACrashIsSentByTheNextPass() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        // the person pins a page; the app is killed before the bridge ran (the tab model's file was saved, the core never heard)
        let node = try XCTUnwrap(store.addPin(url: URL(string: "https://lost.example/")!, title: "Lost?", in: store.spaces[0].id))
        let reopened = TabStore(snapshot: try JSONDecoder.crescent.decode(ModelSnapshot.self, from: try JSONEncoder.crescent.encode(store.snapshot)))
        let restarted = SyncBridge(store: reopened, engine: host)    // a new process: the file holds the tabs and the agreement together
        await restarted.run()
        let view = try await host.bridgeCore!.viewJSON()
        XCTAssertTrue((view["state"]?["nodes"]?.array ?? []).contains { $0["id"]?.string == node.id.uuidString }, "the pin reached the core")
    }

    func testRenamesMovesAndRemovalsGoToTheCoreAndTheDesktopsChangesComeBack() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        let space = store.spaces[0]
        let pins = store.pinned(in: space.id)
        store.rename(pins[0].id, to: "Renamed on phone")
        store.remove(pins[1].id)
        await bridge.run()
        var nodes = try await host.bridgeCore!.viewJSON()["state"]?["nodes"]?.array ?? []
        XCTAssertEqual(nodes.first { $0["id"]?.string == "pin-100" }?["content"]?["title"]?.string, "Renamed on phone")
        XCTAssertEqual(nodes.first { $0["id"]?.string == "pin-200" }?["parent"]?.string, "trash", "a pin removed on the phone is in the Trash, not deleted")
        // and the desktop adds a pin and renames the Space
        try await desktopMakes([["op": "node.create", "id": "pin-300", "type": "pin", "parent": "space-1", "pos": "k", "content": ["url": "https://new.example/", "title": "New"]],
                                ["op": "node.setMeta", "id": "space-1", "meta": ["name": "Home base", "icon": "house.fill", "theme": "aurora"]]], in: host)
        await bridge.run()
        XCTAssertEqual(store.spaces[0].name, "Home base")
        XCTAssertEqual(store.pinned(in: store.spaces[0].id).map(\.displayTitle), ["Renamed on phone", "New"])
        nodes = try await host.bridgeCore!.viewJSON()["state"]?["nodes"]?.array ?? []
        XCTAssertEqual(nodes.first { $0["id"]?.string == "pin-200" }?["parent"]?.string, "trash", "the removal was not undone")
    }

    func testAPhoneWithPinsOfItsOwnKeepsThemAndSendsThemInsteadOfAdoptingTheDesktopsTree() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let mine = try XCTUnwrap(store.addPin(url: URL(string: "https://mine.example/")!, title: "Mine", in: store.spaces[0].id))
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        XCTAssertEqual(Set(store.profiles.map(\.name)), ["Personal"], "two Profiles both called Personal: the phone's own and the desktop's")
        XCTAssertEqual(store.profiles.count, 2)
        XCTAssertNotNil(store.node(mine.id), "nothing the person made is dropped")
        let nodes = try await host.bridgeCore!.viewJSON()["state"]?["nodes"]?.array ?? []
        XCTAssertTrue(nodes.contains { $0["id"]?.string == mine.id.uuidString }, "and it is sent")
    }

    func testNothingHappensWhileUnpaired() async throws {
        let host = try await makeHost()
        host.isPaired = false
        let store = TabStore()
        let before = store.snapshot
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        XCTAssertEqual(store.snapshot, before)
        XCTAssertEqual(bridge.passes, 0)
    }
}
