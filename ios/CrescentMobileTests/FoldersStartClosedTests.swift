import CrescentCore
import XCTest
@testable import Crescent

/// Every folder is closed when the app opens, whether it was made here or came from the Hub, and open or closed is only how this phone shows the list: it is not in the
/// saved model, not a change that is announced, and never a command for the Hub (owner, 2026-12-11).
@MainActor
final class FoldersStartClosedTests: XCTestCase {
    private func url(_ name: String) -> URL { URL(string: "https://example.com/\(name)")! }

    func testAFolderMadeHereOrByTheHubIsClosedAndOpeningItIsOnlyThisSessions() throws {
        let store = TabStore(snapshot: TabStore.freshSnapshot())
        let space = store.spaces[0]
        let outer = try XCTUnwrap(store.createFolder(named: "Outer", in: space.id))
        let inner = try XCTUnwrap(store.createFolder(named: "Inner", in: space.id, parentID: outer.id))
        XCTAssertFalse(store.isFolderOpen(outer.id))
        XCTAssertFalse(store.isFolderOpen(inner.id))

        var announced = 0
        store.onChange = { _ in announced += 1 }
        let revision = store.revision
        let nodes = store.nodes
        store.setFolderOpen(outer.id, true)
        XCTAssertTrue(store.isFolderOpen(outer.id))
        XCTAssertFalse(store.isFolderOpen(inner.id), "opening a folder does not open the folders in it")
        store.setFolderOpen(outer.id, false)
        store.setFolderOpen(inner.id, true)
        XCTAssertEqual(announced, 0, "not a change of the model: nothing hears of it (persistence, sync, extensions)")
        XCTAssertEqual(store.revision, revision)
        XCTAssertEqual(store.nodes, nodes, "no node changes")

        // a new launch: the saved model has no memory of what was open
        store.setFolderOpen(outer.id, true)
        let saved = try JSONEncoder.crescent.encode(store.snapshot)
        let text = String(decoding: saved, as: UTF8.self)
        XCTAssertFalse(text.localizedCaseInsensitiveContains("collapsed"))
        XCTAssertFalse(text.localizedCaseInsensitiveContains("expanded"))
        XCTAssertFalse(text.localizedCaseInsensitiveContains("open"))
        let relaunched = TabStore(snapshot: try JSONDecoder.crescent.decode(ModelSnapshot.self, from: saved))
        XCTAssertEqual(relaunched.nodes.filter { $0.kind == .folder }.count, 2)
        XCTAssertTrue(relaunched.nodes.filter { $0.kind == .folder }.allSatisfy { !relaunched.isFolderOpen($0.id) }, "a cold launch shows every folder closed")
    }

    func testAModelSavedByAnOlderAppWithAnOpenOrClosedFolderStillLoadsClosed() throws {
        let store = TabStore(snapshot: TabStore.freshSnapshot())
        let folder = try XCTUnwrap(store.createFolder(named: "Reading", in: store.spaces[0].id))
        var json = try XCTUnwrap(JSONSerialization.jsonObject(with: JSONEncoder.crescent.encode(store.snapshot)) as? [String: Any])
        var nodes = try XCTUnwrap(json["nodes"] as? [[String: Any]])
        for index in nodes.indices { nodes[index]["isCollapsed"] = false }            // (what the earlier app saved for a folder it showed open)
        json["nodes"] = nodes
        let old = try JSONSerialization.data(withJSONObject: json)
        let relaunched = TabStore(snapshot: try JSONDecoder.crescent.decode(ModelSnapshot.self, from: old))
        XCTAssertEqual(relaunched.node(folder.id)?.title, "Reading")
        XCTAssertFalse(relaunched.isFolderOpen(folder.id))
    }

    // MARK: The Hub

    private final class Host: BridgeHost {
        var isPaired = true
        let bridgeCore: SyncCore?
        let bridgeVault: String?
        init(core: SyncCore, vault: String) { bridgeCore = core; bridgeVault = vault }
    }

    private func desktop(_ ops: [JSON], _ host: Host) async throws {
        let made = try await host.bridgeCore!.command(["actor": ["type": "sync", "name": "desktop"], "ops": .array(ops)])
        XCTAssertTrue(made.isOK, made.text)
    }

    private func outboxCount(_ host: Host) async throws -> Int {
        let outbox = try await host.bridgeCore!.outboxNext(max: 100)
        return (outbox["envelopes"]?.array ?? []).count
    }

    func testFoldersFromTheHubArriveClosedAndOpeningOrClosingOneSendsNothing() async throws {
        let crypto = CryptoProvider()
        let key = crypto.generateSoftwareKey()
        let core = try await SyncCore.open(crypto: crypto, store: SQLiteStore(inMemory: MemorySealer()))
        _ = try await core.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
        let made = try await core.createVault()
        let host = Host(core: core, vault: try XCTUnwrap(made["vault"]?.string))
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        let seen = ChangeLog()
        store.onChange = { change in seen.records.append(change); bridge.storeChanged(change) }

        try await desktop([
            ["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
            ["op": "node.create", "id": "space-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Home", "icon": "house.fill", "theme": "aurora"]],
            ["op": "node.create", "id": "fold-1", "type": "folder", "parent": "space-1", "pos": "i", "meta": ["name": "Reading"]],
            ["op": "node.create", "id": "pin-1", "type": "pin", "parent": "fold-1", "pos": "i", "content": ["url": "https://example.com/a", "title": "A"]],
        ], host)
        await bridge.run()
        XCTAssertNil(bridge.lastError)
        let space = try XCTUnwrap(store.spaces.first)
        let reading = try XCTUnwrap(store.pinned(in: space.id).first { $0.kind == .folder })
        XCTAssertEqual(store.children(of: reading.id).map(\.title), ["A"])
        XCTAssertFalse(store.isFolderOpen(reading.id), "a folder that came from the Hub is closed")

        let before = try await outboxCount(host)
        let viewBefore = try await core.viewJSON()
        let announcedBefore = seen.records.count
        store.setFolderOpen(reading.id, true)
        await bridge.run()
        store.setFolderOpen(reading.id, false)
        await bridge.run()
        let afterCount = try await outboxCount(host)
        XCTAssertEqual(afterCount, before, "opening and closing a folder queues no command")
        XCTAssertEqual(seen.records.count, announcedBefore, "and announces no change")
        let viewAfter = try await core.viewJSON()
        XCTAssertEqual(viewAfter["state"]?["nodes"]?.array?.count, viewBefore["state"]?["nodes"]?.array?.count)

        // a folder that arrives while the app is running is closed too, and another folder's state is as it was
        store.setFolderOpen(reading.id, true)
        try await desktop([["op": "node.create", "id": "fold-2", "type": "folder", "parent": "space-1", "pos": "j", "meta": ["name": "Later"]]], host)
        await bridge.run()
        let later = try XCTUnwrap(store.pinned(in: space.id).first { $0.title == "Later" })
        XCTAssertFalse(store.isFolderOpen(later.id), "a folder synced in while the app runs arrives closed")
        XCTAssertTrue(store.isFolderOpen(reading.id), "what the person opened this session stays open")
    }

    private final class ChangeLog { var records: [ChangeRecord] = [] }
}
