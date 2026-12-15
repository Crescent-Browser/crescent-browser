// Copyright 2026 Crescent Authors. MIT License.
import XCTest

final class TabCardPlacementUITests: XCTestCase {
    private let app = XCUIApplication()
    private let cards = NSPredicate(format: "identifier BEGINSWITH 'tabCard-'")

    private func launchDeck(_ extra: [String] = []) -> XCUIElement {
        continueAfterFailure = false
        app.launchArguments = ["-uitest-reset", "-uitest-store-demo", "-uitest-tab-card-actions"] + extra
        app.launch()
        XCTAssertTrue(app.webViews.staticTexts["Brown butter and sage, no hurry"].waitForExistence(timeout: 12) ||
                      app.webViews.staticTexts["A weekend on the coast path"].exists)
        app.buttons["tabsButton"].tap()
        let active = app.buttons.matching(cards).matching(NSPredicate(format: "selected == true")).firstMatch
        XCTAssertTrue(active.waitForExistence(timeout: 8))
        return active
    }

    private func cardIdentity(from action: String) -> String {
        let item = app.buttons[action].firstMatch
        XCTAssertTrue(item.waitForExistence(timeout: 5))
        let prefix = "card-organize-"
        XCTAssertTrue(item.identifier.hasPrefix(prefix))
        let id = String(item.identifier.dropFirst(prefix.count))
        XCTAssertNotNil(UUID(uuidString: id))
        return id
    }

    func testHoldPinsAndRemindsTheSameCard() throws {
        let active = launchDeck()
        let title = active.label
        active.press(forDuration: 1.2)
        let id = cardIdentity(from: "Pin to…")
        try shot("01-today-menu")
        app.buttons["Pin to…"].tap()
        let studio = app.buttons["pinSpace-Studio"]
        XCTAssertTrue(studio.waitForExistence(timeout: 5))
        try shot("04-pin-to")
        studio.tap()
        let same = app.buttons.matching(cards).matching(NSPredicate(format: "label == %@", title)).firstMatch
        XCTAssertTrue(same.waitForExistence(timeout: 5))
        XCTAssertTrue((same.value as? String)?.contains("Pinned") == true)
        same.press(forDuration: 1.2)
        XCTAssertEqual(cardIdentity(from: "Unpin"), id)
        try shot("02-pin-menu")
        app.buttons["Remind Me"].tap()
        let tomorrow = app.buttons.matching(NSPredicate(format: "label BEGINSWITH 'Tomorrow'")).firstMatch
        XCTAssertTrue(tomorrow.waitForExistence(timeout: 5))
        try shot("05-reminders")
        tomorrow.tap()
        XCTAssertTrue(same.waitForExistence(timeout: 5))
        XCTAssertTrue((same.value as? String)?.contains("Snoozed pin") == true)
        same.press(forDuration: 1.2)
        app.buttons["Wake Now"].tap()
        same.press(forDuration: 1.2)
        app.buttons["Unpin"].tap()
        same.press(forDuration: 1.2)
        XCTAssertEqual(cardIdentity(from: "Pin to…"), id)
    }

