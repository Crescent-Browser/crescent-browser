import XCTest
@testable import Crescent

/// What dropping a carried tab on the sidebar does (`SidebarDrop`): pinning, unpinning, reordering, folders, splits, Spaces; and what it refuses.
@MainActor
final class SidebarDropTests: XCTestCase {
    private var store: TabStore!
    private var space: Space!
    private func url(_ name: String) -> URL { URL(string: "https://\(name).example/")! }

    override func setUp() {
        store = TabStore()
        space = store.spaces[0]
    }

    private func today(_ name: String) -> Node { store.addTab(url: url(name), title: name, in: space.id)! }
    private func pin(_ name: String) -> Node { store.addPin(url: url(name), title: name, in: space.id)! }
    private func titles(_ nodes: [Node]) -> [String] { nodes.map { $0.title } }
    private func drop(_ dragged: Node, _ target: Node, _ zone: DropZone) -> Bool {
        SidebarDrop.apply(SidebarDrop.resolve(dragged.id, onto: target.id, zone: zone, in: store), dragged: dragged.id, in: store)
    }

    // MARK: The zones

    func testTheZonesOfARow() {
        XCTAssertEqual(DropZone.zone(y: 0, height: 56), .before)
        XCTAssertEqual(DropZone.zone(y: 13.9, height: 56), .before)
        XCTAssertEqual(DropZone.zone(y: 14.1, height: 56), .onto)
        XCTAssertEqual(DropZone.zone(y: 41.9, height: 56), .onto)
        XCTAssertEqual(DropZone.zone(y: 42.1, height: 56), .after)
        XCTAssertEqual(DropZone.zone(y: 56, height: 56), .after)
        XCTAssertEqual(DropZone.zone(y: 10, height: 0), .onto, "a row not measured yet is all middle")
    }

    // MARK: Pinning and unpinning

    func testCredentialTabRefusesPinnedDropAndRemindMeWithoutLeavingToday() throws {
        let pin = pin("target")
        let tab = today("source")
        let placement = Placement(section: .pinned, spaceID: space.id, parentID: nil, index: 0)
        let onceAllowed = SidebarDrop.resolve(tab.id, intoSection: .pinned, of: space.id, in: store)
        XCTAssertNotEqual(onceAllowed, SidebarDrop.none)

        let credential = URL(string: "https://reader:sample@example.org/report")!
        store.recordNavigation(tab.id, url: credential, title: nil)
        let revision = store.revision
        XCTAssertEqual(SidebarDrop.resolve(tab.id, onto: pin.id, zone: .before, in: store), SidebarDrop.none)
        XCTAssertEqual(SidebarDrop.resolve(tab.id, intoSection: .pinned, of: space.id, in: store), SidebarDrop.none)
        XCTAssertFalse(SidebarDrop.apply(onceAllowed, dragged: tab.id, in: store))
        XCTAssertFalse(store.move(tab.id, to: placement))
        XCTAssertFalse(store.canSnooze(tab.id))
        store.setSnooze(tab.id, until: Date().addingTimeInterval(3600))
        let live = try XCTUnwrap(store.node(tab.id))
        XCTAssertEqual(live.section, .today)
        XCTAssertEqual(live.url, credential)
        XCTAssertNil(live.savedURL)
        XCTAssertNil(live.snoozeUntil)
        XCTAssertEqual(store.revision, revision)
    }

    func testRemindMeRefusesBothSavedAndCurrentCredentials() throws {
        let credential = URL(string: "https://reader:sample@example.org/report")!
        let saved = try XCTUnwrap(store.addPin(url: credential, in: space.id, origin: .share))
        store.recordNavigation(saved.id, url: url("clean"), title: nil)
        let current = pin("clean")
        store.recordNavigation(current.id, url: credential, title: nil)
        let revision = store.revision
        for page in [saved, current] {
            XCTAssertFalse(store.canSnooze(page.id))
            store.setSnooze(page.id, until: Date().addingTimeInterval(3600))
            XCTAssertNil(store.node(page.id)?.snoozeUntil)
        }
        XCTAssertEqual(store.revision, revision)
    }

    func testATodayTabDroppedBetweenPinsIsPinnedThere() {
        let p1 = pin("p1"), p2 = pin("p2"), t = today("t")
        XCTAssertTrue(drop(t, p1, .after))
        XCTAssertEqual(titles(store.pinned(in: space.id)), ["p1", "t", "p2"])
        XCTAssertEqual(store.node(t.id)?.section, .pinned)
        XCTAssertEqual(store.node(t.id)?.savedURL, url("t"), "a pin keeps the address it was pinned at")
        XCTAssertTrue(store.today(in: space.id).isEmpty)
        _ = p2
    }

    func testATodayTabDroppedAboveTheFirstPinIsTheFirstPin() {
        let p1 = pin("p1"), t = today("t")
        XCTAssertTrue(drop(t, p1, .before))
        XCTAssertEqual(titles(store.pinned(in: space.id)), ["t", "p1"])
    }

    func testAPinDroppedAmongTodayTabsIsUnpinnedThere() {
        let p = pin("p"), t1 = today("t1"), t2 = today("t2")           // Today: t2, t1
        XCTAssertTrue(drop(p, t1, .before))
        XCTAssertEqual(titles(store.today(in: space.id)), ["t2", "p", "t1"])
        XCTAssertEqual(store.node(p.id)?.section, .today)
        XCTAssertNil(store.node(p.id)?.savedURL, "an open tab has no saved address")
        XCTAssertTrue(store.pinned(in: space.id).isEmpty)
        _ = t2
    }

    func testDroppingOnASectionHeadingPinsAtTheEndAndUnpinsAtTheTop() {
        let p1 = pin("p1"), p2 = pin("p2"), t1 = today("t1"), t2 = today("t2")      // Today: t2, t1
        XCTAssertTrue(SidebarDrop.apply(SidebarDrop.resolve(t1.id, intoSection: .pinned, of: space.id, in: store), dragged: t1.id, in: store))
        XCTAssertEqual(titles(store.pinned(in: space.id)), ["p1", "p2", "t1"], "the end of Pinned")
        XCTAssertTrue(SidebarDrop.apply(SidebarDrop.resolve(p1.id, intoSection: .today, of: space.id, in: store), dragged: p1.id, in: store))
        XCTAssertEqual(titles(store.today(in: space.id)), ["p1", "t2"], "the top of Today")
        _ = (p2, t2)
    }

