import CrescentCore
import XCTest
@testable import Crescent

/// More cases for `TreePlanner` and the id map, each one a way the bridge once lost or duplicated something.
final class TreePlannerCasesTests: XCTestCase {
    private func tree(_ entities: [SyncedEntity]) -> SyncedTree {
        var t = SyncedTree()
        for e in entities { t.add(e) }
        return t
    }
    private func profile(_ id: String, _ name: String = "P") -> SyncedEntity { SyncedEntity(id: id, kind: .profile, parent: "root", name: name) }
    private func space(_ id: String, in profile: String, _ name: String = "S") -> SyncedEntity { SyncedEntity(id: id, kind: .space, parent: profile, name: name, icon: "house.fill", theme: "aurora") }
    private func folder(_ id: String, in parent: String, _ name: String = "F") -> SyncedEntity { SyncedEntity(id: id, kind: .folder, parent: parent, name: name) }
    private func pin(_ id: String, in parent: String, _ title: String = "T", _ url: String? = nil) -> SyncedEntity {
        SyncedEntity(id: id, kind: .pin, parent: parent, url: url ?? "https://example.com/\(id)", title: title)
    }
    private func ops(_ plan: TreePlanner.Plan) -> [JSON] { plan.commands.flatMap { $0["ops"]?.array ?? [] } }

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
        var r: [String: String] = [:]
        for n in view["state"]?["nodes"]?.array ?? [] { if let id = n["id"]?.string, let pos = n["pos"]?.string { r[id] = pos } }
        return r
    }

    // MARK: Size

    func testCommandsAreCutByBytesAsWellAsByOperations() {
        var entities = [profile("p"), space("s", in: "p")]
        for index in 0..<30 { entities.append(pin("big\(index)", in: "s", "Big", "https://big.example/\(index)/" + String(repeating: "a", count: 7_800))) }
        let plan = TreePlanner.plan(local: tree(entities), baseline: SyncedTree(), remote: SyncedTree(), positions: [:])
        XCTAssertGreaterThan(plan.commands.count, 2, "about 240 KB of pins cannot be one command")
        for command in plan.commands { XCTAssertLessThanOrEqual(command.text.utf8.count, 100_000, "each command fits under the 128 KiB limit with room for the envelope") }
        XCTAssertEqual(ops(plan).count, 32, "and nothing is dropped")
    }

    // MARK: Keys

    func testAHundredAndTwentyOneNewPinsInOneGapGetKeysInOrderAndReadBackInOrder() async throws {
        let core = try await makeCore()
        var entities = [profile("p"), space("s", in: "p")]
        for index in 0..<125 { entities.append(pin("pin\(String(format: "%03d", index))", in: "s")) }
        let local = tree(entities)
        let plan = TreePlanner.plan(local: local, baseline: SyncedTree(), remote: SyncedTree(), positions: [:])
        XCTAssertTrue(plan.exhausted.isEmpty, "keys are spread over the gap, not appended one after another until they run out")
        for command in plan.commands { let made = try await core.command(command); XCTAssertTrue(made.isOK, made.text) }
        let remote = SyncedTree(view: try await core.viewJSON())
        XCTAssertEqual(remote.order["s"], local.order["s"])
    }

    func testTwoNeighboursWithTheSameKeyAskForAReindexInsteadOfPlacingAfterBoth() {
        let base = tree([profile("p"), space("s", in: "p"), pin("a", in: "s"), pin("b", in: "s")])
        let local = tree([profile("p"), space("s", in: "p"), pin("a", in: "s"), pin("x", in: "s"), pin("b", in: "s")])
        let plan = TreePlanner.plan(local: local, baseline: base, remote: base, positions: ["p": "i", "s": "i", "a": "m", "b": "m"])
        XCTAssertEqual(plan.exhausted, ["s"])
    }

    func testAPinTheDesktopMovedAwayIsNeitherMovedBackNorUsedAsAKeyBound() {
        let base = tree([profile("p"), space("s", in: "p"), folder("f", in: "s"), pin("a", in: "s"), pin("b", in: "s")])
        // the desktop moved b into the folder; the phone (which has not heard yet) adds x between a and b
        let remote = tree([profile("p"), space("s", in: "p"), folder("f", in: "s"), pin("b", in: "f"), pin("a", in: "s")])
        let local = tree([profile("p"), space("s", in: "p"), folder("f", in: "s"), pin("a", in: "s"), pin("x", in: "s"), pin("b", in: "s")])
        // b's key (in the folder) lies just above a's: if it bounded x, x would have to fit between "m" and "n"
        let plan = TreePlanner.plan(local: local, baseline: base, remote: remote, positions: ["p": "i", "s": "i", "f": "g", "a": "m", "b": "n"])
        XCTAssertFalse(ops(plan).contains { $0["op"]?.string == "node.move" && $0["id"]?.string == "b" }, "b is the desktop's move to make, not ours to undo")
        let create = ops(plan).first { $0["op"]?.string == "node.create" && $0["id"]?.string == "x" }
        XCTAssertGreaterThan(create?["pos"]?.string ?? "", "n", "x goes after a, bounded only by siblings the Hub shows in this parent (b is in the folder)")
    }

    func testMovesRunInAnOrderTheReducerAcceptsAndTheNestingReadsBack() async throws {
        let core = try await makeCore()
        let start = tree([profile("p"), space("s", in: "p"), folder("a", in: "s", "A"), folder("b", in: "a", "B"), pin("x", in: "b")])
        let first = TreePlanner.plan(local: start, baseline: SyncedTree(), remote: SyncedTree(), positions: [:])
        for command in first.commands { _ = try await core.command(command) }
        let view0 = try await core.viewJSON()
        let base = SyncedTree(view: view0)
        // the person takes B out of A and puts A inside B
        let local = tree([profile("p"), space("s", in: "p"), folder("b", in: "s", "B"), folder("a", in: "b", "A"), pin("x", in: "b")])
        let plan = TreePlanner.plan(local: local, baseline: base, remote: base, positions: positions(view0))
        for command in plan.commands { let made = try await core.command(command); XCTAssertTrue(made.isOK, made.text) }
        let remote = SyncedTree(view: try await core.viewJSON())
        XCTAssertEqual(remote.entities["b"]?.parent, "s")
        XCTAssertEqual(remote.entities["a"]?.parent, "b", "the intended nesting arrived (a move that would make a cycle is refused by the reducer)")
        XCTAssertEqual(remote.entities["x"]?.parent, "b")
    }

    // MARK: What the Hub has that the phone's tree does not show

    func testAPageTheHubHoldsAsATabIsMovedBackIntoPlaceNotCreatedAgain() {
        let view: JSON = ["state": ["nodes": [
            ["id": "p", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "P"]],
            ["id": "s", "type": "space", "parent": "p", "pos": "i", "meta": ["name": "S", "icon": "house.fill", "theme": "aurora"]],
            ["id": "x", "type": "tab", "parent": "today:s", "pos": "i", "content": ["url": "https://example.com/x", "title": "T"]],
        ]]]
        let remote = SyncedTree(view: view)
        XCTAssertNil(remote.entities["x"], "a tab is not in the phone's tree")
        let local = tree([profile("p"), space("s", in: "p"), pin("x", in: "s")])
        let plan = TreePlanner.plan(local: local, baseline: remote, remote: remote, positions: positions(view), hub: HubIndex(view: view))
        let kinds = ops(plan).map { $0["op"]?.string ?? "" }
        XCTAssertEqual(kinds, ["node.move"], "pinning it again is a move that keeps the page's identity (a second create of that id is ignored)")
    }

    func testAPinTheHubKeepsInsideOneOfItsSplitsIsLeftAlone() {
        let view: JSON = ["state": ["nodes": [
            ["id": "p", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "P"]],
            ["id": "s", "type": "space", "parent": "p", "pos": "i", "meta": ["name": "S", "icon": "house.fill", "theme": "aurora"]],
            ["id": "sp", "type": "split", "parent": "s", "pos": "i", "layout": [:]],
            ["id": "x", "type": "pin", "parent": "sp", "pos": "i", "content": ["url": "https://example.com/x", "title": "T"]],
        ]]]
        let remote = SyncedTree(view: view)
        let local = tree([profile("p"), space("s", in: "p"), pin("x", in: "s")])
        let plan = TreePlanner.plan(local: local, baseline: SyncedTree(), remote: remote, positions: positions(view), hub: HubIndex(view: view))
        XCTAssertTrue(plan.isEmpty, "not created and not moved out of the desktop's split: \(plan.commands.map(\.text))")
        XCTAssertEqual(HubIndex(view: view).place(of: "x"), .inSplit)
    }

    func testPagesInASplitHereAreNotDeletedOnTheHub() {
        let base = tree([profile("p"), space("s", in: "p"), pin("a", in: "s"), pin("b", in: "s")])
        let local = tree([profile("p"), space("s", in: "p")])      // a and b are panes of a split on the phone: not in the tree, still here
        let plan = TreePlanner.plan(local: local, baseline: base, remote: base, positions: ["p": "i", "s": "i", "a": "i", "b": "j"], retained: ["a", "b"])
        XCTAssertTrue(plan.isEmpty, "\(plan.commands.map(\.text))")
        let without = TreePlanner.plan(local: local, baseline: base, remote: base, positions: ["p": "i", "s": "i", "a": "i", "b": "j"])
        XCTAssertEqual(ops(without).filter { $0["op"]?.string == "node.trash" }.count, 2, "(and they are deleted when they really are gone)")
    }

    /// The desktop filed a pin into a folder; the phone kept that pin in a split of its own, so the folder shows empty there. Deleting the folder on the phone must not take the pin
    /// with it (the Hub's trash takes a node's subtree): it is moved out first.
    func testDeletingAFolderThatHoldsAPhoneSplitsPinMovesThePinOutFirst() throws {
        let base = tree([profile("p"), space("s", in: "p"), folder("f", in: "s"), pin("a", in: "f"), pin("b", in: "s")])
        let local = tree([profile("p"), space("s", in: "p")])          // the folder is gone; a and b are panes of a split here
        let positions = ["p": "i", "s": "i", "f": "i", "a": "i", "b": "j"]
        let plan = TreePlanner.plan(local: local, baseline: base, remote: base, positions: positions, retained: ["a", "b"])
        let list = ops(plan)
        let move = try XCTUnwrap(list.firstIndex { $0["op"]?.string == "node.move" && $0["id"]?.string == "a" }, "the pin is moved out: \(plan.commands.map(\.text))")
        let trash = try XCTUnwrap(list.firstIndex { $0["op"]?.string == "node.trash" && $0["id"]?.string == "f" }, "the folder is trashed")
        XCTAssertLessThan(move, trash, "first")
        XCTAssertEqual(list[move]["parent"]?.string, "s", "to what held the folder")
        XCTAssertNil(list.first { $0["id"]?.string == "b" }, "a pin that was never under it is left alone")
        XCTAssertNil(list.first { $0["op"]?.string == "node.trash" && $0["id"]?.string == "a" }, "and the pin is not trashed itself")
        // a folder inside the folder: its pin too
        let nested = tree([profile("p"), space("s", in: "p"), folder("f", in: "s"), folder("g", in: "f"), pin("a", in: "g")])
        let deep = TreePlanner.plan(local: tree([profile("p"), space("s", in: "p")]), baseline: nested, remote: nested,
                                    positions: ["p": "i", "s": "i", "f": "i", "g": "i", "a": "i"], retained: ["a"])
        let deepOps = ops(deep)
        XCTAssertEqual(deepOps.filter { $0["op"]?.string == "node.move" }.compactMap { $0["id"]?.string }, ["a"], "from two folders down")
        XCTAssertEqual(deepOps.filter { $0["op"]?.string == "node.trash" }.compactMap { $0["id"]?.string }, ["f"], "(the top folder alone is trashed)")
    }

    func testDeletingAProfileTrashesItAloneNotItsFavoritesToo() {
        let base = tree([profile("p"), space("s", in: "p"), pin("a", in: "s"), pin("fav", in: "fav:p")])
        let local = tree([profile("q")])
        let plan = TreePlanner.plan(local: local, baseline: base, remote: base, positions: ["p": "i", "s": "i", "a": "i", "fav": "i"])
        let trashed = ops(plan).filter { $0["op"]?.string == "node.trash" }.compactMap { $0["id"]?.string }
        XCTAssertEqual(trashed, ["p"], "the Favorites go with their Profile, so restoring it brings them back")
    }

    func testNewPinsUnderAFolderThatIsGoneAreHeldNotSent() {
        let base = tree([profile("p"), space("s", in: "p"), folder("f", in: "s")])
        let remote = tree([profile("p"), space("s", in: "p")])              // the desktop trashed the folder
        let local = tree([profile("p"), space("s", in: "p"), folder("f", in: "s"), pin("x", in: "f")])
        let plan = TreePlanner.plan(local: local, baseline: base, remote: remote, positions: ["p": "i", "s": "i"])
        XCTAssertTrue(plan.held)
        XCTAssertFalse(ops(plan).contains { $0["op"]?.string == "node.create" }, "a create under a folder in the Trash would be hidden there")
    }

    // MARK: Who did it

    func testAScriptsOrAnImportsChangesCarryTheirOwnActor() {
        let base = tree([profile("p"), space("s", in: "p"), pin("a", in: "s", "Old"), pin("b", in: "s", "Old")])
        var local = base
        local.entities["a"]?.title = "By a script"
        local.entities["b"]?.title = "By the person"
        let plan = TreePlanner.plan(local: local, baseline: base, remote: base, positions: ["p": "i", "s": "i", "a": "i", "b": "j"], origins: ["a": .script])
        XCTAssertEqual(plan.commands.count, 2, "one command per actor")
        let actors = plan.commands.compactMap { $0["actor"]?["type"]?.string }
        XCTAssertEqual(Set(actors), ["script", "user"])
        let scripted = plan.commands.first { $0["actor"]?["type"]?.string == "script" }
        XCTAssertEqual(scripted?["ops"]?.array?.first?["id"]?.string, "a")
    }

    // MARK: Ids

    func testWireIdsThatDifferOnlyInCaseGetTwoLocalIds() {
        var map = SyncIDMap()
        let upper = map.local(for: "AAAAAAAA-0000-0000-0000-000000000001")
        let lower = map.local(for: "aaaaaaaa-0000-0000-0000-000000000001")
        XCTAssertNotEqual(upper, lower, "two Spaces the desktop named apart stay two Spaces here")
        XCTAssertEqual(map.sync(for: upper), "AAAAAAAA-0000-0000-0000-000000000001")
        XCTAssertEqual(map.sync(for: lower), "aaaaaaaa-0000-0000-0000-000000000001")
        XCTAssertEqual(map.local(for: "AAAAAAAA-0000-0000-0000-000000000001"), upper, "and each stays the same")
    }

    func testAWireIdThatSpellsAnotherNodesDerivedUUIDDoesNotCollideWithIt() {
        var map = SyncIDMap()
        let derived = map.local(for: "pin-1", vault: "v")
        let spelled = map.local(for: derived.uuidString, vault: "v")        // another node whose id is that UUID's text
        XCTAssertNotEqual(spelled, derived)
        XCTAssertEqual(map.sync(for: derived), "pin-1")
        XCTAssertEqual(map.sync(for: spelled), derived.uuidString)
    }

    func testBindingMakesTheLocalNodeTheWireNodeAndForgetsWhatEitherWasTiedTo() {
        var map = SyncIDMap()
        let born = UUID()
        XCTAssertEqual(map.sync(for: born), born.uuidString)
        map.bind(local: born, sync: "prof-1")
        XCTAssertEqual(map.local(for: "prof-1"), born)
        XCTAssertEqual(map.sync(for: born), "prof-1")
        XCTAssertNil(map.toLocal[born.uuidString], "its old name is free")
    }

    func testAnAcceptedChangeTheViewDoesNotShowIsNotPlannedAgainWhileTheNodeIsUnchanged() {
        let base = tree([profile("p"), space("s", in: "p"), pin("a", in: "s", "Old")])
        var local = base
        local.entities["a"]?.title = "New"
        let tried = local.entities["a"]
        let positions = ["p": "i", "s": "i", "a": "i"]
        XCTAssertFalse(TreePlanner.plan(local: local, baseline: base, remote: base, positions: positions).isEmpty)
        XCTAssertTrue(TreePlanner.plan(local: local, baseline: base, remote: base, positions: positions, refused: ["a": tried!]).isEmpty, "not again, and again")
        local.entities["a"]?.title = "Newer"
        XCTAssertFalse(TreePlanner.plan(local: local, baseline: base, remote: base, positions: positions, refused: ["a": tried!]).isEmpty, "but a new change is sent")
    }

    func testSiblingsTheHubAlreadyShowsInThisOrderNeedNoMovesWhenAPassIsRepeated() {
        let base = tree([profile("p"), space("s", in: "p"), pin("a", in: "s"), pin("b", in: "s"), pin("c", in: "s")])
        let local = tree([profile("p"), space("s", in: "p"), pin("c", in: "s"), pin("a", in: "s"), pin("b", in: "s")])       // the person moved c to the front
        let remote = local                                                                                                  // and a pass that was cut off had already made the move
        let plan = TreePlanner.plan(local: local, baseline: base, remote: remote, positions: ["p": "i", "s": "i", "c": "g", "a": "i", "b": "j"])
        XCTAssertTrue(plan.isEmpty, "\(plan.commands.map(\.text))")
    }

    func testAPlaceInsideAProfileInTheTrashIsTrashed() {
        let view: JSON = ["state": ["nodes": [
            ["id": "p", "type": "profile", "parent": "trash", "pos": "i", "meta": ["name": "P"]],
            ["id": "x", "type": "pin", "parent": "fav:p", "pos": "i", "content": ["url": "https://example.com/x", "title": "T"]],
        ]]]
        XCTAssertEqual(HubIndex(view: view).place(of: "x"), .trashed, "a Favorite of a Profile in the Trash is in the Trash")
    }

    @MainActor func testBackoffDoublesFromTwoSecondsToAtMostFiveMinutes() {
        XCTAssertEqual(SyncEngine.backoff(afterFailures: 1), 2)
        XCTAssertEqual(SyncEngine.backoff(afterFailures: 2), 4)
        XCTAssertEqual(SyncEngine.backoff(afterFailures: 5), 32)
        XCTAssertEqual(SyncEngine.backoff(afterFailures: 9), 300)
        XCTAssertEqual(SyncEngine.backoff(afterFailures: 50), 300)
    }
}