    func testMovingTheSameCardWithinAndAcrossProfilesByTouch() throws {
        let active = launchDeck()
        let title = active.label
        active.press(forDuration: 1.2)
        let id = cardIdentity(from: "Pin to…")
        let same = app.buttons.matching(cards).matching(NSPredicate(format: "label == %@", title)).firstMatch
        for (index, profile) in ["Personal", "Work"].enumerated() {
            let current = index == 0 ? "Studio · Personal" : "Weekend · Personal"
            app.buttons["Move to Space"].tap()
            let choice = app.buttons["Weekend · " + profile]
            XCTAssertTrue(choice.waitForExistence(timeout: 5))
            XCTAssertTrue(app.staticTexts["In " + current].exists)
            XCTAssertFalse(app.buttons[current].exists)
            if index == 0 { try shot("03-move-to-space") }
            choice.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5)).tap()
            XCTAssertTrue(same.waitForNonExistence(timeout: 5))
            app.buttons.matching(identifier: "switcherSpace-Weekend").element(boundBy: index).tap()
            XCTAssertTrue(same.waitForExistence(timeout: 5))
            XCTAssertTrue((same.value as? String)?.contains("Weekend · " + profile) == true)
            if index == 1 { try shot("07-moved-to-work") }
            same.press(forDuration: 1.2)
            XCTAssertEqual(cardIdentity(from: "Pin to…"), id)
        }
        app.buttons["Open"].tap()
        XCTAssertTrue(app.webViews.staticTexts[title].waitForExistence(timeout: 12))
    }

    func testGridOpensTheSharedMoveMenu() throws {
        let active = launchDeck(["-tabSwitcherLayout", "grid"])
        let switcher = app.descendants(matching: .any)["tabSwitcher"].firstMatch
        XCTAssertEqual(switcher.value as? String, "Grid")
        active.press(forDuration: 1.2)
        _ = cardIdentity(from: "Pin to…")
        app.buttons["Move to Space"].tap()
        XCTAssertTrue(app.buttons["Weekend · Work"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts["In Studio · Personal"].exists)
    }

    func testSpacesRowStillOpensItsActionsPopover() throws {
        _ = launchDeck()
        app.buttons["spacesButton"].tap()
        let row = app.buttons["tab-Notes on a calmer interface"].firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        row.press(forDuration: 1.4)
        XCTAssertTrue(app.popovers.buttons["Move to Space"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.popovers.buttons["Move to Folder…"].exists)
        try shot("06-spaces-row")
    }

    func testFavoriteAndPrivateCardMenusRespectWhatEachPageCanDo() throws {
        try XCTSkipIf(UIDevice.current.userInterfaceIdiom == .pad, "The iPhone carousel review")
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["-uitest-reset", "-uitest-store-demo", "-uitest-tab-card-actions"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        XCTAssertTrue(app.webViews.staticTexts["Brown butter and sage, no hurry"].waitForExistence(timeout: 12) ||
                      app.webViews.staticTexts["A weekend on the coast path"].exists)
        app.buttons["pageMenuButton"].tap()
        let makeFavorite = app.buttons["pageFavorite"]
        XCTAssertTrue(makeFavorite.waitForExistence(timeout: 5))
        makeFavorite.tap()
        app.buttons["tabsButton"].tap()
        let cards = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'tabCard-'"))
        let active = cards.matching(NSPredicate(format: "selected == true")).firstMatch
        XCTAssertTrue(active.waitForExistence(timeout: 5))
        active.press(forDuration: 1.2)
        XCTAssertTrue(app.buttons["Unpin to This Space"].waitForExistence(timeout: 5))
        try shot("iphone-carousel-favorite-menu")
        app.buttons["Open"].tap()
        app.buttons["tabsButton"].tap()
        app.buttons["modePrivate"].tap()
        let privateCard = cards.firstMatch
        XCTAssertTrue(privateCard.waitForExistence(timeout: 5))
        privateCard.press(forDuration: 1.2)
        XCTAssertTrue(app.buttons["Close Tab"].waitForExistence(timeout: 5))
        XCTAssertFalse(app.buttons["Move to Space"].exists)
        XCTAssertFalse(app.buttons["Pin to…"].exists)
        try shot("iphone-carousel-private-menu")
    }

    private func shot(_ name: String) throws {
        let directory = URL(fileURLWithPath: "/tmp/crescent-shots/tabcard2", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let capture = XCUIScreen.main.screenshot()
        let attachment = XCTAttachment(screenshot: capture)
        attachment.name = name
        attachment.lifetime = .keepAlways
        add(attachment)
        try capture.pngRepresentation.write(to: directory.appendingPathComponent(name + ".png"))
    }
}
