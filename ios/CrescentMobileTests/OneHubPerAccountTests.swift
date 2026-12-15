import XCTest
@testable import Crescent

/// Owner decision, 2026-12-06: the Hub is the single source of truth for an account. A phone signed in to an account is on that account's Hub and leaves it only by
/// signing out. Disconnect stays only for a phone paired without an account (an older version's code).
@MainActor
final class OneHubPerAccountTests: XCTestCase {
    private var stores: [AccountStore] = []
    override func tearDown() async throws { stores.forEach { $0.delete() }; stores = [] }

    /// An engine whose account is whatever `email.value` says, kept in its own defaults (a relaunch is a new engine on the same defaults).
    private final class Email { var value: String? }
    private func engine(_ email: Email, defaults: UserDefaults = UserDefaults(suiteName: "one-hub-\(UUID().uuidString)")!) -> SyncEngine {
        let engine = SyncEngine(defaults: defaults)
        engine.accountEmail = { email.value }
        return engine
    }

    private func signedInAccount(_ service: ScriptedAccounts, email: String = "ana@example.com") -> AccountModel {
        let store = AccountStore(origin: URL(string: "https://accounts-test-\(UUID().uuidString.lowercased()).example")!)
        stores.append(store)
        store.save(.init(token: "phone-token", account: AccountInfo(name: "Ana", email: email)))
        let account = AccountModel(origin: URL(string: "https://accounts.crescentbrowser.com")!, transport: service, store: store, sleep: AccountModelTests.quickSleep)
        account.load()
        return account
    }

    // MARK: Disconnect

    func testOnlyAPhonePairedWithoutAnAccountAndSignedOutMayDisconnect() {
        let email = Email()
        for state in [SyncEngine.State.paired, .revoked, .needsUpdate] {
            for hub in [nil, "ana@example.com"] {
                for signedIn in [false, true] {
                    email.value = signedIn ? "ana@example.com" : nil
                    let sync = engine(email)
                    sync.forceForUITest(state: state, hubAccount: hub)
                    // (a phone that was removed while signed in has just been signed out by the app: `forceForUITest` ran that path with the stand-in below)
                    let expected = hub == nil && !signedIn
                    if state == .revoked && signedIn { continue }          // the removal handler signs the account out; covered below
                    XCTAssertEqual(sync.mayDisconnect, expected, "state \(state), account's Hub \(hub ?? "none"), signed in \(signedIn)")
                }
            }
        }
        for state in [SyncEngine.State.unpaired, .pairing(checkNumber: "1")] {
            email.value = nil
            let sync = engine(email)
            sync.forceForUITest(state: state, hubAccount: nil)
            XCTAssertFalse(sync.mayDisconnect, "nothing to disconnect from")
        }
    }

    func testASignedInPairedPhoneHasNoDisconnectEvenIfAnEarlierBuildNeverMarkedItsHub() {
        let email = Email(); email.value = "Ana@Example.com "
        let sync = engine(email)
        sync.forceForUITest(state: .paired, hubAccount: nil)
        XCTAssertFalse(sync.mayDisconnect)
        XCTAssertEqual(sync.signedIn(as: "Ana@Example.com "), .sameHub)
        XCTAssertEqual(sync.hubAccount, "ana@example.com", "signed in and paired: it is on this account's Hub (normalised)")
        XCTAssertFalse(sync.mayDisconnect)
    }

    // MARK: Signing out and in

    func testSigningOutKeepsThePairingAndStopsSyncAndSigningInResumesIt() {
        let email = Email(); email.value = "ana@example.com"
        let defaults = UserDefaults(suiteName: "one-hub-keep-\(UUID().uuidString)")!
        let sync = engine(email, defaults: defaults)
        sync.forceForUITest(state: .paired, hubAccount: "ana@example.com")
        XCTAssertFalse(sync.isSuspended)
        email.value = nil                                           // signed out
        XCTAssertTrue(sync.isSuspended, "paired, but signed out of its account: it does not sync")
        XCTAssertEqual(sync.state, .paired, "the pairing is kept")
        XCTAssertEqual(sync.hubAccount, "ana@example.com", "and what lets it rejoin the same Hub")
        XCTAssertFalse(sync.mayDisconnect, "signed out is not a way to leave: it only waits")
        // a relaunch: the mark is read again
        let relaunched = engine(email, defaults: defaults)
        XCTAssertEqual(relaunched.hubAccount, "ana@example.com")
        email.value = "ana@example.com"                            // signed in again to the same account
        XCTAssertEqual(sync.signedIn(as: "ana@example.com"), .sameHub, "the same pairing resumes, no pairing again")
        XCTAssertFalse(sync.isSuspended)
    }

