import XCTest

/// The small fixes for phones on their side and big screens: onboarding that fits, the Spaces tip without its film in a short window, the Pin-to card that does
/// not outlive a turn, and the hardware keyboard (tab switching, never acting behind a sheet). Needs the local test server
/// (python3 -I ios/Tools/test-server.py 8765).
final class SmallFixesUITests: XCTestCase {
    private var app: XCUIApplication!

    override func setUpWithError() throws {
        continueAfterFailure = true
        app = XCUIApplication()
    }

    private func launch(_ extra: [String], orientation: String = "portrait") {
        app.terminate()
        if UIDevice.current.userInterfaceIdiom == .pad {
            XCUIDevice.shared.orientation = orientation == "portrait" ? .portrait : orientation == "landscapeRight" ? .landscapeRight : .landscapeLeft
            sleep(2)
        }
        app.launchArguments = ["-uitest-reset", "-uitest-open-folders", "-uitest-layout-badge", "-uitest-orientation", orientation] + extra
        app.launch()
        sleep(3)
    }

    /// Opens a page through the search sheet (a demo pin, an open tab or a Favorite by its title).
    private func open(_ title: String) {
        let plus = app.buttons["newTabButton"]
        XCTAssertTrue(plus.waitForExistence(timeout: 15))
        plus.tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 6))
        field.typeText(title)
        let suggestion = app.buttons["suggestion-\(title)"]
        XCTAssertTrue(suggestion.waitForExistence(timeout: 10), "\(title) among the suggestions")
        suggestion.tap()
        XCTAssertTrue(app.webViews.staticTexts[title].waitForExistence(timeout: 25))
    }

    // MARK: Onboarding

    private func onboardingFits(orientation: String, file: StaticString = #filePath, line: UInt = #line) {
        launch(["-uitest-onboarding"], orientation: orientation)
        let window = app.windows.firstMatch.frame
        for index in 0..<4 {
            let next = app.buttons["onboardingNext"]
            XCTAssertTrue(next.waitForExistence(timeout: 15), "Next on card \(index)", file: file, line: line)
            XCTAssertTrue(app.descendants(matching: .any)["onboardingCard-\(index)"].waitForExistence(timeout: 5), "card \(index)", file: file, line: line)
            let card = app.descendants(matching: .any)["onboardingWords-\(index)"]       // (its title and words, as one element)
            XCTAssertTrue(card.waitForExistence(timeout: 5), "the words of card \(index)", file: file, line: line)
            let dots = app.descendants(matching: .any).matching(NSPredicate(format: "label BEGINSWITH 'Page \(index + 1) of'")).firstMatch
            XCTAssertTrue(dots.exists, "the page dots on card \(index)", file: file, line: line)
            XCTAssertGreaterThanOrEqual(card.frame.minY, 0, "card \(index) starts on screen", file: file, line: line)
            XCTAssertLessThanOrEqual(card.frame.maxY, dots.frame.minY, "card \(index): its words end above the dots (\(card.frame) / \(dots.frame))", file: file, line: line)
            // on the folded phone (two displays) Next stands in the side column, a capsule as long as it is tall, together at the end away from the camera;
            // everywhere else under the dots
            if XCUIScreen.screens.count > 1 {
                XCTAssertTrue(next.frame.minX >= window.maxX - 90 || next.frame.maxX <= 90, "card \(index): Next stands in the side column (\(next.frame))", file: file, line: line)
                XCTAssertGreaterThan(next.frame.height, next.frame.width * 1.5, "Next is a capsule as long as it is tall", file: file, line: line)
                XCTAssertTrue(window.contains(next.frame), "Next is inside the window", file: file, line: line)
            } else {
                XCTAssertLessThanOrEqual(dots.frame.maxY, next.frame.minY + 2, "card \(index): the dots are above Next", file: file, line: line)
            }
            XCTAssertTrue(next.isHittable, "Next can be tapped on card \(index)", file: file, line: line)
            XCTAssertLessThanOrEqual(next.frame.maxY, window.maxY, file: file, line: line)
            XCTAssertGreaterThan(card.frame.height, 60, "card \(index): the words are all there", file: file, line: line)
            next.tap()
            sleep(1)
        }
        // the last page, where the person signs in or goes on without: both buttons can be reached (the page scrolls when the window is short), and stand clear of the dots
        let skip = app.buttons["onboardingSkip"], signIn = app.buttons["onboardingSignIn"]
        XCTAssertTrue(skip.waitForExistence(timeout: 10), "Not now on the last page", file: file, line: line)
        var scrolls = 0
        while !(skip.isHittable && signIn.isHittable), scrolls < 4 { app.swipeUp(); scrolls += 1 }
        XCTAssertTrue(skip.isHittable, "Not now can be tapped on the last page (\(skip.frame) in \(window))", file: file, line: line)
        XCTAssertTrue(signIn.isHittable, "Continue can be tapped on the last page (\(signIn.frame) in \(window))", file: file, line: line)
        let last = app.descendants(matching: .any).matching(NSPredicate(format: "label BEGINSWITH 'Page 5 of'")).firstMatch
        XCTAssertTrue(last.exists, "the page dots on the last page", file: file, line: line)
        XCTAssertLessThanOrEqual(skip.frame.maxY, last.frame.minY + 2, "Not now is above the dots (\(skip.frame) / \(last.frame))", file: file, line: line)
    }

    func testOnboardingFitsUpright() { onboardingFits(orientation: "portrait") }
    func testOnboardingFitsOnItsSide() { onboardingFits(orientation: "landscapeLeft") }

    // MARK: Move to Folder

    /// On a phone the Spaces sheet is the sidebar: a pin's long press offers Move to Folder there too, and the panel stands over the sheet.
    func testMoveToFolderFromTheSpacesSheetOnAPhone() throws {
        try XCTSkipIf(UIDevice.current.userInterfaceIdiom == .pad, "the phone's Spaces sheet")
        launch(["-uitest-store-demo", "-uitest-pin-folders"], orientation: "portrait")
        let tabs = app.buttons["tabsButton"]
        XCTAssertTrue(tabs.waitForExistence(timeout: 15))
        tabs.tap()
        let spaces = app.buttons["spacesButton"]
        XCTAssertTrue(spaces.waitForExistence(timeout: 8))
        spaces.tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 8))
        sleep(1)
        let row = app.buttons.matching(identifier: "tab-Notes on a calmer interface").firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 8), "a pin in the Spaces sheet")
        row.press(forDuration: 1.2)
        let move = app.buttons["moveToFolder"]
        XCTAssertTrue(move.waitForExistence(timeout: 5), "Move to Folder is in the pin's menu")
        move.tap()
        let panel = app.descendants(matching: .any)["moveToFolderSheet"]
        XCTAssertTrue(panel.waitForExistence(timeout: 8), "the panel opens over the sheet")
        XCTAssertTrue(app.buttons["moveFolder-Reading list"].waitForExistence(timeout: 5), "the Space's folders")
        app.buttons["moveFolder-Reading list"].tap()
        XCTAssertTrue(panel.waitForNonExistence(timeout: 8), "choosing a folder closes the panel")
        XCTAssertTrue(app.staticTexts["spaceTitle"].exists, "and leaves the Spaces sheet as it was")
    }

    // MARK: The Spaces tip

    func testTheTipKeepsItsFilmWhereThereIsRoomForIt() {
        launch(["-uitest-store-demo", "-uitest-spaces-tip-due"], orientation: "portrait")
        open("The case for slow reading")
        app.buttons["tabsButton"].tap()
        let tip = app.descendants(matching: .any)["spacesTip"]
        XCTAssertTrue(tip.waitForExistence(timeout: 8), "the tip")
        XCTAssertGreaterThan(tip.frame.height, 180, "the film is part of the tip upright")
    }

    func testTheTipLosesItsFilmInAShortWindow() throws {
        launch(["-uitest-store-demo", "-uitest-spaces-tip-due"], orientation: "landscapeLeft")
        let window = app.windows.firstMatch.frame
        try XCTSkipUnless(window.height < 500, "a window this tall has room for the film")
        open("The case for slow reading")
        app.buttons["tabsButton"].tap()
        let tip = app.descendants(matching: .any)["spacesTip"]
        XCTAssertTrue(tip.waitForExistence(timeout: 8), "the tip")
        XCTAssertLessThan(tip.frame.height, 120, "the hand and the line, no film")
        XCTAssertLessThan(tip.frame.height, window.height * 0.3, "it does not cover the cards")
    }

    // MARK: The Pin-to card

    func testThePinToCardDoesNotOutliveATurn() throws {
        try XCTSkipUnless(UIDevice.current.userInterfaceIdiom == .pad, "turns the device")
        launch(["-uitest-store-demo"], orientation: "portrait")
        open("A weekend on the coast path")                  // (a tab, not a pin: the Pin tile of a pinned page unpins at once)
        app.buttons["pageMenuButton"].tap()
        XCTAssertTrue(app.buttons["pageAddress"].waitForExistence(timeout: 6))
        let pin = app.buttons["pagePin"]
        XCTAssertTrue(pin.waitForExistence(timeout: 4))
        pin.tap()
        let card = app.descendants(matching: .any)["pinPopover"]
        XCTAssertTrue(card.waitForExistence(timeout: 5), "the Pin-to card opens")
        XCUIDevice.shared.orientation = .landscapeLeft
        sleep(3)
        XCTAssertTrue(card.waitForNonExistence(timeout: 5), "the card was placed for the old window: it closes when the window turns")
        XCUIDevice.shared.orientation = .portrait
    }

    // MARK: The hardware keyboard

    /// Which of the phone's tabs is on screen, and how many there are (the app's debug readout).
    private func tabPosition(file: StaticString = #filePath, line: UInt = #line) -> (index: Int, count: Int) {
        let badge = app.staticTexts["layoutBadge"]
        XCTAssertTrue(badge.waitForExistence(timeout: 8), "the readout", file: file, line: line)
        let label = badge.label
        if let range = label.range(of: #"tab (\d+)/(\d+)"#, options: .regularExpression) {
            let parts = label[range].dropFirst(4).split(separator: "/").compactMap { Int($0) }
            if parts.count == 2 { return (parts[0], parts[1]) }
        }
        return (-1, 0)
    }

    /// Waits for the tab on screen to become `index` (a slide to another tab takes a moment).
    private func waitForTab(_ index: Int, _ message: String, file: StaticString = #filePath, line: UInt = #line) {
        var now = tabPosition(file: file, line: line)
        for _ in 0..<20 where now.index != index { usleep(300_000); now = tabPosition(file: file, line: line) }
        XCTAssertEqual(now.index, index, message, file: file, line: line)
    }

    func testTheKeyboardMovesBetweenTabsAndStaysClearOfSheets() {
        launch(["-uitest-seed", "5"])                       // five pages in the first Space: enough for a direction to matter
        let web = app.webViews.firstMatch
        XCTAssertTrue(web.waitForExistence(timeout: 20))
        sleep(2)
        web.tap()
        let count = tabPosition().count
        XCTAssertGreaterThanOrEqual(count, 4, "enough tabs for a direction to matter")
        // (not ⌘1: on the iPhone Duo the system keeps it; ⌘2 to ⌘9 reach the app. The first key after the app comes up is sometimes lost there: one more is sent if the tab did not move.)
        app.typeKey("2", modifierFlags: .command)
        var now = tabPosition().index
        for _ in 0..<8 where now != 2 { usleep(300_000); now = tabPosition().index }
        if now != 2 { app.typeKey("2", modifierFlags: .command) }
        waitForTab(2, "⌘2 is the second tab")
        app.typeKey("9", modifierFlags: .command)
        waitForTab(count, "⌘9 is the last tab")
        app.typeKey("\t", modifierFlags: .control)
        waitForTab(1, "⌃Tab after the last tab comes round to the first")
        app.typeKey("\t", modifierFlags: .control)
        waitForTab(2, "⌃Tab goes on to the second")
        app.typeKey("\t", modifierFlags: [.control, .shift])
        waitForTab(1, "⌃⇧Tab goes back")
        app.typeKey("\t", modifierFlags: [.control, .shift])
        waitForTab(count, "⌃⇧Tab before the first comes round to the last")
        app.typeKey("]", modifierFlags: [.command, .shift])
        waitForTab(1, "⌘⇧] is the next tab too")
        app.typeKey("[", modifierFlags: [.command, .shift])
        waitForTab(count, "⌘⇧[ is the previous tab too")

        // with the search sheet up, ⌘T must not stack another over it, and ⌘1 must not move the page behind it
        app.typeKey("t", modifierFlags: .command)
        XCTAssertTrue(app.textFields["addressField"].waitForExistence(timeout: 6), "⌘T opens the search")
        app.typeKey("t", modifierFlags: .command)
        app.typeKey("1", modifierFlags: .command)
        sleep(2)
        XCTAssertEqual(app.textFields.matching(identifier: "addressField").count, 1, "one search sheet, not two")
        if app.buttons["searchCancel"].exists { app.buttons["searchCancel"].tap() }
        sleep(1)
        waitForTab(count, "a key does not move the page behind a sheet")

        // the tab overview opens from the keyboard, and a new tab can be asked for there (as in Safari)
        app.typeKey("\\", modifierFlags: [.command, .shift])
        XCTAssertTrue(app.descendants(matching: .any)["tabSwitcher"].waitForExistence(timeout: 6), "⌘⇧\\ shows all tabs")
        app.typeKey("t", modifierFlags: .command)
        XCTAssertTrue(app.textFields["addressField"].waitForExistence(timeout: 6), "⌘T opens the search from the switcher")
        if app.buttons["searchCancel"].exists { app.buttons["searchCancel"].tap() }
    }

    func testTabKeysFromAPinGoToTheNearestEnd() {
        launch(["-uitest-store-demo", "-uitest-seed", "2"])
        open("The case for slow reading")                  // a demo pin: not one of the phone's tabs
        XCTAssertEqual(tabPosition().index, 0, "a pin is not among the phone's tabs")
        app.webViews.firstMatch.tap()
        app.typeKey("\t", modifierFlags: .control)
        waitForTab(1, "⌃Tab from a pin goes to the first tab")
    }
}
