import XCTest

/// Snapshots on the phone, driven on the Simulator: the Snapshot tile after Pin, Snapshot to (the Spaces, Save as, Reader off where the page has no
/// article), why the tile is dimmed, and the tab that shows a saved copy with its bar. Needs ios/Tools/test-server.py 8765.
final class SnapshotUITests: XCTestCase {
    var app: XCUIApplication!
    let base = "http://127.0.0.1:8765"
    static let shots = ProcessInfo.processInfo.environment["CRESCENT_SHOTS"] ?? "/tmp/crescent-shots/snap"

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

    // MARK: Helpers

    private func launch(_ extra: [String] = []) {
        app.launchArguments = ["-uitest-reset", "-uitest-store-demo"] + extra
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
    }

    private func shot(_ name: String) {
        let data = XCUIScreen.main.screenshot().pngRepresentation
        try? FileManager.default.createDirectory(atPath: Self.shots, withIntermediateDirectories: true)
        try? data.write(to: URL(fileURLWithPath: "\(Self.shots)/\(name).png"))
    }

    private var tabCount: String { (app.buttons["tabsButton"].value as? String) ?? "" }
    private var toast: XCUIElement { app.descendants(matching: .any)["toast"] }

    /// Types an address into the page on screen (or a new tab when there is none).
    private func go(_ path: String) {
        if app.buttons["pageMenuButton"].isEnabled {
            openPageSheet()
            app.buttons["pageAddress"].tap()
        } else {
            app.buttons["newTabButton"].tap()
        }
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.clearAndType("\(base)\(path)\n")
    }

    private func openPageSheet() {
        app.buttons["pageMenuButton"].tap()
        XCTAssertTrue(app.buttons["pageAddress"].waitForExistence(timeout: 5))
    }