    // MARK: Reordering

    func testReorderingTodayAboveAndBelow() {
        let a = today("a"), b = today("b"), c = today("c")             // Today: c, b, a
        XCTAssertTrue(drop(c, a, .after))
        XCTAssertEqual(titles(store.today(in: space.id)), ["b", "a", "c"])
        XCTAssertTrue(drop(c, b, .before))
        XCTAssertEqual(titles(store.today(in: space.id)), ["c", "b", "a"])
        XCTAssertTrue(drop(a, c, .before))
        XCTAssertEqual(titles(store.today(in: space.id)), ["a", "c", "b"])
    }

    func testReorderingPinsKeepsThemPinned() {
        let a = pin("a"), b = pin("b"), c = pin("c")
        XCTAssertTrue(drop(a, c, .after))
        XCTAssertEqual(titles(store.pinned(in: space.id)), ["b", "c", "a"])
        XCTAssertEqual(store.node(a.id)?.savedURL, url("a"))
        _ = b
    }

    // MARK: Folders

    func testDroppingOnAFolderFilesTheTabInsideAndPinsIt() throws {
        let folder = try XCTUnwrap(store.createFolder(named: "F", in: space.id))
        let inside = store.addPin(url: url("in"), title: "in", in: space.id, parentID: folder.id)!
        let t = today("t")
        XCTAssertTrue(drop(t, folder, .onto))
        XCTAssertEqual(titles(store.children(of: folder.id)), ["in", "t"])
        XCTAssertEqual(store.node(t.id)?.section, .pinned)
        XCTAssertEqual(store.node(t.id)?.parentID, folder.id)
        _ = inside
    }

    func testATabDroppedNextToAFolderChildJoinsTheFolderAtThatPlace() throws {
        let folder = try XCTUnwrap(store.createFolder(named: "F", in: space.id))
        let c1 = store.addPin(url: url("c1"), title: "c1", in: space.id, parentID: folder.id)!
        let c2 = store.addPin(url: url("c2"), title: "c2", in: space.id, parentID: folder.id)!
        let t = today("t")
        XCTAssertTrue(drop(t, c1, .after))
        XCTAssertEqual(titles(store.children(of: folder.id)), ["c1", "t", "c2"])
        _ = c2
    }

    func testATabDraggedOutOfAFolderIsAPinAgain() throws {
        let folder = try XCTUnwrap(store.createFolder(named: "F", in: space.id))
        let child = store.addPin(url: url("c"), title: "c", in: space.id, parentID: folder.id)!
        let p = pin("p")
        XCTAssertTrue(drop(child, p, .before))
        XCTAssertNil(store.node(child.id)?.parentID)
        XCTAssertEqual(titles(store.pinned(in: space.id)), ["F", "c", "p"])
    }

    func testAFolderCannotGoIntoItselfOrItsOwnContentsOrIntoToday() throws {
        let folder = try XCTUnwrap(store.createFolder(named: "F", in: space.id))
        let child = store.addPin(url: url("c"), title: "c", in: space.id, parentID: folder.id)!
        let t = today("t")
        XCTAssertEqual(SidebarDrop.resolve(folder.id, onto: child.id, zone: .after, in: store).action, .none, "onto what it holds")
        XCTAssertEqual(SidebarDrop.resolve(folder.id, onto: folder.id, zone: .onto, in: store).action, .none, "onto itself")
        XCTAssertEqual(SidebarDrop.resolve(folder.id, onto: t.id, zone: .before, in: store).action, .none, "a folder is pinned: it cannot be among the day's tabs, and no line is drawn for it")
        XCTAssertFalse(drop(folder, t, .before))
        XCTAssertEqual(store.node(folder.id)?.section, .pinned)
    }

    func testAChildIsTakenOutByDroppingNextToItsOwnFolder() throws {
        let folder = try XCTUnwrap(store.createFolder(named: "F", in: space.id))
        let child = store.addPin(url: url("c"), title: "c", in: space.id, parentID: folder.id)!
        let other = pin("other")
        XCTAssertEqual(SidebarDrop.resolve(child.id, onto: folder.id, zone: .onto, in: store).action, .none, "on the folder it is in already: nothing")
        XCTAssertTrue(drop(child, folder, .before), "above the folder: out of it")
        XCTAssertNil(store.node(child.id)?.parentID)
        XCTAssertTrue(drop(child, other, .after), "and below another pin")
        XCTAssertEqual(store.pinned(in: space.id).map(\.title), ["F", "other", "c"])
    }

    func testBelowAnOpenFolderIsTheTopOfItsContents() throws {
        let folder = try XCTUnwrap(store.createFolder(named: "F", in: space.id))
        _ = store.addPin(url: url("c1"), title: "c1", in: space.id, parentID: folder.id)!
        store.setFolderOpen(folder.id, true)                   // (folders start closed: this one is shown open)
        let t = today("t")
        XCTAssertTrue(drop(t, folder, .after), "the line under the heading is the first place inside")
        XCTAssertEqual(titles(store.children(of: folder.id)), ["t", "c1"])
        store.setFolderOpen(folder.id, false)
        let u = today("u")
        XCTAssertTrue(drop(u, folder, .after), "a closed folder has no inside: next to it")
        XCTAssertEqual(store.pinned(in: space.id).map(\.title), ["F", "u"])
    }

    func testASplitStaysInItsOwnSection() throws {
        let a = pin("a"), b = pin("b"), t = today("t")
        XCTAssertTrue(drop(b, a, .onto))
        let split = try XCTUnwrap(store.pinned(in: space.id).first { $0.kind == .split })
        XCTAssertEqual(SidebarDrop.resolve(split.id, onto: t.id, zone: .after, in: store).action, .none, "a pinned split cannot be among the tabs")
    }

    // MARK: Splits

    func testDroppingATabOnAnotherOfTheSameKindMakesASplitInThatOrder() throws {
        let a = today("a"), b = today("b")                             // Today: b, a
        XCTAssertTrue(drop(b, a, .onto))
        let split = try XCTUnwrap(store.today(in: space.id).first { $0.kind == .split })
        XCTAssertEqual(titles(store.panes(of: split.id)), ["a", "b"], "the target first, the dragged one after it")
        XCTAssertEqual(store.today(in: space.id).count, 1)
    }

    func testTwoPinsMakeASplitToo() throws {
        let a = pin("a"), b = pin("b")
        XCTAssertTrue(drop(b, a, .onto))
        XCTAssertEqual(store.pinned(in: space.id).first?.kind, .split)
    }

