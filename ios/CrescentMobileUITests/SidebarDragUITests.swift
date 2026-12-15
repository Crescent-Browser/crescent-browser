import XCTest

/// The carried tab is held above the finger (34 pt), and it is the tab that is aimed: to put it somewhere the finger goes that far below.
private let carryLift = CGVector(dx: 0, dy: 34)

/// Carrying tabs in the sidebar: pin, unpin, reorder, into a folder, onto another tab for a split, onto a Space, and the things that must stay as they were (a tap,
/// the actions of a still press, a drop outside). Runs where the sidebar stands open or slides over the page (the iPad mini's drawer, the iPad Pro's column); a
/// phone's Spaces sheet carries too, and has its own tests (`SpacesSheetDragUITests`). Needs the local test server (python3 -I ios/Tools/test-server.py 8765).
final class SidebarDragUITests: XCTestCase {
    private var app: XCUIApplication!
    private let notes = "tab-Notes on a calmer interface", theCase = "tab-The case for slow reading", brown = "tab-Brown butter and sage, no hurry"
    private let weekend = "tab-A weekend on the coast path", folder = "folder-Reading list"

    override func setUpWithError() throws {
        continueAfterFailure = true
        app = XCUIApplication()
    }

    private func launch(_ extra: [String] = ["-uitest-store-demo"], orientation: String = "portrait") {
        app.terminate()
        if UIDevice.current.userInterfaceIdiom == .pad {
            XCUIDevice.shared.orientation = orientation == "portrait" ? .portrait : .landscapeLeft
            sleep(2)
        }
        app.launchArguments = ["-uitest-reset", "-uitest-open-folders", "-uitest-orientation", orientation] + extra
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 20))
        sleep(2)
    }

    /// The sidebar with its Today and Pinned lists: open beside the page, or opened as the drawer.
    private func openSidebar(waitingFor first: String? = nil) throws {
        try XCTSkipIf(UIDevice.current.userInterfaceIdiom != .pad, "the iPad's sidebar")
        let button = app.buttons["sidebarButton"]
        if button.waitForExistence(timeout: 3) { button.tap() }
        XCTAssertTrue(app.descendants(matching: .any)["sidebarList"].waitForExistence(timeout: 8), "the sidebar")
        XCTAssertTrue(app.buttons[first ?? notes].waitForExistence(timeout: 8))
        sleep(2)            // (the carry's recogniser is put on the list's scroll view a moment after the list is on screen: longer on a slow Simulator)
    }

    /// (a folder's rows carry the folder's identifier too: the first is the folder)
    private func row(_ id: String) -> XCUIElement { app.buttons.matching(identifier: id).firstMatch }

    /// Picks `source` up with a press and carries it to `fraction` of the way down `target`, slowly, and lets go.
    private func carry(_ source: String, to target: XCUIElement, at fraction: CGFloat = 0.5, hold: TimeInterval = 0.5, file: StaticString = #filePath, line: UInt = #line) {
        let from = row(source)
        XCTAssertTrue(from.waitForExistence(timeout: 5), "\(source) is in the sidebar", file: file, line: line)
        XCTAssertTrue(target.waitForExistence(timeout: 5), "the drop target", file: file, line: line)
        from.coordinate(withNormalizedOffset: CGVector(dx: 0.35, dy: 0.5))
            .press(forDuration: hold, thenDragTo: target.coordinate(withNormalizedOffset: CGVector(dx: 0.35, dy: fraction)).withOffset(carryLift), withVelocity: .slow, thenHoldForDuration: 1.2)
        sleep(2)
    }

    /// The tab is among Today's (below the Today heading's Clear button) or among the pinned (above it).
    private func isPinned(_ id: String, file: StaticString = #filePath, line: UInt = #line) -> Bool {
        let clear = app.buttons["clearToday"]
        guard clear.waitForExistence(timeout: 3) else { XCTFail("Today has tabs", file: file, line: line); return false }
        return row(id).frame.minY < clear.frame.minY
    }

    private func y(_ id: String) -> CGFloat { row(id).frame.minY }

    /// The column's rows are 38 pt apart (not 52, with no rule between them) and, beside the page, its footer stands at the bottom edge of the screen (not above the
    /// home indicator's room, which is under the page).
    func testTheSidebarsRowsAreCloseTogetherAndItsFooterIsLow() throws {
        launch(); try openSidebar()
        let apart = abs(y(weekend) - y(brown))
        XCTAssertGreaterThan(apart, 30, "two rows (\(apart))")
        XCTAssertLessThan(apart, 44, "close together: 38 pt, not the 52 of the sidebar's own rows (\(apart))")
        try XCTSkipIf(!app.buttons["hideSidebar"].exists, "the footer stands low only in the column beside the page (a drawer keeps clear of the home indicator)")
        let screen = app.windows.firstMatch.frame
        XCTAssertGreaterThanOrEqual(app.buttons["newTab"].frame.maxY, screen.maxY - 14, "the + stands within 14 pt of the bottom of the screen (\(app.buttons["newTab"].frame.maxY) of \(screen.maxY))")
        XCTAssertGreaterThanOrEqual(app.buttons["openSettings"].frame.minX, app.buttons["hideSidebar"].frame.maxX - 1, "the icons stand in a row")
        XCTAssertLessThan(app.buttons["openSettings"].frame.minX - app.buttons["hideSidebar"].frame.maxX, 8, "close together")
    }

    func testCarryingATodayTabIntoPinnedPinsItThere() throws {
        launch(); try openSidebar()
        XCTAssertFalse(isPinned(weekend), "it is one of Today's to begin with")
        carry(weekend, to: row(notes), at: 0.9)                           // (just under Notes: after it)
        XCTAssertTrue(isPinned(weekend), "dropped among the pins: pinned")
        XCTAssertGreaterThan(y(weekend), y(notes), "after Notes")
        XCTAssertLessThan(y(weekend), y(theCase), "and before the next pin")
    }

    func testCarryingAPinIntoTodayUnpinsIt() throws {
        launch(); try openSidebar()
        XCTAssertTrue(isPinned(theCase))
        carry(theCase, to: row(weekend), at: 0.9)                         // (below the last tab: after it)
        XCTAssertFalse(isPinned(theCase), "dropped among Today's: no longer a pin")
        XCTAssertGreaterThan(y(theCase), y(weekend), "after A weekend")
    }

    func testReorderingTodayAndThePins() throws {
        launch(); try openSidebar()
        XCTAssertLessThan(y(brown), y(weekend))
        carry(weekend, to: row(brown), at: 0.05)                          // (above Brown butter)
        XCTAssertLessThan(y(weekend), y(brown), "A weekend is first now")
        XCTAssertFalse(isPinned(weekend), "and still a tab")
        carry(notes, to: row(theCase), at: 0.95)
        XCTAssertGreaterThan(y(notes), y(theCase), "Notes after The case")
        XCTAssertTrue(isPinned(notes), "still a pin")
    }

    func testCarryingATabOntoAnotherMakesASplitOfTheTwo() throws {
        launch(); try openSidebar()
        let gap = y(weekend) - y(brown)
        XCTAssertGreaterThan(gap, 34, "two separate rows")
        carry(brown, to: row(weekend), at: 0.5)                           // (the upper onto the lower: rows are 38 pt apart, so the lower onto the upper moves the finger only 4 pt, less than a pan needs to begin)
        // (the page that joined is shown: on a medium window that closes the drawer, which is opened again to look at the sidebar)
        if !app.descendants(matching: .any)["sidebarList"].exists, app.buttons["sidebarButton"].waitForExistence(timeout: 5) { app.buttons["sidebarButton"].tap() }
        XCTAssertTrue(row(weekend).waitForExistence(timeout: 6))
        let together = abs(y(weekend) - y(brown))
        XCTAssertLessThan(together, 34, "the two are panes of one split row now, closer than separate rows were (\(together))")
        XCTAssertFalse(isPinned(weekend))
    }

    func testCarryingATabOntoAFolderFilesItInside() throws {
        launch(); try openSidebar()
        carry(weekend, to: row(folder), at: 0.5)
        // (a folder's rows carry the folder's identifier: this one is found by its title)
        let filed = app.buttons.matching(NSPredicate(format: "label BEGINSWITH 'A weekend'")).firstMatch
        XCTAssertTrue(filed.waitForExistence(timeout: 5), "still in the sidebar")
        XCTAssertLessThan(filed.frame.minY, app.buttons["clearToday"].frame.minY, "a folder is among the pins: the tab is pinned")
        XCTAssertGreaterThan(filed.frame.minY, row(folder).frame.minY)
        // it is inside the folder, not a pin after it: the folder closed hides it, and a pin outside the folder stays
        row(folder).tap()
        sleep(1)
        XCTAssertTrue(filed.waitForNonExistence(timeout: 5), "the folder is closed: the tab filed in it is out of sight")
        XCTAssertTrue(row(notes).exists, "while a pin that is not in the folder stays")
        row(folder).tap()
        XCTAssertTrue(filed.waitForExistence(timeout: 5), "and the folder opened shows it again")
    }

    func testLettingGoOutsideTheSidebarChangesNothing() throws {
        launch(); try openSidebar()
        let before = [y(notes), y(theCase), y(brown), y(weekend)]
        let window = app.windows.firstMatch
        row(weekend).coordinate(withNormalizedOffset: CGVector(dx: 0.35, dy: 0.5))
            .press(forDuration: 0.5, thenDragTo: window.coordinate(withNormalizedOffset: CGVector(dx: 0.8, dy: 0.5)).withOffset(carryLift), withVelocity: .slow, thenHoldForDuration: 1.2)
        sleep(2)
        if !app.descendants(matching: .any)["sidebarList"].exists, app.buttons["sidebarButton"].exists { app.buttons["sidebarButton"].tap(); sleep(1) }
        XCTAssertEqual([y(notes), y(theCase), y(brown), y(weekend)], before, "every tab where it was")
        XCTAssertFalse(isPinned(weekend))
    }

    func testCarryingATabToAnotherSpaceMovesIt() throws {
        launch(); try openSidebar()
        let badge = app.buttons["space-Weekend"]
        XCTAssertTrue(badge.waitForExistence(timeout: 5))
        carry(weekend, to: badge)
        XCTAssertFalse(row(weekend).waitForExistence(timeout: 3), "it left this Space")
        badge.tap()
        XCTAssertTrue(row(weekend).waitForExistence(timeout: 6), "and is in the Weekend Space")
    }

    func testATapAndALongPressStillDoWhatTheyDid() throws {
        launch(); try openSidebar()
        // a long press that does not move is the row's menu, not a carry
        row(weekend).press(forDuration: 1.2)
        XCTAssertTrue(app.buttons["Pin"].waitForExistence(timeout: 4) || app.buttons["Split with Current Tab"].waitForExistence(timeout: 2), "the row's menu")
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.9, dy: 0.12)).tap()
        sleep(1)
        XCTAssertFalse(isPinned(weekend), "nothing was moved")
        // a tap chooses the page
        if !row(weekend).exists, app.buttons["sidebarButton"].exists { app.buttons["sidebarButton"].tap() }
        row(weekend).tap()
        XCTAssertTrue(app.webViews.staticTexts["A weekend on the coast path"].waitForExistence(timeout: 25), "the page opens")
    }

    func testTheListStillScrollsAndLongListsCanBeCarriedAcrossTheirEnd() throws {
        launch(["-uitest-seed", "40"]); try openSidebar(waitingFor: "tab-Page 40")
        let first = row("tab-Page 40")
        XCTAssertTrue(first.waitForExistence(timeout: 8))
        // a plain swipe scrolls
        // (rows are 38 pt: it takes forty of them to be longer than a tall iPad's list)
        for _ in 0..<3 where row("tab-Page 40").isHittable {
            app.descendants(matching: .any).matching(identifier: "sidebarList").firstMatch.swipeUp()
            sleep(1)
        }
        XCTAssertFalse(row("tab-Page 40").isHittable, "the list scrolled")
        app.descendants(matching: .any).matching(identifier: "sidebarList").firstMatch.swipeDown()
        sleep(1)
        // carrying the first tab to the bottom edge scrolls the list for it, and it lands down there
        let list = app.descendants(matching: .any).matching(identifier: "sidebarList").firstMatch.frame
        let from = row("tab-Page 40").coordinate(withNormalizedOffset: CGVector(dx: 0.35, dy: 0.5))
        let edge = app.windows.firstMatch.coordinate(withNormalizedOffset: .zero).withOffset(CGVector(dx: row("tab-Page 40").frame.midX, dy: list.maxY - 14 + 34))
        from.press(forDuration: 0.5, thenDragTo: edge, withVelocity: .slow, thenHoldForDuration: 6)
        sleep(2)
        if !app.descendants(matching: .any)["sidebarList"].exists, app.buttons["sidebarButton"].exists { app.buttons["sidebarButton"].tap(); sleep(1) }
        let list2 = app.descendants(matching: .any).matching(identifier: "sidebarList").firstMatch
        for _ in 0..<12 where !row("tab-Page 1").isHittable { list2.swipeUp(); usleep(400_000) }
        XCTAssertTrue(row("tab-Page 40").exists, "it is still a tab")
        for _ in 0..<12 where !row("tab-Page 1").isHittable { list2.swipeUp(); usleep(400_000) }
        XCTAssertGreaterThan(row("tab-Page 40").frame.minY, row("tab-Page 1").frame.minY, "Page 40 was the first tab: it came to the end, past Page 1, not left at the top")
    }

    func testAStillPressOnAFolderOpensItsActionsAndTheNextTapStillOpensATab() throws {
        launch(); try openSidebar()
        row(folder).press(forDuration: 1.6)
        XCTAssertTrue(app.buttons["Rename"].waitForExistence(timeout: 5), "the folder's actions")
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.96, dy: 0.5)).tap()
        sleep(1)
        if !row(weekend).exists, app.buttons["sidebarButton"].exists { app.buttons["sidebarButton"].tap() }
        row(weekend).tap()
        XCTAssertTrue(app.webViews.staticTexts["A weekend on the coast path"].waitForExistence(timeout: 45), "a tap after the actions were dismissed opens the page")
    }

    func testRenamingFromTheActionsShowsTheAlert() throws {
        launch(); try openSidebar()
        row(weekend).press(forDuration: 1.6)
        XCTAssertTrue(app.buttons["Rename"].waitForExistence(timeout: 5))
        app.buttons["Rename"].tap()
        XCTAssertTrue(app.alerts.firstMatch.waitForExistence(timeout: 6), "the Rename alert, after the actions have gone")
        app.alerts.firstMatch.buttons["Cancel"].tap()
    }

    /// Move to Folder, from a tab's actions: a tab goes into a folder two levels down (Reading list > Birds) in a tap or two, and is pinned there; the folder is then in the Recent
    /// list, and typing finds it by name with the path above it.
    func testMoveToFolderFilesATabInANestedFolderAndRemembersIt() throws {
        launch(["-uitest-store-demo", "-uitest-pin-folders"]); try openSidebar()
        XCTAssertFalse(isPinned(weekend), "(a tab to begin with)")
        row(weekend).press(forDuration: 1.6)
        XCTAssertTrue(app.buttons["moveToFolder"].waitForExistence(timeout: 5), "Move to Folder is among a tab's actions")
        app.buttons["moveToFolder"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["moveToFolderSheet"].waitForExistence(timeout: 8), "the panel")
        let expand = app.buttons["moveExpand-Reading list"]
        XCTAssertTrue(expand.waitForExistence(timeout: 5), "the folders are a tree")
        expand.tap()
        let birds = app.buttons["moveFolder-Birds"]
        XCTAssertTrue(birds.waitForExistence(timeout: 5), "the subfolder under its folder")
        birds.tap()
        sleep(2)
        if !app.descendants(matching: .any)["sidebarList"].exists, app.buttons["sidebarButton"].waitForExistence(timeout: 5) { app.buttons["sidebarButton"].tap(); sleep(1) }     // (a drawer closes with the sheet)
        // (a row two folders down is found by what it says: the identifier of the folders around it covers it)
        let filed = app.buttons.matching(NSPredicate(format: "label CONTAINS 'A weekend on the coast'")).firstMatch
        XCTAssertTrue(filed.waitForExistence(timeout: 6), "the tab is in the list")
        XCTAssertTrue(app.buttons["clearToday"].waitForExistence(timeout: 3))
        XCTAssertLessThan(filed.frame.minY, app.buttons["clearToday"].frame.minY, "pinned now: above Today's heading")
        XCTAssertGreaterThan(filed.frame.minY, row(folder).frame.minY, "inside the folders, under Reading list")
        // again, for a pin at the top level: Birds is among the Recent, and typing finds it
        row(notes).press(forDuration: 1.6)
        XCTAssertTrue(app.buttons["moveToFolder"].waitForExistence(timeout: 5))
        app.buttons["moveToFolder"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["moveToFolderSheet"].waitForExistence(timeout: 8))
        XCTAssertTrue(app.buttons["moveRecent-Birds"].waitForExistence(timeout: 5), "the folder just used is listed as Recent")
        let search = app.searchFields.firstMatch
        XCTAssertTrue(search.waitForExistence(timeout: 5), "the box that filters the folders")
        search.tap()
        search.typeText("bir")
        XCTAssertTrue(app.buttons["moveFolder-Birds"].waitForExistence(timeout: 5), "found by typing, however deep it is")
        XCTAssertFalse(app.buttons["moveFolder-Trips"].exists, "and nothing that does not match")
        app.buttons["moveFolder-Birds"].tap()
        sleep(2)
        if !app.descendants(matching: .any)["sidebarList"].exists, app.buttons["sidebarButton"].waitForExistence(timeout: 5) { app.buttons["sidebarButton"].tap(); sleep(1) }
        let second = app.buttons.matching(NSPredicate(format: "label CONTAINS 'Notes on a calmer'")).firstMatch
        XCTAssertTrue(second.waitForExistence(timeout: 6))
        XCTAssertGreaterThan(second.frame.minY, row(folder).frame.minY, "a pin from the top level went into the folders too (it was above Reading list)")
    }

    func testAStillPressOnAPaneOffersUnsplitAndItWorks() throws {
        launch(); try openSidebar()
        carry(brown, to: row(weekend), at: 0.5)                         // a split of the two (the upper onto the lower: the finger has to move more than a pan's 10 pt)
        if !app.descendants(matching: .any).matching(identifier: "sidebarList").firstMatch.exists, app.buttons["sidebarButton"].waitForExistence(timeout: 5) { app.buttons["sidebarButton"].tap() }
        XCTAssertTrue(row(weekend).waitForExistence(timeout: 6))
        XCTAssertLessThan(abs(y(weekend) - y(brown)), 34, "panes of one split")
        row(weekend).press(forDuration: 1.6)
        XCTAssertTrue(app.buttons["Unsplit"].waitForExistence(timeout: 5), "a pane's actions have Unsplit")
        app.buttons["Unsplit"].tap()
        sleep(2)
        if !row(weekend).exists, app.buttons["sidebarButton"].exists { app.buttons["sidebarButton"].tap(); sleep(1) }
        XCTAssertGreaterThan(abs(y(weekend) - y(brown)), 34, "two rows again")
    }
}

