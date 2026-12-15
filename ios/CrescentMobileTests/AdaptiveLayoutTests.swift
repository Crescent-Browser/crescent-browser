import XCTest
@testable import Crescent

/// How the browser decides its shape from a window's size (`AdaptiveLayout`): checked against the real sizes of the devices and windows it meets, and at
/// both sides of each boundary. The decision uses the size and nothing else (not the device, the orientation or the size class).
final class AdaptiveLayoutTests: XCTestCase {
    private func layout(_ width: CGFloat, _ height: CGFloat, bar: AdaptiveLayout.BarEdge = .none) -> AdaptiveLayout {
        AdaptiveLayout.make(size: CGSize(width: width, height: height), barEdge: bar)
    }

    func testEveryPhoneUpright() {
        for (width, height) in [(375.0, 667.0), (390, 844), (430, 932), (402, 874), (320, 568)] {
            let l = layout(width, height)
            XCTAssertEqual(l.tier, .phone, "\(width)x\(height)")
            XCTAssertFalse(l.short)
            XCTAssertEqual(l.sidebarWidth, 0)
        }
    }

    /// The Max and Plus phones are wide enough in landscape for the sidebar, but 428 pt tall: they keep the phone layout (the iPad one showed three rows).
    func testEveryPhoneOnItsSideKeepsThePhoneLayout() {
        for (width, height) in [(926.0, 428.0), (956, 440), (932, 430), (844, 390), (667, 375), (568, 320), (874, 402)] {
            let l = layout(width, height)
            XCTAssertEqual(l.tier, .phone, "\(width)x\(height)")
            XCTAssertTrue(l.short, "\(width)x\(height)")
            XCTAssertEqual(l.sidebarWidth, 0, "\(width)x\(height)")
        }
    }

    func testTheFoldedDuoHasTheRailInBothOrientations() {
        let portrait = layout(466, 678, bar: .trailing)
        XCTAssertEqual(portrait.tier, .phone)
        XCTAssertEqual(portrait.rail, .trailing)
        XCTAssertTrue(portrait.hasRail)
        let landscape = layout(678, 466, bar: .trailing)
        XCTAssertEqual(landscape.tier, .phone)
        XCTAssertTrue(landscape.short)
        XCTAssertEqual(layout(678, 466, bar: .leading).rail, .leading, "the column is on the other side the other way up")
    }

    func testTheUnfoldedDuo() {
        // upright (the system keeps horizontal bars there: no side column): room for more than a phone
        let portrait = layout(669, 951)
        XCTAssertEqual(portrait.tier, .medium)
        XCTAssertTrue(portrait.isLarge)
        XCTAssertFalse(portrait.hasRail)
        // on its side: the sidebar, and the side column again
        let landscape = layout(951, 669, bar: .trailing)
        XCTAssertEqual(landscape.tier, .wide)
        XCTAssertEqual(landscape.sidebarWidth, 320)
        XCTAssertEqual(landscape.rail, .trailing)
        // two windows side by side: each is a folded phone
        XCTAssertEqual(layout(475, 669, bar: .leading).tier, .phone)
        XCTAssertEqual(layout(475, 669, bar: .trailing).tier, .phone)
    }

    func testIPads() {
        XCTAssertEqual(layout(756, 1158).tier, .medium, "iPad mini upright: the page keeps its width, no sidebar squeezing it to 436 pt")
        XCTAssertEqual(layout(1158, 756).tier, .wide)
        XCTAssertEqual(layout(834, 1210).tier, .wide, "iPad Pro 11 upright")
        XCTAssertEqual(layout(1210, 834).tier, .wide)
        XCTAssertEqual(layout(1032, 1376).tier, .wide, "iPad Pro 13 upright")
        XCTAssertEqual(layout(1376, 1032).tier, .wide)
        XCTAssertEqual(layout(1024, 768).tier, .wide)
    }

    func testIPadMultitaskingWidths() {
        XCTAssertEqual(layout(320, 1000).tier, .phone, "Slide Over")
        XCTAssertEqual(layout(375, 1000).tier, .phone, "a third")
        XCTAssertEqual(layout(507, 1000).tier, .phone, "a half of a small iPad")
        XCTAssertEqual(layout(678, 1000).tier, .medium, "two thirds")
        XCTAssertEqual(layout(695, 834).tier, .medium)
        XCTAssertEqual(layout(800, 834).tier, .wide)
    }

