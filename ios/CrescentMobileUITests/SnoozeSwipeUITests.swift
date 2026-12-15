// Copyright 2026 Crescent Authors. MIT License.
import XCTest

final class SnoozeSwipeUITests: XCTestCase {
    private let app = XCUIApplication()
    private let studioTitle = "Brown butter and sage, no hurry"
    private let notesTitle = "Notes on a calmer interface"
    private var spaceName: XCUIElement { app.staticTexts["switcherSpaceName"] }
    private var switcher: XCUIElement { app.descendants(matching: .any)["tabSwitcher"].firstMatch }

    override func setUp() {
        continueAfterFailure = false
    }

    private func openSwitcher() {
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(spaceName.waitForExistence(timeout: 8))
    }

    private func launch(_ extra: [String] = []) {
        // Require a real page from the local server. A missing server is a failure instead of a skipped check.
        app.launchArguments = ["-uitest-reset", "-uitest-store-demo"] + extra
        app.launch()
        let page = app.webViews.staticTexts.matching(NSPredicate(format: "label IN %@", [studioTitle, "A weekend on the coast path"])).firstMatch
        XCTAssertTrue(page.waitForExistence(timeout: 15))
        openSwitcher()
        XCTAssertEqual(spaceName.label, "Studio · Personal")
    }

    private func card(_ title: String) -> XCUIElement {
        app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'tabCard-' AND label == %@", title)).firstMatch
    }

    private func assertSpace(_ title: String) {
        let labelMatches = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == %@", title), object: spaceName)
        XCTAssertEqual(XCTWaiter.wait(for: [labelMatches], timeout: 5), .completed)
    }

    private func snoozeCard(_ destination: String, reminder: String = "Tomorrow", capture: Bool = false) throws {
        let space = app.buttons["pinSpace-\(destination)"]
        XCTAssertTrue(space.waitForExistence(timeout: 6))
        XCTAssertTrue(app.staticTexts["Snooze to"].exists)
        XCTAssertFalse(app.buttons["remind-Off"].exists)
        XCTAssertTrue(app.buttons["remind-Tomorrow"].isSelected)
        XCTAssertTrue(app.buttons["pinSpace-Studio"].exists)
        if capture { try shot("02-snooze-to") }
        if reminder != "Tomorrow" { app.buttons["remind-\(reminder)"].tap() }
        space.tap()
        XCTAssertTrue(space.waitForNonExistence(timeout: 6))
    }

