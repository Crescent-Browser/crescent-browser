import CrescentCore
import XCTest
@testable import Crescent

/// The cases a review of the sync bridge found by running it: each one used to lose or duplicate something on the Hub or on the phone. They run
/// the real `TabStore`, the real planner, `SyncBridge` and a real core (a vault of its own stands for the Hub's state: what the desktop changes is
/// a command on it, and what the person changes in the tab model must show up in its view).
@MainActor
final class SyncBridgeSafetyTests: XCTestCase {
    @MainActor
    final class Host: BridgeHost {
        var isPaired = true
        var core: SyncCore
        var vault: String
        var accesses = 0
        /// Runs when the bridge asks for the core; the bridge asks once to start a pass and once more just before it applies the Hub's view,
        /// so the second ask is the middle of a pass.
        var onAccess: ((Int) -> Void)?
        var problems: [String?] = []
        var queuedCalls = 0
        var bridgeCore: SyncCore? { accesses += 1; onAccess?(accesses); return core }
        var bridgeVault: String? { vault }
        func bridgeReported(_ problem: String?) { problems.append(problem) }
        func bridgeQueued() async { queuedCalls += 1 }
        init(core: SyncCore, vault: String) { self.core = core; self.vault = vault }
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
        let made = try await host.core.command(["actor": ["type": "sync", "name": "desktop"], "ops": .array(ops)])
        XCTAssertTrue(made.isOK, made.text)
    }

    private func hubNodes(_ host: Host) async throws -> [JSON] { try await host.core.viewJSON()["state"]?["nodes"]?.array ?? [] }
    private func hubNode(_ id: String, _ host: Host) async throws -> JSON? { try await hubNodes(host).first { $0["id"]?.string == id } }

    private let desktopTree: [JSON] = [
        ["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
        ["op": "node.create", "id": "space-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Home", "icon": "house.fill", "theme": "aurora"]],
        ["op": "node.create", "id": "pin-100", "type": "pin", "parent": "space-1", "pos": "i", "content": ["url": "https://example.com/", "title": "Example"]],
        ["op": "node.create", "id": "pin-200", "type": "pin", "parent": "space-1", "pos": "j", "content": ["url": "https://example.org/", "title": "Org"]],
    ]

    /// What a file on disk would hold: the snapshot goes through the same JSON the app writes.
    private func relaunch(_ store: TabStore) throws -> TabStore {
        let data = try JSONEncoder.crescent.encode(store.snapshot)
        return TabStore(snapshot: try JSONDecoder.crescent.decode(ModelSnapshot.self, from: data))
    }

    // MARK: Crashes and refusals

