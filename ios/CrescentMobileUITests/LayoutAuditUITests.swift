import XCTest

/// Layout audit (not a regression test): walks the main screens in each orientation of whatever device it runs on and writes a screenshot and a line of facts per
/// screen to /tmp/layout-audit/<AUDIT_LABEL>/. Needs the local test server (python3 -I ios/Tools/test-server.py 8765).
///   TEST_RUNNER_AUDIT_LABEL=duo-outer xcodebuild test … -only-testing:CrescentMobileUITests/LayoutAuditUITests/testAudit
/// TEST_RUNNER_AUDIT_ORIENTATIONS (default "portrait,landscapeLeft") limits the orientations; TEST_RUNNER_AUDIT_ONLY runs the named steps only.
final class LayoutAuditUITests: XCTestCase {
    var app: XCUIApplication!
    var directory = ""
    var orientationName = ""
    var facts: [String] = []
    let env = ProcessInfo.processInfo.environment

    override func setUpWithError() throws {
        try XCTSkipUnless(ProcessInfo.processInfo.environment["AUDIT_LABEL"] != nil, "an audit, not a test: run it with TEST_RUNNER_AUDIT_LABEL=<name>")
        continueAfterFailure = true
        let label = env["AUDIT_LABEL"] ?? "device"
        directory = "/tmp/layout-audit/\(label)"
        try? FileManager.default.createDirectory(atPath: directory, withIntermediateDirectories: true)
        app = XCUIApplication()
    }

    private func orientation(_ name: String) -> UIDeviceOrientation {
        switch name {
        case "landscapeLeft": .landscapeLeft
        case "landscapeRight": .landscapeRight
        case "upsideDown": .portraitUpsideDown
        default: .portrait
        }
    }

    private func launch(_ extra: [String] = [], demo: Bool = true) {
        app.terminate()
        app.launchArguments = ["-uitest-reset"] + (demo ? ["-uitest-store-demo"] : []) + ["-uitest-layout-badge", "-uitest-orientation", orientationName] + extra
        app.launch()
        _ = app.otherElements["browserRoot"].waitForExistence(timeout: 20)
        sleep(2)
    }

    private func badgeText() -> String {
        let badge = app.staticTexts["layoutBadge"]
        return badge.exists ? badge.label.replacingOccurrences(of: "\n", with: " |") : "(no badge)"
    }

    private func exists(_ ids: [String]) -> String {
        ids.map { id in
            let any = app.descendants(matching: .any)[id]
            return "\(id)=\(any.exists ? "Y" : "n")"
        }.joined(separator: " ")
    }

    private func shot(_ name: String, settle: UInt32 = 1) {
        sleep(settle)
        let file = "\(orientationName)-\(name)"
        let png = XCUIScreen.main.screenshot().pngRepresentation
        try? png.write(to: URL(fileURLWithPath: "\(directory)/\(file).png"))
        let window = app.windows.firstMatch.frame
        facts.append("\(file): window \(Int(window.width))x\(Int(window.height)) screens=\(XCUIScreen.screens.count) \(badgeText()) :: \(exists(["tabsButton", "newTabButton", "pageMenuButton", "openSettings", "spacesButton", "newSpace"]))")
    }

    private func wants(_ step: String) -> Bool {
        guard let only = env["AUDIT_ONLY"], !only.isEmpty else { return true }
        return only.split(separator: ",").contains(Substring(step))
    }

    private func tap(_ id: String, wait: TimeInterval = 4) -> Bool {
        let button = app.buttons[id]
        guard button.waitForExistence(timeout: wait) else { return false }
        button.tap()
        return true
    }

    private func goToPage(_ title: String) {
        let fromSwitcher = app.buttons["switcherNewTab"]
        let plus = fromSwitcher.exists ? fromSwitcher : app.buttons["newTabButton"]
        guard plus.waitForExistence(timeout: 6) else { return }
        plus.tap()
        let field = app.textFields["addressField"]
        guard field.waitForExistence(timeout: 6) else { return }
        field.typeText(title)
        let suggestion = app.buttons["suggestion-\(title)"]
        if suggestion.waitForExistence(timeout: 10) { suggestion.tap() }
        _ = app.webViews.staticTexts[title].waitForExistence(timeout: 20)
    }

