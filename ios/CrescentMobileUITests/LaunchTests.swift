import Network
import XCTest

/// Drives the real app on the Simulator. Needs the local test server:
///   python3 -I ios/Tools/test-server.py 8765
final class CrescentUITests: XCTestCase {
    var app: XCUIApplication!
    let base = "http://127.0.0.1:8765"
    static let shotsDirectory = ProcessInfo.processInfo.environment["CRESCENT_SHOTS"] ?? "/tmp/crescent-shots/ui"

    override func setUpWithError() throws {
        continueAfterFailure = false
        try XCTSkipUnless(serverIsUp(), "Start ios/Tools/test-server.py first")
        app = XCUIApplication()
    }

    private func serverIsUp() -> Bool {
        var up = false
        let done = DispatchSemaphore(value: 0)
        URLSession.shared.dataTask(with: URL(string: base)!) { _, response, _ in
            up = (response as? HTTPURLResponse)?.statusCode == 200
            done.signal()
        }.resume()
        _ = done.wait(timeout: .now() + 3)
        return up
    }

    private func launch(reset: Bool = true, seed: Int = 0, extra: [String] = []) {
        app.launchArguments = (reset ? ["-uitest-reset"] : []) + (seed > 0 ? ["-uitest-seed", "\(seed)"] : []) + extra
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
    }

    private func shot(_ name: String) {
        let data = XCUIScreen.main.screenshot().pngRepresentation
        try? FileManager.default.createDirectory(atPath: Self.shotsDirectory, withIntermediateDirectories: true)
        try? data.write(to: URL(fileURLWithPath: "\(Self.shotsDirectory)/\(name).png"))
        let attachment = XCTAttachment(data: data, uniformTypeIdentifier: "public.png")
        attachment.name = name
        attachment.lifetime = .keepAlways
        add(attachment)
    }

    /// Types an address for the page on screen: the chevron's page sheet, then its address.
    private func open(_ path: String) {
        if app.buttons["pageMenuButton"].isEnabled {
            app.buttons["pageMenuButton"].tap()
            let address = app.buttons["pageAddress"]
            XCTAssertTrue(address.waitForExistence(timeout: 5))
            address.tap()
        } else {
            app.buttons["newTabButton"].tap()              // no tab open (no empty new-tab page): + opens it
        }
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.clearAndType("\(base)\(path)\n")
    }

    /// The page's host is the chevron's value (the bar shows no address).
    private func waitForHost(_ host: String = "127.0.0.1") {
        let button = app.buttons["pageMenuButton"]
        XCTAssertTrue(button.waitForExistence(timeout: 10))
        expectation(for: NSPredicate(format: "value CONTAINS %@", host), evaluatedWith: button)
        waitForExpectations(timeout: 15)
    }

    private func tabCount() -> String { (app.buttons["tabsButton"].value as? String) ?? "" }

    /// Settings, from the tab switcher's gear.
    private func openSettings() {
        app.buttons["tabsButton"].tap()
        let gear = app.buttons["openSettings"]
        XCTAssertTrue(gear.waitForExistence(timeout: 5))
        gear.tap()
    }

    /// The Spaces sheet, from the tab switcher.
    private func openSpaces() {
        app.buttons["tabsButton"].tap()
        let spaces = app.buttons["spacesButton"]
        XCTAssertTrue(spaces.waitForExistence(timeout: 5))
        spaces.tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
    }

    func testBrowseAndPinFromTheBar() throws {
        launch()
        shot("01-start-page")
        open("/page/1")
        waitForHost()
        XCTAssertTrue(app.webViews.staticTexts["Page 1"].waitForExistence(timeout: 15))
        shot("02-page-loaded")
        app.buttons["pageMenuButton"].tap()
        XCTAssertTrue(app.buttons["pagePin"].waitForExistence(timeout: 5))
        shot("02b-page-sheet")
        app.buttons["pagePin"].tap()
        // Pin to: the only Space there is
        let here = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'pinSpace-'")).firstMatch
        XCTAssertTrue(here.waitForExistence(timeout: 5))
        here.tap()
        openSpaces()
        XCTAssertTrue(app.buttons["tab-Page 1"].waitForExistence(timeout: 5), "The pinned page shows in the Space")
        shot("03-spaces-pinned")
    }