    func testATabDroppedOnASplitJoinsItUpToFourPanes() throws {
        let a = today("a"), b = today("b"), c = today("c"), d = today("d"), e = today("e")
        XCTAssertTrue(drop(b, a, .onto))
        let split = try XCTUnwrap(store.today(in: space.id).first { $0.kind == .split })
        XCTAssertTrue(drop(c, a, .onto), "dropped on a pane: the whole split takes it")
        XCTAssertTrue(drop(d, split, .onto))
        XCTAssertEqual(titles(store.panes(of: split.id)), ["a", "b", "c", "d"])
        XCTAssertEqual(store.node(split.id)?.splitRatios, [0.25, 0.25, 0.25, 0.25])
        // full: the fifth lands next to the split instead
        let outcome = SidebarDrop.resolve(e.id, onto: split.id, zone: .onto, in: store)
        XCTAssertEqual(outcome.shown, .after)
        guard case .place = outcome.action else { return XCTFail("next to the full split, not in it") }
    }

    func testATabOfAnotherSectionDroppedOnAPageLandsBelowItNotInASplit() {
        let p = pin("p"), t = today("t")
        let outcome = SidebarDrop.resolve(t.id, onto: p.id, zone: .onto, in: store)
        XCTAssertEqual(outcome.shown, .after, "the line is drawn where it will land")
        XCTAssertTrue(SidebarDrop.apply(outcome, dragged: t.id, in: store))
        XCTAssertEqual(titles(store.pinned(in: space.id)), ["p", "t"])
        XCTAssertEqual(store.pinned(in: space.id).filter { $0.kind == .split }.count, 0)
    }

    func testAPaneDraggedOutLeavesTheSplitAndTheSplitGoesWhenOneIsLeft() throws {
        let a = today("a"), b = today("b"), c = today("c")             // Today: c, b, a
        XCTAssertTrue(drop(b, a, .onto))                                  // Today: c, [a b]
        XCTAssertTrue(drop(b, c, .before))
        XCTAssertEqual(titles(store.today(in: space.id)), ["b", "c", "a"], "b is a tab of its own again and a stands alone")
        XCTAssertTrue(store.today(in: space.id).allSatisfy { $0.kind == .page })
        XCTAssertNil(store.node(a.id)?.parentID)
    }

    func testAPaneCannotBeDroppedOnItsOwnSplit() throws {
        let a = today("a"), b = today("b")
        XCTAssertTrue(drop(b, a, .onto))
        XCTAssertEqual(SidebarDrop.resolve(b.id, onto: a.id, zone: .onto, in: store).action, .none)
    }

    func testATabInAFolderIsNotJoinedToASplit() throws {
        let folder = try XCTUnwrap(store.createFolder(named: "F", in: space.id))
        let child = store.addPin(url: url("c"), title: "c", in: space.id, parentID: folder.id)!
        let p = pin("p")
        let outcome = SidebarDrop.resolve(p.id, onto: child.id, zone: .onto, in: store)
        XCTAssertEqual(outcome.shown, .after, "a split stands among the pins and the tabs, not inside a folder")
    }

    // MARK: Spaces

    func testDroppingOnAnotherSpacesBadgeMovesTheTab() throws {
        let other = store.addSpace(named: "Other", in: store.profiles[0].id)!
        let t = today("t"), p = pin("p")
        XCTAssertTrue(SidebarDrop.apply(SidebarDrop.resolve(t.id, toSpace: other.id, in: store), dragged: t.id, in: store))
        XCTAssertTrue(SidebarDrop.apply(SidebarDrop.resolve(p.id, toSpace: other.id, in: store), dragged: p.id, in: store))
        XCTAssertEqual(store.node(t.id)?.spaceID, other.id)
        XCTAssertEqual(store.node(t.id)?.section, .today, "a tab stays a tab")
        XCTAssertEqual(store.node(p.id)?.section, .pinned, "a pin stays a pin")
        XCTAssertEqual(SidebarDrop.resolve(t.id, toSpace: other.id, in: store).action, .none, "not into the Space it is in")
    }

    // MARK: Refusals

    func testAPrivateTabIsNeverMovedOrDroppedOn() throws {
        let privateTab = try XCTUnwrap(store.addPrivateTab(url: url("x"), profileID: store.profiles[0].id))
        let t = today("t")
        XCTAssertEqual(SidebarDrop.resolve(privateTab.id, onto: t.id, zone: .after, in: store).action, .none)
        XCTAssertEqual(SidebarDrop.resolve(t.id, onto: privateTab.id, zone: .after, in: store).action, .none)
        XCTAssertEqual(SidebarDrop.resolve(privateTab.id, intoSection: .pinned, of: space.id, in: store).action, .none)
    }

    func testNothingHappensWhenDroppedOnItselfOrOnNothing() {
        let t = today("t")
        XCTAssertEqual(SidebarDrop.resolve(t.id, onto: t.id, zone: .onto, in: store).action, .none)
        XCTAssertEqual(SidebarDrop.resolve(UUID(), onto: t.id, zone: .onto, in: store).action, .none)
        XCTAssertEqual(SidebarDrop.resolve(t.id, onto: UUID(), zone: .onto, in: store).action, .none)
        XCTAssertFalse(SidebarDrop.apply(SidebarDrop.none, dragged: t.id, in: store))
    }

    func testTheOrderOfOtherNodesIsKeptWhenOneIsMoved() {
        let a = today("a"), b = today("b"), c = today("c"), d = today("d")           // Today: d, c, b, a
        XCTAssertTrue(drop(a, d, .before))
        XCTAssertEqual(titles(store.today(in: space.id)), ["a", "d", "c", "b"])
        _ = (b, c)
    }

    func testAMoveIsRecordedAsTheChangeItIs() {
        var kinds: [ChangeRecord.Kind] = []
        store.onChange = { kinds.append($0.kind) }
        let p = pin("p"), t = today("t")
        kinds = []
        _ = drop(t, p, .after)
        XCTAssertTrue(kinds.contains(.pin), "pinning by dragging is a pin, as the command and the menu make it: \(kinds)")
        kinds = []
        _ = drop(t, p, .before)
        _ = SidebarDrop.apply(SidebarDrop.resolve(t.id, intoSection: .today, of: space.id, in: store), dragged: t.id, in: store)
        XCTAssertTrue(kinds.contains(.unpin), "unpinning by dragging is an unpin: \(kinds)")
    }
}