    func testAPhoneWithNoAccountMarkIsNeverSuspended() {
        let email = Email()
        let sync = engine(email)
        sync.forceForUITest(state: .paired, hubAccount: nil)
        XCTAssertFalse(sync.isSuspended, "paired by a code, signed out: it keeps syncing, as it always did")
    }

    func testSigningInAsAnotherAccountOrAfterARemovalStartsOver() {
        let email = Email()
        let sync = engine(email)
        sync.forceForUITest(state: .paired, hubAccount: "ana@example.com")
        XCTAssertEqual(sync.signedIn(as: "bo@example.com"), .startOver, "another account's Hub is not this account's")
        XCTAssertEqual(sync.signedIn(as: "ANA@example.com"), .sameHub, "case does not make another account")
        let needsUpdate = engine(email)
        needsUpdate.forceForUITest(state: .needsUpdate, hubAccount: "ana@example.com")
        XCTAssertEqual(needsUpdate.signedIn(as: "ana@example.com"), .sameHub)
        let removed = engine(email)
        removed.forceForUITest(state: .revoked, hubAccount: nil)
        XCTAssertEqual(removed.signedIn(as: "ana@example.com"), .startOver, "the computer removed it: it joins again as a new phone")
        let fresh = engine(email)
        XCTAssertEqual(fresh.signedIn(as: "ana@example.com"), .sameHub, "no pairing yet: the link looks for the account's computer")
        XCTAssertNil(fresh.hubAccount)
    }

    // MARK: Removed by the computer

