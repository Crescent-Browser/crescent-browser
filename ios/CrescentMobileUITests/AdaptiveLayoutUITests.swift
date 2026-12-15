import XCTest

/// The adaptive layout on a real screen: whatever device this runs on (a folding phone's two displays, a big phone on its side, an iPad), the controls and the
/// page stand where `AdaptiveLayout` says. Reads the layout the app reports (-uitest-layout-badge) and checks the screen against it; it is the same test on
/// every Simulator. Needs the local test server (python3 -I ios/Tools/test-server.py 8765).
final class AdaptiveLayoutUITests: XCTestCase {
    private var app: XCUIApplication!

    override func setUpWithError() throws {
        continueAfterFailure = true
        app = XCUIApplication()
    }

    private struct Shape {
        var width: CGFloat, height: CGFloat
        var tier: String, rail: String, short: Bool
        /// The orientation the window is in (the interface's, as the readout names it), and, when the system refused the one the test asked for, why.
        var orientation = "?"
        var denied: String?
        /// The camera's reserved areas (the clock and the Dynamic Island) the system reports, in window points.
        var occlusions: [CGRect] = []
        /// The safe areas the window has on each side.
        var safe = UIEdgeInsets.zero
    }

    /// Launches turned the way the test is named for and returns the layout the window reports. A window that is not in that orientation says nothing about it: the test is
    /// skipped when the system refused to turn it (this device cannot, and the readout says why) and fails when it simply did not turn.
    private func launch(orientation: String) throws -> Shape? {
        app.terminate()
        if UIDevice.current.userInterfaceIdiom == .pad {
            XCUIDevice.shared.orientation = orientation == "portrait" ? .portrait : orientation == "landscapeRight" ? .landscapeRight : .landscapeLeft
            sleep(2)
        }
        app.launchArguments = ["-uitest-reset", "-uitest-store-demo", "-uitest-layout-badge", "-uitest-orientation", orientation]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 20))
        // the first page: the demo's own tabs are in the sidebar / the switcher; open one through the search sheet
        let badge = app.staticTexts["layoutBadge"]
        XCTAssertTrue(badge.waitForExistence(timeout: 10))
        sleep(2)
        var current = shape(of: badge.label)
        let deadline = Date().addingTimeInterval(15)
        while let now = current, now.orientation != orientation, now.denied == nil, Date() < deadline {
            sleep(1)
            current = shape(of: badge.label)
        }
        if let denied = current?.denied, current?.orientation != orientation {
            throw XCTSkip("the system did not turn this window to \(orientation) (\(denied)): nothing here says anything about that orientation")
        }
        XCTAssertEqual(current?.orientation, orientation, "the window did not reach the orientation this test is named for")
        return current
    }

    private func shape(of label: String) -> Shape? {
        func match(_ pattern: String) -> [String]? {
            guard let regex = try? NSRegularExpression(pattern: pattern), let m = regex.firstMatch(in: label, range: NSRange(label.startIndex..., in: label)) else { return nil }
            return (1..<m.numberOfRanges).compactMap { Range(m.range(at: $0), in: label).map { String(label[$0]) } }
        }
        guard let size = match(#"(\d+)x(\d+)pt"#), let tier = match(#"tier (phone|medium|wide)"#), let rail = match(#"rail (none|leading|trailing)"#),
              let short = match(#"short (true|false)"#), let w = Double(size[0]), let h = Double(size[1]) else { return nil }
        var shape = Shape(width: w, height: h, tier: tier[0], rail: rail[0], short: short[0] == "true")
        if let found = match(#"pt (?:pad|phone) (portrait|upside-down|landscapeLeft|landscapeRight|\?)"#) { shape.orientation = found[0] }
        if let found = match(#"geometry denied: ([^\n]*?)\s*$"#) { shape.denied = found[0] }
        if let regex = try? NSRegularExpression(pattern: #"(\d+),(\d+) (\d+)x(\d+)"#), let start = label.range(of: "occ:") {
            let tail = String(label[start.upperBound...])
            for m in regex.matches(in: tail, range: NSRange(tail.startIndex..., in: tail)) {
                let n = (1...4).compactMap { Range(m.range(at: $0), in: tail).flatMap { Double(tail[$0]) } }
                if n.count == 4 { shape.occlusions.append(CGRect(x: n[0], y: n[1], width: n[2], height: n[3])) }
            }
        }
        if let inset = match(#"safe t(\d+) l(\d+) b(\d+) r(\d+)"#), inset.count == 4, let t = Double(inset[0]), let l = Double(inset[1]), let b = Double(inset[2]), let r = Double(inset[3]) {
            shape.safe = UIEdgeInsets(top: t, left: l, bottom: b, right: r)
        }
        return shape
    }

    /// The unfolded Duo upright: the system keeps an 82 pt band at the top, but reserves only the corner beside the clock. The page runs up to the top edge of the screen (it
    /// scrolls up under a soft blur over the band) and begins below the band at rest, so that nothing of the page's own is under the sensor. Only on a window that has such a
    /// corner and no side column; the folded Duo's outer display, a phone and an iPad have none.
    func testThePageRunsUpToTheTopEdgeBesideTheClockOfAnUnfoldedDuoUpright() throws {
        guard let shape = try launch(orientation: "portrait") else { return XCTFail("the layout badge") }
        let corner = shape.occlusions.first { $0.minY < 2 && $0.height >= 30 && $0.width < shape.width / 2 && $0.minX >= shape.width / 2 }
        try XCTSkipIf(corner == nil || shape.rail != "none" || shape.tier == "phone", "no reserved corner along the top here (\(shape.occlusions))")
        let web = app.webViews.firstMatch
        XCTAssertTrue(web.waitForExistence(timeout: 20), "a page")
        XCTAssertLessThan(web.frame.minY, 2, "the page's area starts at the top edge of the screen, not under the band")
        let title = app.webViews.staticTexts["Brown butter and sage, no hurry"]
        XCTAssertTrue(title.waitForExistence(timeout: 25), "the page's own heading")
        XCTAssertGreaterThanOrEqual(title.frame.minY, shape.safe.top - 1, "and what the page shows begins below the band (\(title.frame.minY) of \(shape.safe.top))")
        XCTAssertTrue(app.buttons["newTabButton"].frame.minY > shape.height / 2, "the controls stay at the bottom, within the thumb's reach")
    }

    /// Where there is no reserved corner (every phone, every iPad, the Duo's folded display and its unfolded one on its side) the page is where it always was: below the
    /// status bar, in view, in each orientation. (An iPad turned on its side reports its status bar as a strip down its left edge, and treating that as the unfolded Duo's
    /// corner gave the page an inset as tall as the window: nothing was shown.)
    func testAPageIsInViewBelowTheStatusBarInEveryOrientationWhereThereIsNoReservedCorner() throws {
        for orientation in ["portrait", "landscapeLeft"] {
            guard let shape = try launch(orientation: orientation) else { return XCTFail("the layout badge (\(orientation))") }
            let corner = shape.occlusions.first { $0.minY < 2 && $0.height >= 30 && $0.width < shape.width / 2 && ($0.minX >= shape.width / 2 || $0.maxX <= shape.width / 2) }
            if corner != nil, shape.rail == "none", shape.tier != "phone", shape.height > 400, (corner?.height ?? 0) <= shape.height / 5 { continue }      // (the unfolded Duo upright: its own test)
            let web = app.webViews.firstMatch
            XCTAssertTrue(web.waitForExistence(timeout: 20), "a page (\(orientation))")
            let title = app.webViews.staticTexts["Brown butter and sage, no hurry"]
            XCTAssertTrue(title.waitForExistence(timeout: 25), "the page's own heading (\(orientation))")
            XCTAssertTrue(title.isHittable, "the page is in view, not pushed out of its area (\(orientation), \(shape.width)x\(shape.height), corner \(String(describing: corner)))")
            XCTAssertGreaterThanOrEqual(web.frame.minY, shape.safe.top - 1, "and below the status bar (\(orientation))")
        }
    }

    private func openFirstPage(file: StaticString = #filePath, line: UInt = #line) {
        let plus = app.buttons["newTabButton"]
        XCTAssertTrue(plus.waitForExistence(timeout: 8), "the + to open a page with", file: file, line: line)
        plus.tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 6), "the search field", file: file, line: line)
        field.typeText("The case for slow reading")
        let suggestion = app.buttons["suggestion-The case for slow reading"]
        XCTAssertTrue(suggestion.waitForExistence(timeout: 10), "the demo page among the suggestions", file: file, line: line)
        suggestion.tap()
        XCTAssertTrue(app.webViews.staticTexts["The case for slow reading"].waitForExistence(timeout: 25), "the page loaded", file: file, line: line)
    }

    /// The rule the app is meant to follow, restated here (a mistake in either shows up as a difference). The side column, where there is one, is not the page's: the tier is
    /// decided from the width that is left of it.
    private func expectedTier(_ w: CGFloat, _ h: CGFloat, rail: String) -> String {
        let page = w - (rail == "none" ? 0 : 84)
        if h < 500 || page < 560 { return "phone" }
        return page < 800 ? "medium" : "wide"
    }

    private func check(orientation: String, file: StaticString = #filePath, line: UInt = #line) throws {
        let found = try launch(orientation: orientation)
        let shape = try XCTUnwrap(found, "the layout readout", file: file, line: line)
        openFirstPage(file: file, line: line)
        let window = app.windows.firstMatch.frame
        XCTAssertEqual(shape.width, window.width, accuracy: 1, "readout width matches the window", file: file, line: line)
        XCTAssertEqual(shape.height, window.height, accuracy: 1, "readout height matches the window", file: file, line: line)
        XCTAssertEqual(shape.tier, expectedTier(shape.width, shape.height, rail: shape.rail), "tier for \(shape.width)x\(shape.height) with the rail \(shape.rail)", file: file, line: line)
        XCTAssertEqual(shape.short, shape.height < 500, file: file, line: line)
        // the folding phone has two displays; on its folded one the system keeps toolbars in a side column, so the controls must stand there
        if XCUIScreen.screens.count > 1, shape.width < 700 { XCTAssertNotEqual(shape.rail, "none", "the folded phone reports its side column", file: file, line: line) }

        let bar = app.otherElements["bottomBar"].exists ? app.otherElements["bottomBar"] : app.descendants(matching: .any)["bottomBar"]
        XCTAssertTrue(bar.waitForExistence(timeout: 5), "the bar", file: file, line: line)
        let sidebarShown = app.buttons["newSpace"].exists
        XCTAssertEqual(sidebarShown, shape.tier == "wide", "the sidebar stands beside the page only when wide (\(shape.tier))", file: file, line: line)

        let page = app.webViews.firstMatch.frame
        let buttons = ["tabsButton", "newTabButton", "pageMenuButton"].map { app.buttons[$0] }
        for button in buttons { XCTAssertTrue(button.exists && button.isHittable, "\(button.identifier) can be tapped", file: file, line: line) }

        if shape.rail == "none" {
            // along the bottom, as wide as the page area, under it
            XCTAssertGreaterThan(bar.frame.width, bar.frame.height * 3, "a horizontal bar", file: file, line: line)
            XCTAssertEqual(bar.frame.maxY, window.maxY, accuracy: 2, "at the bottom", file: file, line: line)
            if shape.tier == "wide" { XCTAssertEqual(bar.frame.minX, 320, accuracy: 2, "beside the sidebar", file: file, line: line) }
            let ys = buttons.map { $0.frame.midY }
            XCTAssertLessThan((ys.max() ?? 0) - (ys.min() ?? 0), 4, "the three controls in a row", file: file, line: line)
            // clear of the side safe areas (a notch on a phone on its side, the system's column): only where the bar reaches that edge
            if bar.frame.minX <= 1 { XCTAssertGreaterThanOrEqual(buttons[0].frame.minX, shape.safe.left, "the tabs button is inside the left safe area", file: file, line: line) }
            if bar.frame.maxX >= window.maxX - 1 { XCTAssertLessThanOrEqual(buttons[2].frame.maxX, window.maxX - shape.safe.right, "the page button is inside the right safe area", file: file, line: line) }
        } else {
            // a rail in the system's column: narrow, on the reported edge, the controls inside it, the page clear of it
            let onLeft = bar.frame.midX < window.midX
            XCTAssertEqual(bar.frame.width, 84, accuracy: 2, "the column", file: file, line: line)
            XCTAssertEqual(onLeft ? bar.frame.minX : bar.frame.maxX, onLeft ? window.minX : window.maxX, accuracy: 2, file: file, line: line)
            for button in buttons {
                XCTAssertTrue(bar.frame.insetBy(dx: -1, dy: -1).contains(button.frame), "\(button.identifier) is inside the rail", file: file, line: line)
            }
            let xs = buttons.map { $0.frame.midX }
            XCTAssertLessThan((xs.max() ?? 0) - (xs.min() ?? 0), 4, "the three controls in a column", file: file, line: line)
            // the bottom bar's left to right is top to bottom: the tabs, the +, the page menu; the + is a capsule as long as it is tall
            XCTAssertLessThan(buttons[0].frame.midY, buttons[1].frame.midY, "the tabs are above the +", file: file, line: line)
            XCTAssertLessThan(buttons[1].frame.midY, buttons[2].frame.midY, "the + is above the page menu", file: file, line: line)
            XCTAssertGreaterThan(buttons[1].frame.height, buttons[1].frame.width * 1.8, "the + keeps its capsule, its length now the height", file: file, line: line)
            let ys = buttons.map { $0.frame.midY }.sorted()
            XCTAssertGreaterThan(ys[1] - ys[0], 40, "controls do not overlap", file: file, line: line)
            XCTAssertGreaterThan(ys[2] - ys[1], 40, file: file, line: line)
            XCTAssertFalse(shape.occlusions.filter { $0.width >= 40 }.isEmpty, "the system reports the camera's reserved area on the folded phone", file: file, line: line)
            for region in shape.occlusions where region.width >= 40 {      // the camera's area: nothing of ours stands in it
                for button in buttons { XCTAssertFalse(region.intersects(button.frame), "\(button.identifier) stays out of the camera's reserved area \(region)", file: file, line: line) }
            }
            if onLeft { XCTAssertGreaterThanOrEqual(page.minX, bar.frame.maxX - 1, "the page keeps clear of the column", file: file, line: line) }
            else { XCTAssertLessThanOrEqual(page.maxX, bar.frame.minX + 1, "the page keeps clear of the column", file: file, line: line) }
        }

        // every control still does its job from where it stands
        app.buttons["newTabButton"].tap()
        XCTAssertTrue(app.textFields["addressField"].waitForExistence(timeout: 6), "the + opens the search", file: file, line: line)
        if app.buttons["searchCancel"].waitForExistence(timeout: 3) { app.buttons["searchCancel"].tap() }
        sleep(1)
        app.buttons["pageMenuButton"].tap()
        XCTAssertTrue(app.buttons["pageAddress"].waitForExistence(timeout: 6), "the page menu opens", file: file, line: line)
        // close the page menu by a tap above it, and wait until it is gone
        for _ in 0..<3 where app.buttons["pageAddress"].exists {
            app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.12)).tap()
            _ = app.buttons["pageAddress"].waitForNonExistence(timeout: 3)
        }
        XCTAssertFalse(app.buttons["pageAddress"].exists, "the page menu closed", file: file, line: line)
        sleep(1)
        app.buttons["tabsButton"].tap()
        let opened = app.descendants(matching: .any)["tabSwitcher"].waitForExistence(timeout: 6)
        if !opened {
            let shot = XCTAttachment(screenshot: app.screenshot()); shot.lifetime = .keepAlways; add(shot)
        }
        XCTAssertTrue(opened, "the tabs button opens the switcher", file: file, line: line)
        // on the folded phone the switcher's bottom buttons stand in the side column too, in the bottom bar's order turned top to bottom, the + as tall as a capsule
        if shape.rail != "none" {
            let spaces = app.descendants(matching: .any)["spacesButton"], plus = app.buttons["switcherNewTab"], gear = app.buttons["openSettings"]
            XCTAssertTrue(spaces.waitForExistence(timeout: 5) && plus.waitForExistence(timeout: 5) && gear.waitForExistence(timeout: 5), "the switcher's three buttons", file: file, line: line)
            let columnX: ClosedRange<CGFloat> = shape.safe.right >= 60 ? (window.maxX - shape.safe.right)...window.maxX : window.minX...(window.minX + shape.safe.left)
            for button in [spaces, plus, gear] {
                XCTAssertTrue(columnX.contains(button.frame.minX - 1) || columnX.contains(button.frame.minX + 1), "\(button.identifier) stands in the side column \(columnX): \(button.frame)", file: file, line: line)
                XCTAssertTrue(columnX.contains(button.frame.maxX - 1) || columnX.contains(button.frame.maxX + 1), "\(button.identifier) ends in the side column", file: file, line: line)
            }
            XCTAssertLessThan(spaces.frame.midY, plus.frame.midY, "the desktop button is above the +", file: file, line: line)
            XCTAssertLessThan(plus.frame.midY, gear.frame.midY, "the + is above Settings", file: file, line: line)
            XCTAssertGreaterThan(plus.frame.height, plus.frame.width * 1.8, "the + keeps its capsule, its length now the height", file: file, line: line)
            for region in shape.occlusions where region.width >= 40 {
                for button in [spaces, plus, gear] { XCTAssertFalse(region.intersects(button.frame), "\(button.identifier) stays out of the camera's reserved area", file: file, line: line) }
                // together, at the end of the column away from the camera
                if region.midY < window.midY { XCTAssertGreaterThan(spaces.frame.minY, window.height * 0.3, "the camera is at the top: the buttons gather at the bottom", file: file, line: line) }
                else { XCTAssertLessThan(gear.frame.maxY, window.height * 0.7, "the camera is at the bottom: the buttons gather at the top", file: file, line: line) }
            }
            XCTAssertLessThan(gear.frame.maxY - spaces.frame.minY, 260, "the three stand together, not spread along the column", file: file, line: line)
            // the hold menu opens level with the desktop button, inside the window
            spaces.press(forDuration: 1.0)
            let menu = app.descendants(matching: .any)["spacesHoldMenu"]
            XCTAssertTrue(menu.waitForExistence(timeout: 5), "holding the desktop button opens the menu of Spaces", file: file, line: line)
            XCTAssertEqual(menu.frame.minY, spaces.frame.minY, accuracy: 24, "the menu is level with the button", file: file, line: line)
            XCTAssertTrue(window.insetBy(dx: -1, dy: -1).contains(menu.frame), "the menu is inside the window: \(menu.frame)", file: file, line: line)
            // a tap outside the menu, on the empty ground under the cards, closes it and leaves the switcher up (the column's own empty space takes no taps: it is the system's)
            // (upright the menu reaches down the right-hand side: the empty top-left corner; on its side the menu hangs from the top: the bottom middle)
            let away = window.height > window.width ? CGVector(dx: 0.08, dy: 0.04) : CGVector(dx: 0.5, dy: 0.93)
            app.windows.firstMatch.coordinate(withNormalizedOffset: away).tap()
            let closed = menu.waitForNonExistence(timeout: 5)
            if !closed { let shot = XCTAttachment(screenshot: app.screenshot()); shot.lifetime = .keepAlways; add(shot) }
            XCTAssertTrue(closed, "a tap outside closes the menu", file: file, line: line)
            XCTAssertTrue(spaces.exists, "and leaves the switcher up", file: file, line: line)
            // and the column's buttons work
            plus.tap()
            let opened = app.textFields["addressField"].waitForExistence(timeout: 6)
            if !opened { let shot = XCTAttachment(screenshot: app.screenshot()); shot.lifetime = .keepAlways; add(shot); let tree = XCTAttachment(string: app.debugDescription); tree.lifetime = .keepAlways; add(tree) }
            XCTAssertTrue(opened, "the switcher's + opens the search from the column", file: file, line: line)
            if app.buttons["searchCancel"].waitForExistence(timeout: 3) { app.buttons["searchCancel"].tap() }
            sleep(1)
        }
        // a large window opens the tabs as a grid by default (the deck leaves most of its screen empty); a phone keeps the deck
        let switcher = app.descendants(matching: .any)["tabSwitcher"]
        let isGrid = (switcher.value as? String) == "Grid"
        XCTAssertEqual(isGrid, shape.tier != "phone", "grid on a large window, deck on a phone (\(shape.tier), the switcher says \(String(describing: switcher.value)))", file: file, line: line)
        if isGrid {
            let cards = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'tabCard-'"))
            XCTAssertGreaterThan(cards.count, 0, file: file, line: line)
            // the cards a window of this size gets: about a normal iPhone's, at most four columns, an even number when wider than tall
            let usable = shape.width - shape.safe.left - shape.safe.right        // (the side safe areas are not the switcher's)
            let usableHeight = shape.height - shape.safe.top - shape.safe.bottom      // (the app measures the switcher's own box)
            var columns = Int(((usable - 40 + 16) / (190 + 16)).rounded(.down))
            if usable > usableHeight { columns -= columns % 2 }
            columns = min(4, max(2, columns))
            let expectedWidth = (usable - 40 - 16 * CGFloat(columns - 1)) / CGFloat(columns)
            let card = cards.element(boundBy: 0).frame
            XCTAssertEqual(card.width, expectedWidth, accuracy: 2, "\(columns) columns in \(usable) pt", file: file, line: line)
            XCTAssertEqual(card.height, card.width * 1.3, accuracy: 3, "a card is as tall as a phone's", file: file, line: line)
            XCTAssertGreaterThanOrEqual(card.width, 190, "a card is not smaller than a phone's", file: file, line: line)
            if usable > usableHeight { XCTAssertEqual(columns % 2, 0, file: file, line: line) }
        }
    }

    /// "No open tabs" has a Spaces button only where there is no sidebar. It used to keep the button it was built with: after the window changed shape it
    /// did nothing (a button for a sheet that does not open beside a sidebar) or was missing.
    func testNoOpenTabsFollowsTheShapeWhenTheWindowChanges() throws {
        try XCTSkipUnless(UIDevice.current.userInterfaceIdiom == .pad, "needs a window that crosses 800 pt: an iPad turned over")
        XCUIDevice.shared.orientation = .portrait
        sleep(2)
        app.terminate()
        app.launchArguments = ["-uitest-reset", "-uitest-layout-badge"]
        app.launch()
        XCTAssertTrue(app.otherElements["noTabsPage"].waitForExistence(timeout: 20) || app.descendants(matching: .any)["noTabsPage"].waitForExistence(timeout: 5))
        let portraitWidth = app.windows.firstMatch.frame.width
        try XCTSkipUnless(portraitWidth < 800, "this iPad is already wide upright")
        XCTAssertTrue(app.buttons["noTabsSpaces"].waitForExistence(timeout: 5), "upright (\(portraitWidth) pt): no sidebar, so a Spaces button")
        XCUIDevice.shared.orientation = .landscapeLeft
        sleep(3)
        XCTAssertGreaterThanOrEqual(app.windows.firstMatch.frame.width, 800)
        XCTAssertTrue(app.buttons["noTabsSpaces"].waitForNonExistence(timeout: 5), "on its side: the sidebar is there, and the button is gone")
        XCUIDevice.shared.orientation = .portrait
        sleep(3)
        XCTAssertTrue(app.buttons["noTabsSpaces"].waitForExistence(timeout: 5), "upright again: back")
    }

    func testPortrait() throws { try check(orientation: "portrait") }
    func testLandscapeLeft() throws { try check(orientation: "landscapeLeft") }
    func testLandscapeRight() throws { try check(orientation: "landscapeRight") }
}