// MARK: Dropping on the page that is open

@MainActor
final class SidebarPageDropTests: XCTestCase {
    private var store: TabStore!
    private var space: Space!
    private func url(_ name: String) -> URL { URL(string: "https://\(name).example/")! }
    private func today(_ name: String) -> Node { store.addTab(url: url(name), title: name, in: space.id)! }
    private func pin(_ name: String) -> Node { store.addPin(url: url(name), title: name, in: space.id)! }
    private let roomy: (Int) -> Bool = { _ in true }

    override func setUp() {
        store = TabStore()
        space = store.spaces[0]
    }

    private func drop(_ dragged: Node, on current: Node, _ side: PageSide, fits: ((Int) -> Bool)? = nil) -> Bool {
        SidebarDrop.apply(SidebarDrop.resolve(dragged.id, page: current.id, side: side, fits: fits ?? roomy, in: store), dragged: dragged.id, in: store)
    }

    func testDroppingOnTheRightOfThePageMakesASplitWithTheTabOnTheRight() throws {
        let page = today("page"), other = today("other")
        XCTAssertTrue(drop(other, on: page, .right))
        let split = try XCTUnwrap(store.today(in: space.id).first { $0.kind == .split })
        XCTAssertEqual(store.panes(of: split.id).map(\.title), ["page", "other"])
    }

    func testDroppingOnTheLeftPutsTheTabOnTheLeft() throws {
        let page = today("page"), other = today("other")
        XCTAssertTrue(drop(other, on: page, .left))
        let split = try XCTUnwrap(store.today(in: space.id).first { $0.kind == .split })
        XCTAssertEqual(store.panes(of: split.id).map(\.title), ["other", "page"])
    }

    func testThePageThatIsAlreadyInASplitTakesTheTabAtTheStartOrTheEnd() throws {
        let a = today("a"), b = today("b"), c = today("c"), d = today("d")
        XCTAssertTrue(drop(b, on: a, .right))
        let split = try XCTUnwrap(store.today(in: space.id).first { $0.kind == .split })
        XCTAssertTrue(drop(c, on: a, .left), "the open page is a pane: the whole split takes it")
        XCTAssertTrue(drop(d, on: b, .right))
        XCTAssertEqual(store.panes(of: split.id).map(\.title), ["c", "a", "b", "d"])
        XCTAssertEqual(store.node(split.id)?.splitRatios, [0.25, 0.25, 0.25, 0.25])
    }

    func testAFullSplitTakesNoMore() {
        let a = today("a"), b = today("b"), c = today("c"), d = today("d"), e = today("e")
        _ = drop(b, on: a, .right); _ = drop(c, on: a, .right); _ = drop(d, on: a, .right)
        XCTAssertEqual(SidebarDrop.resolve(e.id, page: a.id, side: .right, fits: roomy, in: store).action, .none)
    }

    func testNothingIsOfferedWhereThePanesWouldNotFit() {
        let page = today("page"), other = today("other")
        XCTAssertEqual(SidebarDrop.resolve(other.id, page: page.id, side: .right, fits: { $0 <= 1 }, in: store).action, .none, "two panes do not fit")
        XCTAssertEqual(SidebarDrop.resolve(other.id, page: page.id, side: .left, fits: { $0 <= 2 }, in: store).action != .none, true)
        _ = drop(other, on: page, .right, fits: { $0 <= 2 })
        let third = today("third")
        XCTAssertEqual(SidebarDrop.resolve(third.id, page: page.id, side: .right, fits: { $0 <= 2 }, in: store).action, .none, "a third pane does not fit")
    }

    func testAPinAndATabDoNotShareASplit() {
        let page = pin("page"), tab = today("tab")
        XCTAssertEqual(SidebarDrop.resolve(tab.id, page: page.id, side: .right, fits: roomy, in: store).action, .none, "a split belongs to one section")
    }

    func testTheOpenPageItselfAndPrivateTabsAndPanesOfOtherSplitsAreRefused() throws {
        let page = today("page"), other = today("other"), third = today("third")
        XCTAssertEqual(SidebarDrop.resolve(page.id, page: page.id, side: .left, fits: roomy, in: store).action, .none)
        let priv = try XCTUnwrap(store.addPrivateTab(url: url("x"), profileID: store.profiles[0].id))
        XCTAssertEqual(SidebarDrop.resolve(priv.id, page: page.id, side: .left, fits: roomy, in: store).action, .none)
        XCTAssertEqual(SidebarDrop.resolve(page.id, page: priv.id, side: .left, fits: roomy, in: store).action, .none)
        _ = drop(third, on: other, .right)                           // third is a pane of another split
        XCTAssertEqual(SidebarDrop.resolve(third.id, page: page.id, side: .left, fits: roomy, in: store).action, .none, "it leaves its split first")
    }

    func testTwoPinsMakeASplitOnThePageToo() throws {
        let page = pin("page"), other = pin("other")
        XCTAssertTrue(drop(other, on: page, .left))
        XCTAssertEqual(try XCTUnwrap(store.pinned(in: space.id).first).kind, .split)
    }
}

// MARK: A pointer's secondary click on a row

@MainActor
final class SidebarSecondaryClickTests: XCTestCase {
    private let first = UUID(), second = UUID(), third = UUID()

    /// A list 320 wide from y 100 to 500: a heading, then three rows 26 high with gaps of 14 between them (a row's frame is its label, not the row).
    private func state() -> SidebarDragState {
        let state = SidebarDragState()
        state.listFrame = CGRect(x: 0, y: 100, width: 320, height: 400)
        state.frames = [
            .section(.pinned): CGRect(x: 16, y: 110, width: 200, height: 20),
            .row(first): CGRect(x: 16, y: 150, width: 280, height: 26),
            .row(second): CGRect(x: 16, y: 190, width: 280, height: 26),
            .row(third): CGRect(x: 16, y: 230, width: 280, height: 26),
        ]
        return state
    }

    func testAClickOnARowIsThatRowAndBetweenTwoRowsIsTheNearer() {
        let state = state()
        XCTAssertEqual(state.row(at: CGPoint(x: 100, y: 160)), first)
        XCTAssertEqual(state.row(at: CGPoint(x: 100, y: 203)), second)
        XCTAssertEqual(state.row(at: CGPoint(x: 100, y: 181)), first, "the gap below a row is its own")
        XCTAssertEqual(state.row(at: CGPoint(x: 100, y: 185)), second, "and the gap above the next is the next's")
        XCTAssertEqual(state.row(at: CGPoint(x: 100, y: 250)), third)
    }

