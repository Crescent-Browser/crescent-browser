import XCTest
@testable import Crescent

/// The tab switcher's grid on large windows: how many columns a width gets, and that the default switcher is the grid there and the deck on a phone.
@MainActor
final class TabGridTests: XCTestCase {
    /// (width, height, columns): the windows it meets. Cards stay near a normal iPhone's size; never more than four; even in a window wider than it is tall.
    private let windows: [(CGFloat, CGFloat, Int)] = [
        (320, 568, 2), (375, 667, 2), (430, 932, 2), (466, 678, 2), (382, 678, 2),    // phones, and the folded Duo
        (594, 466, 2),                                                                   // the folded Duo on its side
        (667, 375, 4), (926, 428, 4),                                                    // phones on their side keep their smaller cards (a tall card would not fit)
        (669, 951, 3),                                                                   // the unfolded Duo upright
        (951, 669, 4),                                                                   // the unfolded Duo on its side: two columns on each side of the fold
        (756, 1158, 3), (834, 1210, 3), (1032, 1376, 4),                                 // iPads upright
        (1158, 756, 4), (1210, 834, 4), (1376, 1032, 4),                                 // iPads on their side
        (2000, 1200, 4),
    ]

    func testColumnsForTheWindowsItMeets() {
        for (width, height, columns) in windows {
            XCTAssertEqual(TabSwitcherView.gridColumns(forWidth: width, height: height), columns, "\(width)x\(height) pt")
        }
    }

    func testNeverMoreThanFourAndEvenWhenWiderThanTall() {
        for width in stride(from: CGFloat(300), through: 2400, by: 11) {
            for height in [CGFloat(500), 700, 1000, 1400] {
                let columns = TabSwitcherView.gridColumns(forWidth: width, height: height)
                XCTAssertTrue((2...4).contains(columns), "\(width)x\(height)")
                if width > height { XCTAssertEqual(columns % 2, 0, "\(width)x\(height): even, so a fold falls between columns") }
            }
        }
    }

    /// The cards of every window the grid is the default in are about a normal iPhone's (167 pt wide), a little larger on a big screen, never tiny.
    func testCardsAreAboutAPhonesSize() {
        for (width, height, _) in windows where width >= 560 && height >= 500 && width <= 1400 {
            let card = TabSwitcherView.gridCardWidth(forWidth: width, height: height)
            XCTAssertGreaterThanOrEqual(card, 190, "\(width)x\(height)")
            XCTAssertLessThanOrEqual(card, 330, "\(width)x\(height)")
        }
    }

    func testACardFillsTheWidthAndIsNeverNarrowerThanItsMinimumWhereTheWidthAllowsIt() {
        for width in stride(from: CGFloat(440), through: 1500, by: 7) {      // (a phone's two cards are a little under 190 pt: 167 on a 390 pt screen, as on any iPhone)
            for height in [CGFloat(700), 1100] {
                let card = TabSwitcherView.gridCardWidth(forWidth: width, height: height)
                XCTAssertGreaterThanOrEqual(card, TabSwitcherView.gridMinimumCard - 1, "\(width)x\(height)")
                let columns = CGFloat(TabSwitcherView.gridColumns(forWidth: width, height: height))
                let used = columns * card + (columns - 1) * TabSwitcherView.gridSpacing + 2 * TabSwitcherView.gridSide
                XCTAssertEqual(used, width, accuracy: 0.5, "the cards fill the width at \(width) pt")
            }
        }
    }

    /// A phone on its side (under 500 pt tall) keeps the smaller cards: two cards of 300 pt, 1.3 times as tall, would be taller than the window.
    func testAPhoneOnItsSideKeepsItsSmallCardsAndTheyFitItsHeight() {
        for (width, height) in [(CGFloat(667), CGFloat(375)), (844, 390), (926, 428), (956, 440)] {
            let card = TabSwitcherView.gridCardWidth(forWidth: width, height: height)
            XCTAssertLessThanOrEqual(card * 1.3, height, "\(width)x\(height): a card is not taller than the window")
            XCTAssertEqual(TabSwitcherView.gridColumns(forWidth: width, height: height) % 2, 0)
        }
    }

    func testMoreColumnsNeverComeWithNarrowerWindows() {
        var last = 0
        for width in stride(from: CGFloat(300), through: 1600, by: 5) {
            let columns = TabSwitcherView.gridColumns(forWidth: width, height: 2000)       // (upright: no even-count rule to step over)
            XCTAssertGreaterThanOrEqual(columns, last, "\(width) pt")
            last = columns
        }
    }

    func testTheSwitcherChoicesAndTheDefault() {
        XCTAssertEqual(TabSwitcherLayout.allCases, [.automatic, .carousel, .grid])
        XCTAssertEqual(TabSwitcherLayout.automatic.label, "Automatic")
        let suite = UserDefaults(suiteName: "TabGridTests-\(UUID())")!
        XCTAssertEqual(AppSettings(defaults: suite).tabSwitcherLayout, .automatic)
        // a person who chose the deck keeps it
        suite.set("carousel", forKey: "tabSwitcherLayout")
        XCTAssertEqual(AppSettings(defaults: suite).tabSwitcherLayout, .carousel)
        suite.set("grid", forKey: "tabSwitcherLayout")
        XCTAssertEqual(AppSettings(defaults: suite).tabSwitcherLayout, .grid)
    }

    /// Only a large window (where the grid is the default) is large to `AdaptiveLayout`: a phone, in either orientation, is not.
    func testWhatCountsAsLargeForTheDefault() {
        XCTAssertFalse(AdaptiveLayout.make(size: CGSize(width: 466, height: 678)).isLarge, "the folded Duo")
        XCTAssertFalse(AdaptiveLayout.make(size: CGSize(width: 926, height: 428)).isLarge, "a Pro Max on its side")
        XCTAssertTrue(AdaptiveLayout.make(size: CGSize(width: 669, height: 951)).isLarge, "the unfolded Duo upright")
        XCTAssertTrue(AdaptiveLayout.make(size: CGSize(width: 756, height: 1158)).isLarge, "an iPad mini")
        XCTAssertTrue(AdaptiveLayout.make(size: CGSize(width: 1210, height: 834)).isLarge, "an iPad Pro 11")
    }
}
