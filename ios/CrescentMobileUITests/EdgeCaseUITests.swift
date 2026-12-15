import XCTest

/// The Arc-style chrome's edge cases, driven on the Simulator: ends of the tab list, one tab, the last tab, many tabs, blank tabs, a page
/// with no article, zoom limits, two toasts, Favorites, back and forward, other Profiles, empty Spaces, folders, the sheets' menus,
/// landscape and the largest text. Needs ios/Tools/test-server.py 8765.
final class EdgeCaseUITests: XCTestCase {
    var app: XCUIApplication!
    let base = "http://127.0.0.1:8765"
    static let shots = ProcessInfo.processInfo.environment["CRESCENT_SHOTS"] ?? "/tmp/crescent-shots/edge"

    override func setUpWithError() throws {
        continueAfterFailure = false
        try XCTSkipIf(UIDevice.current.userInterfaceIdiom == .pad, "the phone's layout")
        var up = false
        let done = DispatchSemaphore(value: 0)
        URLSession.shared.dataTask(with: URL(string: base)!) { _, response, _ in
            up = (response as? HTTPURLResponse)?.statusCode == 200
            done.signal()
        }.resume()
        _ = done.wait(timeout: .now() + 3)
        try XCTSkipUnless(up, "Start ios/Tools/test-server.py first")
        app = XCUIApplication()
    }

    override func tearDown() {
        XCUIDevice.shared.orientation = .portrait
        super.tearDown()
    }

    // MARK: Helpers

    private func launch(seed: Int = 0, demo: Bool = false, extra: [String] = []) {
        app.launchArguments = ["-uitest-reset", "-uitest-open-folders"] + (seed > 0 ? ["-uitest-seed", "\(seed)"] : []) + (demo ? ["-uitest-store-demo"] : []) + extra
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
    }

    private func shot(_ name: String) {
        let data = XCUIScreen.main.screenshot().pngRepresentation
        try? FileManager.default.createDirectory(atPath: Self.shots, withIntermediateDirectories: true)
        try? data.write(to: URL(fileURLWithPath: "\(Self.shots)/\(name).png"))
    }

    private var tabCount: String { (app.buttons["tabsButton"].value as? String) ?? "" }
    private var host: String { (app.buttons["pageMenuButton"].value as? String) ?? "" }
    private var switcher: XCUIElement { app.descendants(matching: .any)["tabSwitcher"] }
    private var toast: XCUIElement { app.descendants(matching: .any)["toast"] }

    private func page(_ text: String, timeout: TimeInterval = 20) -> Bool {
        let found = app.webViews.staticTexts[text].waitForExistence(timeout: timeout)
        if !found, timeout >= 5 { shot("fail-no-\(text.replacingOccurrences(of: " ", with: "-"))-\(name.split(separator: " ").last ?? "")") }
        return found
    }

    /// Types an address for the page on screen.
    private func go(_ path: String) {
        if app.buttons["pageMenuButton"].isEnabled {
            openPageSheet()
            app.buttons["pageAddress"].tap()
        } else {
            app.buttons["newTabButton"].tap()              // no tab open (no empty new-tab page): + opens it
        }
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.clearAndType("\(base)\(path)\n")
    }

    private func openPageSheet() {
        app.buttons["pageMenuButton"].tap()
        if !app.buttons["pageAddress"].waitForExistence(timeout: 5) { shot("fail-no-page-sheet-\(name.split(separator: " ").last ?? "")") }
        XCTAssertTrue(app.buttons["pageAddress"].exists)
    }