    func testAClickOnAHeadingOrOutsideTheListOrBelowTheLastRowIsNoRow() {
        let state = state()
        XCTAssertNil(state.row(at: CGPoint(x: 100, y: 120)), "a heading has no row actions")
        XCTAssertNil(state.row(at: CGPoint(x: 100, y: 400)), "empty space under the rows")
        XCTAssertNil(state.row(at: CGPoint(x: 400, y: 160)), "beside the list")
        XCTAssertNil(state.row(at: CGPoint(x: 100, y: 60)), "above the list")
        XCTAssertNil(SidebarDragState().row(at: CGPoint(x: 10, y: 10)), "a list with nothing in it")
    }

    func testAClickOnSomethingBetweenTwoRowsIsNeitherRowsAndNextToARowIsThatRows() {
        let state = SidebarDragState()
        state.listFrame = CGRect(x: 0, y: 100, width: 320, height: 400)
        state.frames = [.row(first): CGRect(x: 16, y: 150, width: 280, height: 26), .row(second): CGRect(x: 16, y: 260, width: 280, height: 26)]
        XCTAssertEqual(state.row(at: CGPoint(x: 100, y: 160)), first)
        XCTAssertNil(state.row(at: CGPoint(x: 100, y: 215)), "a button (New Folder) or the Snoozed rows between the two are not a row's: Delete is in a row's actions")
        XCTAssertEqual(state.row(at: CGPoint(x: 100, y: 255)), second, "right above a row is the row's own cell")
    }

    func testAClickAsksForTheActionsOfTheRowUnderItExceptWhileARowIsCarried() throws {
        let store = TabStore()
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://a.example/")!, title: "a", in: store.spaces[0].id))
        let state = SidebarDragState()
        state.listFrame = CGRect(x: 0, y: 100, width: 320, height: 400)
        state.frames = [.row(tab.id): CGRect(x: 16, y: 150, width: 280, height: 26), .row(first): CGRect(x: 16, y: 190, width: 280, height: 26)]
        var asked: [UUID] = []
        let coordinator = SidebarCarryRecognizer.Coordinator(state: state, store: store, joined: { _ in }, actions: { asked.append($0) })
        coordinator.secondaryClick(at: CGPoint(x: 100, y: 160))
        XCTAssertEqual(asked, [tab.id], "the tab under the pointer")
        coordinator.secondaryClick(at: CGPoint(x: 100, y: 200))
        XCTAssertEqual(asked, [tab.id], "a row that is not a tab of the store (gone since) is not asked for")
        coordinator.secondaryClick(at: CGPoint(x: 100, y: 450))
        XCTAssertEqual(asked, [tab.id], "empty space is no row")
        state.lift(tab.id, at: CGPoint(x: 100, y: 160))
        coordinator.secondaryClick(at: CGPoint(x: 100, y: 160))
        XCTAssertEqual(asked, [tab.id], "nothing opens under a carried row")
    }

    func testOnlyAPointersSecondaryButtonIsRecognised() {
        let click = SidebarCarryRecognizer.secondaryClick()
        XCTAssertEqual(click.buttonMaskRequired, .secondary, "the right button, not the primary one (a click selects)")
        XCTAssertEqual(click.allowedTouchTypes.map(\.intValue), [UITouch.TouchType.indirectPointer.rawValue],
                       "a pointer only: a finger's press is the carry and its actions are the still press")
        XCTAssertEqual(click.numberOfTapsRequired, 1)
        XCTAssertFalse(click.cancelsTouchesInView, "the click does not take the touches of the rows")
    }
}

// MARK: How a drop is drawn

@MainActor
final class SidebarDropValidationTests: XCTestCase {
    /// A tab carried onto another Profile's Space, or a folder with pages in it, says which pages changed Profile: the picture of the old Profile's page goes (the card
    /// in the switcher would still show it, signed in, after the old Profile's data was cleared), and the extensions are told of every page.
    func testAMoveToAnotherProfileSaysWhichPagesChangedProfile() throws {
        let store = TabStore(snapshot: TabStore.freshSnapshot())
        let home = store.spaces[0]
        let work = store.addProfile(named: "Work")
        let office = try XCTUnwrap(store.spaces(in: work.id).first)
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://work.example/")!, in: home.id))
        let folder = try XCTUnwrap(store.createFolder(named: "Reading", in: home.id))
        let inFolder = try XCTUnwrap(store.addPin(url: URL(string: "https://in.example/")!, title: "In", in: home.id, parentID: folder.id, id: UUID(), origin: .user))
        var records: [ChangeRecord] = []
        store.onChange = { records.append($0) }

        XCTAssertTrue(store.move(tab.id, to: Placement(section: .today, spaceID: office.id, parentID: nil, index: nil)))
        XCTAssertEqual(records.last?.changedProfile, [tab.id])
        XCTAssertTrue(store.move(folder.id, to: Placement(section: .pinned, spaceID: office.id, parentID: nil, index: nil)))
        XCTAssertEqual(records.last?.ids, [folder.id], "the folder moved")
        XCTAssertEqual(records.last?.changedProfile, [inFolder.id], "and the page inside it changed Profile with it")
        XCTAssertTrue(store.move(tab.id, to: Placement(section: .today, spaceID: office.id, parentID: nil, index: 0)))
        XCTAssertEqual(records.last?.changedProfile, [], "a move inside one Profile changes none")
    }


    /// The tab is let go over the footer's buttons, below the list: nothing is dropped there (it used to resolve to the last row, and unpin a pin let go over Settings).
    func testAReleaseBelowOrAboveTheListDropsNothingButOneOnItAndJustPastItsEndDoes() throws {
        let store = TabStore(snapshot: TabStore.freshSnapshot())
        let space = store.spaces[0]
        let pin = try XCTUnwrap(store.addPin(url: URL(string: "https://saved.example/")!, title: "Saved", in: space.id, id: UUID(), origin: .user))
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://tab.example/")!, in: space.id))
        let state = SidebarDragState()
        state.listFrame = CGRect(x: 0, y: 100, width: 320, height: 400)
        state.frames = [.row(pin.id): CGRect(x: 16, y: 150, width: 280, height: 26), .row(tab.id): CGRect(x: 16, y: 190, width: 280, height: 26)]
        state.dragging = pin.id
        XCTAssertNotNil(state.resolve(pin.id, at: CGPoint(x: 100, y: 230), in: store), "on the list, below its last row: the end of it")
        XCTAssertNotNil(state.resolve(pin.id, at: CGPoint(x: 100, y: 515), in: store), "a little past its end")
        XCTAssertNil(state.resolve(pin.id, at: CGPoint(x: 100, y: 560), in: store), "over the footer")
        XCTAssertNil(state.resolve(pin.id, at: CGPoint(x: 100, y: 40), in: store), "above the list")
    }