    func testACrashBeforeTheModelFileIsWrittenCannotTurnADesktopPinIntoADeletion() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        let generationOne = try JSONEncoder.crescent.encode(store.snapshot)       // the file after the first pass: tabs and agreement together
        XCTAssertNotNil(store.snapshot.sync?.baseline.entities["pin-200"])
        try await desktopMakes([["op": "node.create", "id": "pin-300", "type": "pin", "parent": "space-1", "pos": "k", "content": ["url": "https://new.example/", "title": "New"]]], in: host)
        await bridge.run()
        XCTAssertTrue(store.pinned(in: store.spaces[0].id).contains { $0.displayTitle == "New" })
        // the app dies before that second generation is written: the next launch reads the first, whole
        let relaunched = TabStore(snapshot: try JSONDecoder.crescent.decode(ModelSnapshot.self, from: generationOne))
        let second = SyncBridge(store: relaunched, engine: host)
        await second.run()
        let node = try await hubNode("pin-300", host)
        XCTAssertEqual(node?["parent"]?.string, "space-1", "the desktop's pin is still pinned on the Hub: the phone did not read its own old file as a deletion")
        XCTAssertTrue(relaunched.pinned(in: relaunched.spaces[0].id).contains { $0.displayTitle == "New" }, "and it comes back to the tabs")
    }

    func testARefusedBatchIsKeptAndSentLaterNotTakenForTheDesktopDeletingIt() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        let space = store.spaces[0]
        var added: [UUID] = []
        for index in 0..<19 {
            let url = URL(string: "https://big.example/\(index)/" + String(repeating: "a", count: 7_800))!
            added.append(try XCTUnwrap(store.addPin(url: url, title: "Big \(index)", in: space.id)).id)
        }
        // one command far over the limit: the core refuses it
        let oldLimit = TreePlanner.maxBytes
        TreePlanner.maxBytes = 50_000_000
        TreePlanner.maxOps = 256
        await bridge.run()
        TreePlanner.maxBytes = oldLimit
        TreePlanner.maxOps = 200
        XCTAssertNotNil(bridge.lastError, "the refusal is reported")
        XCTAssertNotNil(host.problems.compactMap { $0 }.last, "and reaches the Sync screen")
        let afterRefusal = try await hubNodes(host)
        XCTAssertFalse(afterRefusal.contains { $0["id"]?.string == added[0].uuidString }, "nothing of the batch reached the Hub")
        XCTAssertEqual(added.filter { store.node($0) != nil }.count, 19, "and nothing was lost here")
        // a second pass (the limits right again) is not told the pins were deleted: it sends them, in commands that fit
        await bridge.run()
        XCTAssertNil(bridge.lastError)
        let after = try await hubNodes(host)
        XCTAssertEqual(added.filter { id in after.contains { $0["id"]?.string == id.uuidString && $0["parent"]?.string == "space-1" } }.count, 19)
        XCTAssertEqual(added.filter { store.node($0) != nil }.count, 19)
    }

    func testBigBatchesAreCutByBytesSoTheyAreNotRefused() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        var added: [UUID] = []
        for index in 0..<19 {
            let url = URL(string: "https://big.example/\(index)/" + String(repeating: "b", count: 7_800))!
            added.append(try XCTUnwrap(store.addPin(url: url, title: "Big \(index)", in: store.spaces[0].id)).id)
        }
        await bridge.run()
        XCTAssertNil(bridge.lastError)
        let nodes = try await hubNodes(host)
        XCTAssertEqual(added.filter { id in nodes.contains { $0["id"]?.string == id.uuidString } }.count, 19, "all of them reached the Hub")
        await bridge.run()
        XCTAssertEqual(added.filter { store.node($0) != nil }.count, 19, "and a second pass keeps them")
        XCTAssertGreaterThan(host.queuedCalls, 0, "the screen's count of what waits is refreshed when commands are made")
    }

    // MARK: Edits during a pass

    func testAnEditMadeWhileAPassWaitsOnTheCoreIsNotOverwrittenAndIsSent() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        let pin = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first { $0.displayTitle == "Example" })
        host.accesses = 0
        var added: Node?
        host.onAccess = { [unowned store] count in
            // the second ask is just before the Hub's view is applied: the person renames a pin and pins a page, in the middle of the pass
            guard count == 2 else { return }
            store.rename(pin.id, to: "Renamed mid-pass")
            added = store.addPin(url: URL(string: "https://mid.example/")!, title: "Mid", in: store.spaces[0].id)
        }
        await bridge.run()
        host.onAccess = nil
        XCTAssertEqual(store.node(pin.id)?.displayTitle, "Renamed mid-pass", "the Hub's older title did not overwrite it")
        let mid = try XCTUnwrap(added)
        XCTAssertNotNil(store.node(mid.id), "and the new pin was not read as a deletion")
        let renamed = try await hubNode("pin-100", host)
        XCTAssertEqual(renamed?["content"]?["title"]?.string, "Renamed mid-pass", "the next attempt sent it")
        let created = try await hubNode(mid.id.uuidString, host)
        XCTAssertEqual(created?["parent"]?.string, "space-1")
    }

    // MARK: Splits

    func testMakingASplitFromSyncedPinsKeepsBothPagesHereAndOnTheHub() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        let pins = store.pinned(in: store.spaces[0].id)
        XCTAssertEqual(pins.count, 2)
        let split = try XCTUnwrap(store.makeSplit(pins.map(\.id)))
        bridge.storeChanged(ChangeRecord(kind: .split, ids: [split.id] + pins.map(\.id), origin: .user))
        await bridge.run()
        XCTAssertNil(bridge.lastError)
        XCTAssertEqual(store.children(of: split.id).count, 2, "both panes are still in the split")
        for id in ["pin-100", "pin-200"] {
            let node = try await hubNode(id, host)
            XCTAssertEqual(node?["parent"]?.string, "space-1", "\(id) is not in the Trash: a split is the phone's own and is not a deletion")
        }
        await bridge.run()
        XCTAssertEqual(store.children(of: split.id).count, 2)
    }

    // MARK: Pairing

    func testTheFirstPairingKeepsAnOpenTodayTabInTheProfileAndSpaceItAdopts() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://reading.example/"), title: "Reading", in: store.spaces[0].id))
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        XCTAssertEqual(store.profiles.map(\.name), ["Personal"])
        XCTAssertEqual(store.spaces.map(\.name), ["Home"])
        let kept = try XCTUnwrap(store.node(tab.id), "the open page is still open")
        XCTAssertEqual(kept.section, .today)
        XCTAssertNotNil(store.space(try XCTUnwrap(kept.spaceID)), "in a Space that exists")
        XCTAssertEqual(store.pinned(in: store.spaces[0].id).map(\.displayTitle), ["Example", "Org"], "next to the desktop's pins")
        let nodes = try await hubNodes(host)
        XCTAssertFalse(nodes.contains { $0["id"]?.string == store.spaces[0].id.uuidString }, "the phone did not publish its starter Space beside the desktop's")
    }

    func testNothingIsPublishedBeforeTheBootstrapIsIn() async throws {
        // a phone that has been approved and has not yet fetched the Hub's state has an empty view (and the core says so)
        let pending = try await PairedPhone.make(bootstrap: false)
        let hostTwo = Host(core: pending.phone, vault: pending.vault)
        let storeTwo = TabStore()
        let bridgeTwo = SyncBridge(store: storeTwo, engine: hostTwo)
        let waiting = try await pending.phone.status()
        XCTAssertEqual(waiting["needsBootstrap"]?.bool, true)
        let sealedBefore = storeTwo.snapshot
        await bridgeTwo.run()
        XCTAssertEqual(bridgeTwo.passes, 0, "no pass ran")
        XCTAssertEqual(storeTwo.snapshot, sealedBefore, "the tab model was not touched")
        let outbox = try await pending.phone.status()
        XCTAssertEqual(outbox["outbox"]?.int, 0, "and nothing of the starter tree was queued")
        try await pending.bootstrap()
        await bridgeTwo.run()
        XCTAssertEqual(bridgeTwo.passes, 1, "once the state is in, the pass runs")
    }

    func testDisconnectingAndPairingAgainDoesNotDeleteTheTabsTheOldVaultHad() async throws {
        let first = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: first)
        try await desktopMakes(desktopTree, in: first)
        await bridge.run()
        let mine = store.pinned(in: store.spaces[0].id).map(\.id)
        XCTAssertEqual(mine.count, 2)
        // the phone is disconnected and paired with another desktop: a new core database and a new vault, the same bridge
        let second = try await makeHost()
        first.core = second.core
        first.vault = second.vault
        await bridge.run()
        XCTAssertEqual(mine.filter { store.node($0) != nil }.count, 2, "the tabs stay on the phone, as the disconnect screen says")
        let nodes = try await hubNodes(first)
        XCTAssertTrue(nodes.contains { $0["content"]?["url"]?.string == "https://example.com/" }, "and they are shared with the new desktop, not deleted")
    }

    // MARK: A Profile with no Space

    /// The desktop deletes a Profile's last Space (it keeps the Profile with none). The phone needs somewhere to open pages in that Profile, so it keeps a Space of its own, but that Space is not the Hub's:
    /// it is never sent (it would be a new Space on every computer, which the desktop's own rule never makes of an empty Profile), through two passes and a restart.
    func testAProfileTheDesktopLeftWithNoSpaceStaysWithNoneOnTheHub() async throws {
        let host = try await makeHost()
        var store = TabStore()
        var bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        func liveSpaces() async throws -> [JSON] { try await hubNodes(host).filter { $0["type"]?.string == "space" && $0["parent"]?.string == "prof-1" } }
        let before = try await liveSpaces()
        XCTAssertEqual(before.count, 1)
        // Delete Space, as the last one: the Space (with its pins) goes to the Trash, the Profile stays
        try await desktopMakes([["op": "node.trash", "id": "space-1"]], in: host)
        await bridge.run()
        await bridge.run()
        let profile = try XCTUnwrap(store.profiles.first)
        let local = store.spaces(in: profile.id)
        XCTAssertEqual(local.count, 1, "the phone has a place to open pages in the Profile")
        XCTAssertTrue(local[0].standIn, "and it is its own stand-in, not the Hub's")
        var live = try await liveSpaces()
        XCTAssertTrue(live.isEmpty, "the Hub still has no Space in the Profile after two passes: the stand-in was not sent")
        let madeUp = try await hubNode("home-prof-1", host)
        XCTAssertNil(madeUp, "and no Home was made up")
        // a restart: the stand-in comes back from the file as a stand-in, and the next passes still send nothing of it
        store = try relaunch(store)
        bridge = SyncBridge(store: store, engine: host)
        XCTAssertEqual(store.spaces(in: profile.id).map(\.standIn), [true], "the file keeps what it is")
        await bridge.run()
        await bridge.run()
        live = try await liveSpaces()
        XCTAssertTrue(live.isEmpty, "after a restart the Hub still has none")
        XCTAssertEqual(store.spaces(in: profile.id).count, 1, "and the phone did not make a second one")
        // an open page in it is a Today tab: not a pin, and nothing is sent for it either
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://today.example/"), title: "Today", in: local[0].id))
        bridge.storeChanged(ChangeRecord(kind: .add, ids: [tab.id], origin: .user))
        await bridge.run()
        live = try await liveSpaces()
        XCTAssertTrue(live.isEmpty, "a Today tab in it does not make a Space on the Hub")
        // the person pins a page in it: now it is theirs, a Space of the Profile, and it is sent (once)
        store.pin(tab.id)
        bridge.storeChanged(ChangeRecord(kind: .pin, ids: [tab.id], origin: .user))
        await bridge.run()
        await bridge.run()
        live = try await liveSpaces()
        XCTAssertEqual(live.count, 1, "a pin in it makes it a Space of the Profile, once")
        XCTAssertFalse(store.spaces(in: profile.id)[0].standIn)
    }

    /// A phone that pairs for the first time to a Profile the desktop emptied: the Space it was born with is only its own place to open pages. Three passes and a restart, and the Hub still has no Space in the Profile.
    func testAFreshPhonePairedToAnEmptiedProfileDoesNotMakeASpaceOnTheHub() async throws {
        let host = try await makeHost()
        var store = TabStore()
        var bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes([["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]]], in: host)
        func liveSpaces() async throws -> [JSON] { try await hubNodes(host).filter { $0["type"]?.string == "space" } }
        for _ in 0..<3 { await bridge.run() }
        var spaces = try await liveSpaces()
        XCTAssertTrue(spaces.isEmpty, "the Hub still has no Space after three passes")
        XCTAssertEqual(store.profiles.count, 1)
        XCTAssertEqual(store.spaces.count, 1, "the phone has a place to open pages in")
        XCTAssertTrue(store.spaces[0].standIn, "which is its own stand-in")
        store = try relaunch(store)
        bridge = SyncBridge(store: store, engine: host)
        for _ in 0..<2 { await bridge.run() }
        spaces = try await liveSpaces()
        XCTAssertTrue(spaces.isEmpty, "and after a restart")
        XCTAssertEqual(store.spaces.count, 1)
    }

    /// The Home an older desktop made up for a Profile with no Space ("home-<profile>") is not a Space: a fresh phone's born-with Space is not bound to it and the phone does not make a Space of it. A Home somebody
    /// renamed (or put a pin in) is a Space like any other, and is bound.
    func testAPristineLegacyHomeIsNeitherBoundNorMadeASpaceOnAFreshPhone() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        let bornWith = try XCTUnwrap(store.spaces.first).id
        try await desktopMakes([
            ["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
            ["op": "node.create", "id": "home-prof-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Home"]]], in: host)
        for _ in 0..<3 { await bridge.run() }
        XCTAssertEqual(store.spaces.map(\.id), [bornWith], "the phone has only its own Space: the Home was not made one")
        XCTAssertTrue(try XCTUnwrap(store.spaces.first).standIn, "which is a stand-in, never sent")
        let spaces = try await hubNodes(host).filter { $0["type"]?.string == "space" }
        XCTAssertEqual(spaces.compactMap { $0["id"]?.string }, ["home-prof-1"], "and the Hub has only the Home it had")
    }

    func testARenamedLegacyHomeIsASpaceAndIsBound() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes([
            ["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
            ["op": "node.create", "id": "home-prof-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Reading"]]], in: host)
        for _ in 0..<2 { await bridge.run() }
        XCTAssertEqual(store.spaces.map(\.name), ["Reading"], "a Home somebody renamed is the Profile's Space")
        let spaces = try await hubNodes(host).filter { $0["type"]?.string == "space" }
        XCTAssertEqual(spaces.count, 1, "and nothing was added beside it")
    }

    /// A phone already bound to a legacy Home keeps tracking it when it becomes pristine (its pin deleted): a later desktop deletion of the Home is a normal deletion, and the phone does not bring the Space back out of the Trash.
    func testAHomeThePhoneIsBoundToStaysTrackedAndItsDeletionIsNotUndone() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes([
            ["op": "node.create", "id": "prof-1", "type": "profile", "parent": "root", "pos": "i", "meta": ["name": "Personal"]],
            ["op": "node.create", "id": "home-prof-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Home"]],
            ["op": "node.create", "id": "pin-1", "type": "pin", "parent": "home-prof-1", "pos": "i", "content": ["url": "https://example.org/", "title": "Example"]]], in: host)
        await bridge.run()
        XCTAssertNotNil(store.syncCheckpoint.baseline.entities["home-prof-1"], "the phone is bound to the Home while it holds a pin")
        try await desktopMakes([["op": "node.trash", "id": "pin-1"]], in: host)
        await bridge.run()
        XCTAssertNotNil(store.syncCheckpoint.baseline.entities["home-prof-1"], "it goes on tracking the Home when it is pristine: it is bound")
        try await desktopMakes([["op": "node.trash", "id": "home-prof-1"]], in: host)
        for _ in 0..<3 { await bridge.run() }
        let after = try await hubNode("home-prof-1", host)
        XCTAssertEqual(after?["parent"]?.string, "trash", "the Home the desktop deleted stays in the Trash: the phone does not restore it")
        XCTAssertEqual(store.spaces(in: try XCTUnwrap(store.profiles.first).id).filter { $0.name == "Home" && !$0.standIn }.count <= 1, true)
        let live = try await hubNodes(host).filter { $0["type"]?.string == "space" && $0["parent"]?.string == "prof-1" }
        XCTAssertTrue(live.isEmpty, "and no Space of the Profile is live on the Hub")
    }

    /// Edit Space → Save with nothing changed does not make a stand-in the person's: it still is not sent. A real change of the name, the look or the icon does.
    func testSavingAStandInUnchangedKeepsItOutOfSyncAndARealChangeDoesNot() async throws {
        let store = TabStore()
        let profile = try XCTUnwrap(store.profiles.first)
        let id = try XCTUnwrap(store.spaces(in: profile.id).first).id
        store.markStandIn(id)
        let space = try XCTUnwrap(store.space(id))
        store.updateSpace(id, name: space.name, themeID: space.themeID, symbol: space.symbol)
        XCTAssertTrue(try XCTUnwrap(store.space(id)).standIn, "saved with nothing changed: still a stand-in")
        store.updateSpace(id, name: space.name)
        XCTAssertTrue(try XCTUnwrap(store.space(id)).standIn, "the same name again changes nothing")
        for change in 0..<3 {
            let fresh = TabStore()
            let sid = try XCTUnwrap(fresh.spaces.first).id
            fresh.markStandIn(sid)
            switch change {
            case 0: fresh.updateSpace(sid, name: "Reading")
            case 1: fresh.updateSpace(sid, themeID: SpaceTheme.all.first { $0.id != space.themeID }?.id ?? "solar-flare")
            default: fresh.updateSpace(sid, symbol: "star.fill")
            }
            XCTAssertFalse(try XCTUnwrap(fresh.space(sid)).standIn, "a real change of the name, the look or the icon makes it the person's (\(change))")
        }
    }

    func testAnOldFileWithoutTheStandInFlagStillReads() throws {
        let p = Profile(id: UUID(), name: "Personal")
        let space = Space(id: UUID(), profileID: p.id, name: "Home", themeID: "aurora", symbol: "house.fill")
        var json = try JSONSerialization.jsonObject(with: JSONEncoder.crescent.encode(space)) as! [String: Any]
        json.removeValue(forKey: "standIn")
        let decoded = try JSONDecoder.crescent.decode(Space.self, from: JSONSerialization.data(withJSONObject: json))
        XCTAssertEqual(decoded, space)
        XCTAssertFalse(decoded.standIn)
    }

    // MARK: Moves

    func testASpaceTheDesktopMovesToAnotherProfileDoesNotCrashAndKeepsItsPages() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree + [["op": "node.create", "id": "space-3", "type": "space", "parent": "prof-1", "pos": "j", "meta": ["name": "Extra", "icon": "star.fill", "theme": "aurora"]],
                                              ["op": "node.create", "id": "prof-2", "type": "profile", "parent": "root", "pos": "j", "meta": ["name": "Work"]],
                                              ["op": "node.create", "id": "space-2", "type": "space", "parent": "prof-2", "pos": "i", "meta": ["name": "Desk", "icon": "briefcase.fill", "theme": "tidepool"]]], in: host)
        await bridge.run()
        let homeID = try XCTUnwrap(store.spaces.first { $0.name == "Home" }).id
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://today.example/"), title: "Today", in: homeID))
        bridge.storeChanged(ChangeRecord(kind: .add, ids: [tab.id], origin: .user))
        await bridge.run()
        try await desktopMakes([["op": "node.move", "id": "space-1", "parent": "prof-2", "pos": "n"]], in: host)
        await bridge.run()
        XCTAssertNil(bridge.lastError)
        XCTAssertEqual(store.profiles.map(\.name), ["Personal", "Work"])
        let work = try XCTUnwrap(store.profiles.first { $0.name == "Work" })
        let moved = try XCTUnwrap(store.spaces.first { $0.name == "Home" })
        XCTAssertEqual(moved.profileID, work.id, "the Space is under the Profile the desktop put it in")
        XCTAssertEqual(store.spaces.filter { $0.name == "Home" }.count, 1, "once")
        XCTAssertEqual(store.pinned(in: moved.id).map(\.displayTitle), ["Example", "Org"])
        XCTAssertEqual(store.node(tab.id)?.profileID, work.id, "an open tab goes with its Space")
    }

    func testPinningAPageAgainAfterUnpinningItIsAMoveNotASecondCreate() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        let pin = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first { $0.displayTitle == "Example" })
        store.unpin(pin.id)
        bridge.storeChanged(ChangeRecord(kind: .unpin, ids: [pin.id], origin: .user))
        await bridge.run()
        var node = try await hubNode("pin-100", host)
        XCTAssertEqual(node?["type"]?.string, "tab")
        XCTAssertEqual(node?["parent"]?.string, "today:space-1", "unpinning keeps the page's identity (SPEC 6.2)")
        store.pin(pin.id)
        bridge.storeChanged(ChangeRecord(kind: .pin, ids: [pin.id], origin: .user))
        await bridge.run()
        XCTAssertNil(bridge.lastError)
        node = try await hubNode("pin-100", host)
        XCTAssertEqual(node?["type"]?.string, "pin", "pinned again on the Hub, not left a tab")
        XCTAssertEqual(node?["parent"]?.string, "space-1")
    }

    func testAHundredAndTwentyOnePinsOnAnEmptyHubAreAllSentInOrder() async throws {
        let host = try await makeHost()
        let store = TabStore()
        var ids: [UUID] = []
        for index in 0..<125 { ids.append(try XCTUnwrap(store.addPin(url: URL(string: "https://many.example/\(index)")!, title: "Pin \(index)", in: store.spaces[0].id)).id) }
        let bridge = SyncBridge(store: store, engine: host)
        await bridge.run()
        XCTAssertNil(bridge.lastError)
        let nodes = try await hubNodes(host)
        let spaceID = store.spaces[0].id.uuidString
        let sent = nodes.filter { $0["parent"]?.string == spaceID }.sorted { ($0["pos"]?.string ?? "", $0["id"]?.string ?? "") < ($1["pos"]?.string ?? "", $1["id"]?.string ?? "") }
        XCTAssertEqual(sent.compactMap { $0["id"]?.string }, ids.map(\.uuidString), "all 125, in the phone's order")
    }

    // MARK: Folders gone from under the phone

    func testAPinMadeOfflineInAFolderTheDesktopTrashedMovesUpAndIsSent() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree + [["op": "node.create", "id": "fold-1", "type": "folder", "parent": "space-1", "pos": "k", "meta": ["name": "Docs"]]], in: host)
        await bridge.run()
        let folder = try XCTUnwrap(store.nodes.first { $0.kind == .folder })
        let pin = try XCTUnwrap(store.addPin(url: URL(string: "https://offline.example/")!, title: "Offline", in: store.spaces[0].id, parentID: folder.id))
        try await desktopMakes([["op": "node.trash", "id": "fold-1"]], in: host)
        await bridge.run()
        XCTAssertNil(store.node(folder.id), "the folder is gone, as the desktop wanted")
        let kept = try XCTUnwrap(store.node(pin.id), "the pin made while offline is not lost with it")
        XCTAssertNil(kept.parentID, "it moved up to the Space")
        let node = try await hubNode(pin.id.uuidString, host)
        XCTAssertEqual(node?["parent"]?.string, "space-1", "and was sent there")
    }

    // MARK: Names and fields

    func testACustomPinNameSurvivesTheHubConfirmingItAndADesktopRenameWins() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        let pin = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first { $0.displayTitle == "Example" })
        store.rename(pin.id, to: "My label")
        await bridge.run()
        XCTAssertEqual(store.node(pin.id)?.userTitle, "My label", "the person's own label is still the person's own")
        try await desktopMakes([["op": "node.setContent", "id": "pin-100", "content": ["url": "https://example.com/", "title": "Desktop label"]]], in: host)
        await bridge.run()
        XCTAssertEqual(store.node(pin.id)?.displayTitle, "Desktop label")
    }

    func testRenamingWhatTheDesktopStyledKeepsTheDesktopsOtherFields() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        var tree = desktopTree
        tree[1] = ["op": "node.create", "id": "space-1", "type": "space", "parent": "prof-1", "pos": "i", "meta": ["name": "Home", "icon": "house.fill", "theme": "a-theme-from-the-future"]]
        tree[2] = ["op": "node.create", "id": "pin-100", "type": "pin", "parent": "space-1", "pos": "i", "content": ["url": "https://example.com/", "title": "Example", "icon": "star"]]
        try await desktopMakes(tree, in: host)
        await bridge.run()
        let pin = try XCTUnwrap(store.pinned(in: store.spaces[0].id).first { $0.displayTitle == "Example" })
        store.rename(pin.id, to: "Renamed")
        store.updateSpace(store.spaces[0].id, name: "Renamed space")
        await bridge.run()
        let pinNode = try await hubNode("pin-100", host)
        XCTAssertEqual(pinNode?["content"]?["title"]?.string, "Renamed")
        XCTAssertEqual(pinNode?["content"]?["icon"]?.string, "star", "the pin's icon, which the phone cannot show, was not erased")
        let spaceNode = try await hubNode("space-1", host)
        XCTAssertEqual(spaceNode?["meta"]?["name"]?.string, "Renamed space")
        XCTAssertEqual(spaceNode?["meta"]?["theme"]?.string, "a-theme-from-the-future", "nor was a theme this app does not know replaced by its fallback")
    }

    // MARK: The Share sheet

    func testAShareCommandKeepsItsIdentityAcrossARestart() async throws {
        let host = try await makeHost()
        let store = TabStore()
        let bridge = SyncBridge(store: store, engine: host)
        try await desktopMakes(desktopTree, in: host)
        await bridge.run()
        // the Share pin is taken in and the app is killed before the bridge ran: the file has the pin and the note that it is a Share command
        let shared = try XCTUnwrap(store.addPin(url: URL(string: "https://shared.example/")!, title: "Shared", in: store.spaces[0].id, origin: .share))
        let relaunched = try relaunch(store)
        XCTAssertTrue(relaunched.syncCheckpoint.shareIDs.contains(shared.id.uuidString))
        let second = SyncBridge(store: relaunched, engine: host)
        await second.run()
        let outbox = try await host.core.outboxNext(max: 50)
        let mine = (outbox["envelopes"]?.array ?? []).filter { $0["commandId"]?.string == shared.id.uuidString }
        XCTAssertEqual(mine.count, 1, "the command's id is the pin's id (SPEC 6.6a), even after a restart")
        XCTAssertFalse(relaunched.syncCheckpoint.shareIDs.contains(shared.id.uuidString), "and it is no longer waiting")
    }

    func testAFileWrittenBeforeTheCheckpointExistedStillLoads() throws {
        var snapshot = TabStore.freshSnapshot()
        snapshot.sync = nil
        let data = try JSONEncoder.crescent.encode(snapshot)
        XCTAssertFalse(String(decoding: data, as: UTF8.self).contains("\"sync\""))
        let loaded = try JSONDecoder.crescent.decode(ModelSnapshot.self, from: data)
        XCTAssertNil(loaded.sync)
        XCTAssertTrue(TabStore(snapshot: loaded).syncCheckpoint.isEmpty)
    }
}

