import XCTest

/// First-launch sign-in, the phone linking itself to the computer on the same account, and account deletion, driven through the real app.
///
/// `testOnboardingCanBeSkipped` needs nothing else. The other two need a local accounts service and the desktop's dev Hub, which
/// `ios/Tools/account-signin-test.mjs` starts and passes in the environment:
/// - `CRESCENT_ACCOUNTS_ORIGIN`: the local accounts service (`http://127.0.0.1:8790`);
/// - `CRESCENT_APPROVER`: an endpoint of the script that approves the phone's pending sign-in as a person would on the page, as the
///   desktop's account (`?as=desktop`) or a second, new account (`?as=phone`);
/// - `CRESCENT_DESKTOP_EMAIL`: the desktop's account. The script plays the computer signed in to it: it answers the phone's link request
///   with a pairing code from `crescent_dev_hub --auto-approve`.
final class AccountUITests: XCTestCase {
    var app: XCUIApplication!
    static let shotsDirectory = ProcessInfo.processInfo.environment["CRESCENT_SHOTS"] ?? "/tmp/crescent-shots/account"
    let environment = ProcessInfo.processInfo.environment

    override func setUpWithError() throws {
        continueAfterFailure = false
        app = XCUIApplication()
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

    private func tap(_ id: String, timeout: TimeInterval = 10) {
        let button = app.buttons[id].firstMatch
        XCTAssertTrue(button.waitForExistence(timeout: timeout), "\(id) is missing")
        button.tap()
    }

    private func approver(_ path: String) throws -> [String: Any] {
        let base = try XCTUnwrap(environment["CRESCENT_APPROVER"])
        var answer: [String: Any] = [:]
        let done = DispatchSemaphore(value: 0)
        URLSession.shared.dataTask(with: URL(string: base + path)!) { data, _, _ in
            answer = (data.flatMap { try? JSONSerialization.jsonObject(with: $0) } as? [String: Any]) ?? [:]
            done.signal()
        }.resume()
        _ = done.wait(timeout: .now() + 20)
        return answer
    }

    /// The explainer cards come first; Skip goes to the sign-in page.
    private func skipIntro() {
        let skip = app.buttons["onboardingIntroSkip"]
        XCTAssertTrue(skip.waitForExistence(timeout: 15), "the onboarding starts with its cards")
        skip.tap()
    }

    private func openSettings() {
        app.buttons["tabsButton"].tap()
        let gear = app.buttons["openSettings"]
        XCTAssertTrue(gear.waitForExistence(timeout: 5))
        gear.tap()
    }

    /// The cards explain Crescent Browser one at a time: Next (or a swipe) moves on, and the last card leads to the sign-in page.
    func testTheOnboardingCardsLeadToSignIn() throws {
        app.launchArguments = ["-uitest-reset", "-uitest-onboarding"]
        app.launch()
        for index in 0..<4 {
            let card = app.descendants(matching: .any)["onboardingCard-\(index)"]
            XCTAssertTrue(card.waitForExistence(timeout: 10), "card \(index + 1)")
            sleep(1)
            shot("00-onboarding-card-\(index + 1)")
            if index == 1 { app.swipeLeft() } else { app.buttons["onboardingNext"].tap() }     // a swipe moves on too
        }
        XCTAssertTrue(app.buttons["onboardingSignIn"].waitForExistence(timeout: 10), "then the sign-in page")
        XCTAssertFalse(app.buttons["onboardingNext"].exists)
        sleep(1)
        shot("00-onboarding-sign-in")
    }

    /// The welcome moon turns by itself (here, with no gyroscope, it floats; on a phone it follows the tilt). It was drawn once and never moved: the app hosts
    /// its screens in UIKit, where `scenePhase` is not kept up to date, and the moon took that for "the app is not in front" (owner, 2026-12-01).
    func testTheWelcomeMoonMoves() throws {
        app.launchArguments = ["-uitest-reset", "-uitest-onboarding"]
        app.launch()
        XCTAssertTrue(app.descendants(matching: .any)["onboardingCard-0"].waitForExistence(timeout: 15))
        sleep(2)          // (the card has settled)
        let first = app.screenshot().pngRepresentation
        var moved = false
        for _ in 0..<6 where !moved {
            usleep(700_000)
            moved = app.screenshot().pngRepresentation != first
        }
        XCTAssertTrue(moved, "the moon floats: two pictures a few seconds apart differ")
    }

    /// The last card shows three ways to stay in step, one diagram each. A tap on a toggle shows its diagram; left alone, the diagrams follow each other from the
    /// left to the right (the selected toggle fills as a progress bar), and a tap starts the time again.
    func testTheSyncCardHasThreeTogglesWithADiagramEach() throws {
        app.launchArguments = ["-uitest-reset", "-uitest-onboarding"]
        app.launch()
        for _ in 0..<3 {
            XCTAssertTrue(app.buttons["onboardingNext"].waitForExistence(timeout: 15))
            app.buttons["onboardingNext"].tap()
            sleep(1)
        }
        let diagram = app.descendants(matching: .any)["syncDiagram"]
        XCTAssertTrue(diagram.waitForExistence(timeout: 10), "the last card has a diagram")
        let wifi = app.buttons["syncRoute-wifi"], vpn = app.buttons["syncRoute-vpn"], cloud = app.buttons["syncRoute-cloud"]
        XCTAssertTrue(wifi.exists && vpn.exists && cloud.exists, "three toggles")
        XCTAssertTrue(wifi.isSelected, "it begins with the first")
        XCTAssertEqual(diagram.value as? String, "wifi")
        let top = wifi.frame.minY
        shot("00-sync-1-wifi")
        // a tap shows that diagram
        vpn.tap()
        XCTAssertTrue(vpn.isSelected && !wifi.isSelected)
        XCTAssertEqual(app.descendants(matching: .any)["syncDiagram"].value as? String, "vpn")
        XCTAssertEqual(vpn.frame.minY, top, accuracy: 1, "the toggles stay where they are when the words below change")
        sleep(1)
        shot("00-sync-2-vpn")
        cloud.tap()
        XCTAssertEqual(app.descendants(matching: .any)["syncDiagram"].value as? String, "cloud")
        XCTAssertEqual(cloud.frame.minY, top, accuracy: 1, "nor for the longest words")
        XCTAssertTrue(app.staticTexts["syncTag"].label.contains("Paid"))
        sleep(1)
        shot("00-sync-3-cloud")
        // left alone, it moves on by itself: from the last back to the first (the time is a few seconds)
        let wrapped = NSPredicate(format: "isSelected == true")
        expectation(for: wrapped, evaluatedWith: wifi)
        waitForExpectations(timeout: 12)
        XCTAssertEqual(app.descendants(matching: .any)["syncDiagram"].value as? String, "wifi", "after the cloud, the first again")
        // a tap starts the time again: the toggle tapped stays selected beyond a moment ago
        vpn.tap()
        sleep(2)
        XCTAssertTrue(vpn.isSelected, "two seconds after a tap the toggle is still the one chosen")
        XCTAssertTrue(app.staticTexts["onboardingText-3"].label.contains("Tailscale"), "the words under it are its own")
    }

    func testOnboardingCanBeSkipped() throws {
        app.launchArguments = ["-uitest-reset", "-uitest-onboarding"]
        app.launch()
        skipIntro()
        XCTAssertTrue(app.buttons["onboardingSignIn"].waitForExistence(timeout: 15))
        shot("01-sign-in")
        XCTAssertTrue(app.buttons["onboardingSignIn"].exists)
        tap("onboardingSkip")
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 10))
        XCTAssertFalse(app.buttons["onboardingSignIn"].exists)
        // It shows once: a relaunch goes straight to the browser.
        app.terminate()
        app.launchArguments = ["-uitest-onboarding"]
        app.launch()
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 15))
        XCTAssertFalse(app.buttons["onboardingSignIn"].waitForExistence(timeout: 3), "onboarding is not shown again")
    }

    /// Someone who already uses Crescent on a computer signs in with the same account: the phone links itself to the computer and syncs.
    func testExistingUserSignsInAndThePhoneLinksByItself() throws {
        let origin = environment["CRESCENT_ACCOUNTS_ORIGIN"] ?? ""
        try XCTSkipIf(origin.isEmpty || environment["CRESCENT_APPROVER"] == nil, "needs ios/Tools/account-signin-test.mjs")
        app.launchArguments = ["-uitest-reset", "-uitest-onboarding", "-accounts-origin", origin]
        app.launch()
        skipIntro()
        XCTAssertTrue(app.buttons["onboardingSignIn"].waitForExistence(timeout: 15))
        shot("10-sign-in")
        tap("onboardingSignIn")
        sleep(3)
        shot("11-sign-in-page")
        let approved = try approver("/approve-pending?as=desktop")
        XCTAssertEqual((approved["approved"] as? [String])?.count, 1, "\(approved)")
        let desktopEmail = environment["CRESCENT_DESKTOP_EMAIL"] ?? ""
        XCTAssertTrue(app.staticTexts[desktopEmail].firstMatch.waitForExistence(timeout: 30), "signed in as the desktop's account: the page closed by itself")
        XCTAssertTrue(app.descendants(matching: .any)["linkSynced"].firstMatch.waitForExistence(timeout: 60),
                      "the phone linked itself to the computer on the same account and paired")
        shot("12-synced")
        tap("onboardingFinish")
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 10))

        openSettings()
        let row = app.buttons["row-account"].firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 10))
        row.tap()
        XCTAssertTrue(app.staticTexts["accountEmail"].waitForExistence(timeout: 10))
        XCTAssertTrue(app.descendants(matching: .any)["linkSynced"].firstMatch.exists)
        shot("13-account")
        tap("accountSignOut")
        XCTAssertTrue(app.buttons["accountSignIn"].waitForExistence(timeout: 15), "signed out")
    }

    /// Someone new signs in with an account no computer uses yet: the phone browses with its own Spaces and waits; then they delete the account.
    func testNewUserSignsInWaitsForAComputerThenDeletesTheAccount() throws {
        let origin = environment["CRESCENT_ACCOUNTS_ORIGIN"] ?? ""
        try XCTSkipIf(origin.isEmpty || environment["CRESCENT_APPROVER"] == nil, "needs ios/Tools/account-signin-test.mjs")
        app.launchArguments = ["-uitest-reset", "-uitest-onboarding", "-accounts-origin", origin]
        app.launch()
        skipIntro()
        tap("onboardingSignIn", timeout: 15)
        sleep(3)
        let approved = try approver("/approve-pending?as=phone")
        XCTAssertEqual((approved["approved"] as? [String])?.count, 1, "\(approved)")
        XCTAssertTrue(app.descendants(matching: .any)["linkWaiting"].firstMatch.waitForExistence(timeout: 30), "no computer on this account yet")
        shot("20-waiting-for-a-computer")
        tap("onboardingFinish")
        XCTAssertTrue(app.otherElements["browserRoot"].waitForExistence(timeout: 10))

        openSettings()
        tap("row-account")
        XCTAssertTrue(app.staticTexts["accountEmail"].waitForExistence(timeout: 10))
        let delete = app.buttons["accountDelete"].firstMatch
        for _ in 0..<4 where !delete.isHittable { app.swipeUp() }
        delete.tap()
        let confirm = app.buttons["accountDeleteConfirm"].firstMatch
        XCTAssertTrue(confirm.waitForExistence(timeout: 5))
        confirm.tap()
        XCTAssertTrue(app.descendants(matching: .any)["accountDeleted"].firstMatch.waitForExistence(timeout: 20), "the account was deleted")
        XCTAssertTrue(app.buttons["accountSignIn"].exists, "and the phone is signed out")
        shot("21-deleted")
        let gone = try approver("/user-exists?which=phone")
        XCTAssertEqual(gone["exists"] as? Bool, false, "the service no longer has the account: \(gone)")
    }
}