    /// The bar as on Arc for iPhone: + opens the search sheet over the lower part of the page (and nothing is opened if the person cancels),
    /// the chevron opens the page sheet, the tabs button opens the cards, and from there the Spaces; holding the tabs button lists the Spaces.
    func testArcStyleBarSheetsAndSwitcher() throws {
        launch(seed: 3)
        waitForHost()
        XCTAssertEqual(tabCount(), "3 tabs")
        XCTAssertFalse(app.staticTexts["addressLabel"].isHittable, "the bar shows no address")
        shot("100-bar")

        app.buttons["newTabButton"].tap()
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        sleep(1)
        shot("101-search-sheet")
        let window = app.windows.firstMatch.frame
        XCTAssertGreaterThan(field.frame.minY, window.height * 0.25, "the search sheet covers the lower part of the screen, not all of it")
        app.buttons["searchCancel"].tap()
        XCTAssertTrue(field.waitForNonExistence(timeout: 5))
        XCTAssertEqual(tabCount(), "3 tabs", "a search the person abandons opens no tab")

        app.buttons["newTabButton"].tap()
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("\(base)/page/7\n")
        XCTAssertTrue(app.webViews.staticTexts["Page 7"].waitForExistence(timeout: 20))
        XCTAssertEqual(tabCount(), "4 tabs")

        app.buttons["pageMenuButton"].tap()
        XCTAssertTrue(app.buttons["pageAddress"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["pageAddress"].label.contains("127.0.0.1"), app.buttons["pageAddress"].label)
        shot("102-page-sheet")
        app.buttons["pageReload"].tap()
        XCTAssertTrue(app.buttons["pageAddress"].waitForNonExistence(timeout: 5))

        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["tabSwitcher"].waitForExistence(timeout: 5))
        sleep(1)
        shot("103-tab-switcher")
        // A deck: with four tabs, each card covers most of its neighbour (a large window opens the grid instead).
        try XCTSkipIf(app.descendants(matching: .any)["tabSwitcher"].value as? String == "Grid", "a large window opens the grid by default")
        let cards = (0..<4).map { app.buttons["tabCard-\($0)"] }.filter(\.exists)
        XCTAssertGreaterThanOrEqual(cards.count, 2)
        for (a, b) in zip(cards, cards.dropFirst()) {
            XCTAssertGreaterThan(a.frame.maxX - b.frame.minX, a.frame.width * 0.4, "the cards overlap")
        }
        app.descendants(matching: .any)["tabSwitcher"].swipeRight()
        sleep(1)
        shot("103b-tab-deck-middle")
        app.buttons["spacesButton"].tap()
        if UIDevice.current.userInterfaceIdiom == .pad {
            // An iPad's Spaces are the column beside the page: the button goes back to it.
            XCTAssertTrue(app.descendants(matching: .any)["tabSwitcher"].waitForNonExistence(timeout: 5))
            XCTAssertTrue(app.descendants(matching: .any)["sidebarList"].exists)
            return
        }
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
        shot("104-spaces-sheet")
        app.buttons["closeSpaces"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForNonExistence(timeout: 5))
        // The card on top of the deck is the one on screen; a tap on it goes back to it.
        let card = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'tabCard-' AND selected == true")).firstMatch
        XCTAssertTrue(card.exists)
        card.tap()
        XCTAssertTrue(app.descendants(matching: .any)["tabSwitcher"].waitForNonExistence(timeout: 5))

        app.buttons["tabsButton"].tap()                    // the tab switcher; its desktop button, held, lists the Spaces
        XCTAssertTrue(app.buttons["spacesButton"].waitForExistence(timeout: 5))
        app.buttons["spacesButton"].press(forDuration: 1.2)
        let space = app.buttons.matching(NSPredicate(format: "label == %@", UIDevice.current.userInterfaceIdiom == .pad ? "This iPad" : "This Phone")).firstMatch
        XCTAssertTrue(space.waitForExistence(timeout: 5), "holding the desktop button lists the Spaces")
        shot("105-spaces-menu")
        space.tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
    }

    /// The page sheet as on Arc: back and forward at the left of the address row, copy link and reload at its right; Find on Page,
    /// Reader Mode, Pin and Share as a row of tiles. Copy Link closes the sheet and says so above the bar; zoom keeps the sheet open;
    /// Reader Mode shows the article.
    func testPageSheetCopyLinkZoomAndReader() throws {
        launch()
        open("/demo/slow-reading")
        XCTAssertTrue(app.webViews.staticTexts["The case for slow reading"].waitForExistence(timeout: 20))

        app.buttons["pageMenuButton"].tap()
        XCTAssertTrue(app.buttons["pageAddress"].waitForExistence(timeout: 5))
        let row = ["pageBack", "pageForward", "pageAddress", "pageCopyLink", "pageReload"].map { app.buttons[$0].frame }
        for (a, b) in zip(row, row.dropFirst()) {
            XCTAssertLessThan(a.midX, b.midX, "the address row reads back, forward, address, copy link, reload")
            XCTAssertEqual(a.midY, b.midY, accuracy: 4)
        }
        let tiles = ["pageFind", "pageReader", "pagePin", "pageShare"].map { app.buttons[$0].frame }
        for (a, b) in zip(tiles, tiles.dropFirst()) {
            XCTAssertLessThan(a.midX, b.midX, "the tiles read Find on Page, Reader Mode, Pin, Share")
            XCTAssertEqual(a.midY, b.midY, accuracy: 4)
        }
        XCTAssertGreaterThan(tiles[0].minY, row[0].maxY, "the tiles are under the address row")
        shot("110-page-sheet")

        app.buttons["pageZoomIn"].tap()
        XCTAssertEqual(app.staticTexts["pageZoomValue"].label, "115%", "zoom keeps the sheet open and shows the zoom")
        app.buttons["pageZoomOut"].tap()
        XCTAssertEqual(app.staticTexts["pageZoomValue"].label, "100%")

        app.buttons["pageCopyLink"].tap()
        let toast = app.descendants(matching: .any)["toast"]
        XCTAssertTrue(toast.waitForExistence(timeout: 3), "Copy Link says so")
        XCTAssertEqual(toast.label, "Link copied")
        XCTAssertLessThan(toast.frame.maxY, app.otherElements["bottomBar"].frame.minY, "above the bar")
        XCTAssertFalse(app.buttons["pageAddress"].exists, "and the sheet has closed")
        shot("111-link-copied")
        XCTAssertTrue(toast.waitForNonExistence(timeout: 6), "and goes away")

        app.buttons["pageMenuButton"].tap()
        XCTAssertTrue(app.buttons["pageReader"].waitForExistence(timeout: 5))
        app.buttons["pageReader"].tap()
        let title = app.staticTexts["readerTitle"]
        XCTAssertTrue(title.waitForExistence(timeout: 10))
        XCTAssertEqual(title.label, "The case for slow reading")
        shot("112-reader")
        app.buttons["readerDone"].tap()
        XCTAssertTrue(title.waitForNonExistence(timeout: 5))
    }

