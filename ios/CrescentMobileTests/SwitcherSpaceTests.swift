import XCTest
@testable import Crescent

/// The tab switcher shows one Space's tabs at a time when there are several (owner, 2026-12-02): which tabs those are.
@MainActor
final class SwitcherSpaceTests: XCTestCase {
    private func store() throws -> (TabStore, studio: Space, weekend: Space) {
        let store = TabStore()
        let studio = store.spaces[0]
        let weekend = try XCTUnwrap(store.addSpace(named: "Weekend", in: studio.profileID))
        return (store, studio, weekend)
    }

    func testASpacesTabsAreOnlyItsOwnAndTogetherTheyAreTheWholeList() throws {
        let (store, studio, weekend) = try store()
        let a = try XCTUnwrap(store.addTab(url: URL(string: "https://a.example/"), in: studio.id))
        let b = try XCTUnwrap(store.addTab(url: URL(string: "https://b.example/"), in: weekend.id))
        let c = try XCTUnwrap(store.addTab(url: URL(string: "https://c.example/"), in: studio.id))
        XCTAssertEqual(store.phoneTabs(in: studio.id).map(\.id), [a.id, c.id], "Studio's, oldest first")
        XCTAssertEqual(store.phoneTabs(in: weekend.id).map(\.id), [b.id])
        XCTAssertEqual(Set(store.phoneTabs(in: studio.id).map(\.id)).union(store.phoneTabs(in: weekend.id).map(\.id)), Set(store.phoneTabs().map(\.id)), "every tab is in one of them")
    }

    func testASpaceWithNothingOpenHasNoTabsAndAnotherSpaceIsUntouched() throws {
        let (store, studio, weekend) = try store()
        _ = try XCTUnwrap(store.addTab(url: URL(string: "https://a.example/"), in: studio.id))
        XCTAssertTrue(store.phoneTabs(in: weekend.id).isEmpty)
        XCTAssertEqual(store.phoneTabs(in: studio.id).count, 1)
        XCTAssertTrue(store.phoneTabs(in: UUID()).isEmpty, "a Space that is not there has none")
    }

    func testAPaneOfASplitCountsInItsSpaceAsTheOneInFront() throws {
        let (store, studio, weekend) = try store()
        let a = try XCTUnwrap(store.addTab(url: URL(string: "https://a.example/"), in: studio.id))
        let b = try XCTUnwrap(store.addTab(url: URL(string: "https://b.example/"), in: studio.id))
        _ = try XCTUnwrap(store.makeSplit([a.id, b.id]))
        XCTAssertEqual(store.phoneTabs(in: studio.id).count, 1, "a split is one card")
        XCTAssertTrue(store.phoneTabs(in: weekend.id).isEmpty)
    }

    func testAnArchivedTabIsInNoSpacesList() throws {
        let (store, studio, _) = try store()
        let a = try XCTUnwrap(store.addTab(url: URL(string: "https://a.example/"), in: studio.id))
        _ = store.close(a.id)
        XCTAssertTrue(store.phoneTabs(in: studio.id).isEmpty)
    }
}
