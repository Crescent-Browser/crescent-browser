import XCTest
@testable import Crescent

/// "Move to Folder": the rules (ported from the desktop's `MoveToPolicy` cases) and what choosing a folder does to the tabs.
final class MoveToFolderPolicyTests: XCTestCase {
    private let ids: [String: UUID] = Dictionary(uniqueKeysWithValues: ["clients", "invoices", "y2026", "contracts", "tools", "docs", "reading", "lost", "missing"].map { ($0, UUID()) })
    private func id(_ name: String) -> UUID { ids[name]! }
    private func folder(_ name: String, in parent: String?, _ title: String) -> MoveToFolder.Folder { .init(id: id(name), parent: parent.map(id), name: title) }

    /// Work: Clients > (Invoices > 2026, Contracts), Tools > Docs; Reading. A stray whose parent is gone.
    private var folders: [MoveToFolder.Folder] {
        [folder("clients", in: nil, "Clients"), folder("invoices", in: "clients", "Invoices"), folder("y2026", in: "invoices", "2026"),
         folder("contracts", in: "clients", "Contracts"), folder("tools", in: nil, "Tools"), folder("docs", in: "tools", "Docs"),
         folder("reading", in: nil, "Reading"), folder("lost", in: "missing", "Invoices lost")]
    }

    func testTheTreeShowsTheTopLevelAndOpensWhereAsked() {
        var rows = MoveToFolder.rows(folders, open: [], current: nil)
        XCTAssertEqual(rows.map(\.id), [id("clients"), id("tools"), id("reading")], "closed: only the top level")
        XCTAssertTrue(rows[0].hasChildren)
        XCTAssertFalse(rows[0].isOpen)
        XCTAssertEqual(rows[0].depth, 0)
        XCTAssertFalse(rows[2].hasChildren)
        rows = MoveToFolder.rows(folders, open: [id("clients"), id("invoices")], current: id("y2026"))
        XCTAssertEqual(rows.map(\.id), [id("clients"), id("invoices"), id("y2026"), id("contracts"), id("tools"), id("reading")])
        XCTAssertTrue(rows[1].isOpen)
        XCTAssertEqual(rows[1].depth, 1)
        XCTAssertEqual(rows[2].depth, 2)
        XCTAssertTrue(rows[2].isCurrent, "the item's own folder is shown, marked")
        XCTAssertEqual(rows.filter(\.isCurrent).count, 1)
        XCTAssertEqual(MoveToFolder.rows(folders, open: [UUID()], current: nil).count, 3, "an open folder that is not in the list changes nothing")
        let a = UUID(), b = UUID()
        XCTAssertTrue(MoveToFolder.rows([.init(id: a, parent: b, name: "A"), .init(id: b, parent: a, name: "B")], open: [a, b], current: nil).isEmpty, "a cycle cannot loop")
    }

    func testTheItemsOwnFolderIsInViewByOpeningItsAncestors() {
        XCTAssertEqual(MoveToFolder.ancestors(of: id("y2026"), in: folders), [id("invoices"), id("clients")])
        XCTAssertTrue(MoveToFolder.ancestors(of: id("clients"), in: folders).isEmpty)
        XCTAssertTrue(MoveToFolder.ancestors(of: UUID(), in: folders).isEmpty)
        XCTAssertTrue(MoveToFolder.ancestors(of: nil, in: folders).isEmpty)
    }

    func testPathsAndAnOverlongOneKeepsItsEnds() {
        XCTAssertEqual(MoveToFolder.pathText(["Clients", "Invoices", "2026"]), "Clients / Invoices / 2026")
        XCTAssertEqual(MoveToFolder.pathText(["CB", "Research Notes", "Reading list", "Tools"], maxCharacters: 20), "CB / … / Tools")
        XCTAssertEqual(MoveToFolder.pathText(["CB", "A rather long folder name"], maxCharacters: 10), "CB / A rather long folder name", "two names are never cut")
    }