    func testChangeAppIconOffersIconsThatExist() throws {
        launch()
        openSettings()
        let row = app.buttons["row-appIcon"]
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        row.tap()
        let sheet = app.descendants(matching: .any)["appIconSheet"]
        for label in ["Prism", "Mono", "Daybreak", "World", "Orbit", "Aurora", "Glass", "Pixel", "Signature"] {
            let choice = sheet.buttons[label]
            XCTAssertTrue(choice.waitForExistence(timeout: 5), "\(label) is listed")
            XCTAssertTrue(choice.isEnabled, "\(label) can be chosen: the alternate icon is declared in Info.plist")
        }
        XCTAssertTrue(sheet.buttons["Prism"].isSelected, "the icon in use is marked")
        XCTAssertTrue(app.descendants(matching: .any)["appIconMeaning"].label.contains("Prism"), "and named, with what it stands for")
        shot("12-app-icon-sheet")
        // the shelf scrolls sideways to the newer icons
        let first = sheet.buttons["Prism"]
        first.coordinate(withNormalizedOffset: CGVector(dx: 4, dy: 0.5)).press(forDuration: 0.05, thenDragTo: first.coordinate(withNormalizedOffset: CGVector(dx: -1, dy: 0.5)))
        sleep(1)
        XCTAssertTrue(sheet.buttons["Signature"].isHittable, "the last icon comes into view")
        shot("12b-app-icon-sheet-scrolled")
        app.buttons["appIconClose"].tap()
        XCTAssertTrue(sheet.waitForNonExistence(timeout: 5), "the sheet closes")
        XCTAssertTrue(app.buttons["row-appIcon"].exists, "back on Settings")
    }

    /// A page that offers a file saves it: a toast says so, and Settings › Downloads lists it.
    func testADownloadedFileIsListedInSettings() throws {
        launch()
        open("/file/Field%20notes.pdf")
        let toast = app.descendants(matching: .any)["toast"]
        XCTAssertTrue(toast.waitForExistence(timeout: 15), "a toast says the file is downloading or downloaded")
        expectation(for: NSPredicate(format: "label BEGINSWITH 'Downloaded'"), evaluatedWith: toast)
        waitForExpectations(timeout: 15)
        openSettings()
        app.buttons["row-downloads"].tap()
        let row = app.buttons["download-Field notes.pdf"]
        XCTAssertTrue(row.waitForExistence(timeout: 5), "the file is in Downloads")
        shot("13-downloads")
    }

