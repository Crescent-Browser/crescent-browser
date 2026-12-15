import XCTest

/// Locked Private Browsing (owner, 2026-11-27, after Safari's), driven on the Simulator. This Simulator has no passcode, so the questions the lock asks are answered by the
/// test (`-uitest-lock-auth`): the real Face ID is for the phone. Needs ios/Tools/test-server.py 8765.
final class PrivateLockUITests: XCTestCase {
    var app: XCUIApplication!
    let base = "http://127.0.0.1:8765"
    static let shots = ProcessInfo.processInfo.environment["CRESCENT_SHOTS"] ?? "/tmp/crescent-shots/lock"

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

    private func launch(seed: Int = 0, answers: String, extra: [String] = []) {
        app.launchArguments = ["-uitest-reset"] + (seed > 0 ? ["-uitest-seed", "\(seed)"] : []) + ["-uitest-lock-auth", answers] + extra
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
    }

    private func shot(_ name: String) {
        let data = XCUIScreen.main.screenshot().pngRepresentation
        try? FileManager.default.createDirectory(atPath: Self.shots, withIntermediateDirectories: true)
        try? data.write(to: URL(fileURLWithPath: "\(Self.shots)/\(name).png"))
    }

    private func page(_ text: String, timeout: TimeInterval = 20) -> Bool { app.webViews.staticTexts[text].waitForExistence(timeout: timeout) }
    private var locked: XCUIElement { app.descendants(matching: .any)["privateLocked"] }