    /// While the Space's search box filters the list, nothing is carried or dropped: the list is the search's, and a folder is drawn open or closed by the result where a drop
    /// reads the folder's own state. A carry that was under way when the query began is cancelled; when the query ends the same list takes a carry again.
    func testNothingIsLiftedResolvedOrMovedWhileASearchQueryIsActive() throws {
        let store = TabStore(snapshot: TabStore.freshSnapshot())
        let space = store.spaces[0]
        let pin = try XCTUnwrap(store.addPin(url: URL(string: "https://saved.example/")!, title: "Saved", in: space.id, id: UUID(), origin: .user))
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://tab.example/")!, in: space.id))
        let state = SidebarDragState()
        state.listFrame = CGRect(x: 0, y: 100, width: 320, height: 400)
        state.frames = [.row(pin.id): CGRect(x: 16, y: 150, width: 280, height: 26), .row(tab.id): CGRect(x: 16, y: 190, width: 280, height: 26)]
        let aim = CGPoint(x: 100, y: 163)          // onto the pin's row: the tab is pinned after it

        state.carryOff = true
        state.lift(tab.id, at: CGPoint(x: 100, y: 200), in: store)
        XCTAssertFalse(state.isDragging, "nothing is lifted")
        XCTAssertNil(state.resolve(tab.id, at: aim, in: store), "no drop is resolved, on a row or past the list")
        XCTAssertNil(state.resolve(tab.id, at: CGPoint(x: 100, y: 230), in: store))
        XCTAssertNil(state.drop(at: aim, in: store))
        XCTAssertEqual(store.node(tab.id)?.section, .today, "and nothing moved")

        // a carry under way when the query begins is cancelled, not dropped
        state.carryOff = false
        state.lift(tab.id, at: CGPoint(x: 100, y: 200), in: store)
        XCTAssertTrue(state.isDragging)
        state.carryOff = true
        XCTAssertFalse(state.isDragging)
        XCTAssertEqual(store.node(tab.id)?.section, .today)

        // (control) with the query cleared the same carry pins the tab
        state.carryOff = false
        state.lift(tab.id, at: CGPoint(x: 100, y: 200), in: store)
        state.drop(at: aim, in: store)
        XCTAssertEqual(store.node(tab.id)?.section, .pinned, "carry comes back when the query is cleared")
    }

    /// The picture of a page in the tab switcher goes when the page goes to another Profile: it shows what the old Profile's session had (signed in), and must not outlive
    /// the old Profile's data in the new Profile's switcher.
    func testThePictureOfAPageThatMovedToAnotherProfileIsRemoved() throws {
        let directory = makeTempDirectory()
        let env = makeEnvironment(directory: directory)
        let store = env.store
        let work = store.addProfile(named: "Work")
        let office = try XCTUnwrap(store.spaces(in: work.id).first)
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://work.example/")!, in: store.spaces[0].id))
        let picture = UIGraphicsImageRenderer(size: CGSize(width: 8, height: 8)).jpegData(withCompressionQuality: 0.8) { $0.fill(CGRect(x: 0, y: 0, width: 8, height: 8)) }
        try picture.write(to: directory.appendingPathComponent("tab-snapshots/\(tab.id.uuidString).jpg"))
        XCTAssertNotNil(env.snapshots.image(for: tab.id), "its picture, from the old Profile's session")
        XCTAssertTrue(store.move(tab.id, to: Placement(section: .today, spaceID: store.spaces[0].id, parentID: nil, index: 0)))
        XCTAssertNotNil(env.snapshots.image(for: tab.id), "a move inside its Profile keeps it")
        XCTAssertTrue(store.move(tab.id, to: Placement(section: .today, spaceID: office.id, parentID: nil, index: nil)))
        XCTAssertNil(env.snapshots.image(for: tab.id), "in another Profile it has none until the page is loaded there and pictured again")
    }

    /// The tab is moved by the desktop (a sync arrives) while the finger carries it: letting go does not move it back to where the aim, drawn for the old place, pointed.
    func testACarryLetGoAfterTheTabWasMovedElsewhereDoesNothing() throws {
        func carry(moveFirst: Bool) throws -> (store: TabStore, tab: UUID, office: UUID) {
            let store = TabStore(snapshot: TabStore.freshSnapshot())
            let home = store.spaces[0]
            let work = store.addProfile(named: "Work")
            let office = try XCTUnwrap(store.spaces(in: work.id).first)
            let pin = try XCTUnwrap(store.addPin(url: URL(string: "https://saved.example/")!, title: "Saved", in: home.id, id: UUID(), origin: .user))
            let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://tab.example/")!, in: home.id))
            let state = SidebarDragState()
            state.listFrame = CGRect(x: 0, y: 100, width: 320, height: 400)
            state.frames = [.row(pin.id): CGRect(x: 16, y: 150, width: 280, height: 26), .row(tab.id): CGRect(x: 16, y: 190, width: 280, height: 26)]
            state.lift(tab.id, at: CGPoint(x: 100, y: 200), in: store)
            if moveFirst { XCTAssertTrue(store.move(tab.id, to: Placement(section: .today, spaceID: office.id, parentID: nil, index: nil))) }
            state.drop(at: CGPoint(x: 100, y: 163), in: store)          // onto the pin's row: the tab is pinned after it
            return (store, tab.id, office.id)
        }
        let control = try carry(moveFirst: false)
        XCTAssertEqual(control.store.node(control.tab)?.section, .pinned, "(control) let go where it was aimed, the tab is pinned")
        let moved = try carry(moveFirst: true)
        XCTAssertEqual(moved.store.node(moved.tab)?.spaceID, moved.office, "it stays in the Space it was moved to")
        XCTAssertEqual(moved.store.node(moved.tab)?.section, .today, "and is not pinned back where the aim pointed")
    }

