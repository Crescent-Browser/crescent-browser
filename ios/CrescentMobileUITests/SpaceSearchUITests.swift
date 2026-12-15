import XCTest

/// The Spaces sheet of the phone: every folder starts closed, and the search box at the top of the Space's list filters its pins and folders (case and accents do not
/// matter), shows "No matches" when nothing is left, and the ✕ brings the list back as it was. Needs no test server (the demo store has the pins).
/// `-uitest-search-demo` adds a dozen folders to Studio, one inside another (Travel › Coast path › Tide tables).
final class SpaceSearchUITests: XCTestCase {
    private var app: XCUIApplication!
    static let shots = ProcessInfo.processInfo.environment["CRESCENT_SHOTS"] ?? "/tmp/crescent-shots/space-search"

    override func setUpWithError() throws {
        continueAfterFailure = true
        try XCTSkipIf(UIDevice.current.userInterfaceIdiom == .pad, "the phone's Spaces sheet")
        app = XCUIApplication()
    }

    private func shot(_ name: String) {
        let data = XCUIScreen.main.screenshot().pngRepresentation
        try? FileManager.default.createDirectory(atPath: Self.shots, withIntermediateDirectories: true)
        try? data.write(to: URL(fileURLWithPath: "\(Self.shots)/\(name).png"))
    }

    private func launch(extra: [String] = []) {
        app.terminate()
        app.launchArguments = ["-uitest-reset", "-uitest-store-demo", "-uitest-search-demo"] + extra
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 20))
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.buttons["spacesButton"].waitForExistence(timeout: 8))
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 8), "the Spaces sheet")
        XCTAssertTrue(app.textFields["spaceSearchField"].waitForExistence(timeout: 8), "the search box")
        sleep(1)
    }

    private func folder(_ name: String) -> XCUIElement { app.descendants(matching: .any)["folder-\(name)"].firstMatch }
    /// (a row inside a folder is found by its title: a disclosure group does not keep the row's identifier)
    private func page(_ title: String) -> XCUIElement { app.staticTexts[title] }
    private var field: XCUIElement { app.textFields["spaceSearchField"] }
    private var clear: XCUIElement { app.buttons["spaceSearchClear"] }

    func testFoldersStartClosedAndTheSearchFiltersAndClears() throws {
        launch()
        XCTAssertEqual(app.keyboards.count, 0, "the search box does not take the keyboard when the sheet opens")
        XCTAssertFalse(clear.exists, "nothing typed: no ✕")

        // every folder is closed: the folders are there, what is in them is not
        for name in ["Reading list", "Recipes", "Travel", "Design", "Garden"] {
            XCTAssertTrue(folder(name).waitForExistence(timeout: 5), "\(name) is in the list")
        }
        XCTAssertFalse(page("A field guide to small birds").exists, "Reading list is closed")
        XCTAssertFalse(page("Brown butter gnocchi").exists, "Recipes is closed")
        XCTAssertFalse(page("Tide tables").exists, "and so is Travel, with the folder inside it")
        shot("1-folders-closed")

        // a folder opens and closes by hand
        folder("Recipes").tap()
        XCTAssertTrue(page("Brown butter gnocchi").waitForExistence(timeout: 5), "tapping a folder opens it")
        folder("Recipes").tap()
        XCTAssertTrue(page("Brown butter gnocchi").waitForNonExistence(timeout: 5), "and closes it")

        // a query: the matching pin, in the folders that hold it (open for the search), and nothing else
        field.tap()
        field.typeText("tide")
        XCTAssertTrue(page("Tide tables").waitForExistence(timeout: 5), "the match, inside Travel › Coast path, which open for the search")
        XCTAssertTrue(folder("Travel").exists)
        XCTAssertTrue(app.buttons["Coast path"].exists, "and the folder inside it")
        XCTAssertFalse(folder("Recipes").exists, "a folder with no match is not shown")
        XCTAssertFalse(page("Night trains across Europe").exists, "nor the rest of Travel")
        XCTAssertTrue(clear.exists, "the ✕ is there once something is typed")
        field.typeText("\n")                                    // (the search key puts the keyboard away)
        shot("2-search-in-a-folder")

        // case and accents do not matter, and the pin's address is searched
        clear.tap()
        XCTAssertTrue(folder("Design").waitForExistence(timeout: 5), "the ✕ brings the list back")
        field.tap()
        field.typeText("CAFE")
        XCTAssertTrue(page("Café au lait cake").waitForExistence(timeout: 5), "'CAFE' finds 'Café'")
        XCTAssertTrue(folder("Recipes").exists)
        XCTAssertFalse(folder("Travel").exists)
        clear.tap()
        field.tap()
        field.typeText("trails.example")
        XCTAssertTrue(page("Tide tables").waitForExistence(timeout: 5), "the host of the address")

        // a folder whose name matches is shown with what is in it
        field.replaceSearchText("recipes")
        XCTAssertTrue(page("Sourdough starter notes").waitForExistence(timeout: 5), "the whole folder")
        XCTAssertTrue(page("Brown butter gnocchi").exists)
        XCTAssertFalse(folder("Travel").exists)

        // nothing found
        field.replaceSearchText("zzzqq")
        XCTAssertTrue(app.staticTexts["No matches"].waitForExistence(timeout: 5), "a quiet line")
        XCTAssertFalse(folder("Recipes").exists)
        field.typeText("\n")
        shot("3-no-matches")

        // clearing restores the list, closed as it was
        clear.tap()
        XCTAssertTrue(folder("Recipes").waitForExistence(timeout: 5))
        XCTAssertTrue(folder("Travel").exists)
        XCTAssertFalse(app.staticTexts["No matches"].exists)
        XCTAssertFalse(page("Brown butter gnocchi").exists, "the folders are closed again")
        XCTAssertFalse(page("Tide tables").exists)
        XCTAssertFalse(clear.exists)
        // emptying the field by hand does the same
        field.tap()
        field.typeText("gnocchi")
        XCTAssertTrue(page("Brown butter gnocchi").waitForExistence(timeout: 5))
        field.typeText(String(repeating: XCUIKeyboardKey.delete.rawValue, count: 7))
        XCTAssertTrue(folder("Design").waitForExistence(timeout: 5), "an emptied box shows the whole list")
        XCTAssertFalse(page("Brown butter gnocchi").exists)
    }

    func testTheKeyboardGoesAwayWhenTheListScrolls() throws {
        launch()
        field.tap()
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 5))
        app.otherElements["sidebarList"].swipeUp()
        XCTAssertTrue(app.keyboards.firstMatch.waitForNonExistence(timeout: 5), "scrolling puts the keyboard away")
    }

    func testAFolderOpenedByHandIsClosedAgainOnTheNextLaunch() throws {
        launch()
        folder("Recipes").tap()
        XCTAssertTrue(page("Brown butter gnocchi").waitForExistence(timeout: 5))
        // a relaunch that keeps the saved model (no reset)
        app.terminate()
        app.launchArguments = ["-uitest-store-demo"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 20))
        app.buttons["tabsButton"].tap()
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(folder("Recipes").waitForExistence(timeout: 8), "the folder is still there")
        XCTAssertFalse(page("Brown butter gnocchi").exists, "and closed")
    }
}

private extension XCUIElement {
    /// Replaces what is in a text field.
    func replaceSearchText(_ text: String) {
        tap()
        if let current = value as? String, !current.isEmpty, current != "Search" {
            typeText(String(repeating: XCUIKeyboardKey.delete.rawValue, count: current.count))
        }
        typeText(text)
    }
}
