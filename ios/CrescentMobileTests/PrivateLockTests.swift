import XCTest
@testable import Crescent

/// Answers the lock's questions as the test says (the phone's own Face ID cannot be asked here).
@MainActor
final class FakeAuthenticator: DeviceOwnerAuthenticating {
    var method: UnlockMethod
    /// The answers in order; the last one repeats.
    var answers: [UnlockOutcome]
    private(set) var reasons: [String] = []
    /// How long a question takes (so that two can overlap).
    var delay: Duration = .zero

    init(method: UnlockMethod = .faceID, answers: [UnlockOutcome] = [.unlocked]) {
        self.method = method
        self.answers = answers
    }

    func authenticate(reason: String) async -> UnlockOutcome {
        reasons.append(reason)
        let answer = answers.count > 1 ? answers.removeFirst() : answers[0]
        if delay != .zero { try? await Task.sleep(for: delay) }
        return answer
    }
}

/// Locked Private Browsing (owner, 2026-11-27, after Safari's): the private tabs are hidden behind Face ID or the passcode when they are not in use.
@MainActor
final class PrivateLockTests: XCTestCase {
    private func make(_ authenticator: FakeAuthenticator = FakeAuthenticator(), on: Bool = true, privateTab: Bool = true) throws -> (AppEnvironment, PrivateLock) {
        let env = makeEnvironment(authenticator: authenticator)
        env.settings.lockPrivateBrowsing = on
        if privateTab {
            let profile = env.store.profiles[0].id
            _ = try XCTUnwrap(env.store.addPrivateTab(url: URL(string: "https://secret.example/"), profileID: profile))
        }
        return (env, env.privateLock)
    }

    // MARK: When it locks

    func testLeavingTheAppLocksWhenTheSwitchIsOnAndAPageIsOpen() throws {
        let (_, lock) = try make()
        XCTAssertFalse(lock.isLocked, "in use: open")
        lock.appLeft()
        XCTAssertTrue(lock.isLocked)
    }

    func testNothingLocksWithTheSwitchOff() throws {
        let (_, lock) = try make(on: false)
        lock.appLeft()
        lock.leftPrivateBrowsing()
        XCTAssertFalse(lock.isLocked)
        XCTAssertFalse(lock.coversWhenInactive)
    }

    func testNothingLocksThatHasNoPageInIt() throws {
        let (env, lock) = try make(privateTab: false)
        lock.appLeft()
        XCTAssertFalse(lock.isLocked, "no private tab at all")
        _ = try XCTUnwrap(env.store.addPrivateTab(url: nil, profileID: env.store.profiles[0].id))
        lock.appLeft()
        XCTAssertFalse(lock.isLocked, "an empty private tab has nothing to hide (Safari: \"if you haven't loaded a webpage\")")
    }

    func testLeavingPrivateBrowsingLocks() throws {
        let (_, lock) = try make()
        lock.leftPrivateBrowsing()
        XCTAssertTrue(lock.isLocked)
    }

    func testAWindowGoingFromPrivateToNotTellsTheLockOnlyWhenItLeaves() {
        let state = WindowState(spaceID: UUID())
        var left = 0
        state.onLeavePrivate = { left += 1 }
        state.isPrivate = false
        XCTAssertEqual(left, 0, "it was not in private browsing")
        state.isPrivate = true
        XCTAssertEqual(left, 0)
        state.isPrivate = true
        state.isPrivate = false
        XCTAssertEqual(left, 1)
    }

    func testTheCoverIsForPagesThatAreThere() throws {
        let (env, lock) = try make()
        XCTAssertTrue(lock.coversWhenInactive)
        env.store.closePrivateTabs(in: Set(env.store.profiles.map(\.id)))
        XCTAssertFalse(lock.coversWhenInactive, "nothing to cover")
    }

    func testTheLastPrivateTabClosingOpensTheLock() throws {
        let (env, lock) = try make()
        lock.appLeft()
        XCTAssertTrue(lock.isLocked)
        env.store.closePrivateTabs(in: Set(env.store.profiles.map(\.id)))          // (Clear Browsing Data)
        XCTAssertFalse(lock.isLocked, "nothing is left to hide")
    }