    /// A drop that was resolved against a Space that has gone since (the Hub deleted it while the finger was down) changes nothing: the pin is not unpinned, and it keeps its
    /// saved address, and no change is recorded.
    func testADropOnASpaceThatHasGoneDoesNotUnpinAndClearTheSavedAddress() throws {
        let store = TabStore(snapshot: TabStore.freshSnapshot())
        let space = store.spaces[0]
        let pin = try XCTUnwrap(store.addPin(url: URL(string: "https://saved.example/")!, title: "Saved", in: space.id, id: UUID(), origin: .user))
        var changes = 0
        store.onChange = { _ in changes += 1 }
        let gone = Placement(section: .today, spaceID: UUID(), parentID: nil, index: 0)
        XCTAssertFalse(SidebarDrop.apply(SidebarDrop.Resolution(action: .place(gone), shown: .onto), dragged: pin.id, in: store))
        let after = try XCTUnwrap(store.node(pin.id))
        XCTAssertEqual(after.section, .pinned, "still a pin")
        XCTAssertEqual(after.savedURL, URL(string: "https://saved.example/"), "with its saved address")
        XCTAssertEqual(changes, 0, "nothing was recorded, saved or synced")
        // and a folder that has gone: a tab carried into it is not pinned
        let tab = try XCTUnwrap(store.addTab(url: URL(string: "https://tab.example/")!, in: space.id))
        let before = changes                        // (making the tab was a change)
        let folderGone = Placement(section: .pinned, spaceID: space.id, parentID: UUID(), index: nil)
        XCTAssertFalse(SidebarDrop.apply(SidebarDrop.Resolution(action: .place(folderGone), shown: .onto), dragged: tab.id, in: store))
        XCTAssertEqual(store.node(tab.id)?.section, .today, "still a tab: it was not pinned on the way to a folder that is not there")
        XCTAssertEqual(changes, before)
    }
}

@MainActor
final class SidebarIndicatorTests: XCTestCase {
    private let first = UUID(), second = UUID(), third = UUID()

    /// Three rows 26 high (a row's frame is its label) with 14 between them: the list's separators are halfway across each gap.
    private func state() -> SidebarDragState {
        let state = SidebarDragState()
        state.frames = [
            .row(first): CGRect(x: 16, y: 150, width: 280, height: 26),
            .row(second): CGRect(x: 16, y: 190, width: 280, height: 26),
            .row(third): CGRect(x: 16, y: 230, width: 280, height: 26),
        ]
        state.dragging = UUID()
        return state
    }

    func testALineIsDrawnOnTheSeparatorBetweenTwoRowsNotAtTheEdgeOfALabel() {
        let state = state()
        state.mark = .row(second, .before)
        XCTAssertEqual(state.indicator(), .line(CGRect(x: 16, y: 181, width: 280, height: 4)), "halfway across the gap above the second row (183)")
        state.mark = .row(first, .after)
        XCTAssertEqual(state.indicator(), .line(CGRect(x: 16, y: 181, width: 280, height: 4)), "the same place from the row above: one separator, one line")
        state.mark = .row(third, .after)
        XCTAssertEqual(state.indicator(), .line(CGRect(x: 16, y: 262, width: 280, height: 4)), "below the last row: 8 below it, not out at the end of its place")
    }

    func testADropOnAFolderIsAnOutlineAndOnAPageThatWouldJoinItIsASlotBesideIt() {
        let state = state()
        state.mark = .row(second, .onto)
        state.markAction = .place(Placement(section: .pinned, spaceID: UUID(), parentID: second, index: nil))
        guard case .outline(let outline)? = state.indicator() else { return XCTFail("a folder takes the tab: an outline, \(String(describing: state.indicator()))") }
        XCTAssertGreaterThan(outline.height, 26, "round the row, not round its text")
        XCTAssertFalse(state.makesRoom(second), "a folder makes no room")

        state.markAction = .joinSplit(target: second)
        XCTAssertTrue(state.makesRoom(second), "a page that would be joined makes room beside itself")
        guard case .slot(let slot)? = state.indicator() else { return XCTFail("a slot, \(String(describing: state.indicator()))") }
        XCTAssertGreaterThanOrEqual(slot.minX, 16 + 140, "the right half of the row")
        XCTAssertEqual(slot.midY, 203, accuracy: 1, "level with the row")
        state.markAction = .addToSplit(split: second)
        XCTAssertTrue(state.makesRoom(second), "so does a split that would take another pane")
    }

    func testNoRoomIsMadeForAnotherRowOrAnotherZoneOrNothingMarked() {
        let state = state()
        state.markAction = .joinSplit(target: second)
        state.mark = .row(second, .onto)
        XCTAssertFalse(state.makesRoom(first), "only the row the tab is over")
        state.mark = .row(second, .after)
        XCTAssertFalse(state.makesRoom(second), "between rows there is no slot")
        state.mark = nil
        XCTAssertNil(state.indicator())
        state.mark = .section(.pinned)
        XCTAssertNil(state.indicator(), "a heading lights itself")
    }

    func testTheRowsPlacesRunHalfwayToTheirNeighboursAndTheAimedPlaceFindsTheRowUnderIt() {
        let state = state()
        let places = state.regions()
        XCTAssertEqual(places.count, 3)
        XCTAssertEqual(places[0].region.maxY, 183, accuracy: 0.01)
        XCTAssertEqual(places[1].region.minY, 183, accuracy: 0.01)
        XCTAssertEqual(places[1].region.maxY, 223, accuracy: 0.01)
        XCTAssertEqual(state.entry(at: 222)?.key, .row(second))
        XCTAssertEqual(state.entry(at: 224)?.key, .row(third))
        XCTAssertEqual(state.entry(at: 900)?.key, .row(third), "past the last row it is still the last")
        XCTAssertEqual(state.entry(at: -50)?.key, .row(first), "above the first it is still the first")
    }

