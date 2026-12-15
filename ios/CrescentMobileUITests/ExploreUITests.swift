import XCTest

/// An interactive driver, not a test: it lets someone at a terminal use the app on whatever Simulator it runs on, one step at a time, and see what happened.
/// Skipped unless `TEST_RUNNER_EXPLORE=1`. Start it with `ios/Tools/explore.sh start <udid>`, then send steps with `ios/Tools/explore.sh send '<json>'`
/// (see the script for the steps). It polls /tmp/explore/cmd.json; every step is answered in /tmp/explore/result.json, with a screenshot of the screen after it
/// in /tmp/explore/shot.png and, for `tree`, the accessibility tree in /tmp/explore/tree.txt.
final class ExploreUITests: XCTestCase {
    private let dir = "/tmp/explore"
    private var app = XCUIApplication()

    override func setUpWithError() throws {
        try XCTSkipUnless(ProcessInfo.processInfo.environment["EXPLORE"] != nil, "an explorer, not a test: run it with TEST_RUNNER_EXPLORE=1")
        continueAfterFailure = true
        try? FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
    }

    private func orientation(_ name: String) -> UIDeviceOrientation {
        switch name {
        case "landscapeLeft": .landscapeLeft
        case "landscapeRight": .landscapeRight
        case "upsideDown": .portraitUpsideDown
        default: .portrait
        }
    }

    private func element(_ step: [String: Any]) -> XCUIElement? {
        if let id = step["id"] as? String {
            let match = app.descendants(matching: .any).matching(identifier: id)
            return match.count > 1 ? match.element(boundBy: step["nth"] as? Int ?? 0) : match.firstMatch
        }
        if let label = step["label"] as? String {
            let match = app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS[c] %@", label))
            return match.element(boundBy: step["nth"] as? Int ?? 0)
        }
        return nil
    }

    private func point(_ step: [String: Any], _ kx: String = "x", _ ky: String = "y") -> XCUICoordinate? {
        guard let x = (step[kx] as? NSNumber)?.doubleValue, let y = (step[ky] as? NSNumber)?.doubleValue else { return nil }
        let window = app.windows.firstMatch
        let origin = window.coordinate(withNormalizedOffset: .zero)
        if (step["points"] as? Bool) == true { return origin.withOffset(CGVector(dx: x, dy: y)) }
        return window.coordinate(withNormalizedOffset: CGVector(dx: x, dy: y))
    }

    private func modifiers(_ names: [String]) -> XCUIElement.KeyModifierFlags {
        var flags: XCUIElement.KeyModifierFlags = []
        for name in names {
            switch name {
            case "cmd", "command": flags.insert(.command)
            case "shift": flags.insert(.shift)
            case "ctrl", "control": flags.insert(.control)
            case "alt", "option": flags.insert(.option)
            default: break
            }
        }
        return flags
    }

