// Copyright 2026 Crescent Authors. MIT License.
import XCTest

final class AddressIntentUITests: XCTestCase {
    func testSeparateAddressAndExactSearchWithLocalAndFakeCompletions() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["-uitest-reset", "-uitest-store-demo", "-uitest-address-review"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        let device = UIDevice.current.userInterfaceIdiom == .pad ? "ipad" : "iphone"
        func newTab() -> XCUIElement {
            app.buttons["newTabButton"].tap()
            let field = app.textFields["addressField"]
            XCTAssertTrue(field.waitForExistence(timeout: 5))
            return field
        }

        let domain = newTab()
        domain.typeText("example.com")
        let open = app.buttons["openAddress"]
        let search = app.buttons["goRow"]
        XCTAssertTrue(open.waitForExistence(timeout: 5))
        XCTAssertTrue(search.exists)
        XCTAssertEqual(open.label, "Open address, example.com")
        XCTAssertNotEqual(open.value as? String, "Visited site icon")
        XCTAssertEqual(search.label, "Search Google for example.com")
        XCTAssertLessThan(open.frame.minY, search.frame.minY)
        let earlier = app.buttons["completion-example.com maps"]
        XCTAssertTrue(earlier.waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["completion-example.com maps routes"].exists)
        XCTAssertTrue(earlier.label.hasPrefix("Earlier search"))
        try shot("\(device)-address-domain")
        app.buttons["searchCancel"].tap()

        let words = newTab()
        words.typeText("maps")
        XCTAssertTrue(app.buttons["completion-maps routes"].waitForExistence(timeout: 5))
        XCTAssertFalse(open.exists)
        XCTAssertTrue(search.exists)
        try shot("\(device)-address-words")
        app.buttons["searchCancel"].tap()

        let testURL = "http://127.0.0.1:8765/visited-icon"
        let firstVisit = newTab()
        firstVisit.typeText(testURL + "\n")
        XCTAssertTrue(app.webViews.staticTexts["Visited icon"].waitForExistence(timeout: 12))
        let reopened = newTab()
        reopened.typeText(testURL)
        XCTAssertTrue(open.waitForExistence(timeout: 5))
        let icon = XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", "Visited site icon"), object: open)
        XCTAssertEqual(XCTWaiter.wait(for: [icon], timeout: 5), .completed)
        try shot("\(device)-address-visited")
        app.buttons["searchCancel"].tap()

        app.buttons["tabsButton"].tap()
        app.buttons["modePrivate"].tap()
        app.buttons["switcherNewTab"].tap()
        let privateField = app.textFields["addressField"]
        XCTAssertTrue(privateField.waitForExistence(timeout: 5))
        privateField.typeText("example.com")
        XCTAssertTrue(open.waitForExistence(timeout: 5))
        XCTAssertFalse(earlier.exists)
        try shot("\(device)-address-private")
    }

    func testSearchSettingsShowTheTwoDefaultsAndClearEarlierSearches() throws {
        try XCTSkipIf(UIDevice.current.userInterfaceIdiom == .pad, "The iPhone settings review")
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["-uitest-reset", "-uitest-store-demo", "-uitest-address-review"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        app.buttons["tabsButton"].tap()
        app.buttons["openSettings"].tap()
        let settings = app.buttons["row-searchEngine"]
        XCTAssertTrue(settings.waitForExistence(timeout: 5))
        settings.tap()
        let regular = app.switches["searchSuggestions"]
        let privateSwitch = app.switches["privateSearchSuggestions"]
        XCTAssertTrue(regular.waitForExistence(timeout: 5))
        if !privateSwitch.isHittable || !app.buttons["clearEarlierSearches"].isHittable { app.swipeUp() }
        XCTAssertEqual(regular.value as? String, "1")
        XCTAssertEqual(privateSwitch.value as? String, "0")
        try shot("iphone-search-settings")
        app.buttons["clearEarlierSearches"].tap()
        app.buttons["All Profiles"].tap()
        app.navigationBars["Search Engine"].buttons.firstMatch.tap()
        app.buttons["settingsDone"].tap()
        let newTab = app.buttons["switcherNewTab"].exists ? app.buttons["switcherNewTab"] : app.buttons["newTabButton"]
        newTab.tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("example.com")
        XCTAssertTrue(app.buttons["openAddress"].waitForExistence(timeout: 5))
        XCTAssertFalse(app.buttons["completion-example.com maps"].exists)
    }

    func testPrivateSuggestionsSendOnlyAfterOptIn() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["-uitest-reset", "-uitest-store-demo", "-uitest-count-suggestions"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        func openPrivateDraft() -> XCUIElement {
            app.buttons["newTabButton"].press(forDuration: 1.2)
            app.buttons["New Private Tab"].tap()
            let field = app.textFields["addressField"]
            XCTAssertTrue(field.waitForExistence(timeout: 5))
            return field
        }

        let requests = app.staticTexts["suggestionRequests"]
        openPrivateDraft().typeText("maps")
        let completion = app.buttons["completion-maps routes"]
        XCTAssertFalse(completion.waitForExistence(timeout: 2))
        XCTAssertEqual(requests.label, "0")
        app.buttons["searchCancel"].tap()

        app.buttons["tabsButton"].tap()
        app.buttons["openSettings"].tap()
        app.buttons["row-searchEngine"].tap()
        let privateSwitch = app.switches["privateSearchSuggestions"]
        XCTAssertTrue(privateSwitch.waitForExistence(timeout: 5))
        privateSwitch.coordinate(withNormalizedOffset: CGVector(dx: 0.93, dy: 0.5)).tap()
        XCTAssertEqual(privateSwitch.value as? String, "1")
        app.navigationBars["Search Engine"].buttons.firstMatch.tap()
        app.buttons["settingsDone"].tap()
        if app.buttons["switcherNewTab"].exists {
            app.buttons["modePrivate"].tap()
            app.buttons["switcherNewTab"].tap()
            let field = app.textFields["addressField"]
            XCTAssertTrue(field.waitForExistence(timeout: 5))
            field.typeText("maps")
        } else {
            openPrivateDraft().typeText("maps")
        }
        XCTAssertTrue(completion.waitForExistence(timeout: 5))
        XCTAssertEqual(requests.label, "1")
    }

    private func shot(_ name: String) throws {
        let directory = URL(fileURLWithPath: "/tmp/crescent-shots/tabcard", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let capture = XCUIScreen.main.screenshot()
        let attachment = XCTAttachment(screenshot: capture)
        attachment.name = name
        attachment.lifetime = .keepAlways
        add(attachment)
        try capture.pngRepresentation.write(to: directory.appendingPathComponent(name + ".png"))
    }
}