    private func openSwitcher() {
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.buttons["modeTabs"].waitForExistence(timeout: 5))
    }

    /// The app leaves the screen and comes back (the lock closes in between).
    private func leaveAndComeBack() {
        XCUIDevice.shared.press(.home)
        sleep(2)
        app.activate()
        // (with the lock screen up the browser under it is hidden from accessibility, so it is the lock screen that is waited for then)
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 10) || locked.waitForExistence(timeout: 5))
    }

    /// From the offer to the lock screen and back: the first private tab made, the lock is offered (not for a look at the empty Private side); once on, leaving the app closes it, the lock screen
    /// asks at once, and a person who backs out has the Unlock button; leaving private browsing closes it too, and so does the switcher's Private side then.
    func testOfferedTheFirstTimeThenLockedWhenLeftAndUnlockedWithTheButton() throws {
        // answers, in order: turn on (yes) · the lock screen's own question when the app comes back (backed out) · its button (yes) · the Private side after leaving it
        // (backed out) · again (yes)
        launch(seed: 1, answers: "pass,cancel,pass,cancel,pass")
        XCTAssertTrue(page("Page 1"))

        // Looking at the empty Private side asks nothing, and neither does a search that is given up.
        let offer = app.descendants(matching: .any)["privateLockOffer"]
        openSwitcher()
        app.buttons["modePrivate"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["noPrivateTabs"].waitForExistence(timeout: 5))
        XCTAssertFalse(offer.waitForExistence(timeout: 2), "no tab made yet: nothing to offer")
        app.buttons["switcherNewTab"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        XCTAssertFalse(offer.exists, "the search sheet is not a tab")

        // The first private tab made: the offer, over it.
        field.typeText("\(base)/page/7\n")
        if !offer.waitForExistence(timeout: 10) { shot("fail-no-offer") }
        XCTAssertTrue(offer.exists, "the lock is offered when the first private tab is made")
        XCTAssertTrue(app.staticTexts["Locked Private Browsing"].exists)
        XCTAssertTrue(app.buttons["privateLockNotNow"].exists)
        sleep(1)
        shot("01-offer")
        app.buttons["privateLockTurnOn"].tap()
        XCTAssertTrue(offer.waitForNonExistence(timeout: 5), "answered")

        // The private page.
        XCTAssertTrue(page("Page 7"))
        XCTAssertFalse(locked.exists, "in use: open")
        sleep(2)

        // Leaving the app locks it; coming back asks at once, and backing out leaves the button.
        leaveAndComeBack()
        XCTAssertTrue(locked.waitForExistence(timeout: 5), "Private Browsing is Locked")
        XCTAssertTrue(app.staticTexts["Private Browsing is Locked"].exists)
        XCTAssertTrue(app.buttons["privateUnlock"].exists)
        XCTAssertTrue(app.buttons["privateLeave"].exists)
        sleep(1)
        shot("02-locked")
        app.buttons["privateUnlock"].tap()
        XCTAssertTrue(locked.waitForNonExistence(timeout: 5), "unlocked")
        XCTAssertTrue(page("Page 7"), "the private page, where it was")

        // Leaving private browsing locks it again: the switcher says "Private" and no number, and the Private side asks first.
        openSwitcher()
        app.buttons["modeTabs"].tap()
        XCTAssertEqual(app.buttons["modePrivate"].label, "Private", "a locked list does not say how many tabs it holds")
        sleep(1)
        shot("03-switcher-locked")
        app.buttons["modePrivate"].tap()                                  // (backed out)
        XCTAssertTrue(app.buttons["modeTabs"].isSelected, "still on the other side")
        app.buttons["modePrivate"].tap()                                  // (yes)
        XCTAssertTrue(app.buttons["modePrivate"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["modePrivate"].isSelected)
        XCTAssertEqual(app.buttons["modePrivate"].label, "Private · 1")
    }

    /// "Not Now" is final: the offer does not come again for the next private tab, and nothing locks (the Settings row is the way to turn it on later).
    func testNotNowIsAskedOnlyOnce() throws {
        launch(seed: 1, answers: "pass")
        XCTAssertTrue(page("Page 1"))
        let offer = app.descendants(matching: .any)["privateLockOffer"]
        openSwitcher()
        app.buttons["modePrivate"].tap()
        app.buttons["switcherNewTab"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/page/7\n")
        XCTAssertTrue(offer.waitForExistence(timeout: 10), "the first private tab: the offer")
        app.buttons["privateLockNotNow"].tap()
        XCTAssertTrue(offer.waitForNonExistence(timeout: 5))
        XCTAssertTrue(page("Page 7"))

        // The next private tab: nothing to ask.
        openSwitcher()
        if !app.buttons["modePrivate"].isSelected { app.buttons["modePrivate"].tap() }
        app.buttons["switcherNewTab"].tap()
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/page/8\n")
        XCTAssertTrue(page("Page 8"))
        XCTAssertFalse(offer.waitForExistence(timeout: 3), "asked once")

        // And with it off, leaving the app locks nothing.
        sleep(2)
        leaveAndComeBack()
        XCTAssertFalse(locked.waitForExistence(timeout: 2), "not locked: it was never turned on")
        XCTAssertTrue(page("Page 8"))
    }

    /// The lock screen's other way out: Leave Private Browsing goes back to the ordinary tabs without unlocking anything.
    func testLeavePrivateBrowsingFromTheLockScreen() throws {
        launch(seed: 1, answers: "cancel", extra: ["-uitest-lock-private"])
        XCTAssertTrue(page("Page 1"))
        openSwitcher()
        app.buttons["modePrivate"].tap()
        app.buttons["switcherNewTab"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/page/7\n")
        XCTAssertTrue(page("Page 7"))
        sleep(2)
        leaveAndComeBack()
        XCTAssertTrue(locked.waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["privateUnlock"].exists, "backed out: the button is there")
        app.buttons["privateLeave"].tap()
        XCTAssertTrue(locked.waitForNonExistence(timeout: 5))
        XCTAssertTrue(page("Page 1"), "back at the ordinary tab")
        XCTAssertEqual(app.buttons["newTabButton"].label, "New Tab", "and not in private browsing")
        openSwitcher()
        XCTAssertEqual(app.buttons["modePrivate"].label, "Private", "the private tab is still there, locked")
    }

    /// Leaving the Private side of the switcher takes the private page off the screen under it (the lock closes at once): dismissing the switcher then shows an ordinary tab,
    /// not the private page for a moment before the lock screen.
    func testLeavingThePrivateSideTakesThePrivatePageOffTheScreen() throws {
        launch(seed: 1, answers: "pass", extra: ["-uitest-lock-private"])
        XCTAssertTrue(page("Page 1"))
        openSwitcher()
        app.buttons["modePrivate"].tap()
        app.buttons["switcherNewTab"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/page/7\n")
        XCTAssertTrue(page("Page 7"))
        openSwitcher()
        app.buttons["modeTabs"].tap()
        app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.04, dy: 0.3)).tap()          // the ground: the switcher goes
        XCTAssertTrue(page("Page 1"), "the ordinary tab is under the switcher now")
        XCTAssertFalse(app.webViews.staticTexts["Page 7"].exists, "the private page is not on screen")
        XCTAssertFalse(locked.exists, "and not behind the lock screen either: the person left private browsing")
        XCTAssertEqual(app.buttons["newTabButton"].label, "New Tab")
    }

    /// The switch in Settings: named for what the phone has, and turned on or off only after asking.
    func testTheSettingsSwitchAsksBeforeItChanges() throws {
        launch(answers: "cancel,pass,cancel,pass")
        app.buttons["tabsButton"].tap()
        if !app.buttons["openSettings"].waitForExistence(timeout: 5) { app.buttons["pageMenuButton"].tap() }
        app.buttons["openSettings"].tap()
        let row = app.switches["toggle-lockPrivateBrowsing"]
        for _ in 0..<6 where !row.exists || !row.isHittable { app.swipeUp() }
        XCTAssertTrue(row.exists)
        XCTAssertEqual(row.value as? String, "0", "off until the person turns it on")
        XCTAssertTrue(app.staticTexts["Require Face ID to Unlock Private Browsing"].exists)
        sleep(1)
        shot("04-settings-row")
        row.tap()                                                         // (backed out)
        sleep(1)
        XCTAssertEqual(row.value as? String, "0", "backed out: still off")
        row.tap()                                                         // (yes)
        XCTAssertTrue(waitFor { row.value as? String == "1" }, "on")
        row.tap()                                                         // turning it off asks too (backed out)
        sleep(1)
        XCTAssertEqual(row.value as? String, "1", "backed out: still on")
        row.tap()                                                         // (yes)
        XCTAssertTrue(waitFor { row.value as? String == "0" }, "off")
    }

    private func waitFor(_ condition: () -> Bool, timeout: TimeInterval = 5) -> Bool {
        let end = Date().addingTimeInterval(timeout)
        while Date() < end {
            if condition() { return true }
            Thread.sleep(forTimeInterval: 0.2)
        }
        return condition()
    }
}