    func testPrivateTabsKeptFromTheLastRunStartLocked() throws {
        let (_, lock) = try make()
        lock.appStarted()
        XCTAssertTrue(lock.isLocked)
    }

    // MARK: Unlocking

    func testOnlyTheOwnerOpensTheLock() async throws {
        let auth = FakeAuthenticator(answers: [.cancelled, .failed, .unlocked])
        let (_, lock) = try make(auth)
        lock.appLeft()
        var opened = await lock.unlock()
        XCTAssertFalse(opened, "backed out")
        XCTAssertTrue(lock.isLocked)
        opened = await lock.unlock()
        XCTAssertFalse(opened, "not recognised")
        XCTAssertTrue(lock.isLocked)
        opened = await lock.unlock()
        XCTAssertTrue(opened)
        XCTAssertFalse(lock.isLocked)
        XCTAssertEqual(auth.reasons, ["Unlock Private Browsing", "Unlock Private Browsing", "Unlock Private Browsing"])
    }

    func testAnOpenLockIsNotAskedAbout() async throws {
        let auth = FakeAuthenticator()
        let (_, lock) = try make(auth)
        let opened = await lock.unlock()
        XCTAssertTrue(opened)
        XCTAssertTrue(auth.reasons.isEmpty)
    }

    func testTwoWindowsAskingAtOnceShareOneQuestion() async throws {
        let auth = FakeAuthenticator()
        auth.delay = .milliseconds(60)
        let (_, lock) = try make(auth)
        lock.appLeft()
        async let first = lock.unlock()
        async let second = lock.unlock()
        let results = await [first, second]
        XCTAssertEqual(results, [true, true])
        XCTAssertEqual(auth.reasons.count, 1, "Face ID is asked once, not once per window")
    }

    func testTheLockScreenAsksOncePerLockingAndNotAgainAfterBackingOut() async throws {
        let auth = FakeAuthenticator(answers: [.cancelled])
        let (_, lock) = try make(auth)
        lock.appLeft()
        await lock.unlockOnce()
        await lock.unlockOnce()
        await lock.unlockOnce()
        XCTAssertEqual(auth.reasons.count, 1, "a person who backed out gets the button, not the question again and again")
        lock.appLeft()          // away and back
        await lock.unlockOnce()
        XCTAssertEqual(auth.reasons.count, 2)
        XCTAssertTrue(lock.isLocked)
    }

    func testAnotherQuestionWaitsForTheOneBeingAskedAndKeepsItsOwnWords() async throws {
        let auth = FakeAuthenticator()
        auth.delay = .milliseconds(60)
        let (_, lock) = try make(auth)
        lock.appLeft()
        async let unlocked = lock.unlock()
        try await Task.sleep(for: .milliseconds(15))
        async let off = lock.setOn(false)
        _ = await (unlocked, off)
        XCTAssertEqual(auth.reasons, ["Unlock Private Browsing", "Turn Off Locked Private Browsing"], "the sheet says what is being asked, each time")
    }

    func testAQuestionWaitingBehindAnotherIsNotAskedWhenTheOtherDidItsJob() async throws {
        let auth = FakeAuthenticator()
        auth.delay = .milliseconds(60)
        let (env, lock) = try make(auth)
        lock.appLeft()
        async let off = lock.setOn(false)                                   // (Settings in one window: turning the lock off opens it)
        try await Task.sleep(for: .milliseconds(15))
        async let unlocked = lock.unlock()                                   // (the lock screen of another)
        let results = await (off, unlocked)
        XCTAssertTrue(results.0)
        XCTAssertTrue(results.1)
        XCTAssertFalse(env.settings.lockPrivateBrowsing)
        XCTAssertFalse(lock.isLocked)
        XCTAssertEqual(auth.reasons, ["Turn Off Locked Private Browsing"], "one question: the second window's lock screen was opened by it")
    }

    // MARK: The switch