/// Carrying a tab out of the sidebar onto the left or right of the open page, to split the window (an iPad's wide window: the sidebar stands beside the page).
final class SidebarPageDropUITests: XCTestCase {
    private var app: XCUIApplication!
    private let weekend = "tab-A weekend on the coast path", brown = "tab-Brown butter and sage, no hurry"

    override func setUpWithError() throws {
        continueAfterFailure = true
        app = XCUIApplication()
    }

    private func launch() throws {
        try XCTSkipIf(UIDevice.current.userInterfaceIdiom != .pad, "an iPad's wide window")
        app.terminate()
        XCUIDevice.shared.orientation = .landscapeLeft
        sleep(2)
        app.launchArguments = ["-uitest-reset", "-uitest-open-folders", "-uitest-store-demo", "-uitest-orientation", "landscapeLeft"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 20))
        sleep(3)
        try XCTSkipIf(app.windows.firstMatch.frame.width < 800, "needs a window wide enough for the sidebar and two panes")
    }

    private func carryToThePage(_ id: String, x: CGFloat) {
        let from = app.buttons[id].coordinate(withNormalizedOffset: CGVector(dx: 0.35, dy: 0.5))
        let page = app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: x, dy: 0.45)).withOffset(carryLift)
        from.press(forDuration: 0.5, thenDragTo: page, withVelocity: .slow, thenHoldForDuration: 1.2)
        sleep(3)
    }

    /// The pages on screen, one per place (a web view is several nested elements with the same frame).
    private var panes: [XCUIElement] {
        var seen = Set<String>()
        return app.webViews.allElementsBoundByIndex.filter { view in
            let frame = view.frame
            guard frame.width > 100, frame.height > 100 else { return false }
            return seen.insert("\(Int(frame.minX)),\(Int(frame.minY)),\(Int(frame.width))").inserted
        }
    }

    func testCarryingATabToTheRightOfThePageSplitsTheWindow() throws {
        try launch()
        XCTAssertTrue(app.buttons[weekend].waitForExistence(timeout: 8))
        XCTAssertEqual(panes.count, 1, "one page to begin with")
        carryToThePage(weekend, x: 0.85)
        XCTAssertEqual(panes.count, 2, "two panes side by side")
        let sorted = panes.sorted { $0.frame.minX < $1.frame.minX }
        XCTAssertLessThan(sorted[0].frame.maxX, sorted[1].frame.minX + 4, "side by side")
        XCTAssertTrue(sorted[1].staticTexts["A weekend on the coast path"].exists, "the tab that was carried is the right pane")
    }

    func testCarryingATabToTheLeftOfThePagePutsItOnTheLeft() throws {
        try launch()
        carryToThePage(weekend, x: 0.40)                                    // (the page is right of the sidebar: x 0.40 of the window is its left half)
        XCTAssertEqual(panes.count, 2)
        let sorted = panes.sorted { $0.frame.minX < $1.frame.minX }
        XCTAssertTrue(sorted[0].staticTexts["A weekend on the coast path"].exists, "the carried tab is the left pane")
    }

    func testTheSplitIsInTheSidebarAndCanBeUndone() throws {
        try launch()
        let before = app.buttons[weekend].frame.minY - app.buttons[brown].frame.minY
        carryToThePage(weekend, x: 0.85)
        let together = abs(app.buttons[weekend].frame.minY - app.buttons[brown].frame.minY)
        XCTAssertLessThan(together, abs(before), "the two are rows of one split in the sidebar now")
        app.buttons[weekend].press(forDuration: 1.6)
        XCTAssertTrue(app.buttons["Unsplit"].waitForExistence(timeout: 5))
        app.buttons["Unsplit"].tap()
        sleep(3)
        XCTAssertEqual(panes.count, 1, "unsplit: one page again")
    }

    func testLettingGoOnTheSidebarsOwnEdgeOrOutsideThePageDoesNothing() throws {
        try launch()
        let window = app.windows.firstMatch
        // above the page, on the status bar: not over the page
        app.buttons[weekend].coordinate(withNormalizedOffset: CGVector(dx: 0.35, dy: 0.5))
            .press(forDuration: 0.5, thenDragTo: window.coordinate(withNormalizedOffset: CGVector(dx: 0.6, dy: 0.005)).withOffset(carryLift), withVelocity: .slow, thenHoldForDuration: 1.2)
        sleep(2)
        XCTAssertEqual(panes.count, 1, "no split")
    }
}