    func testAudit() throws {
        let names = (env["AUDIT_ORIENTATIONS"] ?? "portrait,landscapeLeft").split(separator: ",").map(String.init)
        for name in names {
            orientationName = name
            if env["AUDIT_DEVICE_ORIENTATION"] == "1" { XCUIDevice.shared.orientation = orientation(name); sleep(2) }

            if wants("start") || wants("page") || wants("sheet") || wants("search") || wants("switcher") || wants("spaces") || wants("settings") {
                launch()
                if wants("start") { shot("01-start") }
                if wants("page") || wants("sheet") || wants("search") || wants("switcher") || wants("spaces") || wants("settings") {
                    goToPage("The case for slow reading")
                    if wants("page") { shot("02-page", settle: 2) }
                }
                if wants("sheet"), tap("pageMenuButton") {
                    _ = app.buttons["pageAddress"].waitForExistence(timeout: 5)
                    shot("03-page-sheet")
                    if tap("pagePin", wait: 3) { shot("04-pin-to") }
                    // close whatever is open
                    app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.05)).tap()
                    sleep(1)
                    app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.05)).tap()
                    sleep(1)
                }
                if wants("search"), tap("newTabButton") {
                    let field = app.textFields["addressField"]
                    if field.waitForExistence(timeout: 5) {
                        field.typeText("slow")
                        shot("05-search-keyboard", settle: 2)
                    }
                    _ = tap("searchCancel", wait: 3)
                    sleep(1)
                }
                if wants("switcher"), tap("tabsButton") {
                    _ = app.descendants(matching: .any)["tabSwitcher"].waitForExistence(timeout: 5)
                    shot("06-tab-switcher", settle: 2)
                    if wants("spaces"), tap("spacesButton") {
                        shot("07-spaces", settle: 2)
                        _ = tap("closeSpaces", wait: 3)
                    }
                    if wants("settings"), tap("openSettings") {
                        sleep(2)
                        shot("08-settings", settle: 1)
                        if tap("row-globalSiteSettings", wait: 3) { shot("09-site-settings") }
                    }
                } else if wants("spaces"), tap("spacesButton") {
                    shot("07-spaces", settle: 2)
                    _ = tap("closeSpaces", wait: 3)
                }
                if wants("settings"), !app.buttons["tabsButton"].exists, tap("openSettings") {
                    sleep(2)
                    shot("08-settings")
                    if tap("row-globalSiteSettings", wait: 3) { shot("09-site-settings") }
                }
            }

            if wants("split") {
                launch(["-uitest-split"])
                sleep(3)
                shot("10-split", settle: 3)
            }
            if wants("snoozed") {
                launch(["-uitest-snooze-demo", "-uitest-all-snoozed-demo"])
                shot("11-demo-start")
            }
            if wants("grid") {
                launch(["-uitest-seed", "12"], demo: false)       // twelve pages: a switcher with something in it
                sleep(3)
                if tap("tabsButton") { shot("14-switcher-many", settle: 3) }
            }
            if wants("hold") {
                launch()
                goToPage("The case for slow reading")
                if tap("tabsButton") {
                    let spaces = app.descendants(matching: .any)["spacesButton"]
                    if spaces.waitForExistence(timeout: 5) { spaces.press(forDuration: 1.0); shot("15-hold-menu", settle: 2) }
                }
            }
            if wants("drawer") {
                launch()
                goToPage("The case for slow reading")
                shot("16-page-with-sidebar-button", settle: 2)
                if tap("sidebarButton") { shot("17-drawer", settle: 2) }
            }
            if wants("tip") {
                launch(["-uitest-spaces-tip-due"])
                goToPage("The case for slow reading")
                if tap("tabsButton") { shot("13-switcher-with-tip", settle: 3) }
            }
            if wants("onboarding") {
                app.terminate()
                app.launchArguments = ["-uitest-reset", "-uitest-onboarding", "-uitest-layout-badge", "-uitest-orientation", orientationName]
                app.launch()
                sleep(3)
                shot("12-onboarding", settle: 2)
            }
        }
        XCUIDevice.shared.orientation = .portrait
        try? facts.joined(separator: "\n").appending("\n").write(toFile: "\(directory)/facts-\(env["AUDIT_ORIENTATIONS"] ?? "default").txt", atomically: true, encoding: .utf8)
    }
}
