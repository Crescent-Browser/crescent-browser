import XCTest

/// The screens for a Crescent Cloud plan that ends and for a library that moved, in light and dark and with the largest text, and the ways out of a
/// connection that cannot go on. The accounts service is a stand-in inside the app (`-uitest-sync-scenario`): nothing reaches a network. Pictures go to
/// CRESCENT_SHOTS.
final class PlanEndUITests: XCTestCase {
    private var app: XCUIApplication!
    private static let shotsDirectory = ProcessInfo.processInfo.environment["CRESCENT_SHOTS"] ?? "/tmp/crescent-shots/ui"
    private static let largestText = ["-UIPreferredContentSizeCategoryName", "UICTContentSizeCategoryAccessibilityXXXL"]

    override func setUpWithError() throws {
        continueAfterFailure = false
        XCUIDevice.shared.appearance = .light
        app = XCUIApplication()
    }

    override func tearDown() { XCUIDevice.shared.appearance = .light }

    private func element(_ identifier: String) -> XCUIElement { app.descendants(matching: .any)[identifier].firstMatch }

    /// Starts the app in one scenario. A plan that stopped sync takes the screen at once, and the browser behind it is not there to be found.
    private func launch(_ scenario: String, extra: [String] = []) {
        app.terminate()
        app.launchArguments = ["-uitest-reset", "-uitest-sync-scenario", scenario] + extra
        app.launch()
        let blocks = scenario == "cloud-end-ended" || scenario == "cloud-end-deleted"
        XCTAssertTrue((blocks ? app.buttons["planKeepBrowsing"] : app.otherElements["browserRoot"]).waitForExistence(timeout: 30))
    }

    /// Puts the blocking screen away, when the scenario has one.
    private func keepBrowsing() {
        let button = app.buttons["planKeepBrowsing"]
        XCTAssertTrue(button.waitForExistence(timeout: 15))
        button.tap()
        XCTAssertTrue(button.waitForNonExistence(timeout: 10))
    }

    /// Scrolls until `target` can be tapped: with the largest text most rows start below the screen.
    private func reveal(_ target: XCUIElement, swipes: Int = 12) {
        for _ in 0..<swipes where !target.exists || !target.isHittable { app.swipeUp() }
    }

    private func openSync() {
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.buttons["openSettings"].waitForExistence(timeout: 5))
        app.buttons["openSettings"].tap()
        XCTAssertTrue(element("row-account").waitForExistence(timeout: 5))
        let row = element("row-sync")
        reveal(row)
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        row.tap()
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

    private func bothAppearances(_ name: String) {
        Thread.sleep(forTimeInterval: 0.6)
        shot(name + "-light")
        XCUIDevice.shared.appearance = .dark
        Thread.sleep(forTimeInterval: 1)
        shot(name + "-dark")
        XCUIDevice.shared.appearance = .light
        Thread.sleep(forTimeInterval: 0.5)
    }

    private static let syncStates: [(scenario: String, status: String, banner: String?, blocks: Bool)] = [
        ("cloud-end-planned", "cloudSynced", "planPlanned", false),
        ("cloud-end-no-target", "cloudSynced", "planPlanned", false),
        ("cloud-end-moving", "cloudSynced", "planMoving", false),
        ("cloud-end-short", "cloudSynced", "planShort", false),
        ("cloud-end-ended", "cloudEnded", nil, true),
        ("cloud-end-deleted", "cloudDeleted", nil, true),
        ("cloud-moved", "cloudMoved", nil, false),
        ("cloud-held", "cloudHeld", nil, false),
        ("hub-seeking", "syncSeeking", nil, false),
        ("hub-moved", "syncMoved", nil, false),
        ("hub-end-moved", "syncThrough", nil, false),
        ("hub-end-returning", "syncReturning", nil, false),
    ]

    func testTheSyncScreenSaysWhereThePlanAndTheLibraryStand() {
        for state in Self.syncStates {
            launch(state.scenario)
            if state.blocks { keepBrowsing() }
            openSync()
            if let banner = state.banner { XCTAssertTrue(element(banner).waitForExistence(timeout: 15), "\(state.scenario): \(banner)") }
            XCTAssertTrue(element(state.status).waitForExistence(timeout: 30), "\(state.scenario) shows \(state.status)")
            if state.blocks { XCTAssertFalse(element("syncFooter").exists, "\(state.scenario): nothing waits for Crescent Cloud") }
            bothAppearances("sync-" + state.scenario)
        }
    }

    func testTheSyncScreenWithTheLargestText() {
        for state in Self.syncStates where state.scenario != "cloud-end-no-target" {
            launch(state.scenario, extra: Self.largestText)
            if state.blocks { keepBrowsing() }
            openSync()
            let status = element(state.status)
            if let banner = state.banner { XCTAssertTrue(element(banner).waitForExistence(timeout: 15), "\(state.scenario): \(banner)") }
            shot("sync-\(state.scenario)-largest-top")
            reveal(status)
            XCTAssertTrue(status.waitForExistence(timeout: 30), "\(state.scenario) shows \(state.status)")
            app.swipeUp()
            shot("sync-\(state.scenario)-largest")
        }
    }