/// A desktop core, an in-process Hub and a phone core that has been approved by the desktop and has (or has not) bootstrapped, made through the
/// core's own pairing calls. `desktopMakes` and `sync` do what the desktop and the transport do, so a phone's outbox drains the way it does for real.
@MainActor
struct PairedPhone {
    let phone: SyncCore
    let vault: String
    private let desktop: SyncCore
    private let hub: SyncHub
    private let phoneID: String

    private static func callHub(_ hub: SyncHub, _ name: String, _ args: JSON) async throws -> JSON {
        let result = try await hub.call(name, args: args, now: 1_000_000)
        XCTAssertTrue(result.isOK, "\(name) \(result.text)")
        return result
    }

    /// Pulls the Hub's journal after `core`'s cursor and applies it (what a sync's pull does).
    private static func pull(_ core: SyncCore, _ id: String, _ hub: SyncHub) async throws {
        let status = try await core.status()
        let pulled = try await hub.call("pull", args: [.string(id), status["cursor"] ?? 0, 1000], now: 1_000_000)
        XCTAssertTrue(pulled.isOK, pulled.text)
        let applied = try await core.applyJournal(entries: JSON.object(["entries": pulled["entries"] ?? []]).text)
        XCTAssertTrue(applied.isOK, applied.text)
    }

