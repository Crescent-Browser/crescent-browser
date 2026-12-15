import XCTest

/// The carried tab is held above the finger (34 pt), and it is the tab that is aimed: to put it somewhere the finger goes that far below.
private let carryLift = CGVector(dx: 0, dy: 34)

/// Carrying tabs in the phone's Spaces sheet, as in the iPad's sidebar (`SidebarDragUITests`): pin, unpin, reorder, into a folder, onto a Space, onto the Pinned heading,
/// and the things that must stay as they were (a tap, the actions of a still press, a drop outside, the swipe between Spaces, the swipe actions of a row). The owner could not
/// drag a Today tab into the pins there: nothing was carried, no line was drawn and no folder was marked (2026-12-02).
/// Phone only. Needs no test server (the demo store has the tabs).
final class SpacesSheetDragUITests: XCTestCase {
    private var app: XCUIApplication!
    private let notes = "tab-Notes on a calmer interface", theCase = "tab-The case for slow reading", brown = "tab-Brown butter and sage, no hurry"
    private let weekend = "tab-A weekend on the coast path", folder = "folder-Reading list"
    static let shots = ProcessInfo.processInfo.environment["CRESCENT_SHOTS"] ?? "/tmp/crescent-shots/sheet-drag"

    override func setUpWithError() throws {
        continueAfterFailure = true
        try XCTSkipIf(UIDevice.current.userInterfaceIdiom == .pad, "the phone's Spaces sheet (the iPad has the sidebar: SidebarDragUITests)")
        app = XCUIApplication()
    }

    override func tearDown() {
        XCUIDevice.shared.orientation = .portrait
        super.tearDown()
    }

    // MARK: Helpers