    func testAPlanThatIsOverTakesTheScreenOnceAndThePersonCanKeepBrowsing() {
        for (scenario, notice) in [("cloud-end-ended", "planEnded"), ("cloud-end-deleted", "planDeleted")] {
            launch(scenario)
            XCTAssertTrue(app.buttons["planKeepBrowsing"].waitForExistence(timeout: 15), scenario)
            XCTAssertTrue(element(notice).exists, scenario)
            bothAppearances("blocked-" + scenario)
            keepBrowsing()
            XCTAssertTrue(app.buttons["tabsButton"].isHittable, "browsing needs no sync")
            XCUIDevice.shared.press(.home)
            app.activate()
            XCTAssertFalse(app.buttons["planKeepBrowsing"].waitForExistence(timeout: 4), "once in a run of the app")

            launch(scenario, extra: Self.largestText)
            XCTAssertTrue(app.buttons["planKeepBrowsing"].waitForExistence(timeout: 15), scenario)
            XCTAssertTrue(app.buttons["planKeepBrowsing"].isHittable, "the way on stays on screen at any text size")
            shot("blocked-\(scenario)-largest")
            app.swipeUp()
            shot("blocked-\(scenario)-largest-scrolled")
        }
    }

    func testAPlanThatStillRunsBlocksNothing() {
        launch("cloud-end-planned")
        XCTAssertFalse(app.buttons["planKeepBrowsing"].waitForExistence(timeout: 4))
    }

    func testTheBannerStandsInTheSpacesSheet() throws {
        try XCTSkipIf(UIDevice.current.userInterfaceIdiom == .pad, "the phone's Spaces sheet")
        for (scenario, banner) in [("cloud-end-planned", "planPlanned"), ("cloud-end-short", "planShort"), ("cloud-end-ended", "planEnded")] {
            for largest in [false, true] {
                launch(scenario, extra: largest ? Self.largestText : [])
                if banner == "planEnded" { keepBrowsing() }
                app.buttons["tabsButton"].tap()
                XCTAssertTrue(app.buttons["spacesButton"].waitForExistence(timeout: 8))
                app.buttons["spacesButton"].tap()
                XCTAssertTrue(element(banner).waitForExistence(timeout: 10), "\(scenario): \(banner)")
                if largest { shot("spaces-\(scenario)-largest") } else { bothAppearances("spaces-" + scenario) }
            }
        }
    }

    func testTheBannerStandsInTheSidebarOfAWideWindow() throws {
        try XCTSkipUnless(UIDevice.current.userInterfaceIdiom == .pad, "the iPad's sidebar")
        launch("cloud-end-planned")
        XCTAssertTrue(element("planPlanned").waitForExistence(timeout: 15))
        bothAppearances("sidebar-cloud-end-planned")
        launch("cloud-end-ended")
        XCTAssertTrue(app.buttons["planKeepBrowsing"].waitForExistence(timeout: 15))
        bothAppearances("sidebar-blocked-cloud-end-ended")
        keepBrowsing()
        XCTAssertTrue(element("planEnded").waitForExistence(timeout: 10))
        bothAppearances("sidebar-cloud-end-ended")
    }

    func testTheLibraryIsRemovedFromThisIPhoneAfterSayingWhatStays() {
        for largest in [false, true] {
            launch("cloud-synced", extra: largest ? Self.largestText : [])
            openSync()
            let remove = app.buttons["removeLibrary"]
            reveal(remove)
            XCTAssertTrue(remove.waitForExistence(timeout: 5))
            if largest { shot("remove-row-largest") } else { bothAppearances("remove-row") }
            remove.tap()
            let message = app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "Nothing is deleted on Crescent Cloud.")).firstMatch
            XCTAssertTrue(message.waitForExistence(timeout: 5))
            if largest { shot("remove-confirm-largest") } else { bothAppearances("remove-confirm") }
            app.buttons["removeLibraryConfirm"].firstMatch.tap()          // (the dialog holds it twice)
            let signedOut = element("syncSignIn")
            for _ in 0..<12 where !signedOut.exists || !signedOut.isHittable { app.swipeDown() }
            XCTAssertTrue(signedOut.waitForExistence(timeout: 15), "signed out, with no library")
            XCTAssertFalse(app.buttons["removeLibrary"].exists)
            if largest { shot("removed-largest") } else { bothAppearances("removed") }
        }
    }

    func testAHeldPairingCanBeDisconnected() {
        for largest in [false, true] {
            launch("cloud-held", extra: largest ? Self.largestText : [])
            openSync()
            let disconnect = app.buttons["disconnect"]
            reveal(disconnect)
            XCTAssertTrue(disconnect.waitForExistence(timeout: 5))
            if largest { shot("disconnect-row-largest") } else { bothAppearances("disconnect-row") }
            disconnect.tap()
            let message = app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "sets up sync again")).firstMatch
            XCTAssertTrue(message.waitForExistence(timeout: 5))
            if largest { shot("disconnect-confirm-largest") } else { bothAppearances("disconnect-confirm") }
        }
    }

    func testTheWelcomeShowsCrescentCloudWithoutAPrice() {
        for largest in [false, true] {
            app.terminate()
            app.launchArguments = ["-uitest-reset", "-uitest-onboarding"] + (largest ? Self.largestText : [])
            app.launch()
            let next = element("onboardingNext")
            XCTAssertTrue(next.waitForExistence(timeout: 30))
            let cloud = app.buttons["syncRoute-cloud"]
            for _ in 0..<8 where !cloud.exists && next.exists { next.tap() }
            XCTAssertTrue(cloud.waitForExistence(timeout: 10))
            reveal(cloud, swipes: 4)
            cloud.tap()
            let tag = element("syncTag")
            XCTAssertTrue(tag.waitForExistence(timeout: 5))
            XCTAssertTrue(tag.label.contains("We host it"), tag.label)
            if largest {
                shot("welcome-cloud-largest")
                app.swipeUp()
                shot("welcome-cloud-largest-scrolled")
            } else { bothAppearances("welcome-cloud") }
        }
    }
}
