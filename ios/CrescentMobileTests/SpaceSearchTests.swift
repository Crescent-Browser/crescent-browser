import XCTest
@testable import Crescent

/// The search box at the top of a Space's list (`SpaceSearch`): which pins and folders a query leaves.
@MainActor
final class SpaceSearchTests: XCTestCase {
    private var store: TabStore!
    private var space: Space!

    override func setUp() async throws {
        store = TabStore(snapshot: TabStore.freshSnapshot())
        space = store.spaces[0]
    }

    private func url(_ string: String) -> URL { URL(string: string)! }

    @discardableResult
    private func pin(_ title: String, _ address: String = "https://example.com/", in folder: Node? = nil, name: String? = nil) throws -> Node {
        let node = try XCTUnwrap(store.addPin(url: url(address), title: title, in: space.id, parentID: folder?.id))
        if let name { store.rename(node.id, to: name) }
        return try XCTUnwrap(store.node(node.id))
    }

    private func folder(_ name: String, in parent: Node? = nil) throws -> Node {
        try XCTUnwrap(store.createFolder(named: name, in: space.id, parentID: parent?.id))
    }

    private func search(_ query: String) -> SpaceSearch.Result? {
        SpaceSearch.filter(query, in: space.id, store: store, isAsleep: { store.isAsleep($0) })
    }

    private func titles(_ result: SpaceSearch.Result?) -> Set<String> {
        Set((result?.visible ?? []).compactMap { store.node($0)?.title })
    }

    func testAnEmptyOrBlankQueryFiltersNothing() throws {
        try pin("Alpha")
        XCTAssertNil(search(""))
        XCTAssertNil(search("   \n"))
        XCTAssertEqual(SpaceSearch.words("  Foo   BAR "), ["foo", "bar"])
    }

    func testATitleMatchesWithoutRegardToCaseOrAccents() throws {
        try pin("Café au lait cake")
        try pin("Sourdough starter")
        XCTAssertEqual(titles(search("cafe")), ["Café au lait cake"])
        XCTAssertEqual(titles(search("CAFÉ")), ["Café au lait cake"])
        XCTAssertEqual(titles(search("CAFE AU")), ["Café au lait cake"])
        XCTAssertEqual(titles(search("sourdough")), ["Sourdough starter"])
        let creme = try pin("Crème brûlée")
        XCTAssertEqual(search("creme brulee")?.visible, [creme.id])
        XCTAssertEqual(search("zzz")?.isEmpty, true)
    }

    func testTheNameThePersonGaveAndTheAddressAreSearchedToo() throws {
        let named = try pin("Untitled", "https://a.example.com/x", name: "Budget sheet")
        let byHost = try pin("Something", "https://trails.example.org/coast/path?q=secret")
        let byPath = try pin("Another", "https://b.example.com/Recipes/Gnocchi")
        XCTAssertEqual(search("budget")?.visible, [named.id])
        XCTAssertEqual(search("trails.example")?.visible, [byHost.id], "the host")
        XCTAssertEqual(search("coast/path")?.visible, [byHost.id], "the path")
        XCTAssertEqual(search("gnocchi")?.visible, [byPath.id], "the path, any case")
        XCTAssertEqual(search("secret")?.isEmpty, true, "the query string is not searched")
        XCTAssertEqual(search("untitled")?.visible, [named.id], "the page's own title, as well as the name given")
    }

    func testEveryWordMustBeFound() throws {
        let both = try pin("Lisbon in three days", "https://travel.example.com/lisbon/itinerary")
        try pin("Lisbon trams", "https://trams.example.com/")
        XCTAssertEqual(search("lisbon itinerary")?.visible, [both.id])
        XCTAssertEqual(search("lisbon")?.visible.count, 2)
    }

    func testAMatchIsShownInItsFoldersAndTheRestOfThemIsNot() throws {
        let travel = try folder("Travel")
        let coast = try folder("Coast path", in: travel)
        let hit = try pin("Tide tables", in: coast)
        try pin("Night trains", in: travel)
        let other = try folder("Recipes")
        try pin("Gnocchi", in: other)
        try pin("Loose pin")
        let result = try XCTUnwrap(search("tide"))
        XCTAssertEqual(result.visible, [travel.id, coast.id, hit.id], "the pin and the folders that hold it, nothing beside it")
    }

    func testAFolderWhoseNameMatchesIsShownWithEverythingInIt() throws {
        let recipes = try folder("Recipes")
        let a = try pin("Gnocchi", in: recipes)
        let nested = try folder("Desserts", in: recipes)
        let b = try pin("Tiramisu", in: nested)
        try pin("Unrelated")
        let result = try XCTUnwrap(search("RECIPES"))
        XCTAssertEqual(result.visible, [recipes.id, a.id, nested.id, b.id])
        let inner = try XCTUnwrap(search("desserts"))
        XCTAssertEqual(inner.visible, [recipes.id, nested.id, b.id], "an inner folder: it and what is in it, in the folder that holds it")
    }