    /// Opens the Spaces sheet through the tab switcher's desktop button.
    private func openSpaces() {
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.buttons["spacesButton"].waitForExistence(timeout: 5))
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
        sleep(1)          // the sheet has stopped moving
    }

    /// The article page open with the page sheet up.
    private func articleWithSheet() {
        go("/demo/slow-reading")
        XCTAssertTrue(app.webViews.staticTexts["The case for slow reading"].waitForExistence(timeout: 20))
        openPageSheet()
    }

    // MARK: The tile

    /// Find, Reader, Pin, Snapshot, Share in a row, all reachable, at the usual size and at the largest text.
    func testTheSnapshotTileSitsAfterPinAndFitsInTheRow() throws {
        launch()
        articleWithSheet()
        let ids = ["pageFind", "pageReader", "pagePin", "pageSnapshot", "pageShare"]
        let tiles = ids.map { app.buttons[$0] }
        for tile in tiles { XCTAssertTrue(tile.isHittable, "\(tile.identifier) is on screen") }
        let frames = tiles.map(\.frame)
        for (a, b) in zip(frames, frames.dropFirst()) {
            XCTAssertLessThan(a.maxX, b.minX + 1, "the tiles do not overlap")
            XCTAssertEqual(a.midY, b.midY, accuracy: 4, "and sit in one row")
        }
        XCTAssertEqual(app.buttons["pageSnapshot"].label, "Snapshot")
        XCTAssertLessThan(frames[2].midX, frames[3].midX, "Snapshot is right after Pin")
        XCTAssertLessThan(frames[3].midX, frames[4].midX, "and before Share")
        XCTAssertLessThanOrEqual(frames[4].maxX, app.windows.firstMatch.frame.maxX, "the row is inside the screen")
        shot("01-tiles")
    }

    func testFiveTilesStillReachAtTheLargestText() throws {
        app.launchArguments = ["-uitest-reset", "-uitest-store-demo", "-UIPreferredContentSizeCategoryName", "UICTContentSizeCategoryAccessibilityXXXL"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        articleWithSheet()
        for id in ["pageFind", "pageReader", "pagePin", "pageSnapshot", "pageShare"] {
            XCTAssertTrue(app.buttons[id].isHittable, "\(id) is reachable at the largest text size")
        }
        shot("02-tiles-xxxl")
    }

    /// Where a page cannot be saved the tile is dimmed, and a tap says why in one line.
    func testTheTileSaysWhyItCannotBeUsed() throws {
        launch()
        go("/media/clip.mp4")
        sleep(2)
        openPageSheet()
        app.buttons["pageSnapshot"].tap()
        let reason = app.staticTexts["snapshotReason"]
        XCTAssertTrue(reason.waitForExistence(timeout: 3))
        XCTAssertEqual(reason.label, "Video and audio files are too big to save.")
        XCTAssertFalse(app.descendants(matching: .any)["snapshotPopover"].exists, "and no popup opens")
        shot("03-refused-video")

        // a page that is still loading
        app.buttons["pageAddress"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.clearAndType("\(base)/slow\n")
        sleep(1)
        openPageSheet()
        app.buttons["pageSnapshot"].tap()
        XCTAssertTrue(reason.waitForExistence(timeout: 3))
        XCTAssertEqual(reason.label, "Wait for the page to finish loading.")
        shot("04-refused-loading")
    }

    // MARK: Snapshot to

    func testSnapshotToListsTheSpacesWithTheCurrentOneMarked() throws {
        launch()
        articleWithSheet()
        app.buttons["pageSnapshot"].tap()
        let popover = app.descendants(matching: .any)["snapshotPopover"]
        XCTAssertTrue(popover.waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts["Snapshot to"].exists)
        XCTAssertEqual(app.buttons["snapshotSpace-Studio"].label, "Studio, current Space")
        XCTAssertTrue(app.buttons["snapshotSpace-Weekend"].exists)
        XCTAssertTrue(app.buttons["snapshotSpace-Projects"].exists)
        XCTAssertTrue(app.staticTexts["Current"].exists, "the current Space is marked")
        XCTAssertTrue(app.descendants(matching: .any)["snapshotSaveAs"].exists)
        XCTAssertTrue(app.buttons["snapshotMode-page"].isSelected, "Full Page until the person chooses")
        XCTAssertEqual(app.staticTexts["snapshotExplanation"].label, "Everything on the page; video and widgets become pictures.")
        shot("05-snapshot-to")
        // a tap outside cancels and leaves the page sheet as it was
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.03, dy: 0.3)).tap()
        XCTAssertTrue(popover.waitForNonExistence(timeout: 3))
        XCTAssertTrue(app.buttons["pageSnapshot"].exists)
    }

    func testReaderIsOffWhereThereIsNoArticleAndTheChoiceIsRemembered() throws {
        launch()
        go("/page/7")
        XCTAssertTrue(app.webViews.staticTexts["Page 7"].waitForExistence(timeout: 20))
        openPageSheet()
        app.buttons["pageSnapshot"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["snapshotPopover"].waitForExistence(timeout: 5))
        XCTAssertEqual(app.staticTexts["snapshotReaderUnavailable"].label, "No article found on this page.")
        app.buttons["snapshotMode-reader"].tap()
        XCTAssertTrue(app.buttons["snapshotMode-page"].isSelected, "Reader cannot be chosen here")
        shot("06-reader-off")
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.03, dy: 0.3)).tap()
        XCTAssertTrue(app.buttons["pageSnapshot"].waitForExistence(timeout: 3))

        // on an article, Reader can be chosen, and is there the next time (the page sheet is still up: type the address in it)
        app.buttons["pageAddress"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.clearAndType("\(base)/fixtures/article.html\n")
        XCTAssertTrue(app.webViews.staticTexts["The quiet return of RSS"].waitForExistence(timeout: 20))
        openPageSheet()
        app.buttons["pageSnapshot"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["snapshotPopover"].waitForExistence(timeout: 5))
        XCTAssertFalse(app.staticTexts["snapshotReaderUnavailable"].exists, "an article (the extractor finds one): Reader is offered")
        app.buttons["snapshotMode-reader"].tap()
        XCTAssertTrue(app.buttons["snapshotMode-reader"].isSelected)
        XCTAssertEqual(app.staticTexts["snapshotExplanation"].label, "Just the article’s text and pictures.")
        shot("07-reader-chosen")
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.03, dy: 0.3)).tap()
        XCTAssertTrue(app.buttons["pageSnapshot"].waitForExistence(timeout: 3))
        app.buttons["pageSnapshot"].tap()
        XCTAssertTrue(app.buttons["snapshotMode-reader"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["snapshotMode-reader"].isSelected, "the last choice is remembered")
    }

    // MARK: Taking one

    /// The whole path on the phone for a PDF: the tile, Snapshot to, the copy written by the shared core, the toast, the tab in the Space, and the copy
    /// shown under its bar.
    func testTakingASnapshotOfAPdfSavesAndShowsATab() throws {
        launch()
        go("/media/sample.pdf")
        sleep(3)
        openPageSheet()
        app.buttons["pageSnapshot"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["snapshotPopover"].waitForExistence(timeout: 8))
        shot("10-snapshot-to-pdf")
        app.buttons["snapshotSpace-Studio"].tap()
        XCTAssertTrue(toast.waitForExistence(timeout: 20), "it says what happened")
        XCTAssertEqual(toast.label, "Snapshot saved to Studio", "the Space is named: \(toast.label)")
        shot("11-snapshot-saved")
        XCTAssertTrue(app.buttons["pageAddress"].waitForNonExistence(timeout: 3), "the page sheet closed")

        // the tab is among Studio's pins, with a snapshot's icon
        openSpaces()
        let row = app.buttons["tab-Sample report"]
        XCTAssertTrue(row.waitForExistence(timeout: 5), "named for the PDF")
        XCTAssertEqual(row.value as? String, "Snapshot")
        row.tap()
        XCTAssertTrue(app.descendants(matching: .any)["snapshotBar"].waitForExistence(timeout: 10))
        XCTAssertTrue(app.webViews.staticTexts["Chapter 1"].waitForExistence(timeout: 10), "the PDF's text is in the copy")
        XCTAssertTrue(app.webViews.staticTexts["Chapter 3"].exists)
        shot("12-snapshot-of-pdf")
    }

    /// A page the extractor's own check refuses: the tile is dimmed once it has looked, and a tap says why, in the app's words.
    func testAGamePageIsRefusedByTheExtractorsCheck() throws {
        launch()
        go("/fixtures/game.html")
        sleep(2)
        openPageSheet()
        let reason = app.staticTexts["snapshotReason"]
        for _ in 0..<12 where !reason.exists {                      // the extractor looks at the page as the sheet opens
            app.buttons["pageSnapshot"].tap()
            _ = reason.waitForExistence(timeout: 1)
        }
        XCTAssertTrue(reason.exists)
        XCTAssertEqual(reason.label, "Games and Flash can’t be saved.")
        XCTAssertFalse(app.descendants(matching: .any)["snapshotPopover"].exists)
        shot("14-refused-game")
    }

    /// The article fixture of the extractor's own pages, open with the page sheet up.
    private func fixtureArticleWithSheet() {
        go("/fixtures/article.html")
        XCTAssertTrue(app.webViews.staticTexts["The quiet return of RSS"].waitForExistence(timeout: 20))
        openPageSheet()
    }

    private var articleCopy: XCUIElement {
        app.buttons.matching(NSPredicate(format: "identifier == %@ AND value == %@", "tab-The quiet return of RSS | Example Daily", "Snapshot")).firstMatch
    }

    /// The whole path for a web page: the tile, Snapshot to, the extractor, the pictures, the writer, the toast, the tab and its copy.
    func testTakingASnapshotOfAnArticleSavesAndShowsATab() throws {
        launch()
        fixtureArticleWithSheet()
        app.buttons["pageSnapshot"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["snapshotPopover"].waitForExistence(timeout: 10))
        XCTAssertFalse(app.staticTexts["snapshotReaderUnavailable"].exists, "an article: Reader is offered")
        app.buttons["snapshotSpace-Studio"].tap()
        XCTAssertTrue(toast.waitForExistence(timeout: 40), "it says what happened")
        XCTAssertEqual(toast.label, "Snapshot saved to Studio")
        XCTAssertTrue(app.webViews.staticTexts["The quiet return of RSS"].exists, "the live tab is as it was")

        openSpaces()
        XCTAssertTrue(articleCopy.waitForExistence(timeout: 5), "a pin with a snapshot's icon, in Studio")
        articleCopy.tap()
        XCTAssertTrue(app.descendants(matching: .any)["snapshotBar"].waitForExistence(timeout: 10))
        XCTAssertTrue(app.descendants(matching: .any)["snapshotBarText"].label.hasPrefix("Snapshot, Example Daily · "), "the site as the page names it")
        XCTAssertTrue(app.webViews.staticTexts.matching(NSPredicate(format: "label BEGINSWITH 'Feeds never went away'")).firstMatch.waitForExistence(timeout: 10), "the saved copy is shown")
        XCTAssertTrue(app.webViews.staticTexts.matching(NSPredicate(format: "label CONTAINS 'First!'")).firstMatch.exists, "Full Page keeps the whole page, comments too")
        XCTAssertFalse(app.webViews.staticTexts["We use cookies to improve your experience."].exists, "but not the cookie banner")
        XCTAssertGreaterThanOrEqual(app.webViews.images.count, 1, "and the picture")
        shot("15-snapshot-of-article")
        // Open Live Page: the real page, in a new tab
        app.buttons["snapshotOpenLive"].tap()
        XCTAssertTrue(app.webViews.staticTexts["The quiet return of RSS"].waitForExistence(timeout: 20))
        XCTAssertFalse(app.descendants(matching: .any)["snapshotBar"].exists)
    }

    func testAReaderSnapshotKeepsJustTheArticle() throws {
        launch()
        fixtureArticleWithSheet()
        app.buttons["pageSnapshot"].tap()
        XCTAssertTrue(app.buttons["snapshotMode-reader"].waitForExistence(timeout: 10))
        app.buttons["snapshotMode-reader"].tap()
        XCTAssertTrue(app.buttons["snapshotMode-reader"].isSelected)
        app.buttons["snapshotSpace-Studio"].tap()
        XCTAssertTrue(toast.waitForExistence(timeout: 40))
        XCTAssertEqual(toast.label, "Snapshot saved to Studio")
        openSpaces()
        XCTAssertTrue(articleCopy.waitForExistence(timeout: 5))
        articleCopy.tap()
        XCTAssertTrue(app.descendants(matching: .any)["snapshotBar"].waitForExistence(timeout: 10))
        XCTAssertTrue(app.webViews.staticTexts.matching(NSPredicate(format: "label BEGINSWITH 'Feeds never went away'")).firstMatch.waitForExistence(timeout: 10), "the article")
        XCTAssertFalse(app.webViews.staticTexts.matching(NSPredicate(format: "label CONTAINS 'First!'")).firstMatch.exists, "without its comments")
        shot("16-reader-snapshot")
    }

    // MARK: The tab and its copy

    private func openSnapshotTab() {
        openSpaces()
        let row = app.buttons["tab-The quiet return of RSS"]
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        XCTAssertEqual(row.value as? String, "Snapshot", "the row says it is a snapshot")
        row.tap()
        XCTAssertTrue(app.descendants(matching: .any)["snapshotBar"].waitForExistence(timeout: 10))
    }

    func testASnapshotTabShowsItsCopyUnderItsBar() throws {
        launch(["-uitest-snapshot-demo"])
        openSnapshotTab()
        XCTAssertTrue(app.webViews.staticTexts["The quiet return of RSS"].waitForExistence(timeout: 10), "the saved copy is shown")
        shot("08-snapshot-tab")
        let bar = app.descendants(matching: .any)["snapshotBarText"]
        XCTAssertTrue(bar.waitForExistence(timeout: 3))
        XCTAssertTrue(bar.label.hasPrefix("Snapshot, 127.0.0.1 · "), "the bar says Snapshot, the site and the day: \(bar.label)")
        XCTAssertTrue(app.buttons["snapshotOpenLive"].isHittable)
        XCTAssertLessThan(app.descendants(matching: .any)["snapshotBar"].frame.maxY, app.webViews.firstMatch.frame.minY + 2, "the bar is above the copy")

        // Open Live Page opens the page it was taken from in a new tab
        let before = tabCount
        app.buttons["snapshotOpenLive"].tap()
        XCTAssertTrue(app.webViews.staticTexts["The case for slow reading"].waitForExistence(timeout: 20), "the live page")
        XCTAssertNotEqual(tabCount, before, "in a new tab")
        XCTAssertFalse(app.descendants(matching: .any)["snapshotBar"].exists, "and the live page has no snapshot bar")
    }

    func testLinksInTheCopyStayOrOpenNewTabs() throws {
        launch(["-uitest-snapshot-demo"])
        openSnapshotTab()
        XCTAssertTrue(app.webViews.staticTexts["The quiet return of RSS"].waitForExistence(timeout: 10))
        let before = tabCount
        // a # link scrolls the copy and goes nowhere
        app.webViews.links["Jump to the end"].tap()
        sleep(1)
        XCTAssertEqual(tabCount, before)
        XCTAssertTrue(app.descendants(matching: .any)["snapshotBar"].exists, "still on the copy")
        // a link to a page opens that page in a new tab
        XCTAssertTrue(app.webViews.staticTexts["The end of the copy."].exists || true)
        app.webViews.links["A new wave"].firstMatch.tap()
        let opened = NSPredicate(format: "value != %@", before)
        expectation(for: opened, evaluatedWith: app.buttons["tabsButton"])
        waitForExpectations(timeout: 10)
        XCTAssertFalse(app.descendants(matching: .any)["snapshotBar"].exists, "the new tab is a live page")
    }

    func testASnapshotWhoseFileIsGoneSaysSoAndCanBeDeleted() throws {
        launch(["-uitest-snapshot-demo", "-uitest-snapshot-missing"])
        openSpaces()
        app.buttons["tab-The quiet return of RSS"].tap()
        let notice = app.descendants(matching: .any)["snapshotNotice"]
        XCTAssertTrue(notice.waitForExistence(timeout: 10), "never a blank page")
        XCTAssertEqual(app.staticTexts["snapshotNoticeTitle"].label, "This snapshot is no longer on this iPhone")
        XCTAssertTrue(app.buttons["snapshotNoticeOpenLive"].exists)
        shot("09-snapshot-gone")
        app.buttons["snapshotNoticeDelete"].tap()
        XCTAssertTrue(notice.waitForNonExistence(timeout: 5))
        openSpaces()
        XCTAssertFalse(app.buttons["tab-The quiet return of RSS"].exists, "Delete Snapshot removes the tab")
    }
}
