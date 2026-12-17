import XCTest

/// Sync through Crescent Cloud, state by state, in light and dark. The accounts service is a stand-in inside the app (`-uitest-sync-scenario cloud-…`):
/// nothing reaches a network. Pictures go to CRESCENT_SHOTS.
final class CloudSyncUITests: XCTestCase {
    private var app: XCUIApplication!
    private static let shotsDirectory = ProcessInfo.processInfo.environment["CRESCENT_SHOTS"] ?? "/tmp/crescent-shots/ui"

    override func setUpWithError() throws {
        continueAfterFailure = false
        XCUIDevice.shared.appearance = .light
        app = XCUIApplication()
    }

    override func tearDown() { XCUIDevice.shared.appearance = .light }

    private func element(_ identifier: String) -> XCUIElement { app.descendants(matching: .any)[identifier].firstMatch }

    private func launch(_ scenario: String, extra: [String] = []) {
        app.terminate()
        app.launchArguments = ["-uitest-reset", "-uitest-sync-scenario", scenario] + extra
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 30))
    }

    private func openSettings() {
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.buttons["openSettings"].waitForExistence(timeout: 5))
        app.buttons["openSettings"].tap()
        XCTAssertTrue(element("row-account").waitForExistence(timeout: 5))
    }

    private func open(_ row: String) {
        openSettings()
        let target = element(row)
        for _ in 0..<4 where !target.exists || !target.isHittable { app.swipeUp() }
        XCTAssertTrue(target.waitForExistence(timeout: 5), row)
        target.tap()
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
        shot(name + "-light")
        XCUIDevice.shared.appearance = .dark
        Thread.sleep(forTimeInterval: 1)
        shot(name + "-dark")
        XCUIDevice.shared.appearance = .light
        Thread.sleep(forTimeInterval: 0.5)
    }

    func testEveryStateOfSyncOnCrescentCloud() {
        let states = [
            ("cloud-waiting", "cloudWaiting"), ("cloud-joining", "cloudJoining"), ("cloud-expired", "cloudExpired"), ("cloud-closed", "cloudPlanEnded"),
            ("cloud-device-limit", "cloudDeviceLimit"), ("cloud-unverified", "cloudUnverified"), ("cloud-busy", "cloudBusy"),
            ("cloud-unreachable", "cloudUnreachable"), ("cloud-synced", "cloudSynced"), ("cloud-offline", "cloudOffline"),
            ("cloud-plan-ended", "cloudSyncPlanEnded"), ("cloud-storage-full", "cloudStorageFull"), ("cloud-moving", "cloudMoving"),
            ("cloud-moved", "cloudMoved"),
            ("cloud-removed", "cloudRemoved"), ("cloud-held", "cloudHeld"), ("cloud-other-account", "cloudOtherAccount"),
        ]
        for (scenario, shown) in states {
            launch(scenario)
            open("row-sync")
            XCTAssertTrue(element(shown).waitForExistence(timeout: 30), "\(scenario) shows \(shown)")
            XCTAssertFalse(element("disconnect").exists, "\(scenario): a phone on Crescent Cloud leaves by signing out")
            bothAppearances(scenario)
        }
    }

    func testTheCodeCanBeCancelledAndAskedForAgain() {
        launch("cloud-waiting")
        open("row-sync")
        XCTAssertTrue(element("cloudWaiting").waitForExistence(timeout: 30))
        let code = element("cloudCode").label
        XCTAssertNotNil(code.range(of: "^[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{4}$", options: .regularExpression), code)
        app.buttons["syncCancelJoin"].tap()
        XCTAssertTrue(element("cloudCancelled").waitForExistence(timeout: 5))
        XCTAssertFalse(element("cloudCode").exists)
        bothAppearances("cloud-cancelled")
        app.buttons["syncTryAgain"].tap()
        XCTAssertTrue(element("cloudWaiting").waitForExistence(timeout: 30))
        XCTAssertEqual(element("cloudCode").label, code, "the code is this iPhone's key's")
    }

    func testTheCodeFitsAtTheLargestTextSizes() {
        launch("cloud-waiting", extra: ["-UIPreferredContentSizeCategoryName", "UICTContentSizeCategoryAccessibilityXL"])
        open("row-sync")
        let code = element("cloudCode")
        XCTAssertTrue(element("cloudWaiting").waitForExistence(timeout: 30))
        for _ in 0..<3 where !code.exists || !code.isHittable { app.swipeUp() }
        XCTAssertTrue(code.exists)
        XCTAssertLessThanOrEqual(code.frame.maxX, app.frame.maxX)
        shot("cloud-waiting-large-text")
    }

    func testTheSettingsAndAccountScreensOfAPhoneOnCrescentCloud() {
        launch("cloud-synced")
        openSettings()
        bothAppearances("cloud-settings")
        element("row-account").tap()
        XCTAssertTrue(element("cloudSynced").waitForExistence(timeout: 10))
        bothAppearances("cloud-account")
    }
}
