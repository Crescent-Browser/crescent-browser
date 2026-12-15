import XCTest
@testable import Crescent

@MainActor
final class TabStoreTests: XCTestCase {
    private func makeStore() -> (TabStore, Space) {
        let store = TabStore()
        return (store, store.spaces[0])
    }
    private let a = URL(string: "https://a.example/")!
    private let b = URL(string: "https://b.example/page")!

    func testFreshModelHasOneProfileAndSpace() {
        let (store, space) = makeStore()
        XCTAssertEqual(store.profiles.count, 1)
        XCTAssertEqual(store.spaces.count, 1)
        XCTAssertEqual(space.profileID, store.profiles[0].id)
        XCTAssertTrue(store.nodes.isEmpty)
    }

    func testNewTabsGoToTopOfToday() {
        let (store, space) = makeStore()
        let first = store.addTab(url: a, in: space.id)!
        let second = store.addTab(url: b, in: space.id)!
        XCTAssertEqual(store.today(in: space.id).map(\.id), [second.id, first.id])
    }

    func testPinKeepsSavedURLAcrossNavigation() {
        let (store, space) = makeStore()
        let tab = store.addTab(url: a, in: space.id)!
        store.pin(tab.id)
        store.recordNavigation(tab.id, url: b, title: "Elsewhere")
        let pinned = store.node(tab.id)!
        XCTAssertEqual(pinned.section, .pinned)
        XCTAssertEqual(pinned.savedURL, a, "A pin returns to the page it was pinned at (SYNC-8)")
        XCTAssertEqual(pinned.url, b)
        store.unpin(tab.id)
        XCTAssertEqual(store.node(tab.id)?.section, .today)
        XCTAssertNil(store.node(tab.id)?.savedURL)
    }

    func testTogglePinIsCmdDSemantics() {
        let (store, space) = makeStore()
        let tab = store.addTab(url: a, in: space.id)!
        store.togglePin(tab.id)
        XCTAssertEqual(store.node(tab.id)?.section, .pinned)
        store.togglePin(tab.id)
        XCTAssertEqual(store.node(tab.id)?.section, .today)
    }

    func testClosingTodayTabArchivesAndRestores() {
        let (store, space) = makeStore()
        let tab = store.addTab(url: a, title: "A", in: space.id)!
        XCTAssertTrue(store.close(tab.id))
        XCTAssertNil(store.node(tab.id))
        XCTAssertEqual(store.archive.first?.url, a)
        let restored = store.restore(tab.id)
        XCTAssertEqual(restored?.url, a)
        XCTAssertTrue(store.archive.isEmpty)
    }

    func testClosingAPinKeepsIt() {
        let (store, space) = makeStore()
        let pin = store.addPin(url: a, in: space.id)!
        XCTAssertFalse(store.close(pin.id))
        XCTAssertNotNil(store.node(pin.id))
    }

    func testReorderWithinTodayByIndex() {
        let (store, space) = makeStore()
        let tabs = (0..<5).map { store.addTab(url: URL(string: "https://\($0).example")!, in: space.id)! }
        // Today order is newest first: 4,3,2,1,0. Move the last (0) to the top.
        store.reorder(tabs[0].id, toSiblingIndex: 0)
        XCTAssertEqual(store.today(in: space.id).map(\.id), [tabs[0].id, tabs[4].id, tabs[3].id, tabs[2].id, tabs[1].id])
        // And one to the end by an out-of-range index.
        store.reorder(tabs[0].id, toSiblingIndex: 99)
        XCTAssertEqual(store.today(in: space.id).last?.id, tabs[0].id)
    }

    func testFoldersNestAndRefuseCycles() {
        let (store, space) = makeStore()
        let outer = store.createFolder(named: "Outer", in: space.id)!
        let inner = store.createFolder(named: "Inner", in: space.id, parentID: outer.id)!
        let pin = store.addPin(url: a, in: space.id, parentID: inner.id)!
        XCTAssertEqual(store.ancestors(of: pin.id).map(\.id), [inner.id, outer.id])
        XCTAssertFalse(store.move(outer.id, to: Placement(section: .pinned, spaceID: space.id, parentID: inner.id, index: nil)),
                       "A folder cannot move inside its own descendant")
        XCTAssertFalse(store.move(outer.id, to: Placement(section: .pinned, spaceID: space.id, parentID: outer.id, index: nil)))
        XCTAssertNil(store.node(outer.id)?.parentID)
    }

    func testMovingFolderBetweenSpacesCarriesContentsAndProfile() {
        let (store, space) = makeStore()
        let work = store.addProfile(named: "Work")
        let workSpace = store.spaces(in: work.id)[0]
        let folder = store.createFolder(named: "F", in: space.id)!
        let pin = store.addPin(url: a, in: space.id, parentID: folder.id)!
        XCTAssertTrue(store.move(folder.id, to: Placement(section: .pinned, spaceID: workSpace.id, parentID: nil, index: nil)))
        XCTAssertEqual(store.node(pin.id)?.spaceID, workSpace.id)
        XCTAssertEqual(store.node(pin.id)?.profileID, work.id, "Moving to another Profile changes the page's Profile")
    }

