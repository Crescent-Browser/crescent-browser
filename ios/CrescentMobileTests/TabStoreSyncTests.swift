import XCTest
@testable import Crescent

/// `TabStore.syncedTree` and `applySyncedTree`: the part of the model the desktop shares, in and out.
@MainActor
final class TabStoreSyncTests: XCTestCase {
    private func tree(_ entities: [SyncedEntity]) -> SyncedTree {
        var t = SyncedTree()
        for e in entities { t.add(e) }
        return t
    }
    private func profile(_ id: String, _ name: String = "Desk") -> SyncedEntity { SyncedEntity(id: id, kind: .profile, parent: "root", name: name) }
    private func space(_ id: String, in profile: String, _ name: String = "Space", theme: String? = "tidepool") -> SyncedEntity {
        SyncedEntity(id: id, kind: .space, parent: profile, name: name, icon: "briefcase.fill", theme: theme)
    }
    private func folder(_ id: String, in parent: String, _ name: String = "Folder") -> SyncedEntity { SyncedEntity(id: id, kind: .folder, parent: parent, name: name) }
    private func pin(_ id: String, in parent: String, _ title: String = "Pin", _ url: String? = nil) -> SyncedEntity {
        SyncedEntity(id: id, kind: .pin, parent: parent, url: url ?? "https://example.com/\(id)", title: title)
    }

    func testTheDesktopsTreeBecomesProfilesSpacesFoldersPinsAndFavorites() {
        let store = TabStore()
        var map = SyncIDMap()
        let born = store.syncedTree(map: &map).entities.keys
        let desired = tree([profile("prof-desk"), space("space-a", in: "prof-desk", "Work"), space("space-b", in: "prof-desk", "Home"),
                            folder("fold", in: "space-a", "Docs"), pin("pin-1", in: "fold", "Spec"), pin("pin-2", in: "space-a", "Mail"),
                            pin("fav-1", in: "fav:prof-desk", "Inbox")])
        XCTAssertTrue(store.applySyncedTree(desired, map: &map, vault: "v", removed: Set(born)))
        XCTAssertEqual(store.profiles.map(\.name), ["Desk"], "the born-with Profile was replaced")
        XCTAssertEqual(store.spaces.map(\.name), ["Work", "Home"])
        XCTAssertEqual(store.spaces.first?.themeID, "tidepool"); XCTAssertEqual(store.spaces.first?.symbol, "briefcase.fill")
        let work = store.spaces[0]
        XCTAssertEqual(store.pinned(in: work.id).map(\.displayTitle), ["Docs", "Mail"])
        let docs = store.pinned(in: work.id)[0]
        XCTAssertEqual(docs.kind, .folder)
        XCTAssertEqual(store.children(of: docs.id).map(\.displayTitle), ["Spec"])
        XCTAssertEqual(store.favorites(in: store.profiles[0].id).map(\.displayTitle), ["Inbox"])
        XCTAssertEqual(store.nodes.first { $0.title == "Spec" }?.savedURL, URL(string: "https://example.com/pin-1"))
        // and it reads back as the same tree
        XCTAssertEqual(store.syncedTree(map: &map).entities.mapValues { [$0.name, $0.title, $0.url] }, desired.entities.mapValues { [$0.name, $0.title, $0.url] })
    }

    func testApplyingTheSameTreeAgainChangesNothingAndTellsNobody() {
        let store = TabStore()
        var map = SyncIDMap()
        let desired = tree([profile("p"), space("s", in: "p"), pin("a", in: "s"), pin("b", in: "s")])
        store.applySyncedTree(desired, map: &map, vault: "v", removed: Set(store.syncedTree(map: &map).entities.keys))
        var changes = 0
        store.onChange = { _ in changes += 1 }
        let before = store.snapshot
        XCTAssertFalse(store.applySyncedTree(desired, map: &map, vault: "v", removed: []))
        XCTAssertEqual(store.snapshot, before)
        XCTAssertEqual(changes, 0)
    }

    func testChangesFromTheDesktopUpdateRenameReorderMoveAndRemove() {
        let store = TabStore()
        var map = SyncIDMap()
        var t = tree([profile("p"), space("s", in: "p"), folder("f", in: "s"), pin("a", in: "s", "A"), pin("b", in: "s", "B"), pin("c", in: "f", "C")])
        store.applySyncedTree(t, map: &map, vault: "v", removed: Set(store.syncedTree(map: &map).entities.keys))
        let space0 = store.spaces[0]
        let aID = map.local(for: "a"), bID = map.local(for: "b"), cID = map.local(for: "c")
        // the person opens A and it navigates away; Today has a tab
        store.recordNavigation(aID, url: URL(string: "https://elsewhere.example/"), title: "Elsewhere")
        store.addTab(url: URL(string: "https://example.org/"), title: "Today tab", in: space0.id)
        // the desktop: renames B, puts B first, moves C out of the folder, removes A, changes the space name
        t.entities["b"]?.title = "B renamed"; t.entities["s"]?.name = "Space renamed"
        t.entities["c"]?.parent = "s"; t.order["f"] = []; t.order["s"] = ["b", "c", "f"]
        t.entities["a"] = nil
        store.applySyncedTree(t, map: &map, vault: "v", removed: ["a"])
        XCTAssertEqual(store.space(space0.id)?.name, "Space renamed")
        XCTAssertEqual(store.pinned(in: space0.id).map(\.displayTitle), ["B renamed", "C", "Folder"])
        XCTAssertNil(store.node(aID), "A was removed on the desktop")
        XCTAssertEqual(store.node(cID)?.parentID, nil)
        XCTAssertEqual(store.node(bID)?.title, "B renamed")
        XCTAssertEqual(store.today(in: space0.id).map(\.displayTitle), ["Today tab"], "Today tabs are not the desktop's to change")
    }

