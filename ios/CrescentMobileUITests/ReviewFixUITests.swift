import XCTest

/// What the static review of the browser and shell found (2026-11-28), driven on the Simulator. Needs ios/Tools/test-server.py 8765.
final class ReviewFixUITests: XCTestCase {
    var app: XCUIApplication!
    let base = "http://127.0.0.1:8765"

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

    private func launch(extra: [String] = []) {
        app.launchArguments = ["-uitest-reset", "-uitest-seed", "1"] + extra
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        XCTAssertTrue(app.webViews.staticTexts["Page 1"].waitForExistence(timeout: 20))
    }

    /// A pairing code typed or pasted into the address field is not an address and not words to search for: nothing is opened, nothing is sent to the search provider.
    func testAPairingCodeInTheAddressFieldGoesNowhere() throws {
        launch()
        app.buttons["newTabButton"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 10))
        field.typeText("crescent-pair://v2?d=SECRETSECRET\n")
        sleep(3)
        XCTAssertTrue(field.exists, "the search sheet is still up: no page was opened, so nothing was searched for")
        field.clearAndType("\(base)/page/9\n")
        XCTAssertTrue(app.webViews.staticTexts["Page 9"].waitForExistence(timeout: 20), "an ordinary address still opens")
    }

    /// The lock covers a private page opened from the loopback test server.
    func testAPrivatePageIsLockedWhenTheAppIsLeft() throws {
        app.launchArguments = ["-uitest-reset", "-uitest-seed", "1", "-uitest-lock-auth", "cancel", "-uitest-lock-private"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        XCTAssertTrue(app.webViews.staticTexts["Page 1"].waitForExistence(timeout: 20))
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.buttons["modeTabs"].waitForExistence(timeout: 5))
        app.buttons["modePrivate"].tap()
        app.buttons["switcherNewTab"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/page/9\n")
        XCTAssertTrue(app.webViews.staticTexts["Page 9"].waitForExistence(timeout: 20))
        sleep(2)
        XCUIDevice.shared.press(.home)
        sleep(2)
        app.activate()
        let locked = app.descendants(matching: .any)["privateLocked"]
        XCTAssertTrue(locked.waitForExistence(timeout: 10), "the page was shown again without asking")
    }

    func testPrivateAddressDraftFromAnOrdinaryPageIsDiscardedOnBackground() throws {
        launch(extra: ["-uitest-lock-auth", "cancel", "-uitest-lock-private"])
        app.buttons["newTabButton"].press(forDuration: 1.2)
        app.buttons["New Private Tab"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("synthetic private draft")
        XCTAssertEqual(field.value as? String, "synthetic private draft")
        XCUIDevice.shared.press(.home)
        app.activate()
        XCTAssertTrue(field.waitForNonExistence(timeout: 5))
        XCTAssertTrue(app.webViews.staticTexts["Page 1"].exists)
    }

    func testCommandLWithNoTabsOpensTheAddressField() throws {
        app.launchArguments = ["-uitest-reset"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        XCTAssertTrue(app.staticTexts["No open tabs"].waitForExistence(timeout: 5))
        app.typeKey("l", modifierFlags: .command)
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/page/9\n")
        XCTAssertTrue(app.webViews.staticTexts["Page 9"].waitForExistence(timeout: 12))
    }

}