    func testTurningTheSwitchOffAsksFirst() async throws {
        let auth = FakeAuthenticator(answers: [.failed, .cancelled, .unlocked])
        let (env, lock) = try make(auth)
        var changed = await lock.setOn(false)
        XCTAssertFalse(changed)
        XCTAssertTrue(env.settings.lockPrivateBrowsing, "not recognised: still on")
        changed = await lock.setOn(false)
        XCTAssertFalse(changed)
        XCTAssertTrue(env.settings.lockPrivateBrowsing, "backed out: still on")
        changed = await lock.setOn(false)
        XCTAssertTrue(changed)
        XCTAssertFalse(env.settings.lockPrivateBrowsing)
        XCTAssertEqual(auth.reasons.last, "Turn Off Locked Private Browsing")
    }

    func testTurningTheSwitchOnAsksFirstAndLeavesThePrivateTabsOpen() async throws {
        let auth = FakeAuthenticator(answers: [.cancelled, .unlocked])
        let (env, lock) = try make(auth, on: false)
        var changed = await lock.setOn(true)
        XCTAssertFalse(changed)
        XCTAssertFalse(env.settings.lockPrivateBrowsing, "backed out: still off")
        changed = await lock.setOn(true)
        XCTAssertTrue(changed)
        XCTAssertTrue(env.settings.lockPrivateBrowsing)
        XCTAssertFalse(lock.isLocked, "the person is here: it does not lock under them")
        XCTAssertEqual(auth.reasons.last, "Turn On Locked Private Browsing")
    }

    func testTurningTheSwitchOffOpensAClosedLock() async throws {
        let (env, lock) = try make()
        lock.appLeft()
        let changed = await lock.setOn(false)
        XCTAssertTrue(changed)
        XCTAssertFalse(lock.isLocked)
        XCTAssertFalse(env.settings.lockPrivateBrowsing)
    }

    func testTheSwitchIsKeptOnThePhone() async throws {
        let defaults = UserDefaults(suiteName: "crescent-tests-\(UUID().uuidString)")!
        let settings = AppSettings(defaults: defaults)
        XCTAssertFalse(settings.lockPrivateBrowsing, "off until the person turns it on")
        settings.lockPrivateBrowsing = true
        XCTAssertTrue(AppSettings(defaults: defaults).lockPrivateBrowsing)
    }

    // MARK: A phone with no passcode

    func testAPhoneWithNoPasscodeCannotLockAndLocksNothing() async throws {
        let auth = FakeAuthenticator(method: .none, answers: [.unavailable])
        let (env, lock) = try make(auth, on: false)
        let changed = await lock.setOn(true)
        XCTAssertFalse(changed, "nothing could unlock it")
        XCTAssertFalse(env.settings.lockPrivateBrowsing)
        XCTAssertFalse(lock.shouldOffer, "not offered what cannot be had")
        env.settings.lockPrivateBrowsing = true          // (the passcode was removed after it was turned on)
        lock.appLeft()
        XCTAssertFalse(lock.isLocked, "anyone could pick the phone up anyway; locking would only lose the tabs")
        let off = await lock.setOn(false)
        XCTAssertTrue(off, "and it can be turned off without being asked")
    }

    func testTheMethodFollowsThePhone() throws {
        let auth = FakeAuthenticator(method: .passcode)
        let (_, lock) = try make(auth)
        XCTAssertEqual(lock.method, .passcode)
        auth.method = .faceID          // (Face ID set up while the app was away)
        lock.refreshMethod()
        XCTAssertEqual(lock.method, .faceID)
        XCTAssertEqual(UnlockMethod.faceID.name, "Face ID")
        XCTAssertEqual(UnlockMethod.touchID.name, "Touch ID")
        XCTAssertEqual(UnlockMethod.opticID.name, "Optic ID")
        XCTAssertEqual(UnlockMethod.passcode.name, "Passcode")
    }

    // MARK: The first time

    func testTheLockIsOfferedOnceAndOnlyWhereItCanBeHad() throws {
        let (env, lock) = try make(on: false)
        XCTAssertTrue(lock.shouldOffer)
        lock.offerShown()
        XCTAssertFalse(lock.shouldOffer, "once, whatever the answer")
        XCTAssertTrue(env.settings.lockPrivateBrowsingOffered)
        XCTAssertFalse(AppSettings(defaults: UserDefaults(suiteName: "crescent-tests-\(UUID().uuidString)")!).lockPrivateBrowsingOffered)

        let (_, already) = try make(on: true)
        XCTAssertFalse(already.shouldOffer, "no offer of what is on")
    }
}