    func testTheBoundariesAreExactlyWhereTheyAreSaid() {
        XCTAssertEqual(layout(559.5, 800).tier, .phone)
        XCTAssertEqual(layout(560, 800).tier, .medium)
        XCTAssertEqual(layout(799.5, 800).tier, .medium)
        XCTAssertEqual(layout(800, 800).tier, .wide)
        XCTAssertEqual(layout(1000, 499.5).tier, .phone, "a window this short has no room for a page beside a sidebar")
        XCTAssertTrue(layout(1000, 499.5).short)
        XCTAssertEqual(layout(1000, 500).tier, .wide)
        XCTAssertFalse(layout(1000, 500).short)
    }

    func testOnlyTheWideShapeHasASidebarAndOnlyALargeWindowIsLarge() {
        XCTAssertEqual(layout(1000, 800).sidebarWidth, AdaptiveLayout.sidebarWidth)
        XCTAssertEqual(layout(700, 800).sidebarWidth, 0)
        XCTAssertFalse(layout(400, 800).isLarge)
        XCTAssertFalse(layout(950, 400).isLarge, "a phone on its side is not large")
        XCTAssertTrue(layout(700, 800).isLarge)
        XCTAssertTrue(layout(1000, 800).isLarge)
    }

    func testTheBarEdgeIsPassedThrough() {
        for edge in [AdaptiveLayout.BarEdge.none, .leading, .trailing] {
            XCTAssertEqual(layout(700, 800, bar: edge).tier, .medium)
            XCTAssertEqual(layout(700, 800, bar: edge).rail, edge)
        }
        XCTAssertFalse(layout(700, 800).hasRail)
    }

    /// The side column is not the page's: the tier is decided from the width that is left.
    func testTheSideColumnTakesItsWidthOutOfTheTier() {
        XCTAssertEqual(AdaptiveLayout.railWidth, 84)
        XCTAssertEqual(layout(883, 800, bar: .trailing).tier, .medium, "799 left")
        XCTAssertEqual(layout(884, 800, bar: .trailing).tier, .wide, "800 left")
        XCTAssertEqual(layout(884, 800, bar: .leading).tier, .wide)
        XCTAssertEqual(layout(883, 800).tier, .wide, "with no column the whole width counts")
        XCTAssertEqual(layout(643, 800, bar: .trailing).tier, .phone, "559 left")
        XCTAssertEqual(layout(644, 800, bar: .trailing).tier, .medium, "560 left")
        XCTAssertEqual(layout(951, 669, bar: .trailing).tier, .wide, "the unfolded Duo on its side: 867 left")
    }

    func testASplitKeepsItsPanesOnlyWhereEachGetsAUsefulWidth() {
        XCTAssertEqual(AdaptiveLayout.minimumPane, 300)
        XCTAssertTrue(AdaptiveLayout.splitFits(paneCount: 1, pageWidth: 100), "one pane always stands")
        XCTAssertTrue(AdaptiveLayout.splitFits(paneCount: 2, pageWidth: 600))
        XCTAssertFalse(AdaptiveLayout.splitFits(paneCount: 2, pageWidth: 599.5))
        XCTAssertFalse(AdaptiveLayout.splitFits(paneCount: 2, pageWidth: 514), "an iPad Pro 11 upright: the sidebar leaves 514")
        XCTAssertFalse(AdaptiveLayout.splitFits(paneCount: 2, pageWidth: 436), "an iPad mini upright, were it wide")
        XCTAssertTrue(AdaptiveLayout.splitFits(paneCount: 2, pageWidth: 890), "an iPad Pro 11 on its side")
        XCTAssertTrue(AdaptiveLayout.splitFits(paneCount: 3, pageWidth: 900))
        XCTAssertFalse(AdaptiveLayout.splitFits(paneCount: 3, pageWidth: 899))
        XCTAssertFalse(AdaptiveLayout.splitFits(paneCount: 2, pageWidth: 547), "the unfolded Duo on its side: sidebar and column leave 547")
    }

    /// The sidebar is a drawer in a medium window only: beside the page where there is room, a sheet on a phone.
    func testOnlyAMediumWindowHasTheSidebarAsADrawer() {
        XCTAssertTrue(layout(756, 1158).hasDrawer, "an iPad mini upright")
        XCTAssertTrue(layout(669, 951).hasDrawer, "the unfolded Duo upright")
        XCTAssertTrue(layout(678, 1000).hasDrawer, "two thirds of an iPad")
        XCTAssertFalse(layout(1158, 756).hasDrawer, "the sidebar stands beside the page")
        XCTAssertFalse(layout(834, 1210).hasDrawer)
        XCTAssertFalse(layout(390, 844).hasDrawer, "a phone has the Spaces sheet")
        XCTAssertFalse(layout(926, 428).hasDrawer, "a phone on its side")
        XCTAssertFalse(layout(559.5, 800).hasDrawer)
        XCTAssertTrue(layout(560, 800).hasDrawer)
        XCTAssertTrue(layout(799.5, 800).hasDrawer)
        XCTAssertFalse(layout(800, 800).hasDrawer)
        XCTAssertFalse(layout(700, 499).hasDrawer, "a window this short is a phone's, whatever its width")
        XCTAssertFalse(layout(700, 900, bar: .leading).hasDrawer, "the controls are in the system's column, and the button for the drawer would not be")
        XCTAssertFalse(layout(700, 900, bar: .trailing).hasDrawer)
        XCTAssertTrue(layout(700, 900, bar: .none).hasDrawer)
    }