    func testTheLineUnderAnOpenFoldersHeadingStartsWhereItsRowsDoAndNotWhereTheHeadingDoes() {
        let folder = UUID(), child = UUID()
        let state = SidebarDragState()
        state.frames = [.row(folder): CGRect(x: 16, y: 150, width: 280, height: 26), .row(child): CGRect(x: 40, y: 190, width: 256, height: 26)]
        state.dragging = UUID()
        state.mark = .row(folder, .after)
        state.markAction = .place(Placement(section: .pinned, spaceID: UUID(), parentID: folder, index: 0))
        XCTAssertEqual(state.indicator(), .line(CGRect(x: 40, y: 181, width: 256, height: 4)), "the top of the folder's rows: indented like them, under the heading")

        state.markAction = .place(Placement(section: .pinned, spaceID: UUID(), parentID: nil, index: 3))
        XCTAssertEqual(state.indicator(), .line(CGRect(x: 16, y: 181, width: 280, height: 4)), "below a closed folder (a place beside it) the line is the heading's own")

        state.frames = [.row(folder): CGRect(x: 16, y: 150, width: 280, height: 26)]
        state.markAction = .place(Placement(section: .pinned, spaceID: UUID(), parentID: folder, index: 0))
        XCTAssertEqual(state.indicator()?.lineLeft ?? -1, 38, accuracy: 0.01, "an open folder with nothing in it yet: indented a little")
    }

    func testTheLastRowOfAFolderHasItsLineBelowItAtItsOwnIndent() {
        let child = UUID()
        let state = SidebarDragState()
        state.frames = [.row(child): CGRect(x: 40, y: 190, width: 256, height: 26)]
        state.dragging = UUID()
        state.mark = .row(child, .after)
        state.markAction = .place(Placement(section: .pinned, spaceID: UUID(), parentID: UUID(), index: 5))
        XCTAssertEqual(state.indicator(), .line(CGRect(x: 40, y: 222, width: 256, height: 4)), "8 below the row, however far its place reaches")
    }

    func testTheCarriedTabStandsAboveALineSoThatTheLineIsAlwaysSeenAndIsAimedByItsCentreOtherwise() {
        let state = state()
        state.location = CGPoint(x: 120, y: 184)
        state.mark = .row(second, .before)
        XCTAssertEqual(state.cardCenter().x, 120, "it keeps the finger's side to side")
        XCTAssertEqual(state.cardCenter().y, 183 - SidebarDragState.cardLiftAboveLine, accuracy: 0.01, "above the line (halfway across the gap: 183), a half of its height and a little more")
        XCTAssertLessThan(state.cardCenter().y + 20, 183 - 2, "its bottom edge (20 below its centre) is clear of the 4 pt line")

        state.location = CGPoint(x: 150, y: 190)
        XCTAssertEqual(state.cardCenter().y, 183 - SidebarDragState.cardLiftAboveLine, accuracy: 0.01, "the line is the same line wherever the finger is within its place: the tab does not follow it up and down")

        state.mark = .row(second, .onto)
        state.markAction = .place(Placement(section: .pinned, spaceID: UUID(), parentID: second, index: nil))
        XCTAssertEqual(state.cardCenter(), CGPoint(x: 150, y: 190), "over a folder's outline it is held where it is aimed")
        state.mark = nil
        XCTAssertEqual(state.cardCenter(), CGPoint(x: 150, y: 190), "with nothing marked as well")
    }

    func testALineStaysBesideItsRowWhereOtherThingsStandBetweenRowsAndRunsToTheListsEdge() {
        let state = SidebarDragState()
        let last = UUID()
        state.frames = [.row(last): CGRect(x: 40, y: 190, width: 120, height: 24), .section(.today): CGRect(x: 16, y: 300, width: 100, height: 20)]
        state.listFrame = CGRect(x: 0, y: 100, width: 320, height: 600)
        state.dragging = UUID()
        state.mark = .row(last, .after)
        state.markAction = .place(Placement(section: .pinned, spaceID: UUID(), parentID: UUID(), index: 9))
        XCTAssertEqual(state.indicator(), .line(CGRect(x: 40, y: 220, width: 268, height: 4)), "8 below the row (not halfway to a heading 86 below), to 12 short of the list's edge")
        state.mark = .row(last, .before)
        XCTAssertEqual(state.indicator()?.lineLeft, 40)
    }
}

@MainActor
final class SidebarAutoScrollTests: XCTestCase {
    private let top: CGFloat = 200, bottom: CGFloat = 700

    private func speed(_ y: CGFloat) -> CGFloat { SidebarAutoScroll.velocity(y: y, top: top, bottom: bottom) }

    func testTheListStandsStillAwayFromItsEdges() {
        for y in stride(from: top + SidebarAutoScroll.zone, through: bottom - SidebarAutoScroll.zone, by: 20) { XCTAssertEqual(speed(y), 0, "at \(y)") }
    }

    func testItGoesUpAtTheTopAndDownAtTheBottomSlowlyWhereTheZoneBegins() {
        XCTAssertLessThan(speed(top + 40), 0)
        XCTAssertGreaterThan(speed(bottom - 40), 0)
        XCTAssertEqual(speed(top + SidebarAutoScroll.zone - 1), -SidebarAutoScroll.slowest, accuracy: 2, "just inside the zone: the slowest")
        XCTAssertEqual(speed(bottom - SidebarAutoScroll.zone + 1), SidebarAutoScroll.slowest, accuracy: 2)
    }

    func testTheFurtherOutTheFasterAndNeverFasterThanTheFastest() {
        let depths: [CGFloat] = [0, 20, 40, 72, 100, 128, 200]
        let up = depths.map { -speed(top + SidebarAutoScroll.zone - $0 - 1) }
        let down = depths.map { speed(bottom - SidebarAutoScroll.zone + $0 + 1) }
        for series in [up, down] {
            XCTAssertEqual(series, series.sorted(), "never slower the further out")
            XCTAssertLessThan(series[1], series[3], "and noticeably faster")
            XCTAssertEqual(series.last ?? 0, SidebarAutoScroll.fastest, accuracy: 0.01, "capped")
        }
        XCTAssertEqual(speed(top - 500), -SidebarAutoScroll.fastest, accuracy: 0.01, "far above the list: the top speed, not more")
    }

    func testAShortListStillHasAMiddleThatStandsStill() {
        XCTAssertEqual(SidebarAutoScroll.velocity(y: 150, top: 100, bottom: 200), 0, "the middle third of a list 100 pt high")
        XCTAssertNotEqual(SidebarAutoScroll.velocity(y: 105, top: 100, bottom: 200), 0)
        XCTAssertEqual(SidebarAutoScroll.velocity(y: 100, top: 300, bottom: 300), 0, "no list, no scrolling")
    }
}

extension SidebarDragState.Indicator {
    /// The line's left edge, for tests that care only about where it starts.
    var lineLeft: CGFloat? { if case .line(let rect) = self { rect.minX } else { nil } }
}