    func testTodayCardSnoozesIntoAnotherSpaceAndCanBeRescheduled() throws {
        launch()
        let active = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'tabCard-' AND selected == true")).firstMatch
        XCTAssertTrue(active.waitForExistence(timeout: 6))
        let title = active.label
        active.press(forDuration: 1.2)
        XCTAssertTrue(app.buttons["Snooze…"].firstMatch.waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["Pin to…"].exists)
        try shot("01-today-menu")
        app.buttons["Snooze…"].firstMatch.tap()
        try snoozeCard("Weekend", capture: true)
        XCTAssertTrue(card(title).waitForNonExistence(timeout: 5))
        app.buttons["switcherSpace-Weekend"].tap()
        let sleeping = card(title)
        XCTAssertTrue(sleeping.waitForExistence(timeout: 5))
        XCTAssertTrue((sleeping.value as? String)?.contains("Snoozed pin") == true)
        try shot("03-snoozed-card")
        sleeping.press(forDuration: 1.2)
        XCTAssertTrue(app.buttons["Wake Now"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["Remind Me"].exists)
        app.buttons["Snooze…"].firstMatch.tap()
        try snoozeCard("Projects", reminder: "3h")
        app.buttons["switcherSpace-Projects"].tap()
        XCTAssertTrue(sleeping.waitForExistence(timeout: 5))
        XCTAssertTrue((sleeping.value as? String)?.contains("Projects · Work") == true)
        XCTAssertTrue((sleeping.value as? String)?.contains("Snoozed pin") == true)
    }

    func testSpacesPageOpensTheSameSnoozeCard() throws {
        try XCTSkipIf(UIDevice.current.userInterfaceIdiom == .pad, "Uses the phone’s Spaces sheet.")
        launch()
        app.buttons["spacesButton"].tap()
        let row = app.buttons["tab-\(notesTitle)"].firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        row.press(forDuration: 1.4)
        let snooze = app.popovers.buttons["Snooze…"].firstMatch
        XCTAssertTrue(snooze.waitForExistence(timeout: 5))
        snooze.tap()
        try snoozeCard("Studio")
        let sleeping = app.buttons["snoozed-\(notesTitle)"]
        XCTAssertTrue(sleeping.waitForExistence(timeout: 5))
        sleeping.press(forDuration: 1.2)
        XCTAssertTrue(app.buttons["Wake Now"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["Snooze…"].exists)
    }

    func testSpaceRowDragTracksBetweenDecksAndShortDragSpringsBack() throws {
        try XCTSkipIf(UIDevice.current.userInterfaceIdiom == .pad, "Uses the phone’s carousel.")
        launch()
        XCTAssertEqual(switcher.value as? String, "Carousel")
        app.buttons["switcherSpace-Weekend"].tap()
        assertSpace("Weekend · Personal")
        app.buttons["switcherNewTab"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("http://127.0.0.1:8765/page/301\n")
        XCTAssertTrue(app.webViews.staticTexts["Page 301"].waitForExistence(timeout: 12))
        openSwitcher()
        assertSpace("Weekend · Personal")
        XCTAssertTrue(card("Page 301").exists)
        drag(from: 0.24, to: 0.69, holdAtEnd: 1)
        assertSpace("Studio · Personal")
        XCTAssertTrue(card(studioTitle).waitForExistence(timeout: 5))
        XCTAssertFalse(card("Page 301").exists)
        XCTAssertEqual(card(studioTitle).frame.midX, switcher.frame.midX, accuracy: 5,
                       "The neighbouring deck arrives centred on its last card.")
        drag(from: 0.56, to: 0.45)
        XCTAssertEqual(spaceName.label, "Studio · Personal")
        XCTAssertTrue(card(studioTitle).exists)
        drag(from: 0.75, to: 0.3, holdAtEnd: 2)
        assertSpace("Weekend · Personal")
        XCTAssertTrue(card("Page 301").waitForExistence(timeout: 5))
        XCTAssertFalse(card(studioTitle).exists)
        XCTAssertEqual(card("Page 301").frame.midX, switcher.frame.midX, accuracy: 5)
        try shot("05-settled-weekend")
        app.buttons["switcherSpace-Studio"].tap()
        assertSpace("Studio · Personal")
        XCTAssertTrue(card(studioTitle).waitForExistence(timeout: 5))
    }

    func testSpaceRowPagesTheIPadGrid() throws {
        try XCTSkipUnless(UIDevice.current.userInterfaceIdiom == .pad, "Uses the iPad’s grid.")
        launch()
        XCTAssertEqual(switcher.value as? String, "Grid")
        XCTAssertTrue(card(studioTitle).exists)
        try shot("06-ipad-grid")
        drag(from: 0.75, to: 0.3)
        assertSpace("Weekend · Personal")
        XCTAssertTrue(app.descendants(matching: .any)["noTabs"].waitForExistence(timeout: 5))
        app.buttons["switcherSpace-Studio"].tap()
        assertSpace("Studio · Personal")
        XCTAssertTrue(card(studioTitle).waitForExistence(timeout: 5))
        XCTAssertEqual(switcher.value as? String, "Grid")
    }

    func testOverflowingSpaceRowCentresTheSelectedIcon() throws {
        launch(["-uitest-many-spaces"])
        drag(from: 0.75, to: 0.3)
        assertSpace("Weekend · Personal")
        let row = app.descendants(matching: .any)["switcherSpaces"]
        XCTAssertEqual(app.buttons["switcherSpace-Weekend"].frame.midX, row.frame.midX, accuracy: 4)
    }

    private func drag(from: CGFloat, to: CGFloat, holdAtEnd: TimeInterval = 0.4) {
        let row = app.descendants(matching: .any)["switcherSpaces"]
        XCTAssertTrue(row.exists)
        row.coordinate(withNormalizedOffset: CGVector(dx: from, dy: 0.4))
            .press(forDuration: 0.08, thenDragTo: row.coordinate(withNormalizedOffset: CGVector(dx: to, dy: 0.4)),
                   withVelocity: .slow, thenHoldForDuration: holdAtEnd)
    }

    private func shot(_ name: String) throws {
        let directory = URL(fileURLWithPath: "/tmp/crescent-shots/snooze-swipe", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let capture = XCUIScreen.main.screenshot()
        let attachment = XCTAttachment(screenshot: capture)
        attachment.name = name
        attachment.lifetime = .keepAlways
        add(attachment)
        try capture.pngRepresentation.write(to: directory.appendingPathComponent(name + ".png"))
    }
}