    // MARK: The band along the top where the system keeps its clock and sensors in one corner

    func testTheUnfoldedDuoUprightHasAnEightyTwoPointBandAlongItsTop() {
        let corner = CGRect(x: 525, y: 0, width: 144, height: 82)
        XCTAssertEqual(TopBand.height(occlusions: [corner], safeTop: 82, width: 669, windowHeight: 951), 82)
        XCTAssertEqual(TopBand.height(occlusions: [corner], safeTop: 90, width: 669, windowHeight: 951), 90, "never less than the system's own safe area")
        XCTAssertEqual(TopBand.height(occlusions: [CGRect(x: 0, y: 0, width: 144, height: 82)], safeTop: 82, width: 669, windowHeight: 951), 82, "a corner on the left is a corner too")
    }

    func testNothingElseIsATopBand() {
        XCTAssertEqual(TopBand.height(occlusions: [], safeTop: 59, width: 393, windowHeight: 852), 0, "no region reported")
        XCTAssertEqual(TopBand.height(occlusions: [CGRect(x: 137, y: 11, width: 120, height: 37)], safeTop: 59, width: 393, windowHeight: 852), 0, "a Dynamic Island floats below the edge in the middle")
        XCTAssertEqual(TopBand.height(occlusions: [CGRect(x: 136, y: 0, width: 120, height: 37)], safeTop: 59, width: 393, windowHeight: 852), 0, "and in the middle at the edge too")
        XCTAssertEqual(TopBand.height(occlusions: [CGRect(x: 0, y: 0, width: 393, height: 47)], safeTop: 47, width: 393, windowHeight: 852), 0, "a status bar all the way across is the safe area's")
        XCTAssertEqual(TopBand.height(occlusions: [CGRect(x: 525, y: 0, width: 144, height: 20)], safeTop: 20, width: 669, windowHeight: 951), 0, "too short to be more than a status bar")
        XCTAssertEqual(TopBand.height(occlusions: [CGRect(x: 525, y: 40, width: 144, height: 82)], safeTop: 24, width: 669, windowHeight: 951), 0, "away from the top edge")
        XCTAssertEqual(TopBand.height(occlusions: [CGRect(x: 400, y: 0, width: 100, height: 40)], safeTop: 40, width: 669, windowHeight: 951), 0, "a region in the right half that touches neither side is not a corner")
    }

    /// An iPad turned on its side reports its status bar as a strip down the left edge, as tall as the window (0,0 32x834 in a 1210x834 window): not a band. Taken for one,
    /// it gave the page an inset of 834 points and nothing to show in. An iPad upright reports it across the top (834x32): too wide, and not a corner either.
    func testAnIPadsStatusBarIsNotATopBandUprightOrOnItsSide() {
        XCTAssertEqual(TopBand.height(occlusions: [CGRect(x: 0, y: 0, width: 32, height: 834)], safeTop: 32, width: 1210, windowHeight: 834), 0, "turned on its side")
        XCTAssertEqual(TopBand.height(occlusions: [CGRect(x: 0, y: 0, width: 834, height: 32)], safeTop: 32, width: 834, windowHeight: 1210), 0, "upright")
        XCTAssertEqual(TopBand.height(occlusions: [CGRect(x: 1178, y: 0, width: 32, height: 834)], safeTop: 32, width: 1210, windowHeight: 834), 0, "or down the right edge")
        XCTAssertEqual(TopBand.height(occlusions: [CGRect(x: 525, y: 0, width: 144, height: 82)], safeTop: 82, width: 669, windowHeight: 951), 82, "the unfolded Duo upright still has its band")
        XCTAssertEqual(TopBand.height(occlusions: [CGRect(x: 525, y: 0, width: 144, height: 82)], safeTop: 82, width: 669, windowHeight: 300), 0, "a window too short for a band that tall has none")
    }
}