    func testAPhoneItsComputerRemovedWhileSignedInIsSignedOutAndRejoinsAsANewPhoneWhenSignedInAgain() async throws {
        let service = ScriptedAccounts()
        service.on("get-session", AccountResponse(status: 200, body: Data(#"{"session":{"token":"t"},"user":{"name":"Ana","email":"ana@example.com"}}"#.utf8)))
        let account = signedInAccount(service)
        let sync = SyncEngine(defaults: UserDefaults(suiteName: "one-hub-removed-\(UUID().uuidString)")!)
        let env = makeEnvironment(sync: sync, account: account)
        defer { env.accountLink.resume(); env.accountLink.stop() }
        XCTAssertTrue(account.isSignedIn)
        sync.forceForUITest(state: .revoked, hubAccount: nil)             // learns it was removed, through the same path as a sync's answer
        for _ in 0..<200 where account.isSignedIn { try await Task.sleep(for: .milliseconds(10)) }
        XCTAssertFalse(account.isSignedIn, "signed out of the account by the computer's removal")
        XCTAssertEqual(sync.state, .revoked, "the phone's own data and tabs are untouched; the pairing is what was removed")
        XCTAssertTrue(sync.removedByComputer)
        XCTAssertFalse(sync.mayDisconnect)
        XCTAssertEqual(SyncStatus.removedTitle + ". " + SyncStatus.removedDetail,
                       "Your computer signed this phone out. Everything on this phone stays here. Sign in again to rejoin your computer.")
        XCTAssertEqual(service.sent("sign-out").count, 1)
        // signed in again: the old pairing is forgotten and the link looks for the computer as a new phone
        XCTAssertEqual(sync.signedIn(as: "ana@example.com"), .startOver)
    }

    func testARevokedPhoneWithNoAccountIsNotSignedOutOfAnything() async throws {
        let service = ScriptedAccounts()
        let account = AccountModel(origin: URL(string: "https://accounts.crescentbrowser.com")!, transport: service,
                                   store: AccountStore(origin: URL(string: "https://accounts-test-\(UUID().uuidString.lowercased()).example")!),
                                   sleep: AccountModelTests.quickSleep)
        account.load()
        let sync = SyncEngine(defaults: UserDefaults(suiteName: "one-hub-legacy-\(UUID().uuidString)")!)
        let env = makeEnvironment(sync: sync, account: account)
        defer { env.accountLink.stop() }
        sync.forceForUITest(state: .revoked, hubAccount: nil)
        try await Task.sleep(for: .milliseconds(50))
        XCTAssertFalse(sync.removedByComputer, "it never was on an account's Hub: the old notice and Reconnect stay")
        XCTAssertTrue(sync.mayDisconnect, "paired by a code and not signed in: Disconnect stays")
        XCTAssertTrue(service.requests.isEmpty)
    }

    // MARK: Migration and the retry

    func testASignedInPhoneAnEarlierBuildLeftDisconnectedConnectsAgainAtLaunch() async throws {
        let service = ScriptedAccounts()
        let account = signedInAccount(service)
        let env = makeEnvironment(account: account)
        defer { env.accountLink.resume(); env.accountLink.stop() }
        env.accountLink.pause()                                              // what Disconnect, or a cancelled pairing, left behind
        XCTAssertTrue(env.accountLink.isPaused)
        env.resumeLinkAfterAnEarlierDisconnect()
        XCTAssertFalse(env.accountLink.isPaused, "signed in and not paired: it is not out of its account's Hub")
    }

    func testASignedOutPhoneThatDisconnectedStaysDisconnectedUntilItSignsIn() {
        let service = ScriptedAccounts()
        let account = AccountModel(origin: URL(string: "https://accounts.crescentbrowser.com")!, transport: service,
                                   store: AccountStore(origin: URL(string: "https://accounts-test-\(UUID().uuidString.lowercased()).example")!),
                                   sleep: AccountModelTests.quickSleep)
        account.load()
        let env = makeEnvironment(account: account)
        defer { env.accountLink.resume(); env.accountLink.stop() }
        env.accountLink.pause()
        env.resumeLinkAfterAnEarlierDisconnect()
        XCTAssertTrue(env.accountLink.isPaused, "no account: the Disconnect it was given stands")
    }

    func testARetryOfADisconnectThatDidNotFinishRejoinsWhenSignedInAndDisconnectsWhenNot() async throws {
        let directory = makeTempDirectory()
        let service = "com.crescentbrowser.ios.tests.\(UUID().uuidString)"
        let database = directory.appendingPathComponent("core.sqlite")
        try Data("x".utf8).write(to: database)
        try FileManager.default.setAttributes([.immutable: true], ofItemAtPath: database.path)
        let sync = SyncEngine(configuration: .init(directory: directory, keyService: service, sealService: service + ".seal", allowSecureEnclave: false),
                              defaults: UserDefaults(suiteName: "one-hub-retry-\(UUID().uuidString)")!)
        let env = makeEnvironment(sync: sync, account: signedInAccount(ScriptedAccounts()))
        defer {
            try? FileManager.default.setAttributes([.immutable: false], ofItemAtPath: database.path)
            try? FileManager.default.removeItem(at: directory)
            DeviceKeyStore(service: service, allowSecureEnclave: false).delete()
            KeychainSealerCleanup.delete(service: service + ".seal")
            env.accountLink.resume(); env.accountLink.stop()
        }
        let first = await env.retryDisconnect()
        XCTAssertFalse(first, "the database is still locked")
        XCTAssertTrue(sync.cleanupFailed)
        XCTAssertTrue(env.accountLink.isPaused, "held while the cleanup is unfinished")
        try FileManager.default.setAttributes([.immutable: false], ofItemAtPath: database.path)
        let second = await env.retryDisconnect()
        XCTAssertTrue(second)
        XCTAssertFalse(sync.cleanupFailed)
        XCTAssertFalse(env.accountLink.isPaused, "signed in: it looks for its account's computer again, as a new phone")
    }
}