    func testFavoritesBelongToTheProfile() {
        let (store, space) = makeStore()
        let other = store.addSpace(named: "Other", in: space.profileID)!
        let tab = store.addTab(url: a, in: space.id)!
        store.setFavorite(tab.id, true)
        XCTAssertEqual(store.favorites(in: space.profileID).map(\.id), [tab.id])
        XCTAssertNil(store.node(tab.id)?.spaceID)
        XCTAssertTrue(store.orderedPages(in: other.id).contains { $0.id == tab.id }, "Favorites show in every Space of the Profile")
        store.setFavorite(tab.id, false)
        XCTAssertEqual(store.node(tab.id)?.section, .today)
    }

    func testSplitMakeCollapseAndLimit() {
        let (store, space) = makeStore()
        let tabs = (0..<5).map { store.addTab(url: URL(string: "https://\($0).example")!, in: space.id)! }
        XCTAssertNil(store.makeSplit([tabs[0].id]))
        XCTAssertNil(store.makeSplit(tabs.map(\.id)), "A split holds at most four panes")
        let split = store.makeSplit([tabs[0].id, tabs[1].id])!
        XCTAssertEqual(store.panes(of: split.id).map(\.id), [tabs[0].id, tabs[1].id])
        XCTAssertEqual(store.node(split.id)?.splitRatios, [0.5, 0.5])
        XCTAssertTrue(store.today(in: space.id).contains { $0.id == split.id })
        XCTAssertFalse(store.today(in: space.id).contains { $0.id == tabs[0].id }, "Panes leave the top level")
        // Closing one pane leaves one: the split dissolves and the survivor returns.
        store.close(tabs[1].id)
        XCTAssertNil(store.node(split.id))
        XCTAssertNil(store.node(tabs[0].id)?.parentID)
    }

    func testSplitsOnlyJoinPagesOfTheSameSectionAndSpace() {
        let (store, space) = makeStore()
        let tab = store.addTab(url: a, in: space.id)!
        let pin = store.addPin(url: b, in: space.id)!
        XCTAssertNil(store.makeSplit([tab.id, pin.id]))
    }

    func testDeleteSpaceRemovesItsContentButNotTheLastSpace() {
        let (store, space) = makeStore()
        XCTAssertFalse(store.deleteSpace(space.id), "A Profile keeps at least one Space")
        let extra = store.addSpace(named: "Extra", in: space.profileID)!
        let tab = store.addTab(url: a, in: extra.id)!
        XCTAssertTrue(store.deleteSpace(extra.id))
        XCTAssertNil(store.node(tab.id))
    }

    func testDeleteProfileRemovesItsSpacesAndPages() {
        let (store, space) = makeStore()
        let work = store.addProfile(named: "Work")
        let workSpace = store.spaces(in: work.id)[0]
        let tab = store.addTab(url: a, in: workSpace.id)!
        XCTAssertTrue(store.deleteProfile(work.id))
        XCTAssertNil(store.node(tab.id))
        XCTAssertNil(store.space(workSpace.id))
        XCTAssertFalse(store.deleteProfile(space.profileID), "The last Profile cannot be deleted")
    }

    func testArchiveInactiveMovesOldTodayTabsOnly() {
        let (store, space) = makeStore()
        let old = store.addTab(url: a, in: space.id)!
        let fresh = store.addTab(url: b, in: space.id)!
        let pin = store.addPin(url: a, in: space.id)!
        let future = Date().addingTimeInterval(8 * 86_400)
        store.touch(fresh.id, at: future)
        let archived = store.archiveInactive(olderThan: 7 * 86_400, now: future)
        XCTAssertEqual(archived, [old.id])
        XCTAssertNotNil(store.node(fresh.id))
        XCTAssertNotNil(store.node(pin.id), "Pins are never archived for inactivity")
    }

    func testEveryChangeReportsItsOrigin() {
        let (store, space) = makeStore()
        var records: [ChangeRecord] = []
        store.onChange = { records.append($0) }
        _ = store.addTab(url: a, in: space.id, origin: .user)
        _ = store.addPin(url: b, in: space.id, origin: .share)
        XCTAssertEqual(records.map(\.origin), [.user, .share])
    }

    func testSnapshotRoundTripsThroughJSON() throws {
        let (store, space) = makeStore()
        let folder = store.createFolder(named: "F", in: space.id)!
        _ = store.addPin(url: a, title: "A", in: space.id, parentID: folder.id)
        let tab = store.addTab(url: b, in: space.id)!
        _ = store.makeSplit([tab.id, store.addTab(url: a, in: space.id)!.id])
        let data = try JSONEncoder.crescent.encode(store.snapshot)
        let decoded = try JSONDecoder.crescent.decode(ModelSnapshot.self, from: data)
        XCTAssertEqual(decoded.nodes.count, store.nodes.count)
        XCTAssertEqual(decoded.spaces, store.spaces)
        XCTAssertEqual(decoded.nodes.map(\.id), store.nodes.map(\.id))
        XCTAssertEqual(try JSONEncoder.crescent.encode(TabStore(snapshot: decoded).snapshot),
                       try JSONEncoder.crescent.encode(decoded), "A restored model re-saves identically")
    }

    func testTwentyFiveTabsKeepOrderThroughManyMoves() {
        let (store, space) = makeStore()
        let ids = (0..<25).map { store.addTab(url: URL(string: "https://\($0).example")!, in: space.id)!.id }
        for round in 0..<40 {
            let id = ids[(round * 7) % ids.count]
            store.reorder(id, toSiblingIndex: (round * 3) % 25)
        }
        XCTAssertEqual(Set(store.today(in: space.id).map(\.id)), Set(ids), "No tab is lost or duplicated by reordering")
        XCTAssertEqual(store.today(in: space.id).count, 25)
    }
}