    /// Sends a core's outbox to the Hub the way the transport does: each envelope, each answer back into the core.
    private static func send(_ core: SyncCore, _ hub: SyncHub) async throws {
        while true {
            let next = try await core.outboxNext(max: 10)
            let envelopes = next["envelopes"]?.array ?? []
            if envelopes.isEmpty { return }
            for envelope in envelopes {
                let answer = try await hub.call("append", args: [envelope], now: 1_000_000)
                _ = try await core.outboxResult(commandID: envelope["commandId"]!.string!, receipt: answer.text)
            }
        }
    }

    static func make(bootstrap: Bool) async throws -> PairedPhone {
        let dcrypto = CryptoProvider()
        let dkey = dcrypto.generateSoftwareKey()
        let desktop = try await SyncCore.open(crypto: dcrypto, store: SQLiteStore(inMemory: MemorySealer()))
        _ = try await desktop.setDeviceKey(handle: dkey.handle, publicKey: dkey.publicKey)
        let hub = try SyncHub(crypto: CryptoProvider(), store: SQLiteStore(inMemory: nil))
        let desktopID = try await desktop.status()["device"]!.string!
        let created = try await desktop.createVault()
        _ = try await callHub(hub, "createVault", [created["record"]!])
        let kit = try await desktop.createRecoveryKit()
        _ = try await callHub(hub, "appendMember", [kit["record"]!])
        try await pull(desktop, desktopID, hub)
        _ = try await desktop.confirmKitSaved()
        let vault = created["vault"]!.string!
        let (phone, phoneID) = try await pairNewPhone(desktop: desktop, hub: hub, bootstrap: bootstrap)
        return PairedPhone(phone: phone, vault: vault, desktop: desktop, hub: hub, phoneID: phoneID)
    }

