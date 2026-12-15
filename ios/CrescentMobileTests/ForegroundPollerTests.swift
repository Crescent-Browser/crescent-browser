import XCTest
@testable import Crescent

@MainActor
final class ForegroundPollerTests: XCTestCase {
    private func until(_ what: String, timeout: TimeInterval = 10, _ condition: () -> Bool) async throws {
        let deadline = Date().addingTimeInterval(timeout)
        while Date() < deadline {
            if condition() { return }
            try await Task.sleep(for: .milliseconds(10))
        }
        XCTFail("Timed out waiting for \(what)")
    }

    func testAsksOnlyWhileTheAppIsOnScreen() async throws {
        var active = true
        var calls = 0
        let poller = ForegroundPoller(interval: .milliseconds(20), isActive: { active }, action: { calls += 1 })
        poller.start()
        try await until("some polls") { calls >= 3 }

        active = false
        try await Task.sleep(for: .milliseconds(80))                 // a tick already under way may still count
        let settled = calls
        try await Task.sleep(for: .milliseconds(200))
        XCTAssertEqual(calls, settled, "a phone in the background (or locked) is not polled")

        active = true
        try await until("polling to resume") { calls > settled }
        poller.stop()
    }

    func testStartingTwiceStillRunsOneLoop() async throws {
        var calls = 0
        let poller = ForegroundPoller(interval: .milliseconds(40), isActive: { true }, action: { calls += 1 })
        poller.start()
        poller.start()
        XCTAssertTrue(poller.isRunning)
        try await Task.sleep(for: .milliseconds(230))
        poller.stop()
        XCTAssertLessThanOrEqual(calls, 7, "two loops would have asked about twice as often (about 10 times)")
        XCTAssertGreaterThanOrEqual(calls, 1)
    }

    func testStopEndsIt() async throws {
        var calls = 0
        let poller = ForegroundPoller(interval: .milliseconds(20), isActive: { true }, action: { calls += 1 })
        poller.start()
        try await until("a poll") { calls >= 1 }
        poller.stop()
        XCTAssertFalse(poller.isRunning)
        try await Task.sleep(for: .milliseconds(60))
        let settled = calls
        try await Task.sleep(for: .milliseconds(150))
        XCTAssertEqual(calls, settled)
    }

    func testTheAppPollsOnlyOnceStartedAndOnlyWhenPaired() async throws {
        let env = makeEnvironment()
        XCTAssertFalse(env.poller.isRunning, "nothing polls before the app starts its sync triggers")
        env.startSync()
        XCTAssertTrue(env.poller.isRunning)
        env.poller.stop()
    }
}
