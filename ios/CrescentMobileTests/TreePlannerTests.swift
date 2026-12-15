import CrescentCore
import XCTest
@testable import Crescent

/// `TreePlanner`: the commands that bring the Hub's tree up to what the phone has, checked against a real core (the commands are applied and the
/// resulting view read back) and, for the rules about keys and conflicts, against hand-made trees.
final class TreePlannerTests: XCTestCase {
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

    /// A core with a vault of its own (the founder), to apply commands to and read back.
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

    @discardableResult
    private func apply(_ plan: TreePlanner.Plan, to core: SyncCore, file: StaticString = #filePath, line: UInt = #line) async throws -> JSON {
        for command in plan.commands {
            let made = try await core.command(command)
            XCTAssertTrue(made.isOK, made.text, file: file, line: line)
        }
        return try await core.viewJSON()
    }

    // MARK: Against a real core

    func testRevivingATodayIDAsASleepingPinKeepsContentInTheRealCore() async throws {
        let core = try await makeCore()
        let setup: [JSON] = [
            ["op": "node.create", "id": "p", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
            ["op": "node.create", "id": "s", "type": "space", "parent": "p", "pos": "i", "meta": ["name": "Reading"]],
            ["op": "node.create", "id": "page", "type": "tab", "parent": "today:s", "pos": "i",
             "content": ["url": "https://example.com/old", "title": "Old", "icon": "book"]]
        ]
        let created = try await core.command(["actor": ["type": "user"], "ops": .array(setup)])
        XCTAssertTrue(created.isOK, created.text)
        let before = try await core.viewJSON()
        let baseline = SyncedTree(view: before)
        let until: Int64 = 1_800_000_000_000
        var sleeping = pin("page", in: "s", "New", "https://example.com/new")
        sleeping.snooze = until
        var local = baseline
        local.add(sleeping)
        let plan = TreePlanner.plan(local: local, baseline: baseline, remote: baseline,
                                    positions: positions(before), hub: HubIndex(view: before))
        let after = try await apply(plan, to: core)
        let matches = (after["state"]?["nodes"]?.array ?? []).filter { $0["id"]?.string == "page" }
        XCTAssertEqual(matches.count, 1)
        let node = try XCTUnwrap(matches.first)
        XCTAssertEqual(node["parent"]?.string, "s")
        XCTAssertEqual(node["type"]?.string, "pin")
        XCTAssertEqual(node["content"]?["snooze"]?.int, until)
        XCTAssertEqual(node["content"]?["url"]?.string, "https://example.com/new")
        XCTAssertEqual(node["content"]?["icon"]?.string, "book")
        let confirmed = SyncedTree(view: after)
        XCTAssertTrue(TreePlanner.plan(local: local, baseline: confirmed, remote: confirmed,
                                      positions: positions(after), hub: HubIndex(view: after)).isEmpty)
    }

    func testANewTreeIsCreatedParentsFirstAndReadsBackInOrder() async throws {
        let core = try await makeCore()
        let local = tree([profile("prof"), space("home", in: "prof"), space("work", in: "prof", "Work"),
                          folder("docs", in: "home"), pin("a", in: "home"), pin("b", in: "docs"), pin("c", in: "docs"), pin("fav1", in: "fav:prof")])
        let plan = TreePlanner.plan(local: local, baseline: SyncedTree(), remote: SyncedTree(), positions: [:])
        XCTAssertFalse(plan.commands.isEmpty); XCTAssertTrue(plan.exhausted.isEmpty)
        let view = try await apply(plan, to: core)
        let remote = SyncedTree(view: view)
        XCTAssertEqual(remote.entities, local.entities, "every node and its fields")
        XCTAssertEqual(remote.order, local.order, "and the order of every list")
    }

    func testRenamesReordersMovesAndRemovalsAreMinimalAndRoundTrip() async throws {
        let core = try await makeCore()
        let start = tree([profile("prof"), space("home", in: "prof"), folder("docs", in: "home"),
                          pin("a", in: "home"), pin("b", in: "home"), pin("c", in: "home"), pin("d", in: "home"), pin("gone", in: "docs")])
        let plan0 = TreePlanner.plan(local: start, baseline: SyncedTree(), remote: SyncedTree(), positions: [:])
        let view0 = try await apply(plan0, to: core)
        let base = SyncedTree(view: view0)

        // the person: renames b, moves d to the front, moves c into the folder, deletes "gone", renames the space
        var local = base
        local.entities["b"]?.title = "B renamed"
        local.entities["home"]?.name = "Home renamed"
        local.order["home"] = ["d", "a", "b", "docs"]
        local.order["docs"] = ["gone", "c"]; local.entities["c"]?.parent = "docs"
        local.order["docs"] = ["c"]; local.entities["gone"] = nil
        let plan = TreePlanner.plan(local: local, baseline: base, remote: base, positions: positions(view0))
        let ops = plan.commands.flatMap { $0["ops"]?.array ?? [] }
        XCTAssertEqual(ops.filter { $0["op"]?.string == "node.setContent" }.count, 1)
        XCTAssertEqual(ops.filter { $0["op"]?.string == "node.setMeta" }.count, 1)
        XCTAssertEqual(ops.filter { $0["op"]?.string == "node.trash" }.count, 1)
        XCTAssertEqual(ops.filter { $0["op"]?.string == "node.move" }.count, 3, "d to the front, the folder to the end and c into the folder; a and b keep their keys")
        let view = try await apply(plan, to: core)
        let remote = SyncedTree(view: view)
        XCTAssertEqual(remote.order["home"], ["d", "a", "b", "docs"])
        XCTAssertEqual(remote.order["docs"], ["c"])
        XCTAssertEqual(remote.entities["b"]?.title, "B renamed")
        XCTAssertEqual(remote.entities["home"]?.name, "Home renamed")
        XCTAssertNil(remote.entities["gone"], "a trashed pin is not in the tree the phone shows")
        // and nothing more to say
        let again = TreePlanner.plan(local: local, baseline: local, remote: remote, positions: positions(view))
        XCTAssertTrue(again.isEmpty, "a tree that agrees plans nothing: \(again.commands.map(\.text))")
    }

    func testDeletingAFolderTrashesOnlyTheFolder() {
        let base = tree([profile("p"), space("s", in: "p"), folder("f", in: "s"), pin("x", in: "f"), pin("y", in: "f"), pin("keep", in: "s")])
        let local = tree([profile("p"), space("s", in: "p"), pin("keep", in: "s")])
        let plan = TreePlanner.plan(local: local, baseline: base, remote: base, positions: ["p": "i", "s": "i", "keep": "m"])
        let trashed = plan.commands.flatMap { $0["ops"]?.array ?? [] }.filter { $0["op"]?.string == "node.trash" }.compactMap { $0["id"]?.string }
        XCTAssertEqual(trashed, ["f"], "the pins inside go with the folder")
    }

    // MARK: Conflicts and keys

    func testAChangeTheDesktopMadeIsNotOverwrittenByAnOldCopy() {
        let base = tree([profile("p"), space("s", in: "p"), pin("x", in: "s", "Old title"), pin("y", in: "s", "Y")])
        var remote = base; remote.entities["x"]?.title = "Desktop renamed it"
        var local = base; local.entities["y"]?.title = "Phone renamed y"
        let plan = TreePlanner.plan(local: local, baseline: base, remote: remote, positions: ["p": "i", "s": "i", "x": "i", "y": "j"])
        let ops = plan.commands.flatMap { $0["ops"]?.array ?? [] }
        XCTAssertEqual(ops.compactMap { $0["id"]?.string }, ["y"], "only what the phone changed is sent")
    }

    /// The tab model lags the Hub until the next pass: that must never be read as the person undoing what the desktop did.
    func testWhatTheDesktopReorderedOrMovedIsNotRevertedByAnUntouchedPhone() {
        let base = tree([profile("p"), space("s", in: "p"), folder("f", in: "s"), pin("a", in: "s"), pin("b", in: "s"), pin("c", in: "s")])
        var remote = tree([profile("p"), space("s", in: "p"), folder("f", in: "s"), pin("c", in: "s"), pin("a", in: "s"), pin("b", in: "s")])   // reordered
        remote.entities["a"]?.parent = "f"                                                                                                           // and a moved
        remote.order["s"] = ["c", "b", "f"]; remote.order["f"] = ["a"]
        let plan = TreePlanner.plan(local: base, baseline: base, remote: remote, positions: ["p": "i", "s": "i", "f": "h", "c": "i", "a": "j", "b": "k"])
        XCTAssertTrue(plan.isEmpty, "the phone changed nothing: \(plan.commands.map(\.text))")
    }

    func testWhatThePersonReorderedIsSentEvenWhenTheDesktopChangedOtherThingsMeanwhile() {
        let base = tree([profile("p"), space("s", in: "p"), pin("a", in: "s"), pin("b", in: "s"), pin("c", in: "s")])
        var remote = base; remote.entities["a"]?.title = "Desktop renamed a"
        var local = base; local.order["s"] = ["c", "a", "b"]
        let plan = TreePlanner.plan(local: local, baseline: base, remote: remote, positions: ["p": "i", "s": "i", "a": "i", "b": "j", "c": "k"], suffix: { "wxyz" })
        let ops = plan.commands.flatMap { $0["ops"]?.array ?? [] }
        XCTAssertEqual(ops.map { $0["op"]?.string }, ["node.move"], "one move: c to the front")
        XCTAssertEqual(ops.first?["id"]?.string, "c")
        XCTAssertLessThan(ops.first?["pos"]?.string ?? "z", "i", "before a")
    }

    func testAPinMadeInTheShareSheetIsItsOwnCommandWithItsOwnId() {
        let base = tree([profile("p"), space("s", in: "p")])
        let id = "6F1D0C3A-0000-4000-8000-000000000001"
        let local = tree([profile("p"), space("s", in: "p"), pin(id, in: "s", "Shared")])
        let plan = TreePlanner.plan(local: local, baseline: base, remote: base, positions: [:], shareCreated: [id])
        let shared = plan.commands.first { $0["id"]?.string == id }
        XCTAssertNotNil(shared)
        XCTAssertEqual(shared?["cause"]?.string, id)
        XCTAssertEqual(shared?["actor"]?["name"]?.string, "share-extension")
        XCTAssertEqual(shared?["ops"]?[0]?["id"]?.string, id, "the node id is the command id (SPEC 6.6a)")
    }

    func testNewPinsGoAfterTheLastKeyAndExhaustedGapsAreReported() {
        let base = tree([profile("p"), space("s", in: "p"), pin("a", in: "s"), pin("b", in: "s")])
        let local = tree([profile("p"), space("s", in: "p"), pin("a", in: "s"), pin("b", in: "s"), pin("c", in: "s")])
        let plan = TreePlanner.plan(local: local, baseline: base, remote: base, positions: ["p": "i", "s": "i", "a": "i", "b": "j"], suffix: { "abcd" })
        let create = plan.commands.flatMap { $0["ops"]?.array ?? [] }.first { $0["op"]?.string == "node.create" }
        XCTAssertGreaterThan(create?["pos"]?.string ?? "", "j", "after the last sibling")
        // two keys with no room between them (the vectors' own case): the parent is reported, nothing is planned
        let crowded = tree([profile("p"), space("s", in: "p"), pin("a", in: "s"), pin("n", in: "s"), pin("b", in: "s")])
        let tight = TreePlanner.plan(local: crowded, baseline: base, remote: tree([profile("p"), space("s", in: "p"), pin("a", in: "s"), pin("b", in: "s")]),
                                     positions: ["p": "i", "s": "i", "a": "i.aaaa", "b": "i.bbbb"], suffix: { "abcd" })
        XCTAssertEqual(tight.exhausted, ["s"])
        XCTAssertTrue(tight.commands.isEmpty)
    }

    func testLongestIncreasingRunKeepsTheMostNodesInPlace() {
        XCTAssertEqual(TreePlanner.longestIncreasing([]), [])
        XCTAssertEqual(TreePlanner.longestIncreasing([0, 1, 2, 3]), [0, 1, 2, 3])
        XCTAssertEqual(TreePlanner.longestIncreasing([3, 0, 1, 2]).count, 3)
        XCTAssertEqual(TreePlanner.longestIncreasing([2, 1, 0]).count, 1)
        XCTAssertEqual(TreePlanner.longestIncreasing([1, 5, 2, 3, 4]).map { [1, 5, 2, 3, 4][$0] }, [1, 2, 3, 4])
    }

    func testTheRemoteTreeHidesWhatThePhoneDoesNotShow() async throws {
        let core = try await makeCore()
        let ops: [JSON] = [
            ["op": "node.create", "id": "prof", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "P"]],
            ["op": "node.create", "id": "home", "type": "space", "parent": "prof", "pos": "i", "meta": ["name": "H"]],
            ["op": "node.create", "id": "t1", "type": "tab", "parent": "today:home", "pos": "i", "content": ["url": "https://example.com/t", "title": "Tab"]],
            ["op": "node.create", "id": "p1", "type": "pin", "parent": "home", "pos": "k", "content": ["url": "https://example.com/p", "title": "P"]],
            ["op": "node.create", "id": "trashed", "type": "pin", "parent": "home", "pos": "l", "content": ["url": "https://example.com/x", "title": "X"]],
            ["op": "node.trash", "id": "trashed"],
        ]
        for op in ops {
            let made = try await core.command(["actor": ["type": "user"], "ops": [op]])
            XCTAssertTrue(made.isOK, "\(op.text): \(made.text)")
        }
        // a split holds two pins; one command makes all three (a split with fewer than two members dissolves)
        let split = try await core.command(["actor": ["type": "user"], "ops": [
            ["op": "node.create", "id": "sp", "type": "split", "parent": "home", "pos": "m",
             "layout": ["orientation": "horizontal", "children": ["a", "b"], "ratios": [5000, 5000], "focus": "a"]],
            ["op": "node.create", "id": "a", "type": "pin", "parent": "sp", "pos": "i", "content": ["url": "https://example.com/a", "title": "A"]],
            ["op": "node.create", "id": "b", "type": "pin", "parent": "sp", "pos": "j", "content": ["url": "https://example.com/b", "title": "B"]],
        ]])
        XCTAssertTrue(split.isOK, split.text)
        let nodes = try await core.viewJSON()["state"]?["nodes"]?.array ?? []
        XCTAssertEqual(nodes.first { $0["id"]?.string == "a" }?["parent"]?.string, "sp", "the pins really are inside the split")
        let remote = SyncedTree(view: try await core.viewJSON())
        XCTAssertEqual(Set(remote.entities.keys), ["prof", "home", "p1"], "tabs, splits and their pages, and the Trash are not part of what the phone shows")
    }
}
