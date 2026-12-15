// Copyright 2026 Crescent Authors. MIT License.
import XCTest
@testable import Crescent

final class SpacePagerTests: XCTestCase {
    func testDistanceAndVelocitySelectOnlyAnAdjacentPage() {
        func next(_ distance: CGFloat, _ velocity: CGFloat = 0) -> Int {
            SpacePager.target(translation: distance, velocity: velocity, width: 390, index: 1, count: 4, rightToLeft: false)
        }
        XCTAssertEqual(next(-129), 1)
        XCTAssertEqual(next(-130), 2)
        XCTAssertEqual(next(130), 0)
        XCTAssertEqual(next(-52, -700), 2)
        XCTAssertEqual(next(-52, 700), 1)
        XCTAssertEqual(next(-52, -350), 1)
        XCTAssertEqual(next(-4, -2000), 1)
        XCTAssertEqual(next(-150, 700), 2)
        XCTAssertEqual(next(-900, -2000), 2)
    }

    func testTravelAndSelectionProgressTrackTheFinger() {
        let travel = SpacePager.position(translation: -156, width: 390, index: 1, count: 4, rightToLeft: false)
        XCTAssertEqual(travel, 0.4, accuracy: 0.001)
        XCTAssertEqual(SpacePager.progress(of: 1, at: 1 + travel), 0.6, accuracy: 0.001)
        XCTAssertEqual(SpacePager.progress(of: 2, at: 1 + travel), 0.4, accuracy: 0.001)
        XCTAssertEqual(SpacePager.progress(of: 0, at: 1 + travel), 0)
    }

    func testEndsResistAndCannotWrapWhileOneSpaceStaysPut() {
        func travel(_ distance: CGFloat, index: Int = 0, count: Int = 3) -> CGFloat {
            SpacePager.position(translation: distance, width: 390, index: index, count: count, rightToLeft: false)
        }
        XCTAssertEqual(travel(195), -0.28 / 3, accuracy: 0.001)
        XCTAssertGreaterThan(travel(390), -0.28)
        XCTAssertEqual(travel(-195, index: 2), 0.28 / 3, accuracy: 0.001)
        XCTAssertEqual(travel(-999), 1)
        XCTAssertEqual(travel(999, count: 1), 0)
        XCTAssertEqual(SpacePager.target(translation: 190, velocity: 1000, width: 390, index: 0, count: 3, rightToLeft: false), 0)
        XCTAssertEqual(SpacePager.target(translation: -190, velocity: -1000, width: 390, index: 2, count: 3, rightToLeft: false), 2)
        XCTAssertEqual(SpacePager.target(translation: -190, velocity: -1000, width: 390, index: 0, count: 1, rightToLeft: false), 0)
    }

    func testRightToLeftMirrorsTranslationAndVelocity() {
        XCTAssertEqual(SpacePager.direction(rightToLeft: true), -1)
        XCTAssertEqual(SpacePager.position(translation: 156, width: 390, index: 1, count: 3, rightToLeft: true), 0.4, accuracy: 0.001)
        XCTAssertEqual(SpacePager.target(translation: 52, velocity: 700, width: 390, index: 1, count: 3, rightToLeft: true), 2)
        XCTAssertEqual(SpacePager.target(translation: -156, velocity: 0, width: 390, index: 1, count: 3, rightToLeft: true), 0)
    }
}