    /// Another phone with its own key, approved by the same desktop in the same vault: this phone paired again after disconnecting.
    private static func pairNewPhone(desktop: SyncCore, hub: SyncHub, bootstrap: Bool) async throws -> (SyncCore, String) {
        let pcrypto = CryptoProvider()
        let pkey = pcrypto.generateSoftwareKey()
        let phone = try await SyncCore.open(crypto: pcrypto, store: SQLiteStore(inMemory: MemorySealer()))
        let set = try await phone.setDeviceKey(handle: pkey.handle, publicKey: pkey.publicKey)
        let begun = try await desktop.pairingBegin(options: ["routes": [["k": "bonjour"]], "now": 1_000_000])
        let made = try await phone.pairingMakeRequest(code: begun["url"]!.string!, deviceName: "Phone", platform: "ios")
        let requested = try await desktop.pairingRequest(made["request"]!.text, now: 1_000_100)
        let id = requested["pairingId"]!.string!
        let decided = try await desktop.pairingDecide(id: id, approve: true, now: 1_000_200)
        _ = try await callHub(hub, "appendMember", [decided["record"]!])
        _ = try await desktop.pairingPublish(id: id)
        _ = try await phone.pairingAccept(response: try await desktop.pairingStatus(id: id)["response"]!.text)
        let phoneID = set["device"]!.string!
        let desktopID = try await desktop.status()["device"]!.string!
        try await pull(desktop, desktopID, hub)
        if bootstrap {
            let boot = try await callHub(hub, "bootstrap", [.string(phoneID)])
            _ = try await phone.bootstrap(boot.text)
            try await pull(phone, phoneID, hub)
        }
        return (phone, phoneID)
    }

