import XCTest

/// The Spaces sidebar as a drawer in a medium window (an iPad mini upright: 756 x 1158), and nowhere else: a phone has the Spaces sheet, a wide window
/// the sidebar beside the page. The drawer's tests skip on any other window (a run on the iPad mini is what tests the drawer; the last test is what runs
/// elsewhere). Needs the local test server (python3 -I ios/Tools/test-server.py 8765).
final class SidebarDrawerUITests: XCTestCase {
    private var app: XCUIApplication!

    override func setUpWithError() throws {
        continueAfterFailure = true
        app = XCUIApplication()
    }

    private func launch(orientation: String = "portrait", _ extra: [String] = ["-uitest-store-demo"]) {
        app.terminate()
        if UIDevice.current.userInterfaceIdiom == .pad {
            XCUIDevice.shared.orientation = orientation == "portrait" ? .portrait : .landscapeLeft
            sleep(2)
        }
        app.launchArguments = ["-uitest-reset", "-uitest-layout-badge", "-uitest-orientation", orientation] + extra
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 20))
        sleep(2)
    }

    /// A window of the size that has the drawer (560 to 799 pt wide, at least 500 tall), when the device is on its side or upright.
    private var windowIsMedium: Bool {
        let frame = app.windows.firstMatch.frame
        return frame.width >= 560 && frame.width < 800 && frame.height >= 500
    }

    private var drawer: XCUIElement { app.descendants(matching: .any)["sidebarDrawer"] }
    private var scrim: XCUIElement { app.descendants(matching: .any)["drawerScrim"] }

    private func openWithTheButton(file: StaticString = #filePath, line: UInt = #line) {
        let button = app.buttons["sidebarButton"]
        XCTAssertTrue(button.waitForExistence(timeout: 10), "the sidebar button", file: file, line: line)
        button.tap()
        XCTAssertTrue(drawer.waitForExistence(timeout: 6), "the drawer opens", file: file, line: line)
    }

    func testTheButtonOpensTheDrawerAndAnyWayOutClosesIt() throws {
        launch()
        try XCTSkipUnless(windowIsMedium, "only a medium window has the drawer")
        let window = app.windows.firstMatch.frame
        let sidebarFrame = app.buttons["sidebarButton"].frame, tabsFrame = app.buttons["tabsButton"].frame
        XCTAssertLessThan(sidebarFrame.maxX, tabsFrame.minX, "the sidebar button first, the tabs button after it")
        XCTAssertEqual(sidebarFrame.midY, tabsFrame.midY, accuracy: 2)
        openWithTheButton()
        // beside the page, not a sheet: a fixed width from the window's edge, full height, over a veil that is what is left of the page
        // (it springs in over a third of a second: read where it comes to rest)
        let atRest = NSPredicate { _, _ in abs(self.drawer.frame.minX - window.minX) < 1 }
        wait(for: [XCTNSPredicateExpectation(predicate: atRest, object: nil)], timeout: 5)
        let frame = drawer.frame
        XCTAssertEqual(frame.minX, window.minX, accuracy: 2, "the drawer stands at the window's edge")
        XCTAssertEqual(frame.width, 320, accuracy: 2, "as wide as the iPad's sidebar")
        XCTAssertEqual(frame.height, window.height, accuracy: 2, "the whole height")
        XCTAssertTrue(app.descendants(matching: .any)["sidebarList"].exists, "it is the sidebar, with the tabs of the day")
        XCTAssertTrue(scrim.exists)
        XCTAssertFalse(app.buttons["sidebarButton"].isHittable, "the veil is over the bar")

        // a shortcut does not act on the page behind the drawer (⌘T would stack a search sheet under it)
        app.typeKey("t", modifierFlags: .command)
        sleep(1)
        XCTAssertFalse(app.textFields["addressField"].exists, "⌘T does nothing while the drawer is up")
        XCTAssertTrue(drawer.exists)

        // 1. a tap on the page's part
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.92, dy: 0.5)).tap()
        XCTAssertTrue(drawer.waitForNonExistence(timeout: 5), "a tap outside closes it")

        // 2. the keyboard: ⌘⇧L both ways
        app.typeKey("l", modifierFlags: [.command, .shift])
        XCTAssertTrue(drawer.waitForExistence(timeout: 6), "⌘⇧L opens it")
        app.typeKey("l", modifierFlags: [.command, .shift])
        XCTAssertTrue(drawer.waitForNonExistence(timeout: 5), "⌘⇧L again closes it")
        app.typeKey("l", modifierFlags: [.command, .shift])
        XCTAssertTrue(drawer.waitForExistence(timeout: 6))
        // (Esc closes it too, read by the drawer from the keyboard's focus; XCUITest cannot send a bare Esc to the Simulator: a letter arrives, Esc does not.
        // So it is not tested here, and the drawer is closed by the shortcut again.)
        app.typeKey("l", modifierFlags: [.command, .shift])
        XCTAssertTrue(drawer.waitForNonExistence(timeout: 5))

        // 3. "Done" in its bar
        openWithTheButton()
        let done = app.buttons.matching(identifier: "Done").firstMatch
        XCTAssertTrue(done.waitForExistence(timeout: 4), "the sidebar's Done")
        done.tap()
        XCTAssertTrue(drawer.waitForNonExistence(timeout: 5), "Done closes it")
    }

    func testChoosingAPageClosesTheDrawerAndShowsIt() throws {
        launch()
        try XCTSkipUnless(windowIsMedium, "only a medium window has the drawer")
        openWithTheButton()
        let pin = app.staticTexts["The case for slow reading"]
        XCTAssertTrue(pin.waitForExistence(timeout: 6), "a pin in the drawer")
        pin.tap()
        XCTAssertTrue(drawer.waitForNonExistence(timeout: 6), "choosing a page closes the drawer")
        XCTAssertTrue(app.webViews.staticTexts["The case for slow reading"].waitForExistence(timeout: 25), "the page is there")
        XCTAssertFalse(scrim.exists, "and the veil with the drawer")
    }

    func testTheDrawerGoesWhenTheWindowIsWideAndKeysDoNothingOutsideAMediumWindow() throws {
        try XCTSkipUnless(UIDevice.current.userInterfaceIdiom == .pad, "turns the device")
        launch()
        try XCTSkipUnless(windowIsMedium, "only a medium window has the drawer")
        openWithTheButton()
        XCUIDevice.shared.orientation = .landscapeLeft
        sleep(3)
        XCTAssertTrue(drawer.waitForNonExistence(timeout: 6), "the window became wide: the sidebar stands beside the page, no drawer")
        XCTAssertFalse(app.buttons["sidebarButton"].exists, "and no bar button for one: the column has its own, at its bottom left")
        XCTAssertEqual(app.collectionViews.matching(identifier: "sidebarList").count, 1, "one sidebar, beside the page")
        app.typeKey("l", modifierFlags: [.command, .shift])
        sleep(1)
        XCTAssertFalse(drawer.exists, "⌘⇧L opens no drawer there (it puts the column away: see the wide window's test)")
        app.typeKey("l", modifierFlags: [.command, .shift])
        sleep(1)
        XCUIDevice.shared.orientation = .portrait
        sleep(3)
        XCTAssertFalse(drawer.exists, "turning back does not bring it back")
        XCTAssertTrue(app.buttons["sidebarButton"].waitForExistence(timeout: 6), "the button is back with the medium window")
    }

    func testPhonesAndWideWindowsHaveNoDrawer() throws {
        launch()
        try XCTSkipIf(windowIsMedium, "a medium window has one")
        app.typeKey("l", modifierFlags: [.command, .shift])
        sleep(1)
        XCTAssertFalse(drawer.exists, "⌘⇧L opens no drawer")
    }

    /// A wide window (an iPad's landscape, the unfolded iPhone Duo's inner display) keeps the sidebar beside the page; it can be put away, for the page to take the
    /// width, and brought back: by the column's own button at its bottom left, by the bar's button at the bottom left of the screen once it is gone (an iPad), by the
    /// side rail's button (the Duo), and by ⌘⇧L.
    func testAWideWindowsSidebarCanBePutAwayAndBroughtBack() throws {
        try XCTSkipUnless(UIDevice.current.userInterfaceIdiom == .pad, "a wide window: an iPad's")
        launch(orientation: "landscape")
        try XCTSkipIf(windowIsMedium, "a wide window only")
        let list = app.collectionViews.matching(identifier: "sidebarList").firstMatch
        XCTAssertTrue(list.waitForExistence(timeout: 8), "the column is beside the page")
        let page = app.webViews.firstMatch
        let shownWidth = page.frame.width
        XCTAssertFalse(app.buttons["sidebarButton"].exists, "the column is shown: the bar has no button for it")

        // 1. the column's own button
        let hide = app.buttons["hideSidebar"]
        XCTAssertTrue(hide.waitForExistence(timeout: 4), "a button at the column's bottom left")
        hide.tap()
        XCTAssertTrue(list.waitForNonExistence(timeout: 5), "the column is put away")
        XCTAssertGreaterThan(app.webViews.firstMatch.frame.width, shownWidth + 250, "and the page takes its width")
        let bring = app.buttons["sidebarButton"]
        XCTAssertTrue(bring.waitForExistence(timeout: 4), "the way back is in the bar")
        XCTAssertLessThan(bring.frame.minX, 120, "at the bottom left of the screen, where the column's button was")
        bring.tap()
        XCTAssertTrue(list.waitForExistence(timeout: 5), "the bar's button brings the column back")
        XCTAssertEqual(app.webViews.firstMatch.frame.width, shownWidth, accuracy: 2, "and the page gives the width back")

        // 2. the keyboard, both ways
        app.typeKey("l", modifierFlags: [.command, .shift])
        XCTAssertTrue(list.waitForNonExistence(timeout: 5), "⌘⇧L puts it away")
        app.typeKey("l", modifierFlags: [.command, .shift])
        XCTAssertTrue(list.waitForExistence(timeout: 5), "and brings it back")

        // 3. put away, it stays away when the app starts again
        hide.tap()
        XCTAssertTrue(list.waitForNonExistence(timeout: 5))
        app.terminate()
        app.launchArguments = ["-uitest-layout-badge", "-uitest-orientation", "landscape", "-uitest-store-demo"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 20))
        sleep(2)
        XCTAssertFalse(app.collectionViews.matching(identifier: "sidebarList").firstMatch.exists, "it is where the person left it")
        XCTAssertTrue(app.buttons["sidebarButton"].waitForExistence(timeout: 4))
        app.buttons["sidebarButton"].tap()
        XCTAssertTrue(app.collectionViews.matching(identifier: "sidebarList").firstMatch.waitForExistence(timeout: 5))
    }

    /// With the column put away, the tab switcher's Spaces button (which on a wide window "goes back to the column") brings the column back: it used to close the
    /// switcher and leave the person at the page with no Spaces on screen.
    func testTheSwitchersSpacesButtonBringsBackAColumnThatWasPutAway() throws {
        try XCTSkipUnless(UIDevice.current.userInterfaceIdiom == .pad, "a wide window: an iPad's")
        launch(orientation: "landscape")
        try XCTSkipIf(windowIsMedium, "a wide window only")
        let list = app.collectionViews.matching(identifier: "sidebarList").firstMatch
        XCTAssertTrue(list.waitForExistence(timeout: 8))
        app.buttons["hideSidebar"].tap()
        XCTAssertTrue(list.waitForNonExistence(timeout: 5), "the column is put away")
        app.buttons["tabsButton"].tap()
        let spaces = app.buttons["spacesButton"]
        XCTAssertTrue(spaces.waitForExistence(timeout: 8), "the switcher's Spaces button")
        spaces.tap()
        XCTAssertTrue(list.waitForExistence(timeout: 6), "the column is back, with the Spaces in it")
        XCTAssertTrue(app.buttons["hideSidebar"].waitForExistence(timeout: 4))
    }
}
