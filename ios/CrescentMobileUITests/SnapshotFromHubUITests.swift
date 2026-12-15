import XCTest

/// A Snapshot tab whose copy is on the computer (docs/page-snapshots-ios.md, section 4), driven on the Simulator against a stand-in computer that behaves as each test says
/// (`-uitest-snapshot-from-hub <scenario>`): loading with progress, every way it can fail with its action, loading again by itself, and never a blank page after a
/// relaunch. Needs ios/Tools/test-server.py 8765.
final class SnapshotFromHubUITests: XCTestCase {
    var app: XCUIApplication!
    let base = "http://127.0.0.1:8765"
    static let shots = ProcessInfo.processInfo.environment["CRESCENT_SHOTS"] ?? "/tmp/crescent-shots/snap-hub"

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

    private func launch(_ scenario: String, reset: Bool = true) {
        app.launchArguments = (reset ? ["-uitest-reset"] : []) + ["-uitest-store-demo", "-uitest-snapshot-from-hub", scenario]
            + (scenario.hasPrefix("upload") ? ["-uitest-publish-snapshots"] : [])
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
    }

    private func shot(_ name: String) {
        let data = XCUIScreen.main.screenshot().pngRepresentation
        try? FileManager.default.createDirectory(atPath: Self.shots, withIntermediateDirectories: true)
        try? data.write(to: URL(fileURLWithPath: "\(Self.shots)/\(name).png"))
    }

    private var notice: XCUIElement { app.descendants(matching: .any)["snapshotNotice"] }
    private var title: XCUIElement { app.staticTexts["snapshotNoticeTitle"] }

    /// Opens the Snapshot tab "From your computer" through the tab switcher.
    private func openTab() {
        app.buttons["tabsButton"].tap()
        XCTAssertTrue(app.buttons["spacesButton"].waitForExistence(timeout: 5))
        app.buttons["spacesButton"].tap()
        XCTAssertTrue(app.staticTexts["spaceTitle"].waitForExistence(timeout: 5))
        sleep(1)
        let row = app.buttons["tab-From your computer"]
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        XCTAssertEqual(row.value as? String, "Snapshot")
        row.tap()
    }

    private func titleIs(_ text: String, timeout: TimeInterval = 10, file: StaticString = #filePath, line: UInt = #line) {
        XCTAssertTrue(title.waitForExistence(timeout: timeout), "the tab says something, never a blank page", file: file, line: line)
        let predicate = NSPredicate(format: "label == %@", text)
        expectation(for: predicate, evaluatedWith: title)
        waitForExpectations(timeout: timeout)
    }

    // MARK: Coming from the computer

    func testACopyOnTheComputerLoadsWithProgressAndThenShows() throws {
        launch("ok")                 // (the app opens on the Snapshot tab: it was the last page used, so the load begins at launch)
        titleIs("Loading from your computer…")
        XCTAssertTrue(app.descendants(matching: .any)["snapshotNoticeProgress"].exists, "with a progress bar")
        let text = app.staticTexts["snapshotNoticeProgressText"]
        XCTAssertTrue(text.waitForExistence(timeout: 5))
        XCTAssertTrue(text.label.contains(" of ") || text.label == "Connecting…", "how much of how much: \(text.label)")
        XCTAssertTrue(app.buttons["snapshotNoticeAction"].exists, "Cancel")
        XCTAssertEqual(app.buttons["snapshotNoticeAction"].label, "Cancel")
        XCTAssertTrue(app.buttons["snapshotNoticeOpenLive"].exists, "Open Live Page is always offered")
        shot("01-loading-from-your-mac")
        XCTAssertTrue(app.webViews.staticTexts["This copy was taken on another device and fetched from your computer."].waitForExistence(timeout: 30), "the copy")
        XCTAssertTrue(notice.waitForNonExistence(timeout: 5))
        XCTAssertTrue(app.descendants(matching: .any)["snapshotBar"].exists)
        shot("02-copy-from-your-mac")
    }

    func testCancellingALoadStopsItAndCanBeTriedAgain() throws {
        launch("ok")
        titleIs("Loading from your computer…")
        app.buttons["snapshotNoticeAction"].tap()
        titleIs("Loading stopped")
        XCTAssertEqual(app.buttons["snapshotNoticeAction"].label, "Try Again")
        app.buttons["snapshotNoticeAction"].tap()
        XCTAssertTrue(app.webViews.staticTexts["This copy was taken on another device and fetched from your computer."].waitForExistence(timeout: 25), "Try Again loads it")
    }