    /// The Spaces sheet on the Studio Space, which has two pins, a folder with two pages, and two tabs.
    private func launch(demo: Bool = true, extra: [String] = []) {
        app.terminate()
        app.launchArguments = ["-uitest-reset", "-uitest-open-folders"] + (demo ? ["-uitest-store-demo"] : []) + extra
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 20))
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.buttons["spacesButton"].waitForExistence(timeout: 8))
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 8), "the Spaces sheet")
        XCTAssertTrue(app.buttons[demo ? notes : "tab-Page 40"].waitForExistence(timeout: 8))
        sleep(2)            // (the carry's recogniser is put on the list's scroll view a moment after the list is on screen; the Space's rows have finished sliding in)
    }

    /// (a folder's rows carry the folder's identifier too: the first is the folder)
    private func row(_ id: String) -> XCUIElement { app.buttons.matching(identifier: id).firstMatch }
    private func y(_ id: String) -> CGFloat { row(id).frame.minY }
    private var title: XCUIElement { app.staticTexts["spaceTitle"] }

    private func shot(_ name: String) {
        let data = XCUIScreen.main.screenshot().pngRepresentation
        try? FileManager.default.createDirectory(atPath: Self.shots, withIntermediateDirectories: true)
        try? data.write(to: URL(fileURLWithPath: "\(Self.shots)/\(name).png"))
    }

    /// Picks `source` up with a press and carries it to `fraction` of the way down `target`, slowly, and lets go. `snap` takes a picture while the tab is held there (from
    /// another thread: the gesture holds this one).
    private func carry(_ source: String, to target: XCUIElement, at fraction: CGFloat = 0.5, hold: TimeInterval = 0.5, snap: String? = nil,
                       file: StaticString = #filePath, line: UInt = #line) {
        let from = row(source)
        XCTAssertTrue(from.waitForExistence(timeout: 5), "\(source) is in the sheet", file: file, line: line)
        XCTAssertTrue(target.waitForExistence(timeout: 5), "the drop target", file: file, line: line)
        carry(from.coordinate(withNormalizedOffset: CGVector(dx: 0.35, dy: 0.5)),
              to: target.coordinate(withNormalizedOffset: CGVector(dx: 0.35, dy: fraction)).withOffset(carryLift), hold: hold, snap: snap)
    }

    private func carry(_ start: XCUICoordinate, to end: XCUICoordinate, hold: TimeInterval = 0.5, snap: String? = nil, holdAtEnd: TimeInterval? = nil) {
        if let snap {
            DispatchQueue.global().asyncAfter(deadline: .now() + hold + 2.6) {
                let data = XCUIScreen.main.screenshot().pngRepresentation
                try? FileManager.default.createDirectory(atPath: Self.shots, withIntermediateDirectories: true)
                try? data.write(to: URL(fileURLWithPath: "\(Self.shots)/\(snap).png"))
            }
        }
        start.press(forDuration: hold, thenDragTo: end, withVelocity: .slow, thenHoldForDuration: holdAtEnd ?? (snap == nil ? 1.2 : 4))
        sleep(2)
    }

    /// The tab is among Today's (below the Today heading's Clear button) or among the pinned (above it).
    private func isPinned(_ id: String, file: StaticString = #filePath, line: UInt = #line) -> Bool {
        let clear = app.buttons["clearToday"]
        guard clear.waitForExistence(timeout: 3) else { XCTFail("Today has tabs", file: file, line: line); return false }
        return row(id).frame.minY < clear.frame.minY
    }

    // MARK: Pin, unpin, reorder

    func testCarryingATodayTabIntoPinnedPinsItThere() throws {
        launch()
        XCTAssertFalse(isPinned(weekend), "it is one of Today's to begin with")
        carry(weekend, to: row(notes), at: 0.9, snap: "01-between-pins")                    // (just under Notes: after it)
        XCTAssertTrue(isPinned(weekend), "dropped among the pins: pinned")
        XCTAssertGreaterThan(y(weekend), y(notes), "after Notes")
        XCTAssertLessThan(y(weekend), y(theCase), "and before the next pin")
    }

    func testCarryingAPinIntoTodayUnpinsIt() throws {
        launch()
        XCTAssertTrue(isPinned(theCase))
        carry(theCase, to: row(weekend), at: 0.9, snap: "02-below-the-last-tab")           // (below the last tab: after it)
        XCTAssertFalse(isPinned(theCase), "dropped among Today's: no longer a pin")
        XCTAssertGreaterThan(y(theCase), y(weekend), "after A weekend")
    }

    func testReorderingTodayAndThePins() throws {
        launch()
        XCTAssertLessThan(y(brown), y(weekend))
        carry(weekend, to: row(brown), at: 0.05)                                            // (above Brown butter)
        XCTAssertLessThan(y(weekend), y(brown), "A weekend is first now")
        XCTAssertFalse(isPinned(weekend), "and still a tab")
        carry(notes, to: row(theCase), at: 0.95)
        XCTAssertGreaterThan(y(notes), y(theCase), "Notes after The case")
        XCTAssertTrue(isPinned(notes), "still a pin")
    }

    // MARK: Folders, headings, Spaces

    func testCarryingATabOntoAFolderMarksItAndFilesTheTabInside() throws {
        launch()
        carry(weekend, to: row(folder), at: 0.5, snap: "03-over-a-folder")
        // (a folder's rows carry the folder's identifier: this one is found by its title)
        let filed = app.buttons.matching(NSPredicate(format: "label BEGINSWITH 'A weekend'")).firstMatch
        XCTAssertTrue(filed.waitForExistence(timeout: 5), "still in the sheet")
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

    /// A folder with tabs in it is carried onto another folder (owner, 2026-12-02): it becomes a subfolder, and its tabs go with it. (That it reaches the computer as one move is
    /// `FolderIntoFolderSyncTests`.)
    func testCarryingAFolderOntoAnotherFolderMakesItASubfolderWithItsTabs() throws {
        launch()
        app.buttons["newFolderInSpace"].tap()
        let name = app.textFields["Name"]
        XCTAssertTrue(name.waitForExistence(timeout: 5), "the new folder is named first")
        name.typeText("Archive")
        app.buttons["Create"].tap()
        let archive = row("folder-Archive")
        XCTAssertTrue(archive.waitForExistence(timeout: 5))
        let field = app.buttons.matching(NSPredicate(format: "label BEGINSWITH 'A field guide'")).firstMatch
        XCTAssertTrue(field.exists, "Reading list holds this page")
        carry(folder, to: archive, at: 0.5, snap: "12-a-folder-over-a-folder")
        // (a folder inside another carries the outer one's identifier, as the rows of a folder do: it is found by its name)
        let reading = app.buttons.matching(NSPredicate(format: "label == 'Reading list'")).firstMatch
        XCTAssertTrue(reading.waitForExistence(timeout: 5), "Reading list is still in the sheet")
        XCTAssertGreaterThan(reading.frame.minY, archive.frame.minY, "under Archive")
        XCTAssertTrue(field.exists, "with its tab")
        // Archive closed hides all of it: the folder and its tab were inside it
        archive.tap()
        XCTAssertTrue(reading.waitForNonExistence(timeout: 5), "Archive closed: Reading list is out of sight, so it is inside it")
        XCTAssertTrue(field.waitForNonExistence(timeout: 5), "and its tab with it")
        XCTAssertTrue(row(notes).exists, "while a pin that is not in a folder stays")
        archive.tap()
        XCTAssertTrue(reading.waitForExistence(timeout: 5), "Archive opened shows it again")
        XCTAssertTrue(field.waitForExistence(timeout: 5))
    }

    func testCarryingATabOntoThePinnedHeadingPinsItAtTheEnd() throws {
        launch()
        let heading = app.staticTexts["Pinned"]
        XCTAssertTrue(heading.waitForExistence(timeout: 5))
        carry(weekend, to: heading, at: 0.5, snap: "04-on-the-pinned-heading")
        XCTAssertTrue(isPinned(weekend), "dropped on the Pinned heading: pinned")
        XCTAssertGreaterThan(y(weekend), y(notes), "at the end of the pins")
        XCTAssertGreaterThan(y(weekend), y(theCase), "after every pin, not the top")
    }

    func testCarryingAPinOntoTheTodayHeadingUnpinsItAtTheTop() throws {
        launch()
        let heading = app.staticTexts["Today"]
        XCTAssertTrue(heading.waitForExistence(timeout: 5))
        carry(theCase, to: heading, at: 0.5, snap: "05-on-the-today-heading")
        XCTAssertFalse(isPinned(theCase), "dropped on the Today heading: no longer a pin")
        XCTAssertLessThan(y(theCase), y(brown), "at the top of Today")
    }

    func testCarryingATabOntoAnotherSpaceMovesItThere() throws {
        launch()
        let glyph = app.buttons["space-Weekend"]
        XCTAssertTrue(glyph.waitForExistence(timeout: 5))
        carry(weekend, to: glyph, snap: "06-on-a-space")
        XCTAssertFalse(row(weekend).waitForExistence(timeout: 3), "it left this Space")
        XCTAssertEqual(title.label, "Studio", "the sheet stays on the Space it was on")
        glyph.tap()
        XCTAssertTrue(row(weekend).waitForExistence(timeout: 6), "and is in the Weekend Space")
    }

    func testCarryingIntoAnEmptyPinnedSectionPinsTheTab() throws {
        launch()
        carry(weekend, to: app.buttons["space-Weekend"])
        app.buttons["space-Weekend"].tap()
        XCTAssertTrue(row(weekend).waitForExistence(timeout: 6))
        sleep(1)
        let hint = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH 'Pin a page'")).firstMatch
        XCTAssertTrue(hint.waitForExistence(timeout: 5), "this Space has no pins")
        carry(weekend, to: hint, at: 0.5, snap: "07-on-the-empty-pins-text")
        XCTAssertFalse(hint.waitForExistence(timeout: 3), "the hint is gone: there is a pin")
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH 'No open tabs'")).firstMatch.waitForExistence(timeout: 5), "and nothing is left in Today")
    }

    // MARK: Things that must stay as they were

    func testLettingGoOutsideTheListChangesNothingAndLeavesTheSheetOpen() throws {
        launch()
        let before = [y(notes), y(theCase), y(brown), y(weekend)]
        // over the Space's name, above the list
        row(weekend).coordinate(withNormalizedOffset: CGVector(dx: 0.35, dy: 0.5))
            .press(forDuration: 0.5, thenDragTo: title.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5)).withOffset(carryLift), withVelocity: .slow, thenHoldForDuration: 1.2)
        sleep(2)
        XCTAssertTrue(title.exists, "the sheet is still open: carrying a tab up is not the sheet's swipe to close")
        XCTAssertEqual([y(notes), y(theCase), y(brown), y(weekend)], before, "every tab where it was")
        XCTAssertFalse(isPinned(weekend))
    }

    func testCarryingSidewaysDoesNotChangeTheSpace() throws {
        launch()
        let window = app.windows.firstMatch
        row(weekend).coordinate(withNormalizedOffset: CGVector(dx: 0.35, dy: 0.5))
            .press(forDuration: 0.5, thenDragTo: window.coordinate(withNormalizedOffset: CGVector(dx: 0.95, dy: 0.62)), withVelocity: .slow, thenHoldForDuration: 1.2)
        sleep(2)
        XCTAssertEqual(title.label, "Studio", "a tab carried to the side is not a swipe between Spaces")
        XCTAssertTrue(row(weekend).exists)
    }

    func testATapAndAStillPressStillDoWhatTheyDid() throws {
        launch()
        // a press that does not move is the row's actions, not a carry
        row(weekend).press(forDuration: 1.4)
        XCTAssertTrue(app.buttons["Pin"].waitForExistence(timeout: 5), "the row's actions")
        shot("08-actions")
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.96, dy: 0.2)).tap()
        sleep(1)
        XCTAssertFalse(isPinned(weekend), "nothing was moved")
        // a tap after the actions were dismissed chooses the page
        row(weekend).tap()
        XCTAssertTrue(title.waitForNonExistence(timeout: 8), "the sheet closes and the page opens")
    }

    /// The owner's phone showed the actions of a row as a card in a card, cut at the left, with empty room under the last line: the popover opened beside a row that runs the
    /// whole width of the screen, so it was narrower than its choices, and its list was a fixed 400 pt high (2026-12-02).
    private func assertTheActionsAreOneCardWithEveryLineWhole(_ lines: [String], file: StaticString = #filePath, line: UInt = #line) {
        let card = app.popovers.firstMatch
        XCTAssertTrue(card.waitForExistence(timeout: 5), "the row's actions", file: file, line: line)
        XCTAssertTrue(app.buttons[lines[0]].waitForExistence(timeout: 5), file: file, line: line)
        let room = card.frame.insetBy(dx: -1, dy: -1)
        for name in lines {
            let button = card.buttons[name]
            XCTAssertTrue(button.exists, "\(name) is among the actions", file: file, line: line)
            XCTAssertTrue(room.contains(button.frame), "\(name) is whole inside the card (card \(card.frame), line \(button.frame))", file: file, line: line)
        }
        XCTAssertEqual(card.collectionViews.count + card.tables.count, 0, "no list inside the card: a card in a card", file: file, line: line)
        // (as tall as the lines it has as drawn, and the room for the arrow: not a fixed height with empty room under the last line)
        let drawn = lines.reduce(CGFloat(0)) { $0 + card.buttons[$1].frame.height }
        XCTAssertLessThan(card.frame.height, drawn + 24, "the card is as tall as its lines, with no empty room under the last", file: file, line: line)
    }

    func testTheActionsOfARowInTheUpperHalfAreOneCardWithEveryLineWholeInIt() throws {
        launch()
        row(notes).press(forDuration: 1.4)
        assertTheActionsAreOneCardWithEveryLineWhole(["Unpin", "Remind Me", "Add to Favorites", "Move to Space", "Move to Folder…", "Rename", "Delete"])
        shot("09-actions-of-a-pin")
    }

    func testTheActionsOfARowInTheLowerHalfOpenAboveItSoNoLineIsLeftToScrollTo() throws {
        launch()
        row(weekend).press(forDuration: 1.4)
        assertTheActionsAreOneCardWithEveryLineWhole(["Pin", "Add to Favorites", "Split with Current Tab", "Move to Space", "Move to Folder…", "Rename", "Delete"])
        XCTAssertLessThan(app.popovers.firstMatch.frame.maxY, row(weekend).frame.minY + 20, "above the row it is for")
        shot("10-actions-of-a-tab")
    }

    /// A card that is shorter than its choices (a row near the middle of a short screen leaves it little room; here the card is held to 150 pt) scrolls, and its last choice can
    /// still be reached and used. (An Astra review, 2026-12-02: a card given a fixed height that the system then cut was clipped with nothing to scroll. The system cutting it
    /// cannot be made to happen on the simulators there are; the card is a scroll view whose height is flexible, so it takes whatever it is given.)
    func testEveryChoiceCanBeReachedWhenTheCardIsShorterThanItsChoices() throws {
        launch(extra: ["-uitest-short-actions"])
        let target = row(notes)
        XCTAssertTrue(target.waitForExistence(timeout: 8))
        target.press(forDuration: 1.4)
        let card = app.popovers.firstMatch
        XCTAssertTrue(card.waitForExistence(timeout: 5), "the row's actions")
        let last = card.buttons["Delete"]
        XCTAssertTrue(last.waitForExistence(timeout: 5))
        XCTAssertLessThan(card.frame.height, 200, "the card is held short: its choices do not all fit (card \(card.frame))")
        shot("13-actions-in-a-short-card")
        var swipes = 0
        while !last.isHittable && swipes < 6 { card.swipeUp(); swipes += 1 }
        XCTAssertTrue(last.isHittable, "Delete can be reached by scrolling the card (card \(card.frame), line \(last.frame))")
        last.tap()
        XCTAssertTrue(card.waitForNonExistence(timeout: 5), "a choice puts the card away")
        XCTAssertFalse(row(notes).exists, "and the pin was deleted")
    }

    func testRemindMeOpensItsTimesInTheCardAndChoosingOneClosesItAndPutsThePinToSleep() throws {
        launch()
        row(notes).press(forDuration: 1.4)
        XCTAssertTrue(app.buttons["Remind Me"].waitForExistence(timeout: 5))
        app.buttons["Remind Me"].tap()
        XCTAssertTrue(app.buttons["rowActionsBack"].waitForExistence(timeout: 3), "the times take the card over, with a way back")
        app.buttons["rowActionsBack"].tap()
        XCTAssertTrue(app.buttons["Remind Me"].waitForExistence(timeout: 3), "back to the actions")
        app.buttons["Remind Me"].tap()
        let hour = app.buttons.matching(NSPredicate(format: "label BEGINSWITH '1h'")).firstMatch
        XCTAssertTrue(hour.waitForExistence(timeout: 3))
        shot("11-remind-me")
        hour.tap()
        XCTAssertTrue(app.popovers.firstMatch.waitForNonExistence(timeout: 5), "a choice puts the card away")
        XCTAssertTrue(app.buttons["snoozed-Notes on a calmer interface"].waitForExistence(timeout: 5), "the pin sleeps, under Snoozed")
        XCTAssertFalse(row(notes).exists)
    }

    func testAChoiceOfTheActionsPutsTheCardAway() throws {
        launch()
        row(weekend).press(forDuration: 1.4)
        XCTAssertTrue(app.buttons["Pin"].waitForExistence(timeout: 5))
        app.buttons["Pin"].tap()
        XCTAssertTrue(app.popovers.firstMatch.waitForNonExistence(timeout: 5))
        XCTAssertTrue(isPinned(weekend), "it was pinned")
    }

    /// The sheet's headings and rows have insets of their own (the list's default put the icons of a Space's rows outside their highlighted box on the owner's phone).
    func testTheSheetsHeadingsStandAtTheirInsets() throws {
        launch()
        let width = app.windows.firstMatch.frame.width
        XCTAssertEqual(app.staticTexts["Today"].frame.minX, 20, accuracy: 1, "the heading's left edge")
        XCTAssertEqual(app.buttons["clearToday"].frame.maxX, width - 20, accuracy: 1, "Clear's right edge")
    }

    func testTheSwipeActionsAndTheSwipeBetweenSpacesStillWork() throws {
        launch()
        // a swipe on a row is its swipe action, not a carry
        row(weekend).swipeLeft()
        XCTAssertTrue(app.buttons["Close"].waitForExistence(timeout: 4), "the row's Close")
        row(weekend).swipeRight()
        sleep(1)
        // a swipe on the empty part of the list goes to the next Space
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.8, dy: 0.86)).press(forDuration: 0.05, thenDragTo: app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.2, dy: 0.86)))
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 4))
    }

    func testTheListStillScrollsAndALongListCanBeCarriedPastItsEnd() throws {
        launch(demo: false, extra: ["-uitest-seed", "40"])
        let first = row("tab-Page 40")
        XCTAssertTrue(first.waitForExistence(timeout: 8))
        let list = app.descendants(matching: .any).matching(identifier: "sidebarList").firstMatch
        list.swipeUp()
        sleep(1)
        XCTAssertFalse(row("tab-Page 40").isHittable, "a plain swipe scrolled the list")
        list.swipeDown()
        sleep(1)
        // carrying the first tab to the bottom edge scrolls the list for it, and it lands down there
        let frame = list.frame
        let edge = app.windows.firstMatch.coordinate(withNormalizedOffset: .zero).withOffset(CGVector(dx: row("tab-Page 40").frame.midX, dy: frame.maxY - 14 + 34))
        carry(row("tab-Page 40").coordinate(withNormalizedOffset: CGVector(dx: 0.35, dy: 0.5)), to: edge, snap: "09-carried-to-the-bottom-edge", holdAtEnd: 6)
        shot("09b-after-the-carry")
        // the list scrolled under the carried tab and it was let go far down: Page 40 is no longer at the top, and is still a tab
        // (by the window, not by the list's element: with forty rows it is not always found while the list is still settling)
        let window = app.windows.firstMatch
        func onScreenAtTop(_ id: String) -> Bool { row(id).exists && row(id).frame.minY > 140 && row(id).frame.minY < 520 }
        func atTop() -> Bool { onScreenAtTop("tab-Page 39") }
        var attempts = 0
        for _ in 0..<16 where !atTop() {
            window.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.3)).press(forDuration: 0.05, thenDragTo: window.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.85)), withVelocity: .fast, thenHoldForDuration: 0)
            usleep(500_000)
            attempts += 1
            if attempts <= 3 { shot("09c-scrolling-up-\(attempts)") }
        }
        XCTAssertTrue(atTop(), "back at the top of the list")
        XCTAssertFalse(onScreenAtTop("tab-Page 40"), "Page 40 was the first tab: it is no longer at the top, it was carried down the list")
        XCTAssertLessThan(y("tab-Page 39"), y("tab-Page 38"), "(the others kept their order)")
    }
}