    func testAPinThatNavigatedKeepsItsPageWhenOnlyTheSavedAddressChangesAndFollowsItWhenItDidNot() {
        let store = TabStore()
        var map = SyncIDMap()
        var t = tree([profile("p"), space("s", in: "p"), pin("moved", in: "s", "M", "https://one.example/"), pin("still", in: "s", "S", "https://two.example/")])
        store.applySyncedTree(t, map: &map, vault: "v", removed: Set(store.syncedTree(map: &map).entities.keys))
        let moved = map.local(for: "moved"), still = map.local(for: "still")
        store.recordNavigation(moved, url: URL(string: "https://deep.example/page"), title: nil)
        t.entities["moved"]?.url = "https://one-new.example/"; t.entities["still"]?.url = "https://two-new.example/"
        store.applySyncedTree(t, map: &map, vault: "v", removed: [])
        XCTAssertEqual(store.node(moved)?.savedURL, URL(string: "https://one-new.example/"))
        XCTAssertEqual(store.node(moved)?.url, URL(string: "https://deep.example/page"), "the page the person is on is not pulled away")
        XCTAssertEqual(store.node(still)?.url, URL(string: "https://two-new.example/"), "a pin that had not navigated follows its saved address")
    }

    func testASpaceThatStillHasTodayTabsIsNotRemovedAndWhatThePhoneMadeSurvives() {
        let store = TabStore()
        var map = SyncIDMap()
        var t = tree([profile("p"), space("s1", in: "p", "One"), space("s2", in: "p", "Two"), pin("x", in: "s1")])
        store.applySyncedTree(t, map: &map, vault: "v", removed: Set(store.syncedTree(map: &map).entities.keys))
        let one = map.local(for: "s1")
        store.addTab(url: URL(string: "https://example.org/open"), title: "Open", in: one)
        let mine = store.addPin(url: URL(string: "https://mine.example/")!, title: "Mine", in: map.local(for: "s2"))   // not on the Hub yet
        // the desktop removes space One and its pin
        t.entities["s1"] = nil; t.entities["x"] = nil; t.order["p"] = ["s2"]; t.order["s1"] = nil
        store.applySyncedTree(t, map: &map, vault: "v", removed: ["s1", "x"])
        XCTAssertNotNil(store.space(one), "the Space with an open tab stays, so no open page is lost")
        XCTAssertNil(store.node(map.local(for: "x")), "its pin is gone")
        XCTAssertNotNil(store.node(mine!.id), "a pin the phone made and has not sent yet stays")
    }

    func testIdsMapBothWaysAndFromTheDesktopsOwnNames() {
        var map = SyncIDMap()
        let uuid = UUID()
        XCTAssertEqual(map.local(for: uuid.uuidString.lowercased()), uuid, "a UUID id is itself, in any case")
        let named = map.local(for: "pin-1795527295149", vault: "v")
        XCTAssertEqual(map.local(for: "pin-1795527295149", vault: "v"), named, "the same name always gives the same UUID")
        XCTAssertEqual(map.sync(for: named), "pin-1795527295149")
        var other = SyncIDMap()
        XCTAssertEqual(other.local(for: "pin-1795527295149", vault: "v"), named, "and the same on every device")
        var third = SyncIDMap()
        XCTAssertNotEqual(third.local(for: "pin-1795527295149", vault: "another vault"), named, "another vault gives another UUID")
        let mine = UUID()
        XCTAssertEqual(map.sync(for: mine), mine.uuidString, "a node the phone made is named by its UUID")
        XCTAssertEqual(map.local(for: mine.uuidString), mine)
    }

    func testTheModelOffersOnlyWhatTheDesktopCanHold() {
        let store = TabStore()
        var map = SyncIDMap()
        let space = store.spaces[0]
        store.addPin(url: URL(string: "https://ok.example/")!, title: "Ok", in: space.id)
        store.addPin(url: URL(string: "ftp://nope.example/")!, title: "Ftp", in: space.id)
        store.addTab(url: URL(string: "https://tab.example/"), title: "Tab", in: space.id)
        let t = store.syncedTree(map: &map)
        XCTAssertEqual(t.entities.values.filter { $0.kind == .pin }.compactMap(\.title), ["Ok"], "only http and https pins; Today tabs are not synced")
    }
}
