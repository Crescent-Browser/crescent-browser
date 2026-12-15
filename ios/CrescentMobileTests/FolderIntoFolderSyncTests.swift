import CrescentCore
import XCTest
@testable import Crescent

/// A folder dropped on another folder in the sidebar becomes its subfolder, with everything in it, and goes to the Hub as one move (the owner asked, 2026-12-02: does
/// dragging a folder with tabs into another folder work, and does it reach the computer?). The Hub here is the real core's reducer, which refuses a move that would make a cycle.
@MainActor
final class FolderIntoFolderSyncTests: XCTestCase {
    private func makeCore() async throws -> SyncCore {
        let crypto = CryptoProvider()
        let key = crypto.generateSoftwareKey()
        let core = try await SyncCore.open(crypto: crypto, store: SQLiteStore(inMemory: MemorySealer()))
        _ = try await core.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
        let made = try await core.createVault()
        XCTAssertTrue(made.isOK, made.text)
        return core
    }

    private func positions(_ view: JSON) -> [String: String] {
        var result: [String: String] = [:]
        for node in view["state"]?["nodes"]?.array ?? [] { if let id = node["id"]?.string, let pos = node["pos"]?.string { result[id] = pos } }
        return result
    }

    private func ops(_ plan: TreePlanner.Plan) -> [JSON] { plan.commands.flatMap { $0["ops"]?.array ?? [] } }

    func testAFolderDroppedOnAnotherTakesItsContentsAlongAndReachesTheHubAsOneMove() async throws {
        let store = TabStore()
        let space = try XCTUnwrap(store.spaces.first)
        let reading = try XCTUnwrap(store.createFolder(named: "Reading", in: space.id))
        let archive = try XCTUnwrap(store.createFolder(named: "Archive", in: space.id))
        let birds = try XCTUnwrap(store.createFolder(named: "Birds", in: space.id))
        XCTAssertTrue(store.move(birds.id, to: Placement(section: .pinned, spaceID: space.id, parentID: reading.id, index: nil)))
        let pages = try ["one", "two"].map { name -> Node in
            let pin = try XCTUnwrap(store.addPin(url: URL(string: "https://example.com/\(name)")!, title: name, in: space.id))
            XCTAssertTrue(store.move(pin.id, to: Placement(section: .pinned, spaceID: space.id, parentID: name == "one" ? reading.id : birds.id, index: nil)))
            return pin
        }

        // the Hub has what the phone had
        var map = SyncIDMap()
        let core = try await makeCore()
        let before = store.syncedTree(map: &map)
        let first = TreePlanner.plan(local: before, baseline: SyncedTree(), remote: SyncedTree(), positions: [:])
        for command in first.commands { let made = try await core.command(command); XCTAssertTrue(made.isOK, made.text) }
        let view0 = try await core.viewJSON()
        let base = SyncedTree(view: view0)

        // the person carries Reading onto Archive
        let resolution = SidebarDrop.resolve(reading.id, onto: archive.id, zone: .onto, in: store)
        XCTAssertTrue(SidebarDrop.apply(resolution, dragged: reading.id, in: store))
        XCTAssertEqual(store.node(reading.id)?.parentID, archive.id, "a subfolder of Archive")
        XCTAssertEqual(store.node(birds.id)?.parentID, reading.id, "its own subfolder still inside it")
        XCTAssertEqual(pages.map { store.node($0.id)?.parentID }, [reading.id, birds.id], "and the pages in them")

        let after = store.syncedTree(map: &map)
        let plan = TreePlanner.plan(local: after, baseline: base, remote: base, positions: positions(view0))
        let all = ops(plan)
        let readingID = try XCTUnwrap(after.entities.values.first { $0.name == "Reading" }?.id)
        let archiveID = try XCTUnwrap(after.entities.values.first { $0.name == "Archive" }?.id)
        XCTAssertEqual(all.count, 1, "one operation and no other: what is inside a folder goes with it (\(plan.commands.map(\.text)))")
        XCTAssertEqual(all.first?["op"]?.string, "node.move")
        XCTAssertEqual(all.first?["id"]?.string, readingID, "the folder that was carried")
        XCTAssertEqual(all.first?["parent"]?.string, archiveID, "into the folder it was dropped on")
        for command in plan.commands { let made = try await core.command(command); XCTAssertTrue(made.isOK, made.text) }

        let remote = SyncedTree(view: try await core.viewJSON())
        func id(_ name: String) throws -> String { try XCTUnwrap(remote.entities.values.first { $0.name == name || $0.title == name }?.id, name) }
        XCTAssertEqual(remote.entities[try id("Reading")]?.parent, try id("Archive"), "on the Hub, Reading is in Archive")
        XCTAssertEqual(remote.entities[try id("Birds")]?.parent, try id("Reading"))
        XCTAssertEqual(remote.entities[try id("one")]?.parent, try id("Reading"))
        XCTAssertEqual(remote.entities[try id("two")]?.parent, try id("Birds"))
    }

    func testAFolderCannotBeDroppedOnOneOfItsOwnSubfolders() throws {
        let store = TabStore()
        let space = try XCTUnwrap(store.spaces.first)
        let outer = try XCTUnwrap(store.createFolder(named: "Outer", in: space.id))
        let inner = try XCTUnwrap(store.createFolder(named: "Inner", in: space.id))
        XCTAssertTrue(store.move(inner.id, to: Placement(section: .pinned, spaceID: space.id, parentID: outer.id, index: nil)))
        XCTAssertEqual(SidebarDrop.resolve(outer.id, onto: inner.id, zone: .onto, in: store).action, .none, "a folder does not go inside what it holds")
    }
}