    func testTypingFindsNamesThatStartWithItThenHoldItThenFoldersInsideAMatch() {
        var found = MoveToFolder.matches(folders, query: "inv")
        XCTAssertEqual(found.map(\.id), [id("invoices"), id("y2026")], "Invoices, then 2026 inside it; “Invoices lost” is unreachable")
        XCTAssertEqual(found[0].path, "Clients")
        XCTAssertEqual(found[1].path, "Clients / Invoices")
        found = MoveToFolder.matches(folders, query: "  CLIENT ")
        XCTAssertEqual(found.map(\.id), [id("clients"), id("invoices"), id("contracts"), id("y2026")], "itself first, then what is inside it, shorter paths first")
        XCTAssertTrue(MoveToFolder.matches(folders, query: "").isEmpty)
        XCTAssertTrue(MoveToFolder.matches(folders, query: "   ").isEmpty)
        XCTAssertTrue(MoveToFolder.matches(folders, query: "zzz").isEmpty)
        found = MoveToFolder.matches(folders, query: "contracts", current: id("contracts"))
        XCTAssertEqual(found.count, 1)
        XCTAssertTrue(found[0].isCurrent, "the item's own folder is found but marked")
        let accents = [MoveToFolder.Folder(id: UUID(), parent: nil, name: "Café"), MoveToFolder.Folder(id: UUID(), parent: nil, name: "CAFETERIA")]
        XCTAssertEqual(MoveToFolder.matches(accents, query: "caf").count, 2, "case folds")
        XCTAssertEqual(MoveToFolder.matches(accents, query: "café").count, 1, "an accent typed is an accent matched")
        let many = (0..<100).map { MoveToFolder.Folder(id: UUID(), parent: nil, name: "Folder \($0)") }
        XCTAssertEqual(MoveToFolder.matches(many, query: "folder").count, MoveToFolder.maxMatches, "a long list stops at the cap")
    }

    func testTheLastFoldersUsedAreKeptNewestFirstOnceEachAndCapped() {
        var recent: [UUID] = []
        for name in ["clients", "tools", "clients", "reading", "invoices"] { MoveToFolder.pushRecent(&recent, id(name)) }
        XCTAssertEqual(recent, [id("invoices"), id("reading"), id("clients"), id("tools")])
        for _ in 0..<40 { MoveToFolder.pushRecent(&recent, UUID()) }
        XCTAssertEqual(recent.count, MoveToFolder.recentKept)
        let kept = [UUID(), id("invoices"), id("reading"), id("clients"), id("tools")]            // the first one has gone
        let live: Set<UUID> = [id("invoices"), id("reading"), id("clients"), id("tools")]
        XCTAssertEqual(MoveToFolder.recent(kept, live: live), [id("invoices"), id("reading"), id("clients")], "three that still exist")
        XCTAssertEqual(MoveToFolder.recent(kept, live: live, current: id("invoices")), [id("reading"), id("clients"), id("tools")], "not the item's own folder")
        XCTAssertTrue(MoveToFolder.recent([], live: live).isEmpty)
    }

    @MainActor
    func testTheRecentFoldersAreRememberedAcrossLaunches() {
        let suite = "move-recent-\(UUID().uuidString)"
        let defaults = UserDefaults(suiteName: suite)!
        let settings = AppSettings(defaults: defaults)
        XCTAssertTrue(settings.moveRecentFolders.isEmpty)
        let first = UUID(), second = UUID()
        settings.moveRecentFolders = [first, second]
        XCTAssertEqual(AppSettings(defaults: defaults).moveRecentFolders, [first, second])
        defaults.removePersistentDomain(forName: suite)
    }
}

@MainActor
final class MoveToFolderStoreTests: XCTestCase {
    /// Home: pins Reading (a folder with Long reads inside), Work (a folder with Clients inside, and Clients with Invoices inside), a loose pin; Today: a tab.
    private struct Fixture {
        let store: TabStore
        let space: Space
        let reading: Node, work: Node, clients: Node, invoices: Node
        let loose: Node, tab: Node, inReading: Node
    }

    private func fixture() throws -> Fixture {
        let store = TabStore(snapshot: TabStore.freshSnapshot())
        let space = store.spaces[0]
        let reading = try XCTUnwrap(store.createFolder(named: "Reading", in: space.id))
        let work = try XCTUnwrap(store.createFolder(named: "Work", in: space.id))
        let clients = try XCTUnwrap(store.createFolder(named: "Clients", in: space.id, parentID: work.id))
        let invoices = try XCTUnwrap(store.createFolder(named: "Invoices", in: space.id, parentID: clients.id))
        let loose = try XCTUnwrap(store.addPin(url: URL(string: "https://loose.example/")!, title: "Loose", in: space.id, id: UUID(), origin: .user))
        let inReading = try XCTUnwrap(store.addPin(url: URL(string: "https://in.example/")!, title: "In", in: space.id, parentID: reading.id, id: UUID(), origin: .user))
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://tab.example/")!, in: space.id))
        return Fixture(store: store, space: space, reading: reading, work: work, clients: clients, invoices: invoices, loose: loose, tab: tab, inReading: inReading)
    }

    private func choose(_ item: UUID, into folder: UUID?, _ f: Fixture) -> Bool {
        SidebarDrop.apply(SidebarDrop.Resolution(action: .place(MoveToFolder.placement(into: folder, in: f.space.id)), shown: .onto), dragged: item, in: f.store)
    }