    /// A PDF the browser shows by itself has a small Download button at the top right (and the page sheet has the row): the file was on screen with nothing to tap to save
    /// it (owner, 2026-12-01). It goes while the file is read downwards and comes back on the way up. A web page has no such button.
    func testAPdfShownInTheBrowserCanBeDownloaded() throws {
        launch()
        open("/")
        XCTAssertFalse(app.buttons["fileBarDownload"].exists, "a web page has no Download button")
        open("/media/sample.pdf")
        let button = app.buttons["fileBarDownload"]
        XCTAssertTrue(button.waitForExistence(timeout: 15), "the PDF has a Download button")
        sleep(1)
        shot("14-pdf-download-button")
        // away while it is read downwards, back on the way up
        app.swipeUp(velocity: .slow)
        sleep(1)
        shot("14b-pdf-scrolled-down")
        XCTAssertTrue(button.waitForNonExistence(timeout: 5), "reading downwards puts it away")
        app.swipeDown(velocity: .slow)
        XCTAssertTrue(button.waitForExistence(timeout: 5), "scrolling up brings it back")
        // the page sheet offers it too
        app.buttons["pageMenuButton"].tap()
        let row = app.buttons["pageDownload"]
        XCTAssertTrue(row.waitForExistence(timeout: 5), "the page sheet has Download PDF")
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.12)).tap()          // (the page above the sheet closes it)
        XCTAssertTrue(row.waitForNonExistence(timeout: 5))
        XCTAssertTrue(button.waitForExistence(timeout: 5))
        button.tap()
        let toast = app.descendants(matching: .any)["toast"]
        XCTAssertTrue(toast.waitForExistence(timeout: 15), "a toast says the file is downloading or downloaded")
        expectation(for: NSPredicate(format: "label BEGINSWITH 'Downloaded'"), evaluatedWith: toast)
        waitForExpectations(timeout: 15)
        XCTAssertTrue(toast.label.hasSuffix("Show in Files"), "and says where to find it: \(toast.label)")
        openSettings()
        app.buttons["row-downloads"].tap()
        XCTAssertTrue(app.buttons["download-sample.pdf"].waitForExistence(timeout: 5), "the file is in Downloads")
    }

    /// The toast that says a file was saved can be tapped: the Files app opens (at the Downloads folder: the app's files are in Documents, which Files lists under On My iPhone).
    func testTappingTheSavedToastOpensTheFilesApp() throws {
        launch()
        open("/file/Field%20notes.pdf")
        let toast = app.descendants(matching: .any)["toast"]
        let seen = toast.waitForExistence(timeout: 15)
        if !seen { shot("fail-no-toast") }
        XCTAssertTrue(seen, "a toast says the file is downloading or downloaded")
        expectation(for: NSPredicate(format: "label BEGINSWITH 'Downloaded'"), evaluatedWith: toast)
        waitForExpectations(timeout: 15)
        toast.tap()
        let files = XCUIApplication(bundleIdentifier: "com.apple.DocumentsApp")
        XCTAssertTrue(files.wait(for: .runningForeground, timeout: 15), "the Files app came to the front")
        sleep(3)          // (it has finished opening the folder)
        shot("14c-files-opened-from-the-toast")
        files.terminate()
        app.activate()
    }

    /// The Settings screens for the owner's review: the page from top to bottom, Archive and the licences.
    func testSettingsScreensForReview() throws {
        launch(seed: 3)
        for _ in 0..<2 {                                    // two closed tabs, for Archive
            app.buttons["pageMenuButton"].tap()
            XCTAssertTrue(app.buttons["pageCloseTab"].waitForExistence(timeout: 5))
            app.buttons["pageCloseTab"].tap()
            sleep(1)
        }
        openSettings()
        XCTAssertTrue(app.buttons["row-downloads"].waitForExistence(timeout: 5))
        sleep(1)
        shot("14-settings-top")
        app.swipeUp()
        sleep(1)
        shot("15-settings-middle")
        app.swipeUp(); app.swipeUp()
        sleep(1)
        shot("16-settings-bottom")
        XCTAssertTrue(app.staticTexts["settingsVersion"].label.hasPrefix("Crescent "))
        app.buttons["row-licenses"].tap()
        XCTAssertTrue(app.buttons["license-crescent"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["license-libwebp"].exists, "libwebp's notice is listed (it writes the pictures in snapshots)")
        XCTAssertTrue(app.buttons["license-filter-lists"].exists, "the blocking lists' notice is listed (EasyList, EasyPrivacy and the Cookie List, CC BY-SA 4.0)")
        shot("17-licenses")
        app.navigationBars.buttons.element(boundBy: 0).tap()
        for _ in 0..<4 where !app.buttons["row-archive"].isHittable { app.swipeDown() }
        app.buttons["row-archive"].tap()
        XCTAssertTrue(app.navigationBars["Archive"].waitForExistence(timeout: 5))
        shot("18-archive")
        app.navigationBars.buttons.element(boundBy: 0).tap()
        app.buttons["row-archiveInactive"].tap()
        sleep(1)
        shot("19-archive-inactive-menu")
    }

    func testSettingsPageListsEveryArcRow() throws {
        launch()
        openSettings()
        XCTAssertTrue(app.otherElements["settingsRoot"].waitForExistence(timeout: 5) || app.navigationBars["Settings"].waitForExistence(timeout: 5))
        shot("10-settings")
        for id in ["row-account", "row-downloads", "row-archive", "row-globalSiteSettings", "row-defaultBrowser", "row-appIcon",
                   "row-addToHomeScreen", "row-searchEngine", "row-languages", "toggle-autoOpenKeyboard", "row-tabSwitcherLayout", "row-archiveInactive",
                   "row-appLinks", "row-clearData", "row-exportData", "row-sync", "shareCrescent", "row-contact", "row-onboarding",
                   "row-privacy", "row-licenses", "settingsVersion"] {
            let element = app.descendants(matching: .any)[id]
            if !element.exists { app.swipeUp() }
            XCTAssertTrue(element.exists, "Settings row \(id) is missing")
        }
        let first = app.descendants(matching: .any)["row-globalSiteSettings"]
        for _ in 0..<4 where !first.isHittable { app.swipeDown() }
        first.tap()
        for id in ["toggle-blockAds", "toggle-blockCookieBanners", "toggle-blockTrackers", "toggle-collapseBottomBar", "toggle-swipeToNavigate"] {
            XCTAssertTrue(app.switches[id].waitForExistence(timeout: 3), "\(id) is missing")
        }
        shot("11-global-site-settings")
    }

    func testNewSpaceInANewProfile() throws {
        launch()
        openSpaces()
        app.buttons["newSpace"].tap()
        let name = app.textFields["spaceName"]
        XCTAssertTrue(name.waitForExistence(timeout: 5))
        name.tap(); name.typeText("Work")
        app.switches["newProfileToggle"].coordinate(withNormalizedOffset: CGVector(dx: 0.92, dy: 0.5)).tap()
        let profile = app.textFields["profileName"]
        if !profile.exists { app.swipeUp() }   // the keyboard hides the row; Form rows are lazy
        XCTAssertTrue(profile.waitForExistence(timeout: 5))
        profile.tap(); profile.typeText("Office")
        shot("20-new-space-editor")
        app.buttons["saveSpace"].tap()
        let label = app.staticTexts["profileLabel"]
        XCTAssertTrue(label.waitForExistence(timeout: 5))
        XCTAssertEqual(label.label, "Office Profile")
        shot("21-second-profile")
    }

    func testBottomBarCollapsesWhileScrollingAndReturns() throws {
        launch()
        open("/long")
        waitForHost()
        XCTAssertTrue(app.webViews.staticTexts["Long page"].waitForExistence(timeout: 15))
        let bar = app.otherElements["bottomBar"]
        let expandedHeight = bar.frame.height
        shot("30-bar-expanded")
        let web = app.webViews.firstMatch
        web.swipeUp(velocity: .slow); web.swipeUp(velocity: .slow)
        sleep(1)
        XCTAssertLessThan(bar.frame.height, expandedHeight - 10, "The bar collapses as the page scrolls down")
        shot("31-bar-collapsed")
        web.swipeDown(velocity: .slow); web.swipeDown(velocity: .slow)
        sleep(1)
        XCTAssertEqual(bar.frame.height, expandedHeight, accuracy: 2, "The bar comes back when scrolling up")
    }

    func testSeededTabLoadsItsPage() throws {
        launch(seed: 2)
        XCTAssertTrue(app.webViews.staticTexts["Page 2"].waitForExistence(timeout: 20), "The restored tab's page loads and renders")
        shot("35-seeded-page")
    }

    /// End to end on iOS 18.4+: add an extension by ID, approve it, see it run on a page.
    /// A page that cannot load (nothing is listening) shows what went wrong and a Try Again button, instead of a blank tab; once the
    /// server is there, Try Again loads it. (A tab opened while offline used to stay blank for good.)
    func testAPageThatCouldNotLoadOffersTryAgain() throws {
        let port: UInt16 = 8799
        launch(seed: 1, extra: ["-uitest-base", "http://127.0.0.1:\(port)"])
        let retry = app.buttons["loadFailureRetry"]
        XCTAssertTrue(retry.waitForExistence(timeout: 20), "the tab says it could not open the page")
        XCTAssertTrue(app.staticTexts["Can’t open this page"].exists)
        shot("90-page-could-not-load")

        let listener = try NWListener(using: .tcp, on: NWEndpoint.Port(rawValue: port)!)
        let queue = DispatchQueue(label: "crescent.uitest.server")
        listener.newConnectionHandler = { connection in
            connection.start(queue: queue)
            connection.receive(minimumIncompleteLength: 1, maximumLength: 4096) { _, _, _, _ in
                let html = "<html><head><title>Recovered</title></head><body><h1>It works</h1></body></html>"
                let response = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\nContent-Length: \(html.utf8.count)\r\n\r\n\(html)"
                connection.send(content: Data(response.utf8), completion: .contentProcessed { _ in connection.cancel() })
            }
        }
        let ready = expectation(description: "listening")
        listener.stateUpdateHandler = { if case .ready = $0 { ready.fulfill() } }
        listener.start(queue: queue)
        defer { listener.cancel() }
        wait(for: [ready], timeout: 5)

        retry.tap()
        let gone = NSPredicate(format: "exists == false")
        expectation(for: gone, evaluatedWith: retry)
        waitForExpectations(timeout: 15)
        XCTAssertTrue(app.webViews.staticTexts["It works"].waitForExistence(timeout: 10), "Try Again loaded the page")
        shot("91-page-loaded-after-try-again")
    }

    func testInstallAnExtensionByIDAndSeeItRun() throws {
        let idFile = "/tmp/crescent-test.crx.id"
        let id = try XCTUnwrap(try? String(contentsOfFile: idFile, encoding: .utf8), "Run: python3 -I ios/Tools/make-test-crx.py")
        launch(extra: ["-uitest-stub-crx", "/tmp/crescent-test.crx"])
        openSettings()
        let row = app.descendants(matching: .any)["row-extensions"]
        XCTAssertTrue(row.waitForExistence(timeout: 5)); if !row.isHittable { app.swipeUp() }
        row.tap()
        let field = app.textFields["extensionIDField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.tap(); field.typeText("not-an-id")
        app.buttons["addExtension"].tap()
        XCTAssertTrue(app.staticTexts["extensionError"].waitForExistence(timeout: 5), "A bad ID is explained, not ignored")
        shot("70-extensions-bad-id")
        field.clearAndType(id)
        app.buttons["addExtension"].tap()
        XCTAssertTrue(app.buttons["approveExtension"].waitForExistence(timeout: 15), "The person approves what it asks for")
        shot("71-extension-consent")
        app.buttons["approveExtension"].tap()
        XCTAssertTrue(app.staticTexts["Crescent Marker"].waitForExistence(timeout: 10))
        shot("72-extension-installed")
        app.navigationBars.buttons.element(boundBy: 0).tap()
        XCTAssertTrue(app.buttons["settingsDone"].waitForExistence(timeout: 5))
        app.buttons["settingsDone"].tap()
        // no tab is open yet (there is no empty new-tab page): the switcher's + opens one
        app.buttons["switcherNewTab"].tap()
        let address = app.textFields["addressField"]
        XCTAssertTrue(address.waitForExistence(timeout: 5))
        address.typeText("\(base)/page/9\n")
        XCTAssertTrue(app.webViews.staticTexts["Page 9"].waitForExistence(timeout: 20))
        // The content script marked the page; the page sheet's Extensions menu lists the extension's action.
        app.buttons["pageMenuButton"].tap()
        let extensions = app.buttons["pageExtensions"].exists ? app.buttons["pageExtensions"] : app.buttons["Extensions"]
        XCTAssertTrue(extensions.waitForExistence(timeout: 5))
        extensions.tap()
        sleep(1)
        shot("73-extension-in-menu")
        XCTAssertTrue(app.buttons["Crescent Marker"].waitForExistence(timeout: 5) || app.menuItems["Crescent Marker"].exists, "The extension's action is in the menu")
    }

    /// The phone connects only through the Crescent account (owner, 2026-12-02): signed out, the Sync screen asks to sign in, and there is no pairing screen,
    /// QR code or typed code to be found.
    func testSyncScreenSignedOutOffersSignInAndNoPairingCode() throws {
        launch()
        openSettings()
        let row = app.descendants(matching: .any)["row-sync"]
        // The list is lazy and the row sits near its end (below the Crescent account): scroll until it is there.
        XCTAssertTrue(app.descendants(matching: .any)["row-account"].firstMatch.waitForExistence(timeout: 5))
        for _ in 0..<4 where !row.exists || !row.isHittable { app.swipeUp() }
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        row.tap()
        XCTAssertTrue(app.staticTexts["outboxCount"].waitForExistence(timeout: 5) || app.descendants(matching: .any)["outboxCount"].exists)
        XCTAssertTrue(app.descendants(matching: .any)["syncSignIn"].firstMatch.waitForExistence(timeout: 5), "signed out: asked to sign in")
        XCTAssertTrue(app.navigationBars["Sync with Computer"].exists)
        for gone in ["pairWithDesktop", "pairingCodeField", "pairButton", "disconnect"] {
            XCTAssertFalse(app.descendants(matching: .any)[gone].firstMatch.exists, "\(gone) is not on the screen")
        }
        shot("80-sync-screen-signed-out")
        app.buttons["syncSignInButton"].tap()
        XCTAssertTrue(app.buttons["accountSignIn"].waitForExistence(timeout: 5), "Sign In opens the account screen's sign-in")
        shot("81-sync-sign-in")
    }

    private func openSyncScreen() {
        openSettings()
        let row = app.descendants(matching: .any)["row-sync"]
        XCTAssertTrue(app.descendants(matching: .any)["row-account"].firstMatch.waitForExistence(timeout: 5))
        for _ in 0..<4 where !row.exists || !row.isHittable { app.swipeUp() }
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        row.tap()
        XCTAssertTrue(app.descendants(matching: .any)["outboxCount"].waitForExistence(timeout: 5))
    }

    /// The Device name row: it starts on the default (the phone's model), takes a name the person types (trimmed, at most 40 characters), keeps it, and
    /// an empty field puts the default back.
    func testDeviceNameRowTakesAndKeepsAName() throws {
        launch(extra: ["-uitest-store-demo"])
        openSyncScreen()
        func field() -> XCUIElement { app.textFields["deviceNameField"] }
        XCTAssertTrue(field().waitForExistence(timeout: 5), "the Device name row is on the Sync screen")
        XCTAssertTrue(app.staticTexts["Device name"].exists)
        let placeholder = try XCTUnwrap(field().placeholderValue, "the default name is shown while the field is empty")
        XCTAssertFalse(placeholder.isEmpty)
        /// Taps the field until it has the keyboard focus (a Simulator with a hardware keyboard shows no keyboard to wait for).
        func focus() {
            for _ in 0..<3 {
                field().tap()
                let focused = NSPredicate(format: "hasKeyboardFocus == true")
                if XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: focused, object: field())], timeout: 3) == .completed { return }
            }
            XCTFail("the Device name field takes the keyboard focus")
        }
        func clear() {
            guard let text = field().value as? String, text != placeholder, !text.isEmpty else { return }
            sleep(1)                                   // (the screen has finished sliding in)
            focus()
            field().coordinate(withNormalizedOffset: CGVector(dx: 0.99, dy: 0.5)).tap()          // the cursor at the end, for the deletes
            field().typeText(String(repeating: XCUIKeyboardKey.delete.rawValue, count: text.count + 2))
        }
        clear()
        XCTAssertEqual(field().value as? String, placeholder, "empty: the default")
        shot("89-device-name-default")
        // typed with spaces around it and well past the limit
        focus()
        field().typeText("  Demo iPhone " + String(repeating: "z", count: 60))
        let kept = try XCTUnwrap(field().value as? String)
        XCTAssertTrue(kept.hasPrefix("  Demo iPhone zzz"), "the spaces inside what is typed are kept while typing")
        XCTAssertEqual(kept.count, 40, "cut at 40 characters")
        field().typeText("\n")
        let stored = try XCTUnwrap(field().value as? String)
        XCTAssertEqual(stored, "Demo iPhone " + String(repeating: "z", count: 26), "trimmed and cut once typing is done")
        shot("90-device-name")
        // away and back: the stored name is what the row shows
        app.navigationBars.buttons.element(boundBy: 0).tap()
        XCTAssertTrue(app.descendants(matching: .any)["row-sync"].waitForExistence(timeout: 5))
        app.descendants(matching: .any)["row-sync"].tap()
        XCTAssertTrue(field().waitForExistence(timeout: 5))
        XCTAssertEqual(field().value as? String, stored, "kept")
        clear()
        XCTAssertEqual(field().value as? String, placeholder, "empty restores the default")
    }

    /// One Hub per account (owner, 2026-12-06): a phone signed in to an account that has a Hub cannot disconnect from it; it can only sign out.
    func testASignedInPhoneOnItsAccountsHubHasNoDisconnect() throws {
        launch(extra: ["-uitest-sync-scenario", "hub"])
        openSyncScreen()
        XCTAssertTrue(app.descendants(matching: .any)["linkSynced"].firstMatch.waitForExistence(timeout: 5), "connected")
        XCTAssertTrue(app.buttons["syncNow"].exists)
        for gone in ["disconnect", "disconnectConfirm", "syncRetryDisconnect", "syncConnect", "syncCancelPairing"] {
            XCTAssertFalse(app.descendants(matching: .any)[gone].firstMatch.exists, "\(gone) is not on the screen")
        }
        shot("90-sync-signed-in-no-disconnect")
    }

    /// A phone paired without an account (an older version's code) and not signed in still has Disconnect, with its confirmation.
    func testAPhoneWithoutAnAccountStillHasDisconnect() throws {
        launch(extra: ["-uitest-sync-scenario", "legacy"])
        openSyncScreen()
        let disconnect = app.buttons["disconnect"]
        for _ in 0..<3 where !disconnect.exists { app.swipeUp() }
        XCTAssertTrue(disconnect.waitForExistence(timeout: 5), "paired by a code, signed out: Disconnect stays")
        shot("91-sync-no-account-disconnect")
        disconnect.tap()
        XCTAssertTrue(app.buttons["disconnectConfirm"].firstMatch.waitForExistence(timeout: 5))
        shot("92-sync-no-account-disconnect-confirm")
    }

    /// The computer removed the phone while it was signed in: it is signed out, says so, and has no Disconnect or Reconnect.
    func testAPhoneItsComputerRemovedIsSignedOutAndSaysSo() throws {
        launch(extra: ["-uitest-sync-scenario", "removed"])
        openSyncScreen()
        XCTAssertTrue(app.descendants(matching: .any)["syncSignedOutByComputer"].firstMatch.waitForExistence(timeout: 10), "told in plain words")
        XCTAssertTrue(app.staticTexts["Your computer signed this phone out"].exists)
        XCTAssertTrue(app.staticTexts["Everything on this phone stays here. Sign in again to rejoin your computer."].exists)
        XCTAssertTrue(app.buttons["syncSignInButton"].exists, "signed out: Sign In is the way back")
        for gone in ["disconnect", "syncReconnect", "syncRetryDisconnect"] {
            XCTAssertFalse(app.descendants(matching: .any)[gone].firstMatch.exists, "\(gone) is not on the screen")
        }
        shot("93-sync-removed-signed-out")
    }

    /// Signed out of the account whose Hub it is on: the pairing waits and the screen asks to sign in.
    func testAPhoneSignedOutOfItsAccountsHubAsksToSignIn() throws {
        launch(extra: ["-uitest-sync-scenario", "hub-signed-out"])
        openSyncScreen()
        XCTAssertTrue(app.descendants(matching: .any)["syncSignedOut"].firstMatch.waitForExistence(timeout: 5))
        XCTAssertFalse(app.buttons["syncNow"].exists, "it does not sync")
        XCTAssertFalse(app.descendants(matching: .any)["disconnect"].firstMatch.exists)
        shot("94-sync-signed-out-of-hub")
    }

    func testSwipeTheBarToMoveBetweenTabs() throws {
        launch(seed: 3)
        waitForHost()
        let before = app.buttons["pageMenuButton"].value as? String
        let bar = app.otherElements["bottomBar"]
        bar.swipeRight()
        sleep(1)
        shot("40-after-bar-swipe")
        bar.swipeLeft()
        sleep(1)
        XCTAssertTrue(app.otherElements["browserRoot"].exists)
        XCTAssertEqual(app.buttons["pageMenuButton"].value as? String, before, "a swipe each way comes back to the same tab")
    }

    func testTwentyFiveTabsSurviveRelaunch() throws {
        launch(seed: 25)
        XCTAssertTrue(app.buttons["tabsButton"].waitForExistence(timeout: 5))
        XCTAssertEqual(tabCount(), "25 tabs")
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["tabSwitcher"].waitForExistence(timeout: 5))
        shot("50-twenty-five-tabs")
        app.buttons["switcherNewTab"].tap()            // switch to another tab through the search sheet's suggestions
        let field = app.textFields["addressField"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.typeText("Page 24")
        let suggestion = app.buttons["suggestion-Page 24"]
        XCTAssertTrue(suggestion.waitForExistence(timeout: 5))
        suggestion.tap()
        XCTAssertTrue(app.descendants(matching: .any)["tabSwitcher"].waitForNonExistence(timeout: 5),
                      "choosing a tab from a search opened in the switcher closes both")
        XCTAssertTrue(app.webViews.staticTexts["Page 24"].waitForExistence(timeout: 20))
        sleep(2)                                       // let the page load and state save
        app.terminate()
        launch(reset: false)
        XCTAssertEqual(tabCount(), "25 tabs", "All 25 tabs persisted across relaunch")
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.descendants(matching: .any)["tabSwitcher"].waitForExistence(timeout: 5))
        shot("51-after-relaunch")
    }
}

