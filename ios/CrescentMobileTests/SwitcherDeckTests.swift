import XCTest
@testable import Crescent

/// What the tab switcher's deck holds (the owner, 2026-12-02: the open pins are cards among the tabs, not a row of pills above them). An Astra review found the cases that the
/// first version got wrong: a Favorite shown in another Profile's Spaces, and a pin unpinned meanwhile listed twice.
@MainActor
final class SwitcherDeckTests: XCTestCase {
    private func url(_ n: String) -> URL { URL(string: "https://\(n).example/")! }

    private struct Fixture {
        let store: TabStore
        let studio: Space, weekend: Space, work: Space
        @MainActor init() {
            store = TabStore()
            studio = store.spaces[0]
            weekend = store.addSpace(named: "Weekend", in: studio.profileID)!
            work = store.spaces(in: store.addProfile(named: "Work").id)[0]
        }
    }

    private func deck(_ f: Fixture, in space: Space, open: [Node], isPrivate: Bool = false) -> [String] {
        SwitcherDeck.cards(store: f.store, isPrivate: isPrivate, filtersBySpace: true, shown: space.id, openPins: open).map(\.displayTitle)
    }

    func testPinsAreCardsBeforeTheTabsAndFavoritesLeadThePins() throws {
        let f = Fixture()
        let tab = try XCTUnwrap(f.store.addTab(url: url("tab"), title: "Tab", in: f.studio.id))
        let pinA = try XCTUnwrap(f.store.addPin(url: url("a"), title: "Pin A", in: f.studio.id))
        let pinB = try XCTUnwrap(f.store.addPin(url: url("b"), title: "Pin B", in: f.studio.id))
        let fav = try XCTUnwrap(f.store.addTab(url: url("fav"), title: "Fav", in: f.studio.id))
        f.store.setFavorite(fav.id, true)
        _ = tab
        XCTAssertEqual(deck(f, in: f.studio, open: [pinB, pinA, fav]), ["Fav", "Pin A", "Pin B", "Tab"],
                       "Favorites first, then the pins in the store's order (not the order they were opened in), then the tabs")
    }

    func testOnlyThePinsThatAreOpenAreInIt() throws {
        let f = Fixture()
        let open = try XCTUnwrap(f.store.addPin(url: url("open"), title: "Open", in: f.studio.id))
        _ = try XCTUnwrap(f.store.addPin(url: url("shut"), title: "Shut", in: f.studio.id))
        XCTAssertEqual(deck(f, in: f.studio, open: [open]), ["Open"])
    }

    func testAPinIsInItsOwnSpacesDeckOnly() throws {
        let f = Fixture()
        let pin = try XCTUnwrap(f.store.addPin(url: url("p"), title: "Pin", in: f.studio.id))
        XCTAssertEqual(deck(f, in: f.studio, open: [pin]), ["Pin"])
        XCTAssertEqual(deck(f, in: f.weekend, open: [pin]), [], "another Space of the same Profile")
        XCTAssertEqual(deck(f, in: f.work, open: [pin]), [], "a Space of another Profile")
    }

    func testAFavoriteIsInEverySpaceOfItsProfileAndInNoOtherProfilesSpaces() throws {
        let f = Fixture()
        let page = try XCTUnwrap(f.store.addTab(url: url("fav"), title: "Fav", in: f.studio.id))
        f.store.setFavorite(page.id, true)
        let fav = try XCTUnwrap(f.store.node(page.id))
        XCTAssertEqual(deck(f, in: f.studio, open: [fav]), ["Fav"])
        XCTAssertEqual(deck(f, in: f.weekend, open: [fav]), ["Fav"], "a sibling Space: a Favorite belongs to the Profile")
        XCTAssertEqual(deck(f, in: f.work, open: [fav]), [], "another Profile's Space does not show it (tapping it would have taken the window back to the first Profile)")
    }

    func testAPinUnpinnedWhileTheSwitcherIsUpIsListedOnceAsATab() throws {
        let f = Fixture()
        let pin = try XCTUnwrap(f.store.addPin(url: url("p"), title: "Pin", in: f.studio.id))
        let stale = [try XCTUnwrap(f.store.node(pin.id))]          // (what the switcher asked for before another window unpinned it)
        f.store.unpin(pin.id)
        let cards = SwitcherDeck.cards(store: f.store, isPrivate: false, filtersBySpace: true, shown: f.studio.id, openPins: stale)
        XCTAssertEqual(cards.map(\.id).count, Set(cards.map(\.id)).count, "no card twice: the deck is ForEach's and the scroll's ids")
        XCTAssertEqual(cards.count, 1)
        XCTAssertEqual(cards.first?.section, .today, "as what it is now")
    }

    func testThePrivateSideHasPrivateTabsOnly() throws {
        let f = Fixture()
        let pin = try XCTUnwrap(f.store.addPin(url: url("p"), title: "Pin", in: f.studio.id))
        let secret = try XCTUnwrap(f.store.addPrivateTab(url: url("s"), profileID: f.studio.profileID))
        XCTAssertEqual(SwitcherDeck.cards(store: f.store, isPrivate: true, filtersBySpace: false, shown: f.studio.id, openPins: [pin]).map(\.id), [secret.id])
    }

    func testWithOneSpaceEverythingIsInOneDeck() throws {
        let f = Fixture()
        let pin = try XCTUnwrap(f.store.addPin(url: url("p"), title: "Pin", in: f.studio.id))
        let tab = try XCTUnwrap(f.store.addTab(url: url("t"), title: "Tab", in: f.work.id))
        let all = SwitcherDeck.cards(store: f.store, isPrivate: false, filtersBySpace: false, shown: f.studio.id, openPins: [pin]).map(\.id)
        XCTAssertEqual(all, [pin.id, tab.id], "unfiltered: the pins, then every tab of the phone")
    }
}