    func testTheFoldersOfASpaceAreListedAfterTheirParentsAndAFolderDoesNotOfferItselfOrWhatIsInsideIt() throws {
        let f = try fixture()
        XCTAssertEqual(MoveToFolder.folders(in: f.space.id, store: f.store).map(\.name), ["Reading", "Work", "Clients", "Invoices"], "each after the one that holds it")
        XCTAssertEqual(MoveToFolder.folders(in: f.space.id, store: f.store, moving: f.work.id).map(\.name), ["Reading"], "Work cannot go into itself or into Clients or Invoices")
        XCTAssertEqual(MoveToFolder.folders(in: f.space.id, store: f.store, moving: f.clients.id).map(\.name), ["Reading", "Work"])
        XCTAssertEqual(MoveToFolder.folders(in: f.space.id, store: f.store, moving: f.loose.id).count, 4, "a page offers them all")
    }

    func testATodayTabIsPinnedIntoADeepFolderAndAPinMovesBetweenFoldersAndOut() throws {
        let f = try fixture()
        XCTAssertTrue(choose(f.tab.id, into: f.invoices.id, f))
        let pinned = try XCTUnwrap(f.store.node(f.tab.id))
        XCTAssertEqual(pinned.section, .pinned, "a tab becomes a pin, as dropping it on a folder does")
        XCTAssertEqual(pinned.parentID, f.invoices.id, "two folders down")
        XCTAssertEqual(pinned.savedURL, URL(string: "https://tab.example/"), "with its saved address")
        XCTAssertTrue(choose(f.inReading.id, into: f.clients.id, f))
        XCTAssertEqual(f.store.node(f.inReading.id)?.parentID, f.clients.id, "from one folder to another")
        XCTAssertTrue(choose(f.inReading.id, into: nil, f))
        XCTAssertNil(f.store.node(f.inReading.id)?.parentID, "out to the top level")
        XCTAssertEqual(f.store.node(f.inReading.id)?.section, .pinned)
        XCTAssertTrue(choose(f.loose.id, into: f.reading.id, f))
        XCTAssertEqual(f.store.node(f.loose.id)?.parentID, f.reading.id)
    }

    func testAFolderGoesIntoAnotherFolderButNeverIntoWhatItHolds() throws {
        let f = try fixture()
        XCTAssertTrue(choose(f.reading.id, into: f.invoices.id, f), "Reading into Work > Clients > Invoices")
        XCTAssertEqual(f.store.node(f.reading.id)?.parentID, f.invoices.id)
        XCTAssertFalse(choose(f.work.id, into: f.invoices.id, f), "Work cannot go into a folder it holds")
        XCTAssertNil(f.store.node(f.work.id)?.parentID, "and is where it was")
    }

    func testThePanelIsOfferedWhereItCanDoSomething() throws {
        let f = try fixture()
        XCTAssertTrue(MoveToFolder.isOffered(for: try XCTUnwrap(f.store.node(f.tab.id)), in: f.store), "a tab, with folders in its Space")
        XCTAssertTrue(MoveToFolder.isOffered(for: try XCTUnwrap(f.store.node(f.inReading.id)), in: f.store), "a pin in a folder")
        XCTAssertTrue(MoveToFolder.isOffered(for: try XCTUnwrap(f.store.node(f.work.id)), in: f.store), "a folder, with another to go into")
        // a Space with no folder: nothing to choose
        let empty = try XCTUnwrap(f.store.addSpace(named: "Empty", in: f.store.spaces[0].profileID))
        let tab = try XCTUnwrap(f.store.addTab(url: URL(string: "https://e.example/")!, in: empty.id))
        XCTAssertFalse(MoveToFolder.isOffered(for: tab, in: f.store), "no folders in the Space")
        // a favorite, a private tab and a pane of a split
        let favorite = try XCTUnwrap(f.store.addTab(url: URL(string: "https://fav.example/")!, in: f.space.id))
        f.store.setFavorite(favorite.id, true)
        XCTAssertFalse(MoveToFolder.isOffered(for: try XCTUnwrap(f.store.node(favorite.id)), in: f.store), "a Favorite belongs to the Profile")
        let secret = try XCTUnwrap(f.store.addPrivateTab(url: nil, profileID: f.space.profileID))
        XCTAssertFalse(MoveToFolder.isOffered(for: secret, in: f.store), "a private tab is never pinned or filed")
        let a = try XCTUnwrap(f.store.addTab(url: URL(string: "https://a.example/")!, in: f.space.id))
        let b = try XCTUnwrap(f.store.addTab(url: URL(string: "https://b.example/")!, in: f.space.id))
        _ = f.store.makeSplit([a.id, b.id])
        XCTAssertFalse(MoveToFolder.isOffered(for: try XCTUnwrap(f.store.node(a.id)), in: f.store), "a pane leaves its split first")
        // the only folder of a Space, offered to itself: nowhere to go
        let lone = try XCTUnwrap(f.store.addSpace(named: "Lone", in: f.store.spaces[0].profileID))
        let only = try XCTUnwrap(f.store.createFolder(named: "Only", in: lone.id))
        XCTAssertFalse(MoveToFolder.isOffered(for: only, in: f.store), "a folder with no other folder")
    }
}