    /// One step. Returns what to tell the caller.
    private func run(_ step: [String: Any]) -> (ok: Bool, message: String) {
        let op = step["op"] as? String ?? ""
        switch op {
        case "launch":
            app.terminate()
            app = XCUIApplication()
            app.launchArguments = (step["args"] as? [String]) ?? []
            if let env = step["env"] as? [String: String] { app.launchEnvironment = env }
            if let name = step["orientation"] as? String, UIDevice.current.userInterfaceIdiom == .pad { XCUIDevice.shared.orientation = orientation(name); sleep(2) }
            app.launch()
            return (app.wait(for: .runningForeground, timeout: 20), "launched \(app.launchArguments)")
        case "relaunch":
            app.terminate(); app.launch()
            return (true, "relaunched with \(app.launchArguments)")
        case "activate":
            app.activate()
            return (app.wait(for: .runningForeground, timeout: 10), "activated")
        case "home":
            XCUIDevice.shared.press(.home)
            return (true, "home")
        case "orient":
            XCUIDevice.shared.orientation = orientation(step["to"] as? String ?? "portrait")
            return (true, "orientation \(step["to"] as? String ?? "portrait")")
        case "tap", "double", "long":
            let seconds = (step["seconds"] as? NSNumber)?.doubleValue ?? 1.0
            if let target = element(step) {
                guard target.waitForExistence(timeout: (step["wait"] as? NSNumber)?.doubleValue ?? 3) else { return (false, "no such element \(step)") }
                // (described before the action: a tap that closes what it tapped leaves nothing to ask afterwards)
                let described = "\(op) \(target.identifier.isEmpty ? target.label : target.identifier) at \(target.frame)"
                if op == "tap" { target.tap() } else if op == "double" { target.doubleTap() } else { target.press(forDuration: seconds) }
                return (true, described)
            }
            if let at = point(step) {
                if op == "tap" { at.tap() } else if op == "double" { at.doubleTap() } else { at.press(forDuration: seconds) }
                return (true, "\(op) at \(step["x"] ?? "?"),\(step["y"] ?? "?")")
            }
            return (false, "tap needs id, label or x and y")
        case "drag":
            guard let from = point(step, "x1", "y1"), let to = point(step, "x2", "y2") else { return (false, "drag needs x1 y1 x2 y2") }
            // (a drag that is a drag and drop needs a hold to lift, a slow move for the targets to see it, and a hold at the end before it lets go)
            let velocity: XCUIGestureVelocity = (step["velocity"] as? String) == "fast" ? .fast : (step["velocity"] as? String) == "default" ? .default : .slow
            from.press(forDuration: (step["hold"] as? NSNumber)?.doubleValue ?? 0.1, thenDragTo: to, withVelocity: velocity,
                       thenHoldForDuration: (step["endHold"] as? NSNumber)?.doubleValue ?? 0.8)
            return (true, "dragged")
        case "swipe":
            let target = element(step) ?? app.windows.firstMatch
            switch step["dir"] as? String ?? "up" {
            case "left": target.swipeLeft()
            case "right": target.swipeRight()
            case "down": target.swipeDown()
            default: target.swipeUp()
            }
            return (true, "swiped \(step["dir"] as? String ?? "up")")
        case "type":
            app.typeText(step["text"] as? String ?? "")
            return (true, "typed")
        case "key":
            let key = step["key"] as? String ?? ""
            let special: [String: XCUIKeyboardKey] = ["escape": .escape, "return": .return, "tab": .tab, "delete": .delete, "up": .upArrow, "down": .downArrow, "left": .leftArrow, "right": .rightArrow, "space": .space]
            if let named = special[key] { app.typeKey(named, modifierFlags: modifiers(step["mods"] as? [String] ?? [])) }
            else { app.typeKey(key, modifierFlags: modifiers(step["mods"] as? [String] ?? [])) }
            return (true, "key \(key) \(step["mods"] ?? [])")
        case "exists":
            guard let target = element(step) else { return (false, "needs id or label") }
            let found = target.waitForExistence(timeout: (step["wait"] as? NSNumber)?.doubleValue ?? 1)
            return (found, found ? "exists \(target.frame) hittable \(target.isHittable)" : "does not exist")
        case "sleep":
            sleep(UInt32((step["seconds"] as? NSNumber)?.intValue ?? 1))
            return (true, "slept")
        case "tree":
            try? app.debugDescription.write(toFile: "\(dir)/tree.txt", atomically: true, encoding: .utf8)
            let window = app.windows.firstMatch.frame
            return (true, "tree written; window \(Int(window.width))x\(Int(window.height)) screens \(XCUIScreen.screens.count)")
        case "shot":
            return (true, "shot")
        case "terminate":
            app.terminate()
            return (true, "terminated")
        default:
            return (false, "unknown op '\(op)'")
        }
    }

    func testDrive() throws {
        var last = -1
        let deadline = Date().addingTimeInterval(4 * 3600)
        try? FileManager.default.removeItem(atPath: "\(dir)/cmd.json")
        try? "ready".write(toFile: "\(dir)/ready", atomically: true, encoding: .utf8)
        while Date() < deadline {
            guard let data = FileManager.default.contents(atPath: "\(dir)/cmd.json"),
                  let step = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
                  let number = (step["n"] as? NSNumber)?.intValue, number != last else { usleep(250_000); continue }
            last = number
            if (step["op"] as? String) == "quit" { try? "{\"n\":\(number),\"ok\":true,\"message\":\"bye\"}".write(toFile: "\(dir)/result.json", atomically: true, encoding: .utf8); break }
            let outcome = run(step)
            sleep(UInt32((step["settle"] as? NSNumber)?.intValue ?? 1))
            if (step["noshot"] as? Bool) != true, app.state != .notRunning || (step["op"] as? String) == "terminate" {
                try? XCUIScreen.main.screenshot().pngRepresentation.write(to: URL(fileURLWithPath: "\(dir)/shot.png"))
            }
            let window = app.windows.firstMatch
            let facts: [String: Any] = ["n": number, "ok": outcome.ok, "message": outcome.message,
                                        "window": window.exists ? "\(Int(window.frame.width))x\(Int(window.frame.height))" : "none",
                                        "badge": app.staticTexts["layoutBadge"].exists ? app.staticTexts["layoutBadge"].label.replacingOccurrences(of: "\n", with: " | ") : ""]
            if let out = try? JSONSerialization.data(withJSONObject: facts) { try? out.write(to: URL(fileURLWithPath: "\(dir)/result.json")) }
        }
    }
}