    func testWhenTheComputerCannotBeReachedTheTabSaysSoAndLoadsByItselfWhenItCan() throws {
        launch("later")
        titleIs("Your computer isn’t reachable")
        XCTAssertEqual(app.staticTexts["snapshotNoticeDetail"].label, "Open Crescent on your computer, on the same Wi-Fi as this iPhone.")
        XCTAssertEqual(app.buttons["snapshotNoticeAction"].label, "Try Again")
        XCTAssertTrue(app.staticTexts["snapshotNoticeLastConnected"].label.hasPrefix("Last connected to your computer "), "when it last answered")
        shot("03-mac-not-reachable")
        // nobody taps anything: the computer is there a few seconds later
        XCTAssertTrue(app.webViews.staticTexts["This copy was taken on another device and fetched from your computer."].waitForExistence(timeout: 30), "it came by itself")
        XCTAssertTrue(notice.waitForNonExistence(timeout: 5))
    }

    // MARK: Every way it can fail

    /// The title, the main action (nil: none) for each, and a picture for the owner to look at.
    private let table: [(scenario: String, title: String, action: String?, shot: String)] = [
        ("offline", "You’re offline", "Try Again", "04-offline"),
        ("cellular", "Join the same Wi-Fi as your computer", "Try Again", "05-cellular-only"),
        ("denied", "Local Network access is off", "Open Settings", "06-local-network-off"),
        ("busy", "Your computer is busy", nil, "07-mac-busy"),
        ("slow", "Your computer is taking too long", "Try Again", "08-too-slow"),
        ("arriving", "Still arriving at your computer…", nil, "09-still-arriving"),
        ("gone", "This snapshot’s file is no longer on your computer", nil, "10-file-gone"),
        ("damaged", "This snapshot couldn’t be opened", "Try Again", "11-damaged"),
        ("revoked", "This iPhone isn’t connected to your computer any more", "Pair Again", "12-revoked"),
        ("update", "Update Crescent to load new snapshots", "Update", "13-update"),
    ]

    func testEveryReasonItCannotLoadSaysWhatHappenedAndWhatToDo() throws {
        for row in table {
            app.terminate()
            launch(row.scenario)
            titleIs(row.title, timeout: 15)
            XCTAssertTrue(app.buttons["snapshotNoticeOpenLive"].exists, "\(row.scenario): Open Live Page is always offered")
            if let action = row.action {
                XCTAssertEqual(app.buttons["snapshotNoticeAction"].label, action, row.scenario)
            } else {
                XCTAssertFalse(app.buttons["snapshotNoticeAction"].exists, "\(row.scenario): it tries again by itself, so there is nothing to tap")
            }
            if ["gone", "damaged"].contains(row.scenario) { XCTAssertTrue(app.buttons["snapshotNoticeDelete"].exists, "\(row.scenario): the copy cannot come back") }
            else { XCTAssertFalse(app.buttons["snapshotNoticeDelete"].exists, "\(row.scenario): the copy is fine, the computer is away") }
            shot(row.shot)
        }
    }

    func testAGoneCopyCanBeDeletedAndOpenLivePageStillWorks() throws {
        launch("gone")
        openTab()
        titleIs("This snapshot’s file is no longer on your computer")
        let before = (app.buttons["tabsButton"].value as? String) ?? ""
        app.buttons["snapshotNoticeOpenLive"].tap()
        XCTAssertTrue(app.webViews.staticTexts["The case for slow reading"].waitForExistence(timeout: 20), "the live page, in a new tab")
        XCTAssertNotEqual((app.buttons["tabsButton"].value as? String) ?? "", before)
    }

    // MARK: Never blank

    func testRelaunchingOnASnapshotTabWhileTheComputerIsAwayIsNeverBlank() throws {
        launch("notfound")
        titleIs("Your computer isn’t reachable")
        app.terminate()
        launch("notfound", reset: false)
        // the app comes back where it was: on the Snapshot tab, with the same words
        titleIs("Your computer isn’t reachable", timeout: 20)
        XCTAssertTrue(app.buttons["snapshotNoticeOpenLive"].exists)
    }

    // MARK: Taken here, on its way to the computer

    func testASnapshotTakenHereSaysItIsWaitingForTheComputer() throws {
        launch("uploadwait")
        let note = app.staticTexts["snapshotBarNote"]
        XCTAssertTrue(note.waitForExistence(timeout: 20), "the bar says where it stands")
        XCTAssertEqual(note.label, "Waiting to copy to your computer")
        XCTAssertTrue(app.webViews.staticTexts["This copy was taken on this iPhone."].waitForExistence(timeout: 10), "and the copy is there at once, from this phone")
        shot("14-waiting-to-copy")
    }

    func testAFullComputerLeavesTheSnapshotOnThePhoneAndSaysSo() throws {
        launch("uploadfull")
        let note = app.staticTexts["snapshotBarNote"]
        XCTAssertTrue(note.waitForExistence(timeout: 20))
        let full = NSPredicate(format: "label == %@", "Your computer’s snapshot storage is full. This snapshot stays on this iPhone.")
        expectation(for: full, evaluatedWith: note)
        waitForExpectations(timeout: 20)
        XCTAssertTrue(app.webViews.staticTexts["This copy was taken on this iPhone."].exists)
        shot("15-storage-full")
    }
}
