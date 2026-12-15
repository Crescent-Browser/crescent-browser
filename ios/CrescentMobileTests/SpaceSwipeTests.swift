import XCTest
@testable import Crescent

/// Swiping the Spaces sheet's empty part goes to the next or the previous Space (owner, 2026-11-26).
@MainActor
final class SpaceSwipeTests: XCTestCase {
    /// Personal: A, B. Work: C. The bar reads A B C.
    private func store() -> (TabStore, [Space]) {
        let store = TabStore()
        let first = store.spaces[0]
        store.updateSpace(first.id, name: "A")
        store.addSpace(named: "B", in: first.profileID)
        let work = store.addProfile(named: "Work")
        if let c = store.spaces(in: work.id).first { store.updateSpace(c.id, name: "C") }
        return (store, store.spacesInBarOrder)
    }

    func testTheBarOrderIsProfileByProfile() {
        let (_, order) = store()
        XCTAssertEqual(order.map(\.name), ["A", "B", "C"])
    }

    func testANeighbourIsTheNextOrThePreviousSpaceInTheBar() {
        let (store, order) = store()
        XCTAssertEqual(store.neighbourSpace(of: order[0].id, forward: true)?.name, "B")
        XCTAssertEqual(store.neighbourSpace(of: order[1].id, forward: true)?.name, "C", "across into the next Profile")
        XCTAssertEqual(store.neighbourSpace(of: order[2].id, forward: false)?.name, "B")
        XCTAssertEqual(store.neighbourSpace(of: order[1].id, forward: false)?.name, "A")
    }

    func testItStopsAtTheEndsAndDoesNotWrap() {
        let (store, order) = store()
        XCTAssertNil(store.neighbourSpace(of: order[2].id, forward: true))
        XCTAssertNil(store.neighbourSpace(of: order[0].id, forward: false))
        XCTAssertNil(store.neighbourSpace(of: UUID(), forward: true), "a Space that is gone has no neighbour")
    }

    func testOnlyAMostlySidewaysSwipeCounts() {
        typealias C = SpaceSwipe.Coordinator
        XCTAssertEqual(C.direction(translation: CGPoint(x: -120, y: 10), velocity: .zero), true, "to the left is forward")
        XCTAssertEqual(C.direction(translation: CGPoint(x: 120, y: -10), velocity: .zero), false, "to the right is back")
        XCTAssertNil(C.direction(translation: CGPoint(x: -120, y: 100), velocity: .zero), "a diagonal drag is a scroll")
        XCTAssertNil(C.direction(translation: CGPoint(x: -20, y: 0), velocity: CGPoint(x: -100, y: 0)), "too short and too slow")
        XCTAssertEqual(C.direction(translation: CGPoint(x: -30, y: 0), velocity: CGPoint(x: -900, y: 0)), true, "a short flick counts")
        XCTAssertNil(C.direction(translation: CGPoint(x: 0, y: 200), velocity: CGPoint(x: 0, y: 900)), "the sheet's drag down is not a swipe")
    }

    /// A host with a row, a button, a bar that scrolls sideways, a list that does not, and plain space.
    func testTheTouchFilterKeepsOffRowsButtonsAndASidewaysScroll() {
        typealias C = SpaceSwipe.Coordinator
        let host = UIView(frame: CGRect(x: 0, y: 0, width: 400, height: 800))
        let plain = UIView(), list = UIScrollView(), bar = UIScrollView(), row = UICollectionViewCell(), button = UIButton(), label = UILabel()
        list.frame = host.bounds; list.contentSize = CGSize(width: 400, height: 2000)
        bar.frame = CGRect(x: 0, y: 700, width: 400, height: 50); bar.contentSize = CGSize(width: 900, height: 50)
        host.addSubview(plain); host.addSubview(list); host.addSubview(bar)
        list.addSubview(row); row.contentView.addSubview(label); host.addSubview(button)
        let glyph = UIView(); bar.addSubview(glyph)
        XCTAssertTrue(C.accepts(touchOn: plain, below: host), "empty space")
        XCTAssertTrue(C.accepts(touchOn: list, below: host), "the list's own empty part, which only scrolls up and down")
        XCTAssertFalse(C.accepts(touchOn: label, below: host), "a row (a view inside a cell)")
        XCTAssertFalse(C.accepts(touchOn: row, below: host))
        XCTAssertFalse(C.accepts(touchOn: button, below: host), "a button")
        XCTAssertFalse(C.accepts(touchOn: glyph, below: host), "the bar once it scrolls sideways")
        bar.contentSize = CGSize(width: 300, height: 50)
        XCTAssertTrue(C.accepts(touchOn: glyph, below: host), "and swiping it goes to the next Space while it all fits")
        XCTAssertTrue(C.accepts(touchOn: nil, below: host), "a touch with no view")
    }
}
