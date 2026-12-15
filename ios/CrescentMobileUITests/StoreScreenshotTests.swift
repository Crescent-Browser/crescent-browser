import XCTest

/// Captures the App Store screenshots from the real app on the Simulator (not mock-ups).
/// Needs the local test server, and a Simulator with the 9:41 status bar:
///   python3 -I ios/Tools/test-server.py 8765
///   xcrun simctl status_bar booted override --time 9:41 --batteryState charged --batteryLevel 100 --wifiBars 3 --cellularBars 4
/// Writes PNGs to /tmp/crescent-store-shots/<iphone|ipad>/.
final class StoreScreenshotTests: XCTestCase {
    var app: XCUIApplication!
    let base = "http://127.0.0.1:8765"
    var directory: String { "/tmp/crescent-store-shots/\(UIDevice.current.userInterfaceIdiom == .pad ? "ipad" : "iphone")" }

    override func setUpWithError() throws {
        continueAfterFailure = false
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

    private func launch(_ extra: [String] = []) {
        app.launchArguments = ["-uitest-reset", "-uitest-store-demo"] + extra
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
    }

    private func shot(_ name: String, settle: UInt32 = 1) {
        sleep(settle)
        let data = XCUIScreen.main.screenshot().pngRepresentation
        try? FileManager.default.createDirectory(atPath: directory, withIntermediateDirectories: true)
        try? data.write(to: URL(fileURLWithPath: "\(directory)/\(name).png"))
    }

    /// Goes to a page by its title through the search sheet's suggestions (open tabs, pins and Favorites of every Space).
    private func go(to title: String) {
        // From the page (the bar's +) or from the tab switcher (its +).
        let fromSwitcher = app.buttons["switcherNewTab"]
        (fromSwitcher.exists ? fromSwitcher : app.buttons["newTabButton"]).tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText(title)
        let suggestion = app.buttons["suggestion-\(title)"]
        XCTAssertTrue(suggestion.waitForExistence(timeout: 10), "No suggestion \(title)")
        suggestion.tap()
    }

    private func dismissSheet() {
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.1)).tap()
        sleep(1)
    }

    func testIPhoneSet() throws {
        try XCTSkipUnless(UIDevice.current.userInterfaceIdiom == .phone, "iPhone only")
        launch()
        // 1. A page, with the bar: tabs, +, and the page's actions.
        go(to: "The case for slow reading")
        XCTAssertTrue(app.webViews.staticTexts["The case for slow reading"].waitForExistence(timeout: 20))
        shot("01-browse", settle: 2)
        // 2. The tab switcher.
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["tabSwitcher"].waitForExistence(timeout: 5))
        shot("02-tabs", settle: 2)
        // 3. The Spaces sheet: pinned pages and a folder.
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(app.buttons["tab-Notes on a calmer interface"].waitForExistence(timeout: 5))
        shot("03-spaces", settle: 2)
        // 4. A new Space in a Profile of its own.
        app.buttons["newSpace"].tap()
        let name = app.textFields["spaceName"]
        XCTAssertTrue(name.waitForExistence(timeout: 5))
        name.tap(); name.typeText("Research")
        app.staticTexts["New Space"].tap()   // dismiss the keyboard
        shot("04-new-space-profile")
        app.buttons["Cancel"].tap()
        app.buttons["closeSpaces"].tap()
        go(to: "A weekend on the coast path")
        XCTAssertTrue(app.webViews.staticTexts["A weekend on the coast path"].waitForExistence(timeout: 20))
        // 5. The page sheet: the address, back, forward, share, pin and the rest.
        app.buttons["pageMenuButton"].tap()
        XCTAssertTrue(app.buttons["pageAddress"].waitForExistence(timeout: 5))
        shot("05-page-sheet")
        dismissSheet()
        // 6. Search, over the lower part of the page.
        app.buttons["newTabButton"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("slow reading")
        shot("06-search")
        app.buttons["searchCancel"].tap()
        // 7. Settings and Global Site Settings.
        app.buttons["tabsButton"].tap()
        app.buttons["openSettings"].tap()
        XCTAssertTrue(app.otherElements["settingsRoot"].waitForExistence(timeout: 5) || app.navigationBars["Settings"].waitForExistence(timeout: 5))
        shot("07-settings")
        app.buttons["row-globalSiteSettings"].tap()
        XCTAssertTrue(app.switches["toggle-blockAds"].waitForExistence(timeout: 5))
        shot("08-site-settings")
    }

    func testIPadSet() throws {
        try XCTSkipUnless(UIDevice.current.userInterfaceIdiom == .pad, "iPad only")
        launch(["-uitest-split"])
        XCTAssertTrue(app.buttons["tab-Notes on a calmer interface"].waitForExistence(timeout: 10), "The sidebar is a fixed column on iPad")
        sleep(5)
        shot("01-split-view", settle: 2)
        openPinned("Notes on a calmer interface")
        shot("02-pinned-page", settle: 3)
        if app.buttons["newSpace"].waitForExistence(timeout: 5) {
            app.buttons["newSpace"].tap()
            let name = app.textFields["spaceName"]
            if name.waitForExistence(timeout: 5) { name.tap(); name.typeText("Research") }
            let hide = app.keyboards.buttons["Hide keyboard"]
            if hide.exists { hide.tap() } else if app.staticTexts["New Space"].exists { app.staticTexts["New Space"].tap() }
            shot("03-new-space-profile", settle: 2)
            if app.buttons["Cancel"].firstMatch.exists { app.buttons["Cancel"].firstMatch.tap() }
        }
        if app.buttons["openSettings"].waitForExistence(timeout: 5) {
            app.buttons["openSettings"].tap()
            sleep(2)
            shot("04-settings")
        }
    }

    private func clearField(_ field: XCUIElement) {
        let clear = app.buttons.matching(NSPredicate(format: "label CONTAINS[c] 'clear'")).firstMatch
        if clear.waitForExistence(timeout: 2) { clear.tap() }
    }

    private func openPinned(_ title: String) {
        let row = app.buttons["tab-\(title)"]
        if row.waitForExistence(timeout: 5) { row.tap() }
    }
}