    /// The same phone paired again with the same desktop: a new core database, the same vault, nothing of the old outbox.
    func pairedAgain() async throws -> SyncCore {
        try await Self.pairNewPhone(desktop: desktop, hub: hub, bootstrap: true).0
    }

    /// What the desktop does: a command, sent to the Hub (and its own journal entry taken back).
    func desktopMakes(_ ops: [JSON]) async throws {
        let made = try await desktop.command(["actor": ["type": "user", "name": "desktop"], "ops": .array(ops)])
        XCTAssertTrue(made.isOK, made.text)
        try await Self.send(desktop, hub)
        let id = try await desktop.status()["device"]!.string!
        try await Self.pull(desktop, id, hub)
    }

    /// What the phone's sync does: pull, send the outbox, pull again (its own entries come back and leave the outbox).
    func sync(_ core: SyncCore, id: String? = nil) async throws {
        let deviceID = try await core.status()["device"]!.string!
        try await Self.pull(core, deviceID, hub)
        try await Self.send(core, hub)
        try await Self.pull(core, deviceID, hub)
    }

    /// The Hub's own view of a node, by what a fresh pull on the desktop shows.
    func hubNode(_ id: String) async throws -> JSON? {
        let desktopID = try await desktop.status()["device"]!.string!
        try await Self.pull(desktop, desktopID, hub)
        return try await desktop.viewJSON()["state"]?["nodes"]?.array?.first { $0["id"]?.string == id }
    }

    /// What a sync's pull does, for a phone that has only been approved.
    func pull() async throws {
        try await Self.pull(phone, phoneID, hub)
    }

    func bootstrap() async throws {
        let boot = try await Self.callHub(hub, "bootstrap", [.string(phoneID)])
        _ = try await phone.bootstrap(boot.text)
    }
}
