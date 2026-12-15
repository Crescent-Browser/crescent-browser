import SwiftUI
import XCTest
@testable import Crescent

/// When the Spaces tip is due: after the long way twice, or after a week, and never once the person holds the tabs button.
@MainActor
final class SpacesHoldTipTests: XCTestCase {
    private func nudge(at date: Date) -> (SpacesHoldNudge, UserDefaults) {
        let defaults = UserDefaults(suiteName: "crescent-tests-\(UUID().uuidString)")!
        return (SpacesHoldNudge(defaults: defaults, now: { date }), defaults)
    }

    func testDueAfterTheLongWayTwice() {
        let (n, _) = nudge(at: Date())
        n.noteLaunch()
        XCTAssertFalse(n.isDue, "not on the first day")
        n.noteLongWay()
        XCTAssertFalse(n.isDue, "once may be by chance")
        n.noteLongWay()
        XCTAssertTrue(n.isDue, "twice: the shortcut would have helped")
    }

    func testDueAfterAWeekOfUse() {
        let start = Date()
        let (first, defaults) = nudge(at: start)
        first.noteLaunch()
        let sixDays = SpacesHoldNudge(defaults: defaults, now: { start.addingTimeInterval(6 * 86_400) })
        sixDays.noteLaunch()
        XCTAssertFalse(sixDays.isDue)
        let aWeek = SpacesHoldNudge(defaults: defaults, now: { start.addingTimeInterval(7 * 86_400 + 1) })
        aWeek.noteLaunch()
        XCTAssertTrue(aWeek.isDue, "a week after the first launch")
        XCTAssertEqual(aWeek.firstUse, start, "the week starts at the first launch, not the latest")
    }

    func testNeverOnceThePersonHoldsTheButton() {
        let start = Date()
        let (n, defaults) = nudge(at: start)
        n.noteLaunch()
        n.noteLongWay(); n.noteLongWay()
        n.noteHold()
        XCTAssertFalse(n.isDue)
        let later = SpacesHoldNudge(defaults: defaults, now: { start.addingTimeInterval(30 * 86_400) })
        XCTAssertFalse(later.isDue, "not even a month later")
    }

    /// The film plays its story in order: the finger holds the button, the menu opens on "Spaces" with three Spaces, the finger is on the
    /// first one when it lets go, then that Space's tabs come in. (Also writes its frames for review when /tmp/crescent-tip-frames exists.)
    @MainActor
    func testTheTipFilmRendersEveryMoment() throws {
        let folder = URL(fileURLWithPath: "/tmp/crescent-tip-frames")
        let keep = FileManager.default.fileExists(atPath: folder.path)
        XCTAssertEqual(SpacesTipBubble.examples.map(\.name), ["Personal", "Work", "Travel"], "at least three example Spaces")
        for index in 0..<Int(SpacesTipBubble.loop * 10) {
            let renderer = ImageRenderer(content: SpacesTipBubble(onClose: {}, frozenAt: Double(index) / 10).environment(\.colorScheme, .dark))
            renderer.scale = 3
            let image = try XCTUnwrap(renderer.uiImage, "frame \(index) draws")
            XCTAssertEqual(image.size.width, SpacesTipBubble.width, accuracy: 1)
            if keep { try image.pngData()?.write(to: folder.appendingPathComponent(String(format: "frame-%03d.png", index))) }
        }
    }
}