extension XCUIElement {
    func clearAndType(_ text: String) {
        tap()
        if let existing = value as? String, !existing.isEmpty, existing != "Search…", existing != "Search or enter address" {
            typeText(String(repeating: XCUIKeyboardKey.delete.rawValue, count: existing.count))
        }
        typeText(text)
    }
}

/// iPad layouts. Run with SIM="Crescent iPad".
final class CrescentPadUITests: XCTestCase {
    func testSidebarStaysOpenAndSplitShowsTwoPages() throws {
        let app = XCUIApplication()
        try XCTSkipUnless(UIDevice.current.userInterfaceIdiom == .pad, "iPad only")
        // On its side: the sidebar and two panes of at least 300 pt each fit (upright, the page area is narrower than that, and a split shows its focused pane alone).
        XCUIDevice.shared.orientation = .landscapeLeft
        sleep(2)
        app.launchArguments = ["-uitest-reset", "-uitest-seed", "4", "-uitest-split"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        XCTAssertTrue(app.buttons["tab-Page 3"].waitForExistence(timeout: 5), "The sidebar is a fixed column on iPad")
        sleep(4)
        let dir = CrescentUITests.shotsDirectory
        try? FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
        try? XCUIScreen.main.screenshot().pngRepresentation.write(to: URL(fileURLWithPath: "\(dir)/60-ipad-split.png"))
        XCTAssertTrue(app.webViews.staticTexts["Page 4"].waitForExistence(timeout: 15), "First pane renders")
        XCTAssertTrue(app.webViews.staticTexts["Page 3"].waitForExistence(timeout: 15), "Second pane renders beside it")
        try? XCUIScreen.main.screenshot().pngRepresentation.write(to: URL(fileURLWithPath: "\(dir)/60-ipad-split.png"))
        // turned upright, the page area is under 600 pt: the split shows only the focused pane instead of two panes narrower than a phone
        XCUIDevice.shared.orientation = .portrait
        sleep(3)
        let width = app.windows.firstMatch.frame.width
        if width - 320 < 600 {
            sleep(2)
            let showing = ["Page 4", "Page 3"].filter { app.webViews.staticTexts[$0].exists }
            XCTAssertEqual(showing.count, 1, "one pane, the focused one (\(width) pt wide): \(showing)")
        }
        XCUIDevice.shared.orientation = .landscapeLeft
    }

    /// On a wide window (the iPad, the unfolded Duo) the column shows the Space (the ring round its icon), so the toggle in the column keeps the sidebar symbol; once the column is
    /// away nothing shows the Space, so the sidebar button on the bar wears its icon. No second Space button either way (owner, 2026-12-01).
    func testTheSidebarToggleKeepsItsSymbolAndTheBarsSidebarButtonWearsTheSpaceIconOnceItIsAway() throws {
        try XCTSkipUnless(UIDevice.current.userInterfaceIdiom == .pad, "iPad only")
        let app = XCUIApplication()
        app.launchArguments = ["-uitest-reset", "-uitest-store-demo"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        sleep(4)
        func shot(_ name: String) {
            let dir = CrescentUITests.shotsDirectory
            try? FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
            try? XCUIScreen.main.screenshot().pngRepresentation.write(to: URL(fileURLWithPath: "\(dir)/\(name).png"))
        }
        let toggle = app.buttons["hideSidebar"]
        XCTAssertTrue(toggle.waitForExistence(timeout: 10), "the column's footer has the toggle")
        XCTAssertTrue((toggle.value as? String ?? "").isEmpty, "it keeps the sidebar symbol: the column already says the Space")
        XCTAssertFalse(app.buttons["spaceMarkButton"].exists, "and there is no second Space button on the bar")
        shot("space-mark-ipad")
        toggle.tap()
        XCTAssertTrue(toggle.waitForNonExistence(timeout: 5), "it still puts the sidebar away")
        let show = app.buttons["sidebarButton"]
        XCTAssertTrue(show.waitForExistence(timeout: 5), "the bar has the way back")
        XCTAssertFalse((show.value as? String ?? "").isEmpty, "and with the column away it wears the Space's icon: \(String(describing: show.value))")
        XCTAssertFalse(app.buttons["spaceMarkButton"].exists)
        shot("space-mark-ipad-hidden")
    }

    /// ⌘⌥N, the New Window command (the key a person presses, which calls the same `activateSceneSession` a menu does), opens a second window of the app. The app counts its
    /// windows on its readout (`-uitest-layout-badge`), so that a window that never opened cannot pass for one that did; the new one opens on a page of its own, and the first
    /// keeps its page.
    func testTheNewWindowShortcutOpensASecondWindowAndTheFirstKeepsItsPage() throws {
        try XCTSkipUnless(UIDevice.current.userInterfaceIdiom == .pad, "iPad only")
        let app = XCUIApplication()
        app.launchArguments = ["-uitest-reset", "-uitest-seed", "2", "-uitest-layout-badge"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        XCTAssertTrue(app.staticTexts["This is page 2 of the Crescent test server."].waitForExistence(timeout: 20), "First window shows its page")
        let badges = app.staticTexts.matching(identifier: "layoutBadge")
        func labels() -> [String] { badges.allElementsBoundByIndex.map(\.label) }
        XCTAssertTrue(badges.firstMatch.waitForExistence(timeout: 10))
        let started = Date()
        while !labels().contains(where: { $0.contains("windows 1") }), Date().timeIntervalSince(started) < 10 { usleep(300_000) }
        XCTAssertTrue(labels().contains { $0.contains("windows 1") }, "one window before the shortcut: \(labels())")
        try XCTSkipIf(labels().contains { $0.contains("several allowed: no") }, "this device does not allow a second window")
        app.typeKey("n", modifierFlags: [.command, .option])
        let waited = Date()
        while !labels().contains(where: { $0.contains("windows 2") }), Date().timeIntervalSince(waited) < 20 { usleep(300_000) }
        let after = labels()
        let dir = CrescentUITests.shotsDirectory
        try? FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
        try? XCUIScreen.main.screenshot().pngRepresentation.write(to: URL(fileURLWithPath: "\(dir)/61-ipad-two-windows.png"))
        XCTAssertTrue(after.contains { $0.contains("windows 2") }, "the app has a second window after the shortcut: \(after)")
        XCTAssertFalse(after.contains { $0.contains("windows 3") }, "and only one more: \(after)")
        // the new window opened with nothing to restore, not on the first window's page (a page is never in two windows at once), and the first still has it. The window
        // in front hides the other, so each readout says which tab every window shows, in the order they opened.
        let shown = after.compactMap { label -> [String]? in
            guard let range = label.range(of: #"shown \[([^\]]*)\]"#, options: .regularExpression) else { return nil }
            return label[range].dropFirst("shown [".count).dropLast().components(separatedBy: ", ")
        }
        XCTAssertTrue(shown.contains { $0.count == 2 && $0[0] == "2/2" && $0[1] == "0/2" }, "the first window still shows its page (tab 2 of 2) and the new one shows none: \(after)")
    }
}