    /// Closes the page sheet: a tap above it, or a drag down from its top where the sheet leaves no room above it.
    private func closeSheet() {
        let address = app.buttons["pageAddress"]
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.04)).tap()
        if address.waitForNonExistence(timeout: 2) { return }
        let top = address.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: -0.6))
        top.press(forDuration: 0.05, thenDragTo: app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.98)))
        XCTAssertTrue(address.waitForNonExistence(timeout: 3), "the page sheet closed")
    }

    /// Opens the tab switcher (the deck, the grid, or "No open tabs": its Private | Tabs switch is always there).
    private func openSwitcher() {
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.buttons["modeTabs"].waitForExistence(timeout: 5))
    }

    private func cards() -> XCUIElementQuery { app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'tabCard-'")) }

    // MARK: The bar

    func testCollapsedBarComesBackWithATapAndSwipesStopAtTheEnds() throws {
        launch(seed: 3)
        XCTAssertTrue(page("Page 3") || page("Page 1", timeout: 1) || page("Page 2", timeout: 1))
        let bar = app.otherElements["bottomBar"]
        // Swiping past either end of the tabs does nothing (and does not crash).
        for _ in 0..<4 { bar.swipeRight() }
        let first = host
        bar.swipeRight()
        XCTAssertEqual(host, first)
        for _ in 0..<4 { bar.swipeLeft() }
        XCTAssertEqual(tabCount, "3 tabs")

        go("/long")
        XCTAssertTrue(page("Long page"))
        let expanded = bar.frame.height
        let web = app.webViews.firstMatch
        web.swipeUp(velocity: .slow); web.swipeUp(velocity: .slow)
        sleep(1)
        XCTAssertLessThan(bar.frame.height, expanded - 10, "collapsed while the page scrolls")
        XCTAssertFalse(app.buttons["newTabButton"].isHittable, "the bar's buttons are out of the way while collapsed")
        shot("01-collapsed")
        bar.tap()
        sleep(1)
        XCTAssertEqual(bar.frame.height, expanded, accuracy: 2, "a tap on the collapsed bar brings it back")
        XCTAssertTrue(app.buttons["newTabButton"].isHittable)
        app.buttons["newTabButton"].tap()
        XCTAssertTrue(app.textFields["addressField"].waitForExistence(timeout: 5), "and its buttons work again")
    }

    func testHoldingTheSpacesButtonOpensAnotherProfilesSpace() throws {
        launch(demo: true)
        app.buttons["tabsButton"].tap()                    // the tab switcher; its desktop button, held, lists the Spaces
        XCTAssertTrue(app.buttons["spacesButton"].waitForExistence(timeout: 5))
        app.buttons["spacesButton"].press(forDuration: 1.2)
        let projects = app.buttons["holdSpace-Projects"]
        XCTAssertTrue(projects.waitForExistence(timeout: 5), "every Space is listed, other Profiles' too")
        let menu = app.descendants(matching: .any)["spacesHoldMenu"]
        XCTAssertLessThan(menu.frame.maxY, app.buttons["spacesButton"].frame.minY, "the menu stands above the button: the finger covers none of it")
        XCTAssertTrue(app.buttons["holdSpace-Weekend"].exists)
        shot("02-spaces-menu-two-profiles")
        projects.tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
        XCTAssertEqual(app.staticTexts["spaceTitle"].label, "Projects")
        XCTAssertEqual(app.staticTexts["profileLabel"].label, "Work Profile")
    }

    // MARK: Search

    func testSearchSheetEdgeCases() throws {
        launch(seed: 2)
        XCTAssertTrue(page("Page 2") || page("Page 1", timeout: 1))
        // Go with nothing typed does nothing.
        app.buttons["newTabButton"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("   \n")
        XCTAssertTrue(field.exists, "nothing to go to: the sheet stays")
        XCTAssertEqual(tabCount, "2 tabs")
        app.buttons["searchCancel"].tap()

        // Cancel from the switcher's + returns to the switcher, not the page.
        openSwitcher()
        app.buttons["switcherNewTab"].tap()
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        app.buttons["searchCancel"].tap()
        XCTAssertTrue(field.waitForNonExistence(timeout: 5))
        XCTAssertTrue(switcher.exists, "cancelling a search opened from the switcher leaves the switcher up")
        cards().firstMatch.tap()
        XCTAssertTrue(switcher.waitForNonExistence(timeout: 5))

        // A search for words goes to the search engine, in a new tab.
        app.buttons["newTabButton"].tap()
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("crescent browser test\n")
        sleep(2)
        XCTAssertEqual(tabCount, "3 tabs")
        XCTAssertTrue(host.contains("google"), "searched with the search engine: \(host)")

        // A long address does not break the sheet.
        openPageSheet()
        app.buttons["pageAddress"].tap()
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.clearAndType("\(base)/page/" + String(repeating: "x", count: 400))
        XCTAssertTrue(app.buttons["goRow"].waitForExistence(timeout: 3))
        shot("03-long-address")
        app.buttons["searchCancel"].tap()
    }

    /// With no tab open, + opens exactly one tab, and only once there is a page to show.
    func testPlusWithNoTabOpensOneTab() throws {
        launch()
        XCTAssertEqual(tabCount, "0 tabs", "no empty tab is made at launch")
        app.buttons["newTabButton"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        app.buttons["searchCancel"].tap()
        XCTAssertEqual(tabCount, "0 tabs", "an abandoned search opens nothing")
        app.buttons["newTabButton"].tap()
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/page/4\n")
        XCTAssertTrue(page("Page 4"))
        XCTAssertEqual(tabCount, "1 tab")
    }

    // MARK: The page sheet

    /// With no tab open there is no page for the page sheet: the chevron is off, and the window says there are no open tabs.
    func testNoPageSheetWithNoTab() throws {
        launch()
        XCTAssertTrue(app.descendants(matching: .any)["noTabsPage"].waitForExistence(timeout: 5))
        XCTAssertFalse(app.buttons["pageMenuButton"].isEnabled, "the chevron is off")
        app.buttons["noTabsNewTab"].tap()
        XCTAssertTrue(app.textFields["addressField"].waitForExistence(timeout: 5), "New Tab opens the search")
        shot("04-no-tabs-new-tab")
    }

    func testBackAndForwardFromTheAddressRow() throws {
        launch()
        go("/page/1")
        XCTAssertTrue(page("Page 1"))
        go("/page/2")
        XCTAssertTrue(page("Page 2"))
        openPageSheet()
        XCTAssertTrue(app.buttons["pageBack"].isEnabled)
        XCTAssertFalse(app.buttons["pageForward"].isEnabled)
        app.buttons["pageBack"].tap()
        XCTAssertTrue(app.buttons["pageAddress"].waitForNonExistence(timeout: 5), "going back closes the sheet")
        XCTAssertTrue(page("Page 1"))
        openPageSheet()
        XCTAssertTrue(app.buttons["pageForward"].isEnabled)
        app.buttons["pageForward"].tap()
        XCTAssertTrue(page("Page 2"))
    }

    func testPinAndFavoritesFromTheSheetKeepThePageOnScreen() throws {
        launch()
        go("/page/5")
        XCTAssertTrue(page("Page 5"))
        openPageSheet()
        app.buttons["pagePin"].tap()
        let here = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'pinSpace-'")).firstMatch
        XCTAssertTrue(here.waitForExistence(timeout: 5), "Pin to lists the Space")
        here.tap()                                      // pinned with Remind me Off: the page stays on screen
        XCTAssertTrue(page("Page 5", timeout: 5))
        XCTAssertEqual(tabCount, "1 tab", "and stays a tab: the pin is a separate copy in the Space")
        openPageSheet()
        XCTAssertEqual(app.buttons["pagePin"].label, "Pin", "the tab can be pinned again elsewhere")
        app.buttons["pageFavorite"].tap()
        XCTAssertTrue(page("Page 5", timeout: 5), "a page made a Favorite stays on screen")
        openPageSheet()
        XCTAssertFalse(app.buttons["pagePin"].isEnabled, "a Favorite cannot be pinned")
        XCTAssertEqual(app.buttons["pageFavorite"].label, "Remove from Favorites")
        shot("05-page-sheet-favorite")
        app.buttons["pageFavorite"].tap()
        sleep(1)
        XCTAssertTrue(page("Page 5", timeout: 5), "removed from the Favorites, it is still on screen")
        openPageSheet()
        XCTAssertTrue(app.buttons["pagePin"].isEnabled)
    }

    func testCloseTabFromTheSheetAndClosingTheLastTab() throws {
        launch(seed: 2)
        XCTAssertEqual(tabCount, "2 tabs")
        openPageSheet()
        app.buttons["pageCloseTab"].tap()
        sleep(1)
        XCTAssertEqual(tabCount, "1 tab")
        XCTAssertTrue(page("Page 1", timeout: 10) || page("Page 2", timeout: 1), "landed on the other tab")
        openPageSheet()
        app.buttons["pageCloseTab"].tap()
        sleep(1)
        XCTAssertEqual(tabCount, "0 tabs", "closing the last tab leaves no empty tab behind")
        XCTAssertTrue(app.descendants(matching: .any)["noTabsPage"].waitForExistence(timeout: 5), "the window says there are no open tabs")
        shot("06-no-open-tabs")
    }

    func testReaderOnAPageWithoutAnArticleAndOnAFailedPage() throws {
        launch()
        go("/page/1")
        XCTAssertTrue(page("Page 1"))
        openPageSheet()
        app.buttons["pageReader"].tap()
        XCTAssertTrue(toast.waitForExistence(timeout: 5))
        XCTAssertEqual(toast.label, "Reader isn’t available for this page")
        shot("06-reader-unavailable")
        XCTAssertFalse(app.staticTexts["readerTitle"].exists)

        openPageSheet()
        app.buttons["pageAddress"].tap()
        app.textFields["addressField"].clearAndType("http://127.0.0.1:8799/nothing-listens\n")
        XCTAssertTrue(app.buttons["loadFailureRetry"].waitForExistence(timeout: 20))
        openPageSheet()
        XCTAssertTrue(app.buttons["pageReader"].isEnabled)
        app.buttons["pageReader"].tap()
        XCTAssertTrue(toast.waitForExistence(timeout: 5), "a page that did not load has nothing to read")
    }

    func testZoomStopsAtItsLimitsAndIsRememberedByTheTab() throws {
        launch()
        go("/demo/slow-reading")
        XCTAssertTrue(page("The case for slow reading"))
        openPageSheet()
        let zoomIn = app.buttons["pageZoomIn"], zoomOut = app.buttons["pageZoomOut"], value = app.staticTexts["pageZoomValue"]
        for _ in 0..<12 where zoomIn.isEnabled { zoomIn.tap() }
        XCTAssertEqual(value.label, "300%")
        XCTAssertFalse(zoomIn.isEnabled)
        shot("07-zoom-300")
        closeSheet()
        openPageSheet()
        XCTAssertEqual(value.label, "300%", "the tab keeps its zoom")
        for _ in 0..<12 where zoomOut.isEnabled { zoomOut.tap() }
        XCTAssertEqual(value.label, "50%")
        XCTAssertFalse(zoomOut.isEnabled)
        for _ in 0..<3 { zoomIn.tap() }
        XCTAssertEqual(value.label, "100%")
    }

    func testCopyingTwiceShowsOneToast() throws {
        launch()
        go("/page/3")
        XCTAssertTrue(page("Page 3"))
        openPageSheet()
        app.buttons["pageCopyLink"].tap()
        XCTAssertTrue(toast.waitForExistence(timeout: 3))
        openPageSheet()
        app.buttons["pageCopyLink"].tap()
        XCTAssertTrue(toast.waitForExistence(timeout: 3))
        XCTAssertEqual(app.descendants(matching: .any).matching(identifier: "toast").count, 1, "a new toast replaces the old one")
    }

    func testShareAndFindOpenAndClose() throws {
        launch()
        go("/demo/design-notes")
        XCTAssertTrue(page("Notes on a calmer interface"))
        openPageSheet()
        app.buttons["pageShare"].tap()
        // The share sheet runs in another process (its buttons are not in this app's tree) and is slow to appear on a Simulator: the
        // screenshot shows it; closing it is checked by the page sheet opening again afterwards.
        sleep(5)
        shot("08-share")
        // Outside it (its own "dismiss popup" region; the status bar does not count) closes it.
        let outside = app.otherElements["PopoverDismissRegion"]
        XCTAssertTrue(outside.waitForExistence(timeout: 10), "the share sheet is up")
        outside.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.2)).tap()
        XCTAssertTrue(outside.waitForNonExistence(timeout: 8), "and closes")
        openPageSheet()
        app.buttons["pageFind"].tap()
        let findField = app.searchFields.firstMatch.exists ? app.searchFields.firstMatch : app.textFields.firstMatch
        XCTAssertTrue(findField.waitForExistence(timeout: 5), "the find bar opened")
        findField.typeText("calm")
        shot("09-find")
    }

    // MARK: The tab switcher

    func testOneTabThenClosingTheLastTabFromTheSwitcher() throws {
        launch()
        go("/page/1")
        XCTAssertTrue(page("Page 1"))
        openSwitcher()
        XCTAssertEqual(cards().count, 1)
        shot("10-one-card")
        let card = cards().firstMatch
        card.press(forDuration: 1.0)
        let close = app.buttons["Close Tab"]
        XCTAssertTrue(close.waitForExistence(timeout: 5), "the card's menu")
        close.tap()
        XCTAssertTrue(app.descendants(matching: .any)["noTabs"].waitForExistence(timeout: 5), "with no tabs left the switcher says so")
        XCTAssertTrue(app.buttons["switcherNewTab"].exists && app.buttons["spacesButton"].exists, "and stays, with + and the Spaces")
        shot("10b-switcher-no-tabs")
    }

    func testSwipeUpClosesABackgroundCardAndTheActiveOneStays() throws {
        launch(seed: 3)
        let before = app.webViews.staticTexts.matching(NSPredicate(format: "label BEGINSWITH 'Page '")).firstMatch
        XCTAssertTrue(before.waitForExistence(timeout: 20))
        let active = before.label
        openSwitcher()
        sleep(1)
        let other = cards().matching(NSPredicate(format: "NOT (label == %@)", active)).allElementsBoundByIndex.first { $0.isHittable }
        let target = try XCTUnwrap(other, "a card besides the active one is on screen")
        let start = target.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5))
        start.press(forDuration: 0.05, thenDragTo: target.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: -1.2)))
        sleep(1)
        XCTAssertEqual(cards().count, 2, "the card swiped up was closed")
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.17)).tap()   // the ground (under the Private | Tabs switch): back to the page
        XCTAssertTrue(switcher.waitForNonExistence(timeout: 5))
        XCTAssertTrue(app.webViews.staticTexts[active].waitForExistence(timeout: 10), "the page on screen did not change")
        XCTAssertEqual(tabCount, "2 tabs")
    }

    func testClosingTheActiveCardFromItsMenuKeepsTheSwitcherOpen() throws {
        launch(seed: 3)
        openSwitcher()
        sleep(1)
        let active = cards().matching(NSPredicate(format: "selected == true")).firstMatch
        XCTAssertTrue(active.exists)
        active.press(forDuration: 1.2)
        let close = app.buttons["Close Tab"]
        XCTAssertTrue(close.waitForExistence(timeout: 5), "the card's menu")
        close.tap()
        sleep(1)
        XCTAssertTrue(switcher.exists, "other tabs are left: the switcher stays")
        XCTAssertEqual(cards().count, 2)
        XCTAssertEqual(cards().matching(NSPredicate(format: "selected == true")).count, 1, "another tab became the one on screen")
    }

    /// Closing a tab in the switcher left it on another Space (owner, 2026-12-02: a tab of "This Phone" closed, and the switcher jumped to "Test 1"). The tab that is on
    /// screen after a close is the next of the phone's tabs, in whatever Space it is, and the switcher followed the page on screen. It stays on the Space it shows, and the + still
    /// opens its new tab there.
    func testClosingTabsInTheSwitcherStaysOnTheSpaceItShows() throws {
        launch(demo: true)
        XCTAssertTrue(page("Brown butter and sage, no hurry") || page("A weekend on the coast path", timeout: 1))
        // a tab open in another Space (the next of the phone's tabs, when Studio's are closed)
        openSwitcher()
        app.buttons["switcherSpace-Weekend"].tap()
        app.buttons["switcherNewTab"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/page/7\n")
        XCTAssertTrue(page("Page 7"))
        // back on a page of Studio, and the switcher opened again: it shows the Space of the page on screen
        openSwitcher()
        app.buttons["switcherSpace-Studio"].tap()
        cards().element(boundBy: 0).tap()
        XCTAssertTrue(switcher.waitForNonExistence(timeout: 5))
        openSwitcher()
        let name = app.staticTexts["switcherSpaceName"]
        XCTAssertTrue(name.waitForExistence(timeout: 5))
        XCTAssertEqual(name.label, "Studio · Personal")
        let studios = cards().count
        XCTAssertEqual(studios, 2, "Studio has two tabs open on the phone")
        // close the active card, then the one that is left: whichever the next tab is, it is not the shown Space's
        for left in [1, 0] {
            let active = cards().matching(NSPredicate(format: "selected == true")).firstMatch
            XCTAssertTrue(active.waitForExistence(timeout: 5), "a card is the page on screen")
            active.press(forDuration: 1.2)
            let close = app.buttons["Close Tab"]
            XCTAssertTrue(close.waitForExistence(timeout: 5), "the card's menu")
            close.tap()
            sleep(1)
            XCTAssertEqual(cards().count, left, "the card was closed")
            XCTAssertEqual(name.label, "Studio · Personal", "the switcher is still on the Space it showed (\(left) card(s) left)")
        }
        XCTAssertTrue(app.descendants(matching: .any)["noTabs"].waitForExistence(timeout: 5), "Studio has nothing open: it says so, it does not show another Space's tabs")
        shot("14-switcher-stays-on-the-space")
        // and the + opens its tab in the Space shown
        app.buttons["switcherNewTab"].tap()
        let destination = app.descendants(matching: .any)["newTabDestination"]
        XCTAssertTrue(destination.waitForExistence(timeout: 5))
        XCTAssertEqual(destination.label, "New tab in Studio · Personal", "the window's Space was not moved to the other Space by the close")
    }

    func testManyTabsScrollToTheFirstCard() throws {
        launch(seed: 25)
        let window = app.windows.firstMatch.frame
        try XCTSkipIf(window.width >= 560 && window.height >= 500, "a large window opens the grid by default: this is the deck's test")
        openSwitcher()
        let first = app.buttons["tabCard-0"]
        let screen = app.windows.firstMatch.frame
        func onScreen() -> Bool { first.exists && !first.frame.isEmpty && screen.contains(CGPoint(x: first.frame.minX + 20, y: first.frame.midY)) }
        for _ in 0..<30 where !onScreen() {
            switcher.swipeRight()
            XCTAssertTrue(switcher.exists, "swiping the deck never picks a card or closes the switcher")
        }
        XCTAssertTrue(onScreen(), "the first of 25 cards can be reached")
        shot("11-first-of-25")
        first.tap()
        XCTAssertTrue(switcher.waitForNonExistence(timeout: 5))
        XCTAssertTrue(page("Page 1"))
    }

    /// Holding the desktop button and sliding up onto a Space without lifting opens that Space.
    func testSlideFromTheSpacesButtonOntoASpace() throws {
        launch(demo: true)
        app.buttons["tabsButton"].tap()
        let button = app.buttons["spacesButton"]
        XCTAssertTrue(button.waitForExistence(timeout: 5))
        // up past the first rows of the menu (it stands just above the button), and let go there
        let start = button.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5))
        start.press(forDuration: 0.8, thenDragTo: start.withOffset(CGVector(dx: 40, dy: -150)))
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5), "letting go on a Space opens it")
        shot("02b-slid-onto-a-space")
    }

    /// The bar says which Space the page on screen is in (its colours tint the bar, its icon is the first button), the button opens that Space's page, and a small copy of the icon
    /// stays beside the host while the bar is collapsed (owner, 2026-12-01).
    func testTheBarShowsTheSpaceOfThePageAndItsButtonOpensThatSpace() throws {
        launch(demo: true)
        XCTAssertTrue(page("Brown butter and sage, no hurry") || page("A weekend on the coast path", timeout: 1))
        let mark = app.buttons["spaceMarkButton"]
        XCTAssertTrue(mark.waitForExistence(timeout: 10), "the bar has the Space button")
        XCTAssertTrue(mark.label.hasPrefix("Space: "), mark.label)
        let tabs = app.buttons["tabsButton"].frame, plus = app.buttons["newTabButton"].frame, space = mark.frame
        // (the bar runs along the bottom on the phone and down the side as a rail on the foldable's outer display: first is the left one, or the top one)
        let rail = abs(space.minX - tabs.minX) < 4
        let inOrder = rail ? (space.maxY <= tabs.minY && tabs.maxY <= plus.minY) : (space.maxX <= tabs.minX && tabs.maxX <= plus.minX)
        XCTAssertTrue(inOrder, "first, before the tabs button: \(space) \(tabs) \(plus)")
        shot("space-mark")
        // it opens that Space's page
        let name = mark.label.replacingOccurrences(of: "Space: ", with: "")
        mark.tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5), "the Spaces page opens")
        XCTAssertEqual(app.staticTexts["spaceTitle"].label, name, "on the Space of the page")
        app.buttons["closeSpaces"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForNonExistence(timeout: 5))
        // reading down collapses the bar: the Space's icon stays beside the host
        app.swipeUp(velocity: .slow)
        sleep(1)
        shot("space-mark-collapsed")
    }

    func testTabsFromTwoProfilesShareTheDeckAndPlusFollowsThePageOnScreen() throws {
        launch(demo: true)
        // A tab in the Work Profile, from the Spaces sheet's New Tab button.
        app.buttons["tabsButton"].tap()                    // the tab switcher; its desktop button, held, lists the Spaces
        XCTAssertTrue(app.buttons["spacesButton"].waitForExistence(timeout: 5))
        app.buttons["spacesButton"].press(forDuration: 1.2)
        app.buttons["holdSpace-Projects"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
        let newTabHere = app.buttons["newTabInSpace"]          // at the end of the Space's list, not in the ••• menu
        XCTAssertTrue(newTabHere.waitForExistence(timeout: 5))
        newTabHere.tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        let destination = app.descendants(matching: .any)["newTabDestination"]
        XCTAssertTrue(destination.waitForExistence(timeout: 5), "the search sheet says where the tab will be")
        XCTAssertEqual(destination.label, "New tab in Projects · Work")
        shot("12a-new-tab-destination")
        field.typeText("\(base)/page/42\n")
        XCTAssertTrue(page("Page 42"))
        XCTAssertFalse(app.staticTexts["spaceTitle"].exists, "the sheets closed")
        openSwitcher()
        // the switcher is one Space's (the page on screen is in Projects, in the Work Profile): the Work tab alone; the Personal ones are in Studio's
        XCTAssertEqual(cards().count, 1, "the Work tab alone: the Personal ones are in another Space")
        XCTAssertEqual(app.staticTexts["switcherSpaceName"].label, "Projects · Work", "the Space is named under the row, with its Profile (the same page may be open in two Profiles, each signed in to another account)")
        shot("12-deck-projects")
        app.buttons["switcherSpace-Studio"].tap()
        XCTAssertEqual(cards().count, 2, "Studio's own two tabs")
        XCTAssertEqual(app.staticTexts["switcherSpaceName"].label, "Studio · Personal")
        shot("12-deck-studio")
        app.buttons["switcherSpace-Projects"].tap()
        XCTAssertEqual(cards().count, 1)
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
        XCTAssertEqual(app.staticTexts["spaceTitle"].label, "Projects", "the window moved to the Space of the page on screen")
        XCTAssertEqual(app.staticTexts["profileLabel"].label, "Work Profile")
        // and the tab is in that Space's Today list: where the person goes back to find it
        XCTAssertTrue(app.buttons["tab-Page 42"].waitForExistence(timeout: 5), "the new tab is under Today in the Space it was made in")
        shot("12b-space-with-today")
    }

    /// With several Spaces the switcher is one Space's: a row of them above the + changes which, and the + opens its new tab in the Space that is shown (owner, 2026-12-02).
    func testTheSwitcherShowsOneSpacesTabsAndTheRowAboveThePlusChangesSpace() throws {
        launch(demo: true)
        XCTAssertTrue(page("Brown butter and sage, no hurry") || page("A weekend on the coast path", timeout: 1))
        openSwitcher()
        let row = app.descendants(matching: .any)["switcherSpaces"]
        XCTAssertTrue(row.waitForExistence(timeout: 5), "with several Spaces there is a row of them")
        // above the + (on the folded phone's outer display the + stands in the side column, not along the bottom: nothing is above or below it there)
        let plus = app.buttons["switcherNewTab"].frame
        if abs(plus.midX - app.windows.firstMatch.frame.midX) < 40 { XCTAssertLessThanOrEqual(row.frame.maxY, plus.minY + 6, "above the +") }
        for name in ["Studio", "Weekend", "Projects"] { XCTAssertTrue(app.buttons["switcherSpace-\(name)"].exists, "\(name) is in the row") }
        XCTAssertTrue(app.buttons["spacesButton"].exists, "and the panel button is at the left, as before")
        XCTAssertEqual(cards().count, 2, "Studio's two tabs")
        XCTAssertEqual(app.buttons["modeTabs"].label, "2 Tabs")
        shot("switcher-space-row-studio")
        app.buttons["switcherSpace-Weekend"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["noTabs"].waitForExistence(timeout: 5), "none are open on this phone in Weekend")
        XCTAssertEqual(cards().count, 0)
        XCTAssertEqual(app.buttons["modeTabs"].label, "0 Tabs")
        XCTAssertEqual(app.staticTexts["switcherSpaceName"].label, "Weekend · Personal")
        usleep(500_000)
        shot("switcher-space-row-weekend")
        // the + opens the new tab in the Space that is shown
        app.buttons["switcherNewTab"].tap()
        let destination = app.descendants(matching: .any)["newTabDestination"]
        XCTAssertTrue(destination.waitForExistence(timeout: 5))
        XCTAssertEqual(destination.label, "New tab in Weekend · Personal")
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/page/7\n")
        XCTAssertTrue(page("Page 7"))
        openSwitcher()
        XCTAssertEqual(cards().count, 1, "the new tab is the Weekend's one")
        XCTAssertEqual(app.staticTexts["switcherSpaceName"].label, "Weekend · Personal", "the switcher opens on the Space of the page on screen")
        app.buttons["switcherSpace-Studio"].tap()
        XCTAssertEqual(cards().count, 2, "Studio's tabs are as they were")
        // private tabs belong to no Space: no row
        app.buttons["modePrivate"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["noPrivateTabs"].waitForExistence(timeout: 5))
        XCTAssertFalse(row.exists, "no row on the Private side")
    }

    // MARK: A page opened from a pin

    /// A page opened from a pin of a Space (the computer's): the switcher lists it above the phone's tabs, and closing it (from the page sheet or the
    /// switcher) unloads it, keeps it pinned and goes back to the tab used last, or to "No open tabs". It used to open the next pin of the Space, and the
    /// switcher said "No open tabs" while the page was on screen (owner, 2026-11-27).
    func testAnOpenPinIsInTheSwitcherAndClosingItGoesBackToWhereYouWere() throws {
        launch(demo: true)
        XCTAssertTrue(page("Brown butter and sage, no hurry") || page("A weekend on the coast path", timeout: 1))
        let before = host
        openSwitcher()
        app.buttons["spacesButton"].tap()
        let pinRow = app.buttons["tab-Notes on a calmer interface"]
        XCTAssertTrue(pinRow.waitForExistence(timeout: 5))
        pinRow.tap()
        XCTAssertTrue(page("Notes on a calmer interface"))
        openSwitcher()
        // (the pin is a card among the tabs, the first, with a pin at its top: the owner asked for it, 2026-12-02)
        let pinCard = cards().matching(NSPredicate(format: "label == %@", "Notes on a calmer interface")).firstMatch
        XCTAssertTrue(pinCard.waitForExistence(timeout: 5), "the page on screen is in the switcher")
        XCTAssertEqual(cards().count, 3, "the phone's two tabs and the open pin: one deck")
        XCTAssertEqual(cards().element(boundBy: 0).label, "Notes on a calmer interface", "a pin leads the deck")
        XCTAssertTrue((pinCard.value as? String ?? "").hasPrefix("Pinned"), "it says it is pinned: \(String(describing: pinCard.value))")
        XCTAssertFalse(app.descendants(matching: .any)["openPins"].exists, "no row of pins above the deck any more")
        sleep(1)
        shot("30-switcher-open-pin")
        pinCard.tap()
        XCTAssertTrue(page("Notes on a calmer interface"), "a tap goes back to it")
        openPageSheet()
        app.buttons["pageCloseTab"].tap()
        XCTAssertTrue(toast.waitForExistence(timeout: 5))
        XCTAssertEqual(toast.label, "Closed · still pinned in Studio")
        shot("31-closed-pin-toast")
        XCTAssertEqual(host, before, "back to the tab that was on screen before, not to the next pin")
        XCTAssertEqual(tabCount, "2 tabs")

        // With no tab of the phone's own: the switcher says the pin is the only thing open, and its × closes it
        for _ in 0..<2 { openPageSheet(); app.buttons["pageCloseTab"].tap(); sleep(1) }
        XCTAssertEqual(tabCount, "0 tabs")
        // (with no tab of the phone's own the switcher has no deck: it is up once its bar is)
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.buttons["spacesButton"].waitForExistence(timeout: 5))
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(pinRow.waitForExistence(timeout: 5))
        pinRow.tap()
        XCTAssertTrue(page("Notes on a calmer interface"))
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(cards().element(boundBy: 0).waitForExistence(timeout: 5))
        XCTAssertEqual(cards().count, 1, "the pin is the only card")
        XCTAssertEqual(cards().element(boundBy: 0).label, "Notes on a calmer interface")
        sleep(1)
        shot("32-switcher-only-a-pin")
        // held, a pin's card closes it and says it stays pinned
        cards().element(boundBy: 0).press(forDuration: 1.2)
        XCTAssertTrue(app.buttons["Close (Stays Pinned)"].waitForExistence(timeout: 5), "a pin closes without being deleted")
        app.buttons["Close (Stays Pinned)"].tap()
        XCTAssertTrue(app.staticTexts["No open tabs"].waitForExistence(timeout: 5))
        XCTAssertEqual(cards().count, 0)
        shot("33-switcher-pin-closed")
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.3)).tap()
        XCTAssertTrue(app.descendants(matching: .any)["noTabsPage"].waitForExistence(timeout: 5), "closed: no other pin took its place")
        // it is still pinned
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.buttons["spacesButton"].waitForExistence(timeout: 5))
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(pinRow.waitForExistence(timeout: 5), "still pinned in its Space")
    }

    // MARK: Private tabs, the grid and the tabs button

    /// The tabs button shows, small, the two tabs used last behind the page on screen (as on Arc), each with its picture.
    func testTheTabsButtonShowsTheTwoTabsBehind() throws {
        launch(demo: true)
        XCTAssertTrue(page("Brown butter and sage, no hurry") || page("A weekend on the coast path", timeout: 1))
        openSwitcher()
        let coast = cards().matching(NSPredicate(format: "label == %@", "A weekend on the coast path")).firstMatch
        XCTAssertTrue(coast.waitForExistence(timeout: 5))
        coast.tap()
        XCTAssertTrue(page("A weekend on the coast path"))
        sleep(2)
        app.buttons["newTabButton"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/demo/design-notes\n")
        XCTAssertTrue(page("Notes on a calmer interface"))
        sleep(3)
        XCTAssertEqual(tabCount, "3 tabs")
        shot("41-tabs-button-two-behind")
    }

    /// The owner's design (2026-11-27): the tabs button shows the two tabs used last behind the page; the switcher has Private | Tabs at the top; a
    /// private tab has its own dark bar and offers nothing that would keep the page; Settings › Tab Switcher › Grid lays the tabs out in two columns.
    func testPrivateTabsTheGridAndTheTabsBehind() throws {
        launch(seed: 3)
        XCTAssertTrue(page("Page 3") || page("Page 1", timeout: 1) || page("Page 2", timeout: 1))
        // pictures of the tabs: each is taken as it is left
        for index in [0, 1, 2] {
            openSwitcher()
            cards().element(boundBy: index).tap()
            sleep(2)
        }
        openSwitcher()
        XCTAssertTrue(app.buttons["modePrivate"].exists && app.buttons["modeTabs"].exists, "Private | Tabs at the top")
        XCTAssertTrue(app.buttons["modeTabs"].isSelected)
        XCTAssertEqual(app.buttons["modeTabs"].label, "3 Tabs")
        sleep(1)
        shot("40-switcher-toggle-carousel")
        cards().element(boundBy: 0).tap()
        sleep(2)

        // Private
        openSwitcher()
        app.buttons["modePrivate"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["noPrivateTabs"].waitForExistence(timeout: 5))
        sleep(1)
        shot("42-private-empty")
        app.buttons["switcherNewTab"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/page/7\n")
        XCTAssertTrue(page("Page 7"))
        XCTAssertEqual(app.buttons["newTabButton"].label, "New Private Tab", "the bar says it is private")
        XCTAssertEqual(tabCount, "1 tab", "the private tabs are counted apart")
        sleep(1)
        shot("43-private-tab")
        openPageSheet()
        XCTAssertFalse(app.buttons["pagePin"].isEnabled, "a private page is not pinned")
        XCTAssertFalse(app.buttons["pageFavorite"].isEnabled)
        sleep(1)
        shot("44-private-page-sheet")
        closeSheet()
        openSwitcher()
        XCTAssertTrue(app.buttons["modePrivate"].isSelected, "the switcher opens on the private side")
        XCTAssertEqual(app.buttons["modePrivate"].label, "Private · 1")
        sleep(1)
        shot("45-private-switcher")

        // The grid, from Settings
        app.buttons["modeTabs"].tap()
        app.buttons["openSettings"].tap()
        let row = app.buttons["row-tabSwitcherLayout"]
        for _ in 0..<4 where !row.isHittable { app.swipeUp() }
        row.tap()
        XCTAssertTrue(app.buttons["Grid"].waitForExistence(timeout: 5))
        app.buttons["Grid"].tap()
        sleep(1)
        shot("46-settings-tab-switcher")
        app.buttons["settingsDone"].tap()
        sleep(1)
        if !app.descendants(matching: .any)["tabSwitcher"].exists { app.buttons["tabsButton"].tap() }
        XCTAssertTrue(app.descendants(matching: .any)["tabSwitcher"].waitForExistence(timeout: 5), "two columns")
        XCTAssertEqual(app.descendants(matching: .any)["tabSwitcher"].value as? String, "Grid")
        XCTAssertEqual(cards().count, 3)
        sleep(1)
        shot("47-switcher-grid")
        app.buttons["closeCard-2"].tap()
        sleep(1)
        XCTAssertEqual(cards().count, 2, "a card's x closes its tab")
        app.buttons["modePrivate"].tap()
        sleep(1)
        shot("48-private-grid")
        XCTAssertEqual(cards().count, 1)
    }

    /// Owner (2026-11-27): private tabs are still there when the app is closed and opened again (their addresses are kept, apart from everything
    /// else), and a closed one is not.
    func testPrivateTabsAreStillThereWhenTheAppIsOpenedAgain() throws {
        launch(seed: 1)
        XCTAssertTrue(page("Page 1"))
        openSwitcher()
        app.buttons["modePrivate"].tap()
        app.buttons["switcherNewTab"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/page/7\n")
        XCTAssertTrue(page("Page 7"))
        sleep(2)                                           // (what is kept is written a moment after it changes)
        XCUIDevice.shared.press(.home)                     // the app leaves the screen: the page on it gets its picture
        sleep(3)
        app.terminate()
        app.launchArguments = ["-uitest-lock-method", "none"]   // no reset: the app opens with what it kept (on a phone with no passcode: no lock to offer)
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        XCTAssertTrue(page("Page 1"), "the ordinary tab, as before")
        openSwitcher()
        XCTAssertEqual(app.buttons["modePrivate"].label, "Private · 1", "the private tab is still there")
        app.buttons["modePrivate"].tap()
        XCTAssertTrue(cards().element(boundBy: 0).waitForExistence(timeout: 5))
        sleep(1)
        shot("49-private-tab-kept")
        cards().element(boundBy: 0).tap()
        XCTAssertTrue(page("Page 7"), "it opens at the page it was on")
        XCTAssertEqual(app.buttons["newTabButton"].label, "New Private Tab")
        openPageSheet()
        app.buttons["pageCloseTab"].tap()                  // closed: it is not kept
        XCTAssertTrue(page("Page 1"))
        sleep(2)
        app.terminate()
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        openSwitcher()
        app.buttons["modePrivate"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["noPrivateTabs"].waitForExistence(timeout: 5), "a closed private tab does not come back")
    }

    /// Owner (2026-11-27): Close All closes every open pin at once (when there are two or more). It was a button on the row of pins; the pins are cards among the tabs now
    /// (2026-12-02), and it is in the menu of a held pin card.
    func testCloseAllClosesEveryOpenPin() throws {
        launch(demo: true)
        XCTAssertTrue(page("Brown butter and sage, no hurry") || page("A weekend on the coast path", timeout: 1))
        // open two pins from the Spaces sheet
        for title in ["Notes on a calmer interface", "The case for slow reading"] {
            openSwitcher()
            app.buttons["spacesButton"].tap()
            let row = app.buttons["tab-\(title)"]
            if row.waitForExistence(timeout: 5) { row.tap() } else { shot("fail-no-pin-row-\(title)") }
            sleep(2)
        }
        openSwitcher()
        let pinned = { self.cards().matching(NSPredicate(format: "value BEGINSWITH 'Pinned'")) }
        XCTAssertTrue(pinned().firstMatch.waitForExistence(timeout: 5))
        XCTAssertEqual(pinned().count, 2, "the two open pins are cards in the deck")
        XCTAssertEqual(app.buttons["modeTabs"].label, "4 Tabs", "Studio's two tabs and the two pins")
        sleep(1)
        shot("56-close-all-pins")
        pinned().firstMatch.press(forDuration: 1.2)
        XCTAssertTrue(app.buttons["Close All Pins"].waitForExistence(timeout: 5), "two open pins: Close All Pins is in a pin's menu")
        app.buttons["Close All Pins"].tap()
        XCTAssertTrue(pinned().firstMatch.waitForNonExistence(timeout: 5), "every open pin is closed")
        XCTAssertEqual(app.buttons["modeTabs"].label, "2 Tabs", "the phone's own two tabs are still there")
        for title in ["Brown butter and sage, no hurry", "A weekend on the coast path"] {
            XCTAssertTrue(cards().matching(NSPredicate(format: "label == %@", title)).firstMatch.exists, "\(title) is still open")
        }
    }

    // MARK: Holding a link, holding the +

    /// Owner (2026-11-27): holding a link (or a picture that is one) offers Open in New Tab, and from a private tab it opens a private one.
    func testHoldingALinkOffersOpenInNewTab() throws {
        launch(seed: 1)
        XCTAssertTrue(page("Page 1"))
        go("/links")
        XCTAssertTrue(page("Links"))
        let link = app.webViews.links["Open page nine"]
        XCTAssertTrue(link.waitForExistence(timeout: 10))
        link.press(forDuration: 1.2)
        let item = app.descendants(matching: .any)["Open in New Tab"]
        XCTAssertTrue(item.waitForExistence(timeout: 5), "the menu of a held link has Open in New Tab")
        sleep(1)
        shot("50-link-menu")
        item.tap()
        XCTAssertTrue(page("Page 9"), "it opens in a new tab")
        XCTAssertEqual(tabCount, "2 tabs")
        // the linked picture offers it too
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.buttons["modeTabs"].waitForExistence(timeout: 5))
        cards().element(boundBy: 0).tap()
        XCTAssertTrue(page("Links"))
        let picture = app.webViews.images["Linked picture"]
        XCTAssertTrue(picture.waitForExistence(timeout: 10))
        picture.press(forDuration: 1.2)
        let found = app.descendants(matching: .any)["Open in New Tab"].waitForExistence(timeout: 5)
        if !found { shot("fail-picture-menu") }
        XCTAssertTrue(found, "a picture that is a link has it too")
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.05)).tap()
    }

    func testHoldingALinkInAPrivateTabOpensAPrivateTab() throws {
        launch(seed: 1)
        XCTAssertTrue(page("Page 1"))
        openSwitcher()
        app.buttons["modePrivate"].tap()
        app.buttons["switcherNewTab"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/links\n")
        XCTAssertTrue(page("Links"))
        let link = app.webViews.links["Open page nine"]
        XCTAssertTrue(link.waitForExistence(timeout: 10))
        link.press(forDuration: 1.2)
        let item = app.descendants(matching: .any)["Open in New Tab"]
        XCTAssertTrue(item.waitForExistence(timeout: 5))
        item.tap()
        XCTAssertTrue(page("Page 9"))
        XCTAssertEqual(app.buttons["newTabButton"].label, "New Private Tab", "the new tab is private too")
        XCTAssertEqual(tabCount, "2 tabs", "(the private tabs are counted apart)")
    }

    /// Owner (2026-11-27): holding the + offers Paste and Go (Arc's menu) and the other kind of new tab.
    func testHoldingThePlusOffersPasteAndGoAndANewPrivateTab() throws {
        launch(seed: 1)
        XCTAssertTrue(page("Page 1"))
        go("/page/8")                                       // the address is copied in Crescent itself (a copy from another app asks iOS's "Allow Paste" first)
        XCTAssertTrue(page("Page 8"))
        openPageSheet()
        app.buttons["pageCopyLink"].tap()
        closeSheet()
        go("/page/2")
        XCTAssertTrue(page("Page 2"))
        let tabsBefore = tabCount
        app.buttons["newTabButton"].press(forDuration: 1.0)
        let paste = app.descendants(matching: .any)["Paste and Go"]
        XCTAssertTrue(paste.waitForExistence(timeout: 5), "an address on the clipboard: Paste and Go")
        XCTAssertTrue(app.descendants(matching: .any)["New Private Tab"].exists)
        sleep(1)
        shot("51-plus-menu")
        paste.tap()
        let springboard = XCUIApplication(bundleIdentifier: "com.apple.springboard")
        for allow in [springboard.buttons["Allow Paste"], app.buttons["Allow Paste"], app.alerts.buttons["Allow Paste"]] where allow.waitForExistence(timeout: 2) { allow.tap(); break }
        let opened = page("Page 8", timeout: 8)
        if !opened { shot("fail-paste-and-go") }
        XCTAssertTrue(opened, "it opens at once, in a new tab")
        XCTAssertEqual(tabCount, "\((Int(tabsBefore.prefix(1)) ?? 0) + 1) tabs", "a new tab, not the one on screen")
        // the other entry: a private tab, whose search sheet opens
        app.buttons["newTabButton"].press(forDuration: 1.0)
        let privateTab = app.descendants(matching: .any)["New Private Tab"]
        XCTAssertTrue(privateTab.waitForExistence(timeout: 5))
        privateTab.tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/page/7\n")
        XCTAssertTrue(page("Page 7"))
        XCTAssertEqual(app.buttons["newTabButton"].label, "New Private Tab")
        // and from a private tab the menu offers the ordinary one
        app.buttons["newTabButton"].press(forDuration: 1.0)
        XCTAssertTrue(app.descendants(matching: .any)["New Tab"].waitForExistence(timeout: 5))
    }

    // MARK: Clear Browsing Data, and Paste and Go in the search field

    /// Dismisses a confirmation without confirming: an action sheet has Cancel, a popover is dismissed by a tap outside it.
    private func cancelConfirmation() {
        if app.buttons["Cancel"].exists { app.buttons["Cancel"].tap() } else { app.otherElements["PopoverDismissRegion"].firstMatch.tap() }
        XCTAssertTrue(app.buttons["confirmClear"].waitForNonExistence(timeout: 3), "the confirmation is gone")
    }

    private func openClearBrowsingData() {
        openSwitcher()
        app.buttons["openSettings"].tap()
        let row = app.buttons["row-clearData"]
        for _ in 0..<6 where !row.isHittable { app.swipeUp() }
        row.tap()
        XCTAssertTrue(app.buttons["clearAll"].waitForExistence(timeout: 5))
    }

    /// Owner (2026-11-27): each Space on the page has its icon and what it holds, nothing is cleared before it is confirmed, a Space's Clear forgets its
    /// closed tabs, and Select / Clear All Data work on whole Profiles.
    func testClearBrowsingDataShowsEachSpaceAndClearsOnlyAfterConfirming() throws {
        launch(demo: true)
        XCTAssertTrue(page("Brown butter and sage, no hurry") || page("A weekend on the coast path", timeout: 1))
        openPageSheet()
        app.buttons["pageCloseTab"].tap()                  // a closed tab, in the Archive
        sleep(1)
        openClearBrowsingData()
        XCTAssertTrue(app.descendants(matching: .any)["spaceRow-Studio"].exists, "every Space is listed")
        XCTAssertTrue(app.descendants(matching: .any)["profileRow-Work"].exists, "under its Profile")
        sleep(1)
        shot("52-clear-data")
        let enabled = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'clearSpace-' AND enabled == true"))
        XCTAssertEqual(enabled.count, 1, "only the Space with a closed tab can be cleared")
        enabled.element(boundBy: 0).tap()
        XCTAssertTrue(app.buttons["confirmClear"].waitForExistence(timeout: 5), "it asks first")
        sleep(1)
        shot("53-clear-data-confirm")
        cancelConfirmation()
        XCTAssertEqual(enabled.count, 1, "cancelled: nothing was cleared")
        enabled.element(boundBy: 0).tap()
        app.buttons["confirmClear"].firstMatch.tap()
        XCTAssertTrue(app.staticTexts["Cleared"].waitForExistence(timeout: 5))
        XCTAssertEqual(enabled.count, 0, "its closed tabs are gone")

        // Select: whole Profiles; Clear All Data asks first too
        app.buttons["clearSelect"].tap()
        XCTAssertFalse(app.buttons["clearSelected"].isEnabled, "nothing picked yet")
        app.descendants(matching: .any)["profileRow-Work"].tap()
        XCTAssertTrue(app.buttons["clearSelected"].isEnabled)
        XCTAssertEqual(app.buttons["clearSelected"].label, "Clear Selected (1)")
        sleep(1)
        shot("54-clear-data-select")
        app.buttons["clearSelected"].tap()
        XCTAssertTrue(app.buttons["confirmClear"].waitForExistence(timeout: 5))
        cancelConfirmation()
        app.buttons["clearCancelSelect"].tap()
        app.buttons["clearAll"].tap()
        XCTAssertTrue(app.buttons["confirmClear"].waitForExistence(timeout: 5))
        cancelConfirmation()
    }

    /// Owner (2026-11-27): the long-press menu of the search field has Paste and Go (what is on the clipboard replaces the field and is gone to at once).
    func testPasteAndGoInTheSearchFieldsMenu() throws {
        launch(seed: 1)
        XCTAssertTrue(page("Page 1"))
        // an empty clipboard: no Paste and Go
        UIPasteboard.general.items = []
        app.buttons["newTabButton"].tap()
        let emptyField = app.textFields["addressField"]
        XCTAssertTrue(emptyField.waitForExistence(timeout: 5))
        emptyField.press(forDuration: 1.0)
        sleep(1)
        XCTAssertFalse(app.descendants(matching: .any)["Paste and Go"].exists, "nothing on the clipboard to paste")
        app.buttons["searchCancel"].tap()
        XCTAssertTrue(emptyField.waitForNonExistence(timeout: 5))
        go("/page/8")                                       // copied in Crescent itself (a copy from another app asks iOS's "Allow Paste" first)
        XCTAssertTrue(page("Page 8"))
        openPageSheet()
        app.buttons["pageCopyLink"].tap()
        closeSheet()
        go("/page/2")
        XCTAssertTrue(page("Page 2"))
        app.buttons["newTabButton"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.press(forDuration: 1.0)
        let paste = app.descendants(matching: .any).matching(identifier: "Paste and Go").firstMatch
        XCTAssertTrue(paste.waitForExistence(timeout: 5), "the field's menu has Paste and Go")
        sleep(1)
        shot("55-field-paste-and-go")
        paste.tap()
        let springboard = XCUIApplication(bundleIdentifier: "com.apple.springboard")
        for allow in [springboard.buttons["Allow Paste"], app.buttons["Allow Paste"], app.alerts.buttons["Allow Paste"]] where allow.waitForExistence(timeout: 2) { allow.tap(); break }
        XCTAssertTrue(page("Page 8"), "it goes to what was on the clipboard")
        XCTAssertEqual(tabCount, "2 tabs", "in a new tab")
    }

    // MARK: Pin to… and Remind me (snooze)

    /// Pin from the page sheet into another Space with Remind me: the sheet says what snooze does, the page goes to sleep in that Space's
    /// Snoozed list with the time left, and Wake Now brings it back among the pins. Pinning without a time keeps the page on screen.
    func testPinToAnotherSpaceWithRemindMeAndWakeIt() throws {
        launch(demo: true)
        go("/page/9")
        XCTAssertTrue(page("Page 9"))
        let tabsBefore = tabCount
        openPageSheet()
        app.buttons["pagePin"].tap()
        let popup = app.descendants(matching: .any)["pinPopover"]
        XCTAssertTrue(popup.waitForExistence(timeout: 5), "Pin to opens as a popup")
        XCTAssertTrue(app.buttons["pageAddress"].exists, "over the page sheet, which stays")
        XCTAssertTrue(app.buttons["remind-Off"].isSelected, "Remind me is Off unless chosen")
        let explanation = app.staticTexts["remindMeExplanation"]
        XCTAssertTrue(explanation.label.contains("Remind Me Later"), explanation.label)
        app.buttons["remind-Tomorrow"].tap()
        XCTAssertTrue(explanation.label.hasPrefix("Back tomorrow"), explanation.label)
        shot("22-pin-to-remind-me")
        app.buttons["pinSpace-Weekend"].tap()           // a Space pins at once
        XCTAssertTrue(toast.waitForExistence(timeout: 5))
        XCTAssertTrue(toast.label.hasPrefix("Snoozed until tomorrow"), toast.label)
        XCTAssertTrue(toast.label.hasSuffix("in Weekend"), toast.label)
        XCTAssertFalse(app.buttons["pageAddress"].exists, "the popup and the page sheet closed")
        XCTAssertEqual(tabCount, tabsBefore, "the tab stays open: the snoozed pin is a separate copy in Weekend")

        app.buttons["tabsButton"].tap()                    // the tab switcher; its desktop button, held, lists the Spaces
        XCTAssertTrue(app.buttons["spacesButton"].waitForExistence(timeout: 5))
        app.buttons["spacesButton"].press(forDuration: 1.2)
        app.buttons["holdSpace-Weekend"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
        let sleeping = app.buttons["snoozed-Page 9"]
        XCTAssertTrue(sleeping.waitForExistence(timeout: 5), "it waits in the Space's Snoozed list")
        XCTAssertTrue((sleeping.value as? String)?.hasSuffix("left") == true, "with the time left")
        XCTAssertFalse(app.buttons["tab-Page 9"].exists, "and not among the pins while asleep")
        shot("23-snoozed-section")
        sleeping.press(forDuration: 1.0)
        app.buttons["Wake Now"].tap()
        XCTAssertTrue(app.buttons["tab-Page 9"].waitForExistence(timeout: 5), "Wake Now brings it back among the pins")
        XCTAssertFalse(sleeping.exists)
        app.buttons["closeSpaces"].tap()
        // the Spaces opened from the tab switcher, so closing them is back in it: its top card is the page
        app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'tabCard-' AND selected == true")).firstMatch.tap()
        XCTAssertTrue(app.descendants(matching: .any)["tabSwitcher"].waitForNonExistence(timeout: 5))

        // Without a time (Off): pinned in another Profile's Space, and still on screen.
        go("/page/10")
        XCTAssertTrue(page("Page 10"))
        openPageSheet()
        app.buttons["pagePin"].tap()
        XCTAssertTrue(popup.waitForExistence(timeout: 5))
        app.buttons["pinSpace-Projects"].tap()
        XCTAssertTrue(toast.waitForExistence(timeout: 5))
        XCTAssertEqual(toast.label, "Pinned to Projects")
        XCTAssertTrue(page("Page 10", timeout: 5), "the tab stays on screen")
        openPageSheet()
        XCTAssertEqual(app.buttons["pagePin"].label, "Pin", "still a tab: the pin is a separate copy in Projects")
    }

    /// A tap outside Pin to cancels: nothing is pinned and the page sheet is as it was.
    func testATapOutsidePinToCancels() throws {
        launch(demo: true)
        go("/page/11")
        XCTAssertTrue(page("Page 11"))
        openPageSheet()
        app.buttons["pagePin"].tap()
        let popup = app.descendants(matching: .any)["pinPopover"]
        XCTAssertTrue(popup.waitForExistence(timeout: 5))
        app.buttons["remind-3h"].tap()
        // above the popup, over the page: the popup's own dismiss region takes the tap
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.03, dy: 0.3)).tap()
        XCTAssertTrue(popup.waitForNonExistence(timeout: 5), "the popup closed")
        XCTAssertTrue(app.buttons["pageAddress"].exists, "the page sheet is still open")
        XCTAssertEqual(app.buttons["pagePin"].label, "Pin", "and nothing was pinned")
        XCTAssertFalse(toast.exists)
    }

    /// Many Spaces scroll in the list; Remind me stays in view below it, Off selected.
    func testManySpacesScrollWhileRemindMeStaysPut() throws {
        launch(demo: true, extra: ["-uitest-many-spaces"])
        go("/page/12")
        XCTAssertTrue(page("Page 12"))
        openPageSheet()
        app.buttons["pagePin"].tap()
        let popup = app.descendants(matching: .any)["pinPopover"]
        XCTAssertTrue(popup.waitForExistence(timeout: 5))
        let off = app.buttons["remind-Off"], nextWeek = app.buttons["remind-Next week"]
        XCTAssertTrue(off.isHittable && nextWeek.isHittable, "Remind me is in view")
        XCTAssertTrue(off.isSelected)
        let chipsY = off.frame.minY
        let list = app.scrollViews["pinSpaces"]
        XCTAssertTrue(list.exists)
        XCTAssertGreaterThanOrEqual(popup.frame.minY, app.windows.firstMatch.frame.minY + 40, "the popup is below the status bar, not cut off")
        XCTAssertTrue(app.staticTexts["remindMeExplanation"].isHittable, "its last line shows")
        XCTAssertLessThan(popup.frame.height, app.windows.firstMatch.frame.height * 0.8, "the card leaves the page around it")
        shot("24-pin-to-many-spaces")
        let last = app.buttons["pinSpace-Space 12"]
        // Drag by coordinates: the popover's hosting view reports an empty visible frame to XCTest, so `swipeUp()` on the list refuses.
        for _ in 0..<6 where !(last.exists && last.isHittable) {
            list.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.85))
                .press(forDuration: 0.05, thenDragTo: list.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.1)))
        }
        XCTAssertTrue(last.isHittable, "the last Space is reached by scrolling the list")
        XCTAssertEqual(off.frame.minY, chipsY, accuracy: 1, "Remind me did not move")
        XCTAssertTrue(off.isHittable)
        shot("25-pin-to-many-spaces-scrolled")
        last.tap()
        XCTAssertTrue(toast.waitForExistence(timeout: 5))
        XCTAssertEqual(toast.label, "Pinned to Space 12")
    }

    /// Pin to lists each Space as a Space with its folders and subfolders; a folder takes the pin (here with Remind me).
    func testPinToASubfolderOfAnotherSpace() throws {
        launch(demo: true, extra: ["-uitest-pin-folders"])
        go("/demo/trail-map")
        XCTAssertTrue(page("A weekend on the coast path"))
        openPageSheet()
        app.buttons["pagePin"].tap()
        let birds = app.buttons["pinFolder-Birds"]
        XCTAssertTrue(birds.waitForExistence(timeout: 5), "the page's own Space shows its folders open, a subfolder included")
        XCTAssertTrue(app.buttons["pinFolder-Reading list"].exists)
        XCTAssertEqual(app.buttons["pinSpace-Studio"].label, "Studio Space", "a Space says it is one")
        XCTAssertFalse(app.buttons["pinFolder-Trips"].exists, "another Space's folders wait behind its chevron")
        sleep(1)
        shot("26-pin-to-spaces-and-folders")
        app.buttons["pinExpand-Weekend"].tap()
        XCTAssertTrue(app.buttons["pinFolder-Trips"].waitForExistence(timeout: 3), "the chevron shows Weekend's folders")
        XCTAssertTrue(birds.waitForNonExistence(timeout: 3), "and closes Studio's: one Space open at a time")
        // Weekend has many folders: scrolled down through them, its row stays at the top, so it can be folded from there
        let list = app.scrollViews["pinSpaces"]
        list.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.9)).press(forDuration: 0.05, thenDragTo: list.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.1)))
        sleep(1)
        XCTAssertFalse(app.buttons["pinFolder-Trips"].isHittable, "scrolled past the first folders")
        let weekendRow = app.buttons["pinExpand-Weekend"]
        XCTAssertTrue(weekendRow.isHittable, "Weekend's row is still there, at the top of the list")
        XCTAssertLessThan(weekendRow.frame.minY, list.frame.minY + 60)
        shot("27-pin-to-another-space-open")
        weekendRow.tap()
        XCTAssertTrue(app.buttons["pinFolder-Trip 8"].waitForNonExistence(timeout: 3), "folded from the top")
        app.buttons["pinExpand-Studio"].tap()
        XCTAssertTrue(birds.waitForExistence(timeout: 3))
        app.buttons["remind-1h"].tap()
        birds.tap()
        XCTAssertTrue(toast.waitForExistence(timeout: 5))
        XCTAssertTrue(toast.label.hasSuffix("in Studio › Reading list › Birds"), toast.label)
        shot("28-pinned-to-a-subfolder")
    }

    /// In the Spaces sheet a pin swipes left to Unpin, Snooze and a red Delete; a snoozed pin to Unpin, Wake and Delete.
    func testSwipeAPinToUnpinSnoozeOrDelete() throws {
        launch(demo: true)
        openSwitcher()
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
        let row = app.buttons["tab-The case for slow reading"]
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        row.swipeLeft()
        for label in ["Unpin", "Snooze", "Delete"] { XCTAssertTrue(app.buttons[label].waitForExistence(timeout: 3), "\(label) is offered") }
        XCTAssertLessThan(app.buttons["Unpin"].frame.minX, app.buttons["Snooze"].frame.minX, "Unpin, then Snooze")
        XCTAssertLessThan(app.buttons["Snooze"].frame.minX, app.buttons["Delete"].frame.minX, "then Delete at the edge")
        shot("29-swipe-a-pin")
        app.buttons["Snooze"].tap()
        let hour = app.buttons.matching(NSPredicate(format: "label BEGINSWITH '1h'")).firstMatch
        XCTAssertTrue(hour.waitForExistence(timeout: 5), "the desktop's times")
        hour.tap()
        let snoozed = app.buttons["snoozed-The case for slow reading"]
        XCTAssertTrue(snoozed.waitForExistence(timeout: 5), "under Snoozed")
        snoozed.swipeLeft()
        for label in ["Unpin", "Wake", "Delete"] { XCTAssertTrue(app.buttons[label].waitForExistence(timeout: 3), "\(label) is offered") }
        shot("30-swipe-a-snoozed-pin")
        app.buttons["Wake"].tap()
        XCTAssertTrue(row.waitForExistence(timeout: 5), "awake: back among the pins")
        XCTAssertFalse(snoozed.exists)
    }

    /// The snooze screens, for review: Pin to with Remind me off and on, the toast, and a Space with a snoozed pin and a due one.
    func testSnoozeScreensForReview() throws {
        launch(demo: true, extra: ["-uitest-snooze-demo"])
        go("/demo/trail-map")
        XCTAssertTrue(page("A weekend on the coast path"))
        openPageSheet()
        app.buttons["pagePin"].tap()
        XCTAssertTrue(app.buttons["remind-Tomorrow"].waitForExistence(timeout: 5))
        sleep(1)
        shot("review-1-pin-to-remind-me-off")
        app.buttons["remind-Tomorrow"].tap()
        sleep(1)
        shot("review-2-pin-to-remind-me-tomorrow")
        app.buttons["pinSpace-Studio"].tap()
        XCTAssertTrue(toast.waitForExistence(timeout: 5))
        shot("review-3-snoozed-toast")
        openSwitcher()
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.descendants(matching: .any)["dueBadge"].waitForExistence(timeout: 5), "the due pin is marked Due")
        sleep(1)
        shot("review-4-spaces-snoozed-and-due")
    }

    // MARK: All Snoozed

    /// The list of everything snoozed, across Profiles (docs/plans/all-snoozed-list.md): opened from the Spaces sheet's ••• menu, soonest first, a due pin left out,
    /// the Space (and Profile) under each title, a swipe wakes one, and the empty state when none is left.
    func testAllSnoozedListsEverySleepingPinSoonestFirst() throws {
        launch(demo: true, extra: ["-uitest-snooze-demo", "-uitest-all-snoozed-demo"])
        openSwitcher()
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
        app.buttons["spaceMenu"].tap()
        let entry = app.buttons["allSnoozed"]
        XCTAssertTrue(entry.waitForExistence(timeout: 5), "All Snoozed is in the ••• menu")
        shot("allsnoozed-0-menu")
        entry.tap()
        let list = app.descendants(matching: .any)["allSnoozedList"]
        XCTAssertTrue(list.waitForExistence(timeout: 5))
        let first = app.buttons["allSnoozed-Notes on a calmer interface"]
        let second = app.buttons["allSnoozed-A field guide to small birds"]
        let third = app.buttons["allSnoozed-Quarterly planning notes"]
        for row in [first, second, third] { XCTAssertTrue(row.waitForExistence(timeout: 5), "\(row.identifier)") }
        XCTAssertLessThan(first.frame.minY, second.frame.minY, "three hours before a day")
        XCTAssertLessThan(second.frame.minY, third.frame.minY, "a day before two")
        XCTAssertFalse(app.buttons["allSnoozed-The case for slow reading"].exists, "a due pin is back among its pins, not here")
        XCTAssertTrue((first.value as? String ?? "").hasPrefix("snoozed, 3h left, in Studio"), "VoiceOver: \(first.value ?? "")")
        XCTAssertTrue((third.value as? String ?? "").contains("in Projects, Work Profile"), "two Profiles: the Profile is named: \(third.value ?? "")")
        XCTAssertTrue(app.staticTexts["Personal · Studio › Reading list"].exists, "the folder, under the title: Space › Folder, Profile in front")
        XCTAssertTrue(app.staticTexts["Work · Projects"].exists)
        sleep(1)
        shot("allsnoozed-1-list")

        second.swipeLeft()
        for label in ["Unpin", "Wake", "Delete"] { XCTAssertTrue(app.buttons[label].waitForExistence(timeout: 3), "\(label) is offered") }
        shot("allsnoozed-2-swipe")
        app.buttons["Wake"].tap()
        XCTAssertTrue(second.waitForNonExistence(timeout: 5), "woken: it leaves the list")
        XCTAssertTrue(first.exists && third.exists)
        first.swipeLeft(); app.buttons["Wake"].tap()
        third.swipeLeft(); app.buttons["Wake"].tap()
        let empty = app.descendants(matching: .any)["allSnoozedEmpty"]
        XCTAssertTrue(empty.waitForExistence(timeout: 5), "nothing left: the empty state")
        XCTAssertTrue(app.staticTexts["Nothing is snoozed"].exists)
        sleep(1)
        shot("allsnoozed-3-empty")
        // Wake keeps the pin (a swipe that deleted it would leave the list just as empty): back in Studio's pins, the one from a folder inside that folder's rows
        app.buttons["Done"].tap()
        let notes = app.buttons.matching(NSPredicate(format: "label BEGINSWITH 'Notes on a calmer interface'")).firstMatch
        let guide = app.buttons.matching(NSPredicate(format: "label BEGINSWITH 'A field guide to small birds'")).firstMatch
        XCTAssertTrue(notes.waitForExistence(timeout: 6), "a woken pin is among its Space's pins, not gone")
        XCTAssertTrue(guide.waitForExistence(timeout: 6), "the woken pin from the Reading list is back in it")
        let folderRow = app.buttons.matching(NSPredicate(format: "label BEGINSWITH 'Reading list'")).firstMatch
        XCTAssertTrue(folderRow.exists)
        XCTAssertGreaterThan(guide.frame.minY, folderRow.frame.minY, "under the folder it came from")
    }

    func testTappingAPinInAllSnoozedOpensItAndWakesIt() throws {
        launch(demo: true, extra: ["-uitest-snooze-demo", "-uitest-all-snoozed-demo"])
        openSwitcher()
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
        app.buttons["spaceMenu"].tap()
        app.buttons["allSnoozed"].tap()
        let row = app.buttons["allSnoozed-Notes on a calmer interface"]
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        row.tap()
        XCTAssertTrue(page("Notes on a calmer interface"), "the page opened")
        openSwitcher()
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["snoozed-A field guide to small birds"].waitForExistence(timeout: 5), "the Space's Snoozed section is drawn, with the pin still asleep")
        XCTAssertFalse(app.buttons["snoozed-Notes on a calmer interface"].exists, "opening it woke it: it is no longer under Snoozed")
    }

    // MARK: Blocking, site by site

    /// The per-site switch (docs/content-blocking.md): the page sheet's row turns blocking off for the page's site and reloads it (the probe page's ad script, which EasyList
    /// blocks, then loads), the address row says so, Global Site Settings counts the site and lists it, and removing it from the list puts blocking back.
    func testTheSiteBlockingSwitchTurnsBlockingOffForOneSiteAndSettingsListsIt() throws {
        launch(extra: ["-uitest-wait-for-lists"])
        go("/probe")
        XCTAssertTrue(page("Probe", timeout: 30), "the probe page (ios/Tools/test-server.py must be the one from this checkout: an older one has no /probe)")
        XCTAssertTrue(page("ad: stopped", timeout: 60), "the real lists stop the script on this page")
        openPageSheet()
        let row = app.buttons["pageSiteBlocking"]
        XCTAssertTrue(row.waitForExistence(timeout: 5), "the row is in Display Options")
        XCTAssertEqual(row.label, "Turn Off Blocking on This Site")
        XCTAssertEqual(row.value as? String, "Blocking is on for 127.0.0.1")
        XCTAssertFalse(app.descendants(matching: .any)["pageBlockingOffGlyph"].exists)
        sleep(1)
        shot("siteblocking-1-page-sheet-on")
        row.tap()
        XCTAssertTrue(toast.waitForExistence(timeout: 5))
        XCTAssertEqual(toast.label, "Blocking off for 127.0.0.1")
        XCTAssertTrue(page("ad: loaded", timeout: 20), "the page was reloaded without the lists")
        sleep(1)
        shot("siteblocking-2-toast")
        openPageSheet()
        XCTAssertEqual(app.buttons["pageSiteBlocking"].label, "Turn On Blocking on This Site")
        XCTAssertTrue(app.descendants(matching: .any)["pageBlockingOffGlyph"].exists, "the address row says blocking is off")
        XCTAssertTrue(app.buttons["pageAddress"].label.hasSuffix("blocking off"), app.buttons["pageAddress"].label)
        sleep(1)
        shot("siteblocking-3-page-sheet-off")

        app.buttons["pageSettings"].tap()
        let global = app.buttons["row-globalSiteSettings"]
        XCTAssertTrue(global.waitForExistence(timeout: 5))
        global.tap()
        let sites = app.buttons["row-sitesBlockingOff"]
        XCTAssertTrue(sites.waitForExistence(timeout: 5))
        XCTAssertTrue(sites.label.contains("1") || (sites.value as? String) == "1", "Sites With Blocking Off counts one: \(sites.label)")
        sleep(1)
        shot("siteblocking-4-global-site-settings")
        sites.tap()
        let listed = app.staticTexts["blockingOffSite-127.0.0.1"]
        XCTAssertTrue(listed.waitForExistence(timeout: 5), "the site is listed")
        sleep(1)
        shot("siteblocking-5-sites-with-blocking-off")
        listed.swipeLeft()
        XCTAssertTrue(app.buttons["blockingOffRemove"].waitForExistence(timeout: 3))
        app.buttons["blockingOffRemove"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["blockingOffEmpty"].waitForExistence(timeout: 5), "removed: the empty state")
        sleep(1)
        shot("siteblocking-6-empty")
    }

    /// With all three global switches off there is nothing to turn off for a site: the row is not offered.
    func testTheSiteBlockingRowIsNotOfferedWhenAllThreeSwitchesAreOff() throws {
        launch(extra: ["-uitest-wait-for-lists"])
        app.buttons["tabsButton"].tap()
        let gear = app.buttons["openSettings"]
        XCTAssertTrue(gear.waitForExistence(timeout: 5)); gear.tap()
        let global = app.buttons["row-globalSiteSettings"]
        XCTAssertTrue(global.waitForExistence(timeout: 5)); global.tap()
        for id in ["toggle-blockAds", "toggle-blockTrackers", "toggle-blockCookieBanners"] {
            let toggle = app.switches[id]
            XCTAssertTrue(toggle.waitForExistence(timeout: 5))
            if (toggle.value as? String) == "1" { toggle.coordinate(withNormalizedOffset: CGVector(dx: 0.93, dy: 0.5)).tap(); sleep(1) }
        }
        app.terminate()
        app.launchArguments = ["-uitest-wait-for-lists"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        go("/page/1")
        XCTAssertTrue(page("Page 1"))
        openPageSheet()
        XCTAssertTrue(app.buttons["pageDesktopSite"].waitForExistence(timeout: 5))
        XCTAssertFalse(app.buttons["pageSiteBlocking"].exists, "nothing is blocked, so there is nothing to turn off")
    }

    // MARK: The Spaces tip

    /// The tip on the tab switcher's desktop button, when it is due: it says to touch and hold for the Spaces; holding the button opens
    /// them and the tip does not come back.
    func testTheSpacesTipTeachesTheHoldAndGoesAway() throws {
        launch(demo: true, extra: ["-uitest-spaces-tip-due"])
        let tip = app.staticTexts["Hold for Spaces"]
        sleep(2)
        XCTAssertFalse(tip.exists, "not over the page: the hold is in the tab switcher")
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(tip.waitForExistence(timeout: 10), "the tip shows in the tab switcher")
        let bubble = app.descendants(matching: .any)["spacesTip"]
        let button = app.buttons["spacesButton"]
        XCTAssertLessThanOrEqual(bubble.frame.width, 270, "a narrow bubble")
        XCTAssertLessThanOrEqual(bubble.frame.maxY, button.frame.minY, "above the desktop button, covering none of it")
        XCTAssertLessThan(bubble.frame.minX, button.frame.midX, "over it, at the left")
        usleep(700_000)
        shot("review-6-spaces-tip-a")
        sleep(1)
        shot("review-6-spaces-tip-b")                  // later in the loop: the menu open
        button.press(forDuration: 1.2)
        let studio = app.buttons["holdSpace-Studio"]
        XCTAssertTrue(studio.waitForExistence(timeout: 5), "holding the button lists the Spaces")
        shot("review-7-spaces-hold-menu")
        studio.tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
        XCTAssertEqual(app.staticTexts["spaceTitle"].label, "Studio")
        app.buttons["closeSpaces"].tap()
        sleep(2)
        XCTAssertFalse(tip.exists, "it does not come back")
    }

    func testClosingTheSpacesTipKeepsItAway() throws {
        launch(seed: 2, extra: ["-uitest-spaces-tip-due"])
        app.buttons["tabsButton"].tap()
        let tip = app.staticTexts["Hold for Spaces"]
        XCTAssertTrue(tip.waitForExistence(timeout: 10))
        app.buttons["spacesTipClose"].tap()
        XCTAssertTrue(tip.waitForNonExistence(timeout: 5))
        // back to the page and into the switcher again
        app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'tabCard-' AND selected == true")).firstMatch.tap()
        XCTAssertTrue(app.descendants(matching: .any)["tabSwitcher"].waitForNonExistence(timeout: 5))
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.buttons["spacesButton"].waitForExistence(timeout: 5))
        sleep(2)
        XCTAssertFalse(tip.exists, "a closed tip does not come back")
    }

    func testTheSpacesTipIsNotShownBeforeItIsDue() throws {
        launch(seed: 2)
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.buttons["spacesButton"].waitForExistence(timeout: 5))
        sleep(2)
        XCTAssertFalse(app.staticTexts["Hold for Spaces"].exists, "a new phone does not get the tip on its first day")
    }

    // MARK: The Spaces sheet

    /// A swipe across the empty part of the sheet, `left` for a finger moving to the left (the next Space).
    private func swipeSheet(left: Bool) {
        // (low on the sheet: the Space's own tabs and the New Tab / New Folder buttons now fill more of the list, and a row keeps its own swipes)
        let from = app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: left ? 0.8 : 0.2, dy: 0.84))
        let to = app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: left ? 0.2 : 0.8, dy: 0.84))
        from.press(forDuration: 0.05, thenDragTo: to)
    }

    /// The cloud tabs button opens the panel on the Space the switcher is showing: the phone's active tabs of Studio, then Studio's panel. Not on the Space the person
    /// last chose in the switcher's row and left without picking a tab (the switcher opens again on the page's own Space).
    func testTheCloudTabsButtonOpensTheSpacesPanelOnTheSpaceTheSwitcherShows() throws {
        launch(demo: true)
        XCTAssertTrue(page("Brown butter and sage, no hurry") || page("A weekend on the coast path", timeout: 1))
        let title = app.staticTexts["spaceTitle"]
        openSwitcher()
        XCTAssertEqual(app.staticTexts["switcherSpaceName"].label, "Studio · Personal")
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(title.waitForExistence(timeout: 5))
        XCTAssertEqual(title.label, "Studio", "the switcher shows Studio's tabs: its panel opens")
        app.buttons["closeSpaces"].tap()
        XCTAssertTrue(app.buttons["modeTabs"].waitForExistence(timeout: 5))
        // another Space is chosen in the row and the switcher is left without picking a tab: the page is still in Studio
        app.buttons["switcherSpace-Projects"].tap()
        XCTAssertEqual(app.staticTexts["switcherSpaceName"].label, "Projects · Work")
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.06, dy: 0.1)).tap()
        XCTAssertTrue(app.buttons["modeTabs"].waitForNonExistence(timeout: 5), "a tap on the ground leaves the switcher")
        openSwitcher()
        XCTAssertEqual(app.staticTexts["switcherSpaceName"].label, "Studio · Personal", "it opens on the Space of the page on screen")
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(title.waitForExistence(timeout: 5))
        XCTAssertEqual(title.label, "Studio", "the panel opens on the Space the switcher shows, not on the one chosen last time")
        shot("cloud-tabs-button-opens-the-shown-space")
        app.buttons["closeSpaces"].tap()
        // and on the Space chosen in the row, with its Profile
        XCTAssertTrue(app.buttons["modeTabs"].waitForExistence(timeout: 5))
        app.buttons["switcherSpace-Projects"].tap()
        XCTAssertEqual(app.staticTexts["switcherSpaceName"].label, "Projects · Work")
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(title.waitForExistence(timeout: 5))
        XCTAssertEqual(title.label, "Projects")
    }

    func testSwipingTheEmptyPartOfTheSpacesSheetGoesToTheNextAndPreviousSpace() throws {
        launch(demo: true)
        openSwitcher()
        app.buttons["spacesButton"].tap()
        let title = app.staticTexts["spaceTitle"]
        XCTAssertTrue(title.waitForExistence(timeout: 5))
        XCTAssertEqual(title.label, "Studio")
        func expect(_ name: String, _ why: String) {
            let shown = NSPredicate(format: "label == %@", name)
            XCTAssertEqual(XCTWaiter().wait(for: [XCTNSPredicateExpectation(predicate: shown, object: title)], timeout: 5), .completed, why)
        }
        // The bar reads Studio, Weekend (Personal) and Projects (Work).
        swipeSheet(left: true);  expect("Weekend", "a swipe to the left goes to the next Space")
        swipeSheet(left: true);  expect("Projects", "and across into the next Profile")
        swipeSheet(left: true);  sleep(1); expect("Projects", "it stops at the last Space")
        XCTAssertEqual(app.staticTexts["profileLabel"].label.hasSuffix("Work Profile"), true)
        swipeSheet(left: false); expect("Weekend", "a swipe to the right goes back")
        shot("swipe-weekend")
        swipeSheet(left: false); expect("Studio", "to the first Space")
        swipeSheet(left: false); sleep(1); expect("Studio", "it stops at the first Space")
        // Rows keep their own swipes: a swipe on a pin does not change the Space.
        let pin = app.buttons["tab-The case for slow reading"]
        XCTAssertTrue(pin.waitForExistence(timeout: 5))
        pin.swipeLeft()
        for label in ["Unpin", "Snooze"] { XCTAssertTrue(app.buttons[label].waitForExistence(timeout: 3), "the row's own swipe still offers \(label)") }
        XCTAssertEqual(title.label, "Studio", "a swipe on a row is the row's")
        // The bar's buttons still switch Space.
        app.buttons["space-Weekend"].tap()
        expect("Weekend", "tapping a Space in the bar still works")
    }

    /// The Spaces sheet's New Tab and New Folder are the last rows of its list: on a short screen they are below the pins until the list is scrolled.
    private func scrollToTheAddButtons() {
        var scrolls = 0
        while !(app.buttons["newFolderInSpace"].exists && app.buttons["newFolderInSpace"].isHittable), scrolls < 5 { app.swipeUp(); scrolls += 1 }
    }

    func testSpacesSheetSpacesFoldersMenusAndAPin() throws {
        launch(demo: true)
        openSwitcher()
        app.buttons["spacesButton"].tap()
        let title = app.staticTexts["spaceTitle"]
        XCTAssertTrue(title.waitForExistence(timeout: 5))
        XCTAssertEqual(title.label, "Studio")
        // An empty Space says how to fill it.
        app.buttons["space-Weekend"].tap()
        XCTAssertEqual(title.label, "Weekend")
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH 'Pin a page'")).firstMatch.exists)
        XCTAssertTrue(app.buttons["newTabInSpace"].exists, "an empty Space still offers a new tab (owner, 2026-12-01: it was only in the ••• menu)")
        XCTAssertTrue(app.buttons["newFolderInSpace"].exists, "and a new folder")
        shot("13-empty-space")
        app.buttons["space-Studio"].tap()
        XCTAssertEqual(title.label, "Studio")
        scrollToTheAddButtons()          // (a short screen has them below the pins: they are the end of the list)
        XCTAssertTrue(app.buttons["newTabInSpace"].exists && app.buttons["newFolderInSpace"].exists, "a Space with pins has both buttons at the end of its list")
        usleep(700_000)          // (the Space's rows have finished sliding in)
        shot("13a-space-with-pins-and-buttons")
        // A folder folds and unfolds.
        // Inside a folder a row is found by its title (a disclosure group does not keep the row's identifier).
        let child = app.staticTexts["A field guide to small birds"]
        if !child.waitForExistence(timeout: 5) { shot("fail-no-folder-child") }
        XCTAssertTrue(child.exists)
        let folder = app.descendants(matching: .any)["folder-Reading list"]
        folder.buttons.firstMatch.exists ? folder.buttons.firstMatch.tap() : folder.tap()
        XCTAssertTrue(child.waitForNonExistence(timeout: 5), "the folder closed")
        folder.buttons.firstMatch.exists ? folder.buttons.firstMatch.tap() : folder.tap()
        XCTAssertTrue(child.waitForExistence(timeout: 5), "and opened again")
        // New Folder, at the end of the list: the folder is made and its name asked for; the ••• menu has the archive and Settings over the sheet.
        scrollToTheAddButtons()
        app.buttons["newFolderInSpace"].tap()
        XCTAssertTrue(app.alerts["New Folder"].waitForExistence(timeout: 5), "a new folder is named before it is made")
        XCTAssertFalse(app.descendants(matching: .any)["folder-New Folder"].exists, "nothing is made yet")
        app.alerts["New Folder"].buttons["Cancel"].tap()
        XCTAssertTrue(app.alerts["New Folder"].waitForNonExistence(timeout: 5))
        XCTAssertFalse(app.descendants(matching: .any)["folder-New Folder"].exists, "Cancel makes no folder")
        scrollToTheAddButtons()
        app.buttons["newFolderInSpace"].tap()
        XCTAssertTrue(app.alerts["New Folder"].waitForExistence(timeout: 5))
        app.alerts["New Folder"].textFields.firstMatch.typeText("Ideas")
        app.alerts["New Folder"].buttons["Create"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["folder-Ideas"].waitForExistence(timeout: 5), "Create makes the folder, called what was typed")
        app.buttons["spaceMenu"].tap()
        XCTAssertTrue(app.buttons["Edit Space"].waitForExistence(timeout: 5), "the menu is open")
        XCTAssertFalse(app.buttons["New Tab in This Space"].exists, "the ••• menu no longer holds the New Tab entry (the button is at the end of the list)")
        app.buttons["Archive"].tap()
        XCTAssertTrue(app.navigationBars["Archive"].waitForExistence(timeout: 5))
        app.navigationBars["Archive"].buttons["Done"].tap()
        app.buttons["spaceMenu"].tap()
        XCTAssertTrue(app.buttons["Edit Space"].waitForExistence(timeout: 5), "the menu is open")     // before looking for its Settings
        // The menu's Settings (the switcher's gear behind the sheet is also called Settings).
        let menuSettings = app.buttons.matching(NSPredicate(format: "label == 'Settings'")).allElementsBoundByIndex.first { $0.isHittable }
        try XCTUnwrap(menuSettings).tap()
        XCTAssertTrue(app.buttons["settingsDone"].waitForExistence(timeout: 5))
        app.buttons["settingsDone"].tap()
        XCTAssertTrue(title.waitForExistence(timeout: 5), "closing Settings goes back to the Spaces sheet")
        shot("14-spaces-after-menus")
        // A pin opens and everything over the page closes.
        app.buttons["tab-The case for slow reading"].tap()
        XCTAssertTrue(title.waitForNonExistence(timeout: 5))
        XCTAssertFalse(switcher.exists)
        XCTAssertTrue(page("The case for slow reading"))
    }

    /// A new Space gets an emoji; a Space's menu edits it but cannot delete it (Spaces are deleted on the desktop only).
    func testANewSpaceGetsAnEmojiAndSpacesCannotBeDeletedOnThePhone() throws {
        launch(demo: true)
        openSwitcher()
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
        app.buttons["newSpace"].tap()
        let name = app.textFields["spaceName"]
        XCTAssertTrue(name.waitForExistence(timeout: 5))
        name.tap(); name.typeText("Garden")
        app.staticTexts["🌿"].tap()
        app.buttons["saveSpace"].tap()
        let title = app.staticTexts["spaceTitle"]
        XCTAssertTrue(title.waitForExistence(timeout: 5))
        XCTAssertEqual(title.label, "Garden", "the sheet shows the new Space")
        let glyph = app.buttons["space-Garden"]
        XCTAssertTrue(glyph.exists)
        XCTAssertTrue(glyph.staticTexts["🌿"].exists || glyph.label == "Garden", "its emoji is drawn")
        shot("15-new-emoji-space")
        glyph.press(forDuration: 1.0)
        XCTAssertTrue(app.buttons["Edit Space"].waitForExistence(timeout: 5), "a Space's menu edits it")
        XCTAssertFalse(app.buttons["Delete Space"].exists, "but cannot delete it: that is the desktop's")
        shot("16-space-menu-no-delete")
        app.buttons["Edit Space"].tap()
        XCTAssertTrue(app.textFields["spaceName"].waitForExistence(timeout: 5))
        XCTAssertFalse(app.buttons["Delete Space"].exists, "nor does the editor")
    }

    // MARK: Landscape and large text

    func testLandscapeBarSheetsAndSwitcher() throws {
        launch(seed: 3)
        XCUIDevice.shared.orientation = .landscapeLeft
        sleep(2)
        XCTAssertTrue(app.buttons["newTabButton"].isHittable)
        XCTAssertTrue(app.buttons["tabsButton"].isHittable)
        XCTAssertTrue(app.buttons["pageMenuButton"].isHittable)
        shot("16-landscape-bar")
        app.buttons["newTabButton"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        XCTAssertTrue(field.isHittable, "the search field is on screen in landscape, with the keyboard up")
        shot("17-landscape-search")
        app.buttons["searchCancel"].tap()
        openPageSheet()
        XCTAssertTrue(app.buttons["pageAddress"].isHittable)
        shot("18-landscape-page-sheet")
        closeSheet()
        openSwitcher()
        XCTAssertTrue(cards().firstMatch.exists)
        shot("19-landscape-switcher")
        cards().matching(NSPredicate(format: "selected == true")).firstMatch.tap()
        XCTAssertTrue(switcher.waitForNonExistence(timeout: 5))
    }

    func testLargestTextStillFits() throws {
        launch(seed: 2, extra: ["-UIPreferredContentSizeCategoryName", "UICTContentSizeCategoryAccessibilityXXXL"])
        XCTAssertTrue(app.buttons["newTabButton"].isHittable)
        openPageSheet()
        for id in ["pageAddress", "pageFind", "pageReader", "pagePin", "pageShare"] {
            XCTAssertTrue(app.buttons[id].isHittable, "\(id) is reachable at the largest text size")
        }
        shot("20-xxxl-page-sheet")
        closeSheet()
        openSwitcher()
        shot("21-xxxl-switcher")
        XCTAssertTrue(app.buttons["spacesButton"].isHittable)
        XCTAssertTrue(app.buttons["openSettings"].isHittable)
    }
}