    func testAFolderThatMatchesByNameAndHoldsAMatchingPinIsShownOnce() throws {
        let travel = try folder("Travel notes")
        let a = try pin("Travel by night", in: travel)
        XCTAssertEqual(search("travel")?.visible, [travel.id, a.id])
    }

    func testASplitIsOneRowShownWholeWhenAPaneMatches() throws {
        let left = try pin("Left page", "https://example.com/l")
        let right = try pin("Right page", "https://example.com/r")
        let split = try XCTUnwrap(store.makeSplit([left.id, right.id]))
        XCTAssertEqual(split.section, .pinned)
        XCTAssertEqual(search("right")?.visible, [split.id])
        XCTAssertEqual(search("nothing")?.isEmpty, true)
    }

    func testAPinThatIsAsleepIsNotInTheList() throws {
        let sleeping = try pin("Sleeping page")
        store.setSnooze(sleeping.id, until: Date().addingTimeInterval(3600))
        XCTAssertEqual(search("sleeping")?.isEmpty, true, "it is under Snoozed")
    }

    func testTodayTabsAreNotInThePinnedSearch() throws {
        _ = try XCTUnwrap(store.addTab(url: url("https://example.com/t"), title: "Open tab", in: space.id))
        try pin("Pinned page")
        XCTAssertEqual(titles(search("page")), ["Pinned page"])
        XCTAssertEqual(search("open")?.isEmpty, true)
    }

    func testFavoritesAreMatchedWithTheSameWords() throws {
        let tab = try XCTUnwrap(store.addTab(url: url("https://example.com/f"), title: "Café guide", in: space.id))
        store.setFavorite(tab.id, true)
        let favorite = try XCTUnwrap(store.node(tab.id))
        XCTAssertTrue(SpaceSearch.matches(favorite, words: SpaceSearch.words("cafe")))
        XCTAssertFalse(SpaceSearch.matches(favorite, words: SpaceSearch.words("tea")))
    }

    func testTheCacheAnswersOnceUntilTheQueryOrTheLibraryChanges() throws {
        let hit = try pin("Alpha")
        let cache = SpaceSearchCache()
        let now = Date()
        let first = cache.result(for: "alpha", in: space.id, store: store, now: now)
        XCTAssertEqual(first?.visible, [hit.id])
        XCTAssertEqual(cache.result(for: "alpha", in: space.id, store: store, now: now), first)
        let second = try pin("Alpha two")
        XCTAssertEqual(cache.result(for: "alpha", in: space.id, store: store, now: now)?.visible, [hit.id, second.id], "a change of the library is seen")
        XCTAssertEqual(cache.result(for: "two", in: space.id, store: store, now: now)?.visible, [second.id], "so is another query")
        XCTAssertNil(cache.result(for: "", in: space.id, store: store, now: now))
    }

    // MARK: Speed

    /// 600 pins in 40 folders (some inside others), as a big synced library: a query is one walk, and the list's rows ask the cache (no walk).
    func testASpaceOfSixHundredPinsIsFilteredWithinBudget() throws {
        var folders: [Node] = []
        for n in 0..<40 {
            folders.append(try folder("Folder \(n)", in: n % 5 == 4 ? folders[n - 1] : nil))
        }
        for n in 0..<600 {
            let holder = folders[n % 40]
            try pin("Pin \(n) Café", "https://site\(n % 17).example.com/section/\(n)", in: holder)
        }
        XCTAssertEqual(store.nodes.filter(\.isPage).count, 600)

        var result: SpaceSearch.Result?
        let elapsed = ContinuousClock().measure {
            for query in ["pin 59", "cafe", "site3.example", "folder 7", "section/123", "nothing like it"] {
                result = search(query)
            }
        }
        XCTAssertEqual(result?.isEmpty, true)
        let hits = try XCTUnwrap(search("cafe")).visible.count
        XCTAssertEqual(hits, 640, "every pin and every folder that holds one")
        let cache = SpaceSearchCache()
        let now = Date()
        let rows = store.nodes.filter { $0.spaceID == space.id }
        let rowCost = ContinuousClock().measure {
            for row in rows { _ = cache.result(for: "cafe", in: space.id, store: store, now: now)?.visible.contains(row.id) }
        }
        let seconds = Double(elapsed.components.seconds) + Double(elapsed.components.attoseconds) / 1e18
        let rowSeconds = Double(rowCost.components.seconds) + Double(rowCost.components.attoseconds) / 1e18
        print(String(format: "SPACE_SEARCH_TIMING 6 queries %.4fs, %d rows through the cache %.4fs", seconds, rows.count, rowSeconds))
        // A few milliseconds here. The budget is wide so a slow Simulator never fails correct code.
        XCTAssertLessThan(elapsed, .seconds(3))
        XCTAssertLessThan(rowCost, .seconds(3))
    }
}
