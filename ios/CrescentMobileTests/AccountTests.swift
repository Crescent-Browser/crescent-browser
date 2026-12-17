import XCTest
@testable import Crescent

/// The accounts service as a script: answers per path, in order (the last one repeats), and every request kept for inspection.
final class ScriptedAccounts: AccountTransport, @unchecked Sendable {
    private let lock = NSLock()
    private var answers: [String: [AccountResponse]] = [:]
    private(set) var requests: [AccountRequest] = []

    func on(_ path: String, _ responses: AccountResponse...) { lock.withLock { answers[path, default: []] += responses } }

    func send(_ request: AccountRequest) async -> AccountResponse {
        lock.withLock {
            requests.append(request)
            guard var queue = answers[request.path], let first = queue.first else { return .none }
            if queue.count > 1 { queue.removeFirst(); answers[request.path] = queue }
            return first
        }
    }

    func sent(_ path: String) -> [AccountRequest] { lock.withLock { requests.filter { $0.path == path } } }
}

private /// Holds each request until its path is released, so a test can act while one is on its way.
final class SlowAccounts: AccountTransport, @unchecked Sendable {
    private let lock = NSLock()
    private var waiting: [(path: String, continuation: CheckedContinuation<Void, Never>)] = []
    private var paths: [String] = []

    func send(_ request: AccountRequest) async -> AccountResponse {
        await withCheckedContinuation { continuation in
            lock.withLock { paths.append(request.path); waiting.append((request.path, continuation)) }
        }
        return AccountResponse(status: 200, body: Data(#"{"success":true}"#.utf8))
    }

    func count(_ path: String) -> Int { lock.withLock { paths.filter { $0 == path }.count } }

    func release(_ path: String) {
        let ready = lock.withLock { () -> [CheckedContinuation<Void, Never>] in
            let mine = waiting.filter { $0.path == path }.map(\.continuation)
            waiting.removeAll { $0.path == path }
            return mine
        }
        ready.forEach { $0.resume() }
    }
}

private func answer(_ status: Int, _ text: String) -> AccountResponse { AccountResponse(status: status, body: Data(text.utf8)) }

private let accountsOrigin = URL(string: "https://accounts.crescentbrowser.com")!
private let codeAnswer = answer(200, #"{"device_code":"secret-device-code","user_code":"EZA8CNQY","verification_uri":"https://accounts.crescentbrowser.com/device","verification_uri_complete":"https://accounts.crescentbrowser.com/device?user_code=EZA8CNQY","expires_in":600,"interval":5}"#)
private let tokenAnswer = answer(200, #"{"access_token":"token-one","token_type":"Bearer","expires_in":2592000,"scope":""}"#)
private let pendingAnswer = answer(400, #"{"error":"authorization_pending"}"#)
private let sessionAnswer = answer(200, #"{"session":{"id":"s"},"user":{"id":"u","name":"Ana Lim","email":"ana@example.com","emailVerified":true}}"#)

final class AccountRulesTests: XCTestCase {
    func testOnlyTheAccountsServicesAreOrigins() {
        XCTAssertEqual(AccountRules.origin("https://accounts.crescentbrowser.com")?.absoluteString, "https://accounts.crescentbrowser.com")
        XCTAssertEqual(AccountRules.origin("https://ACCOUNTS-DEV.crescentbrowser.com/")?.absoluteString, "https://accounts-dev.crescentbrowser.com")
        XCTAssertEqual(AccountRules.origin("http://localhost:8790")?.absoluteString, "http://localhost:8790")
        XCTAssertEqual(AccountRules.origin("http://127.0.0.1:8790/")?.absoluteString, "http://127.0.0.1:8790")
        for bad in ["https://evil.example", "http://accounts.crescentbrowser.com", "https://accounts.crescentbrowser.com/path",
                    "https://accounts.crescentbrowser.com?x=1", "https://user:pw@accounts.crescentbrowser.com", "https://accounts.crescentbrowser.com:444",
                    "http://localhost:8791", "https://localhost:8790", "http://192.168.1.2:8790", "not a url", ""] {
            XCTAssertNil(AccountRules.origin(bad), bad)
        }
        XCTAssertEqual(AccountRules.endpoint(accountsOrigin, "device/code").absoluteString, "https://accounts.crescentbrowser.com/api/auth/device/code")
    }

    func testRequestBodiesNameThePhonesClient() throws {
        let code = try JSONSerialization.jsonObject(with: AccountRules.codeRequestBody()) as? [String: String]
        XCTAssertEqual(code, ["client_id": "crescent-mobile"])
        let token = try JSONSerialization.jsonObject(with: AccountRules.tokenRequestBody(deviceCode: "dc")) as? [String: String]
        XCTAssertEqual(token, ["client_id": "crescent-mobile", "device_code": "dc", "grant_type": "urn:ietf:params:oauth:grant-type:device_code"])
    }

    func testCodeResponses() throws {
        let code = try XCTUnwrap(AccountRules.parseCode(codeAnswer.body, origin: accountsOrigin))
        XCTAssertEqual(code.userCode, "EZA8CNQY")
        XCTAssertEqual(code.deviceCode, "secret-device-code")
        XCTAssertEqual(code.page.absoluteString, "https://accounts.crescentbrowser.com/device?user_code=EZA8CNQY")
        XCTAssertEqual(code.expiresIn, 600)
        XCTAssertEqual(code.interval, 5)
        // A page elsewhere is never opened: the documented page on the accounts origin instead.
        let foreign = Data(#"{"device_code":"d","user_code":"ABCD1234","verification_uri_complete":"https://evil.example/device?user_code=ABCD1234","expires_in":99999}"#.utf8)
        let fallback = try XCTUnwrap(AccountRules.parseCode(foreign, origin: accountsOrigin))
        XCTAssertEqual(fallback.page.absoluteString, "https://accounts.crescentbrowser.com/device?user_code=ABCD1234")
        XCTAssertEqual(fallback.expiresIn, 1800, "never waits longer than half an hour")
        for bad in [#"{"device_code":"d","user_code":"AB","expires_in":600}"#, #"{"device_code":"d","user_code":"AB CD EF","expires_in":600}"#,
                    #"{"device_code":"","user_code":"ABCD1234","expires_in":600}"#, #"{"device_code":"d","user_code":"ABCD1234","expires_in":0}"#,
                    #"{"device_code":"d","user_code":"ABCDÉ234","expires_in":600}"#, "null", "[]", "not json"] {
            XCTAssertNil(AccountRules.parseCode(Data(bad.utf8), origin: accountsOrigin), bad)
        }
        XCTAssertNil(AccountRules.parseCode(Data(repeating: 0x20, count: AccountRules.maxResponseBytes + 1), origin: accountsOrigin), "oversized")
        XCTAssertEqual(AccountRules.displayUserCode("EZA8CNQY"), "EZA8-CNQY")
        XCTAssertEqual(AccountRules.displayUserCode("ABCD-1234"), "ABCD-1234")
    }

    func testTokenAnswers() {
        typealias O = AccountRules.PollOutcome
        XCTAssertEqual(AccountRules.classifyToken(status: 0, error: "", hasToken: false), O.offline)
        XCTAssertEqual(AccountRules.classifyToken(status: 200, error: "", hasToken: true), O.approved)
        XCTAssertEqual(AccountRules.classifyToken(status: 200, error: "", hasToken: false), O.serverError)
        XCTAssertEqual(AccountRules.classifyToken(status: 429, error: "", hasToken: false), O.rateLimited)
        XCTAssertEqual(AccountRules.classifyToken(status: 400, error: "authorization_pending", hasToken: false), O.pending)
        XCTAssertEqual(AccountRules.classifyToken(status: 400, error: "slow_down", hasToken: false), O.slowDown)
        XCTAssertEqual(AccountRules.classifyToken(status: 400, error: "access_denied", hasToken: false), O.denied)
        XCTAssertEqual(AccountRules.classifyToken(status: 400, error: "expired_token", hasToken: false), O.expired)
        XCTAssertEqual(AccountRules.classifyToken(status: 400, error: "invalid_grant", hasToken: false), O.invalidGrant)
        XCTAssertEqual(AccountRules.classifyToken(status: 500, error: "", hasToken: false), O.serverError)
        XCTAssertEqual(AccountRules.accessToken(tokenAnswer.body), "token-one")
        XCTAssertNil(AccountRules.accessToken(Data(#"{"access_token":"t","token_type":"mac"}"#.utf8)))
        XCTAssertNil(AccountRules.accessToken(Data(#"{"access_token":"","token_type":"Bearer"}"#.utf8)))
        XCTAssertNil(AccountRules.accessToken(Data(#"{"access_token":"tökén","token_type":"Bearer"}"#.utf8)))
    }

    func testSessionAnswers() {
        XCTAssertEqual(AccountRules.parseSession(status: 200, sessionAnswer.body), .signedIn(AccountInfo(name: "Ana Lim", email: "ana@example.com", plan: .free, id: "u")))
        XCTAssertEqual(AccountRules.parseSession(status: 200, Data("null".utf8)), .signedOut, "null means the token no longer works")
        XCTAssertEqual(AccountRules.parseSession(status: 500, Data("null".utf8)), .unknown)
        XCTAssertEqual(AccountRules.parseSession(status: 0, Data()), .unknown, "offline keeps what is known")
        XCTAssertEqual(AccountRules.parseSession(status: 200, Data(#"{"session":{},"user":{"name":"x"}}"#.utf8)), .unknown, "no email")
        let cloud = Data(#"{"session":{},"user":{"name":"","email":"a@b.c","plan":"cloud"}}"#.utf8)
        XCTAssertEqual(AccountRules.parseSession(status: 200, cloud), .signedIn(AccountInfo(name: "", email: "a@b.c", plan: .cloud)))
        let odd = Data(#"{"session":{},"user":{"email":"a@b.c","plan":"platinum"}}"#.utf8)
        XCTAssertEqual(AccountRules.parseSession(status: 200, odd), .signedIn(AccountInfo(name: "", email: "a@b.c", plan: .free)), "an unknown plan is free")
    }

    func testPlansAndRoutes() {
        XCTAssertEqual(AccountPlan.free.routes, [.sameNetwork, .tailnet], "free: the same Wi-Fi, or the person's own tailnet")
        XCTAssertEqual(AccountPlan.cloud.routes, [.sameNetwork, .tailnet, .cloud], "paid adds Crescent Cloud, last")
        XCTAssertEqual(RouteKind.of(host: "192.168.1.20"), .sameNetwork)
        XCTAssertEqual(RouteKind.of(host: "100.101.5.5"), .tailnet)
        XCTAssertEqual(RouteKind.of(host: "100.64.0.1"), .tailnet)
        XCTAssertEqual(RouteKind.of(host: "100.127.255.254"), .tailnet)
        XCTAssertEqual(RouteKind.of(host: "100.128.0.1"), .sameNetwork, "outside 100.64/10")
        XCTAssertEqual(RouteKind.of(host: "100.63.0.1"), .sameNetwork)
        XCTAssertEqual(RouteKind.of(host: "fe80::1"), .sameNetwork)
        XCTAssertEqual(RouteKind.of(host: "fd7a:115c:a1e0::1234"), .tailnet, "Tailscale's IPv6 range")
        XCTAssertEqual(RouteKind.of(host: "[FD7A:115C:A1E0:AB12::1]"), .tailnet)
        XCTAssertEqual(RouteKind.of(host: "fd7a:115c:a1e1::1"), .sameNetwork)
        XCTAssertEqual(RouteKind.of(host: "100.64.0"), .sameNetwork, "not an address")
    }

    func testDeviceFlowPacesItsPolls() {
        let start = Date(timeIntervalSince1970: 1_000_000)
        var flow = DeviceFlow()
        flow.beginRequest()
        flow.codeReceived(now: start, expiresIn: 600, interval: 1)
        XCTAssertEqual(flow.state, .waiting)
        XCTAssertEqual(flow.nextPollDelay(now: start), 5, "never faster than 5 s")
        flow.pollResult(.slowDown)
        XCTAssertEqual(flow.nextPollDelay(now: start), 10, "slow_down adds 5 s")
        flow.pollResult(.offline)
        XCTAssertEqual(flow.nextPollDelay(now: start), 20, "errors back off")
        XCTAssertTrue(flow.retrying)
        flow.pollResult(.pending)
        XCTAssertEqual(flow.nextPollDelay(now: start), 10)
        for _ in 0..<2 { flow.pollResult(.rateLimited) }
        XCTAssertEqual(flow.state, .waiting)
        flow.pollResult(.rateLimited)
        XCTAssertEqual(flow.state, .failed(.rateLimited), "three 429s in a row stop")

        var late = DeviceFlow()
        late.beginRequest()
        late.codeReceived(now: start, expiresIn: 8, interval: 5)
        XCTAssertEqual(late.nextPollDelay(now: start), 5)
        XCTAssertNil(late.nextPollDelay(now: start.addingTimeInterval(4)), "a poll after the expiry ends the flow")
        XCTAssertEqual(late.state, .expired)
        XCTAssertEqual(late.message, "The sign-in code expired. Start again to get a new one.")

        var denied = DeviceFlow()
        denied.beginRequest()
        denied.codeReceived(now: start, expiresIn: 600, interval: 5)
        denied.pollResult(.denied)
        XCTAssertEqual(denied.state, .denied)
        denied.pollResult(.approved)
        XCTAssertEqual(denied.state, .denied, "a finished flow stays finished")
        var cancelled = DeviceFlow()
        cancelled.beginRequest()
        cancelled.cancel()
        XCTAssertEqual(cancelled.state, .cancelled)
        XCTAssertEqual(DeviceFlow.startFailure(status: 0), .offline)
        XCTAssertEqual(DeviceFlow.startFailure(status: 429), .rateLimited)
        XCTAssertEqual(DeviceFlow.startFailure(status: 503), .server)
    }
}

@MainActor
final class AccountModelTests: XCTestCase {
    private var stores: [AccountStore] = []

    override func tearDown() async throws {
        stores.forEach { $0.delete() }
        stores = []
    }

    /// No waiting between polls.
    static let quickSleep: @Sendable (TimeInterval) async -> Void = { _ in await Task.yield() }

    /// A model over the scripted service and its own Keychain item.
    private func model(_ service: ScriptedAccounts) -> (AccountModel, AccountStore) {
        let store = AccountStore(origin: URL(string: "https://accounts-test-\(UUID().uuidString.lowercased()).example")!)
        stores.append(store)
        let model = AccountModel(origin: accountsOrigin, transport: service, store: store, now: { Date(timeIntervalSince1970: 1_000_000) },
                                 sleep: Self.quickSleep)
        model.load()
        return (model, store)
    }

    private func until(_ what: String, timeout: TimeInterval = 5, _ condition: () -> Bool) async throws {
        let deadline = Date().addingTimeInterval(timeout)
        while Date() < deadline {
            if condition() { return }
            try await Task.sleep(for: .milliseconds(5))
        }
        XCTFail("Timed out waiting for \(what)")
    }

    func testSignInOnThePhoneKeepsTheTokenInTheKeychain() async throws {
        let service = ScriptedAccounts()
        service.on("device/code", codeAnswer)
        service.on("device/token", pendingAnswer, pendingAnswer, tokenAnswer)
        service.on("get-session", sessionAnswer)
        let (account, store) = model(service)
        XCTAssertEqual(account.state, .signedOut)
        let page = await account.startSignIn()
        XCTAssertEqual(page?.absoluteString, "https://accounts.crescentbrowser.com/device?user_code=EZA8CNQY")
        try await until("signed in") { account.isSignedIn }
        XCTAssertEqual(account.account, AccountInfo(name: "Ana Lim", email: "ana@example.com", id: "u"))
        XCTAssertEqual(store.load()?.token, "token-one")
        XCTAssertEqual(service.sent("device/token").count, 3)
        // No credential is sent before there is one, and the session is read with the new token only.
        XCTAssertTrue(service.sent("device/code").allSatisfy { $0.token == nil })
        XCTAssertTrue(service.sent("device/token").allSatisfy { $0.token == nil && $0.method == "POST" })
        XCTAssertEqual(service.sent("get-session").map(\.token), ["token-one"])

        // A relaunch reads it back without the network.
        let again = AccountModel(origin: accountsOrigin, transport: ScriptedAccounts(), store: store)
        again.load()
        XCTAssertEqual(again.account?.email, "ana@example.com")
    }

    func testDenyAndExpiry() async throws {
        let service = ScriptedAccounts()
        service.on("device/code", codeAnswer)
        service.on("device/token", pendingAnswer, answer(400, #"{"error":"access_denied"}"#))
        let (account, store) = model(service)
        await account.startSignIn()
        try await until("refused") { account.state == .signedOut }
        XCTAssertEqual(account.message, "Sign-in was cancelled.")
        XCTAssertNil(store.load())

        let expiring = ScriptedAccounts()
        expiring.on("device/code", codeAnswer)
        expiring.on("device/token", answer(400, #"{"error":"expired_token"}"#))
        let (late, _) = model(expiring)
        await late.startSignIn()
        try await until("expired") { late.state == .signedOut }
        XCTAssertEqual(late.message, "The sign-in code expired. Start again to get a new one.")
    }

    func testStartingWhileOfflineSaysSo() async {
        let (account, _) = model(ScriptedAccounts())     // no answers at all: offline
        let page = await account.startSignIn()
        XCTAssertNil(page)
        XCTAssertEqual(account.state, .signedOut)
        XCTAssertEqual(account.message, "Can’t reach Crescent Cloud. Check your connection and try again.")
    }

    func testRefreshSignsOutWhenTheServiceForgotTheToken() async {
        let service = ScriptedAccounts()
        service.on("get-session", answer(200, "null"))
        let (_, store) = model(service)
        store.save(.init(token: "stale", account: AccountInfo(name: "", email: "a@b.c")))
        let account = AccountModel(origin: accountsOrigin, transport: service, store: store)
        await account.refresh()
        XCTAssertEqual(account.state, .signedOut)
        XCTAssertNil(store.load())
        XCTAssertEqual(service.sent("get-session").map(\.token), ["stale"])

        let offline = ScriptedAccounts()
        store.save(.init(token: "kept", account: AccountInfo(name: "", email: "a@b.c")))
        let unknown = AccountModel(origin: accountsOrigin, transport: offline, store: store)
        await unknown.refresh()
        XCTAssertTrue(unknown.isSignedIn, "offline is not signed out")
    }

    func testSignOutForgetsEvenOffline() async {
        let (_, store) = model(ScriptedAccounts())
        store.save(.init(token: "t", account: AccountInfo(name: "", email: "a@b.c")))
        let service = ScriptedAccounts()
        let account = AccountModel(origin: accountsOrigin, transport: service, store: store)
        account.load()
        await account.signOut()
        XCTAssertEqual(account.state, .signedOut)
        XCTAssertNil(store.load())
        XCTAssertEqual(service.sent("sign-out").map(\.token), ["t"], "the session is ended on the service when it can be")
    }

    func testDeletingTheAccount() async throws {
        let (_, store) = model(ScriptedAccounts())
        func signedIn(_ service: ScriptedAccounts) -> AccountModel {
            store.save(.init(token: "t", account: AccountInfo(name: "", email: "a@b.c")))
            let account = AccountModel(origin: accountsOrigin, transport: service, store: store)
            account.load()
            return account
        }
        // A fresh session deletes with no password.
        let ok = ScriptedAccounts()
        ok.on("delete-user", answer(200, #"{"success":true,"message":"User deleted"}"#))
        let a = signedIn(ok)
        await a.deleteAccount()
        XCTAssertEqual(a.deletion, .done)
        XCTAssertEqual(a.state, .signedOut)
        XCTAssertNil(store.load())
        XCTAssertEqual(ok.sent("delete-user").first?.token, "t")
        XCTAssertEqual(ok.sent("delete-user").first?.body, Data("{}".utf8))

        // An old session: prove it, by password or by signing in again.
        let stale = ScriptedAccounts()
        stale.on("delete-user", answer(400, #"{"code":"SESSION_EXPIRED","message":"Session expired"}"#), answer(200, #"{"success":true}"#))
        let b = signedIn(stale)
        await b.deleteAccount()
        guard case .confirmIdentity = b.deletion else { return XCTFail("\(b.deletion)") }
        XCTAssertTrue(b.isSignedIn, "nothing was deleted")
        await b.deleteAccount(password: "hunter2-but-longer")
        XCTAssertEqual(b.deletion, .done)
        let body = try XCTUnwrap(stale.sent("delete-user").last?.body)
        XCTAssertEqual(try JSONSerialization.jsonObject(with: body) as? [String: String], ["password": "hunter2-but-longer"])

        // Apple could not be reached: nothing was deleted, try again.
        let apple = ScriptedAccounts()
        apple.on("delete-user", answer(502, #"{"code":"APPLE_REVOKE_FAILED"}"#))
        let c = signedIn(apple)
        await c.deleteAccount()
        XCTAssertEqual(c.deletion, .failed("Couldn’t remove access with Apple. Your account was not deleted. Try again."))
        XCTAssertTrue(c.isSignedIn)
        XCTAssertNotNil(store.load())

        let offline = signedIn(ScriptedAccounts())
        await offline.deleteAccount()
        XCTAssertEqual(offline.deletion, .failed("Can’t reach Crescent Cloud. Your account was not deleted. Try again."))
        XCTAssertTrue(offline.isSignedIn)
    }

    func testSigningInAgainEndsTheOldSession() async throws {
        let (_, store) = model(ScriptedAccounts())
        store.save(.init(token: "old", account: AccountInfo(name: "", email: "a@b.c")))
        let service = ScriptedAccounts()
        service.on("device/code", codeAnswer)
        service.on("device/token", tokenAnswer)
        service.on("get-session", sessionAnswer)
        let account = AccountModel(origin: accountsOrigin, transport: service, store: store, sleep: { _ in await Task.yield() })
        account.load()
        await account.startSignIn()
        try await until("signed in again") { account.isSignedIn && store.load()?.token == "token-one" }
        try await until("the old session ended") { service.sent("sign-out").map(\.token) == ["old"] }
    }

    func testCancellingWhileSignedInKeepsTheSession() async throws {
        let (_, store) = model(ScriptedAccounts())
        store.save(.init(token: "kept", account: AccountInfo(name: "", email: "a@b.c")))
        let service = ScriptedAccounts()
        service.on("device/code", codeAnswer)
        service.on("device/token", pendingAnswer)
        let account = AccountModel(origin: accountsOrigin, transport: service, store: store, sleep: { _ in try? await Task.sleep(for: .milliseconds(5)) })
        account.load()
        await account.startSignIn()
        XCTAssertTrue(account.isWaiting)
        account.cancel()
        XCTAssertTrue(account.isSignedIn)
        XCTAssertEqual(store.load()?.token, "kept")
    }

    func testATokenTheServiceAlreadyRefusesIsNotKept() async throws {
        let service = ScriptedAccounts()
        service.on("device/code", codeAnswer)
        service.on("device/token", tokenAnswer)
        service.on("get-session", answer(200, "null"))
        let (account, store) = model(service)
        await account.startSignIn()
        try await until("finished") { account.state == .signedOut && account.message != nil }
        XCTAssertNil(store.load(), "a token get-session refuses is not a sign-in")
        XCTAssertEqual(account.message, "Sign-in didn’t complete. Try again.")
    }

    /// The phone is signed out at once and the service told after: a stop while the request is on its way cannot bring the sign-in back.
    func testSignOutIsDoneBeforeTheServiceAnswers() async throws {
        let (_, store) = model(ScriptedAccounts())
        store.save(.init(token: "t", account: AccountInfo(name: "", email: "a@b.c")))
        let slow = SlowAccounts()
        let account = AccountModel(origin: accountsOrigin, transport: slow, store: store)
        account.load()
        let signingOut = Task { await account.signOut() }
        try await until("sign-out sent") { slow.count("sign-out") == 1 }
        XCTAssertEqual(account.state, .signedOut, "signed out while the service has not answered")
        XCTAssertNil(store.load(), "and the saved token is gone: closing the app now cannot bring the sign-in back at the next launch")
        slow.release("sign-out")
        await signingOut.value
    }

    func testSigningOutDuringADeletionDoesNotLeaveItStuck() async throws {
        let (_, store) = model(ScriptedAccounts())
        store.save(.init(token: "t", account: AccountInfo(name: "", email: "a@b.c")))
        let slow = SlowAccounts()
        let account = AccountModel(origin: accountsOrigin, transport: slow, store: store)
        account.load()
        let deleting = Task { await account.deleteAccount() }
        try await until("deleting") { account.deletion == .working }
        let signingOut = Task { await account.signOut() }
        try await until("sign-out sent") { slow.count("sign-out") == 1 }
        slow.release("sign-out")
        await signingOut.value
        XCTAssertEqual(account.state, .signedOut)
        XCTAssertEqual(account.deletion, .idle, "signing out ends the spinner")
        slow.release("delete-user")       // the answer for a session this phone no longer holds
        await deleting.value
        XCTAssertEqual(account.deletion, .idle, "Delete works again after signing in")
    }

    func testSyncSummaries() {
        XCTAssertTrue(SyncSummary.text(plan: .free, state: .unpaired, connectedOver: nil).contains("Tailscale"))
        XCTAssertTrue(SyncSummary.text(plan: .free, state: .paired, connectedOver: .tailnet).hasSuffix("Last connected over: Your tailnet (Tailscale)."))
        XCTAssertTrue(SyncSummary.text(plan: .cloud, state: .paired, connectedOver: .sameNetwork).contains("Crescent Cloud"))
    }

    func testOnboardingIsRecordedOnce() {
        let defaults = UserDefaults(suiteName: "onboarding-\(UUID())")!
        let settings = AppSettings(defaults: defaults)
        XCTAssertFalse(settings.hasOnboardingRecord, "an install that predates onboarding")
        XCTAssertFalse(settings.onboardingDone)
        settings.onboardingDone = false
        XCTAssertTrue(settings.hasOnboardingRecord)
        settings.onboardingDone = true
        XCTAssertTrue(AppSettings(defaults: defaults).onboardingDone)
    }
}

/// The phone linking itself to the computer on the same account (`/api/link`), with a scripted service and a stand-in for pairing.
@MainActor
final class AccountLinkTests: XCTestCase {
    private var stores: [AccountStore] = []
    override func tearDown() async throws { stores.forEach { $0.delete() }; stores = [] }

    private final class Pairing {
        var state: SyncEngine.State = .unpaired
        var error: String?
        var codes: [String] = []
        /// What the computer does with the pairing: approve it (the default), fail it, or leave it waiting.
        var outcome: SyncEngine.State = .paired
        var cancelled = 0
        /// A code scanned by the person: the pairing starts at this read of the state (the link's look is then under way).
        var scanAtRead: Int?
        var reads = 0
    }

    private func signedIn(_ service: ScriptedAccounts) -> AccountModel {
        let store = AccountStore(origin: URL(string: "https://accounts-test-\(UUID().uuidString.lowercased()).example")!)
        stores.append(store)
        store.save(.init(token: "phone-token", account: AccountInfo(name: "Ana", email: "ana@example.com")))
        let account = AccountModel(origin: accountsOrigin, transport: service, store: store, sleep: AccountModelTests.quickSleep)
        account.load()
        return account
    }

    private func link(_ account: AccountModel, _ pairing: Pairing, active: @escaping () -> Bool = { true },
                      defaults: UserDefaults = UserDefaults(suiteName: "account-link-\(UUID().uuidString)")!) -> AccountLink {
        AccountLink(account: account, hooks: AccountLink.Hooks(
            isActive: active,
            syncState: {
                pairing.reads += 1
                if let n = pairing.scanAtRead, pairing.reads >= n, pairing.state == .unpaired, pairing.codes.isEmpty {
                    pairing.state = .pairing(checkNumber: "111 222")
                }
                return pairing.state
            },
            pairingError: { pairing.error },
            startPairing: { code in
                if case .pairing = pairing.state { return false }
                pairing.codes.append(code)
                pairing.state = .pairing(checkNumber: "123 456")
                Task { @MainActor in
                    await Task.yield()
                    pairing.state = pairing.outcome
                    if pairing.outcome == .unpaired { pairing.error = "Could not reach your desktop." }
                }
                return true
            },
            cancelPairing: { pairing.cancelled += 1; pairing.state = .unpaired },
            deviceModel: { "iPhone 12 Pro Max" }), sleep: AccountModelTests.quickSleep, defaults: defaults)
    }

    private func until(_ what: String, timeout: TimeInterval = 5, _ condition: () -> Bool) async throws {
        let deadline = Date().addingTimeInterval(timeout)
        while Date() < deadline {
            if condition() { return }
            try await Task.sleep(for: .milliseconds(5))
        }
        XCTFail("Timed out waiting for \(what)")
    }

    private let linkID = "link-0123456789abcdef"
    private let pairCode = "crescent-pair://v2?d=eyJ2IjoyfQ-from-the-computer"

    func testASignedInPhoneLinksToTheComputerOnTheSameAccount() async throws {
        let service = ScriptedAccounts()
        service.on("/api/link", answer(201, #"{"id":"link-0123456789abcdef","expiresAt":"x"}"#))
        service.on("/api/link/\(linkID)", answer(200, #"{"state":"waiting"}"#), answer(200, #"{"state":"waiting"}"#),
                   answer(200, #"{"state":"ready","code":"crescent-pair://v2?d=eyJ2IjoyfQ-from-the-computer"}"#), answer(204, ""))
        let pairing = Pairing()
        let link = link(signedIn(service), pairing)
        link.start()
        try await until("linked") { link.status == .linked }
        XCTAssertEqual(pairing.codes, [pairCode], "paired once, with the computer's code")
        XCTAssertEqual(pairing.state, .paired)
        // Asked as this phone, with its own session, and cleaned up after.
        let ask = try XCTUnwrap(service.sent("/api/link").first)
        XCTAssertEqual(ask.method, "POST")
        XCTAssertEqual(ask.token, "phone-token")
        XCTAssertEqual(try JSONSerialization.jsonObject(with: ask.body!) as? [String: String], ["name": "iPhone 12 Pro Max", "platform": "ios"])
        try await until("request removed") { service.sent("/api/link/\(linkID)").contains { $0.method == "DELETE" } }
        try await until("stopped") { !link.isRunning }
    }

    func testANewAccountWaitsForAComputerAndAsksAgainWhenTheRequestExpires() async throws {
        let service = ScriptedAccounts()
        service.on("/api/link", answer(201, #"{"id":"link-0123456789abcdef"}"#))
        service.on("/api/link/\(linkID)", answer(200, #"{"state":"waiting"}"#), answer(404, #"{"error":"not_found"}"#), answer(200, #"{"state":"waiting"}"#))
        let pairing = Pairing()
        let link = link(signedIn(service), pairing)
        link.start()
        try await until("waiting") { link.status == .waitingForComputer }
        try await until("asked again after the request expired") { service.sent("/api/link").count >= 2 }
        XCTAssertEqual(link.status, .waitingForComputer)
        XCTAssertTrue(pairing.codes.isEmpty, "no computer, no pairing: the phone keeps its own Spaces")
        link.stop()
        XCTAssertEqual(link.status, .idle)
    }

    func testAFailedPairingIsRetriedWithANewCode() async throws {
        let service = ScriptedAccounts()
        service.on("/api/link", answer(201, #"{"id":"link-0123456789abcdef"}"#))
        service.on("/api/link/\(linkID)", answer(200, #"{"state":"ready","code":"crescent-pair://v2?d=eyJ2IjoyfQ-from-the-computer"}"#))
        let pairing = Pairing()
        pairing.outcome = .unpaired
        let link = link(signedIn(service), pairing)
        link.start()
        try await until("retrying") { if case .retrying = link.status { true } else { false } }
        XCTAssertEqual(link.status, .retrying("Could not reach your desktop."))
        try await until("asked for a fresh code") { service.sent("/api/link").count >= 2 }
        pairing.outcome = .paired
        try await until("linked on a later code") { link.status == .linked }
        link.stop()
    }

    func testNothingRunsSignedOutInTheBackgroundOrOncePaired() async throws {
        let quiet = ScriptedAccounts()
        let pairing = Pairing()
        let store = AccountStore(origin: URL(string: "https://accounts-test-\(UUID().uuidString.lowercased()).example")!)
        stores.append(store)
        let signedOut = AccountModel(origin: accountsOrigin, transport: quiet, store: store)
        signedOut.load()
        let a = link(signedOut, pairing)
        a.start()
        try await until("stopped") { !a.isRunning }
        let background = link(signedIn(quiet), pairing, active: { false })
        background.start()
        try await until("stopped") { !background.isRunning }
        pairing.state = .paired
        let paired = link(signedIn(quiet), pairing)
        paired.start()
        try await until("stopped") { !paired.isRunning }
        XCTAssertTrue(quiet.requests.isEmpty, "signed out, in the background or already paired: no request at all")
    }

    func testAScannedCodeIsNeverCancelledOrTakenForTheLinks() async throws {
        let service = ScriptedAccounts()
        service.on("/api/link", answer(201, #"{"id":"link-0123456789abcdef"}"#))
        service.on("/api/link/\(linkID)", answer(200, #"{"state":"ready","code":"crescent-pair://v2?d=eyJ2IjoyfQ-from-the-computer"}"#))
        let pairing = Pairing()
        pairing.scanAtRead = 3          // reads: the first look, the second look, then the check after the computer's answer arrived
        let link = link(signedIn(service), pairing)
        link.start()
        try await until("the scan began while the answer was on its way") { pairing.state == .pairing(checkNumber: "111 222") }
        try await until("the answer arrived") { service.sent("/api/link/\(linkID)").count >= 1 }
        try await Task.sleep(for: .milliseconds(50))
        XCTAssertTrue(pairing.codes.isEmpty, "the link waits for the scanned pairing instead of starting its own")
        XCTAssertEqual(pairing.cancelled, 0)
        XCTAssertFalse(service.sent("/api/link/\(linkID)").contains { $0.method == "DELETE" }, "its request stays until it is used")
        pairing.state = .paired                                  // the scanned pairing finished
        try await until("stopped") { !link.isRunning }
        XCTAssertEqual(link.status, .idle, "linked by the scan, not by the account")
        XCTAssertTrue(service.sent("/api/link/\(linkID)").contains { $0.method == "DELETE" }, "and the unused request is removed")
    }

    func testSigningOutDuringTheLinksPairingGivesItUp() async throws {
        let service = ScriptedAccounts()
        service.on("/api/link", answer(201, #"{"id":"link-0123456789abcdef"}"#))
        service.on("/api/link/\(linkID)", answer(200, #"{"state":"ready","code":"crescent-pair://v2?d=eyJ2IjoyfQ-from-the-computer"}"#))
        let pairing = Pairing()
        pairing.outcome = .pairing(checkNumber: "123 456")      // the computer has not approved yet
        let account = signedIn(service)
        let link = link(account, pairing)
        account.onSignedOut = { Task { await link.signedOut() } }
        link.start()
        try await until("pairing") { link.status == .pairing }
        await account.signOut()
        try await until("given up") { pairing.cancelled == 1 }
        try await until("stopped") { !link.isRunning && link.status == .idle }
    }

    /// The sync engine keeps a pairing attempt across a relaunch; the link that started it must still know it is its own then, or signing out leaves it waiting for the
    /// computer of the account that was signed out.
    func testASignOutAfterARelaunchStillGivesUpThePairingTheLinkStarted() async throws {
        let service = ScriptedAccounts()
        service.on("/api/link", answer(201, #"{"id":"link-0123456789abcdef"}"#))
        service.on("/api/link/\(linkID)", answer(200, #"{"state":"ready","code":"crescent-pair://v2?d=eyJ2IjoyfQ-from-the-computer"}"#))
        let pairing = Pairing()
        pairing.outcome = .pairing(checkNumber: "123 456")                  // the computer has not approved yet
        let defaults = UserDefaults(suiteName: "account-link-relaunch-\(UUID().uuidString)")!
        let account = signedIn(service)
        let first = link(account, pairing, defaults: defaults)
        first.start()
        try await until("pairing") { first.status == .pairing }
        first.stop()
        let relaunched = link(account, pairing, defaults: defaults)         // a new process: the engine kept the attempt, this link starts from nothing
        await relaunched.signedOut()
        XCTAssertEqual(pairing.cancelled, 1, "the attempt the account started is given up")
        let scanned = Pairing()
        scanned.state = .pairing(checkNumber: "999 999")                    // a pairing from a scanned code is never the link's
        let scannedLink = link(account, scanned, defaults: UserDefaults(suiteName: "account-link-scan-\(UUID().uuidString)")!)
        await scannedLink.signedOut()
        XCTAssertEqual(scanned.cancelled, 0, "(control) a scanned code's pairing is left alone")
    }

    /// Signing out while the pairing is being started: it must not be left running for the account that has gone.
    func testSigningOutWhileThePairingIsBeingStartedEndsIt() async throws {
        let service = ScriptedAccounts()
        service.on("/api/link", answer(201, #"{"id":"link-0123456789abcdef"}"#))
        service.on("/api/link/\(linkID)", answer(200, #"{"state":"ready","code":"crescent-pair://v2?d=eyJ2IjoyfQ-from-the-computer"}"#))
        let account = signedIn(service)
        var started = false, cancelled = 0
        var release: CheckedContinuation<Void, Never>?
        let link = AccountLink(account: account, hooks: AccountLink.Hooks(
            isActive: { true }, syncState: { .unpaired }, pairingError: { nil },
            startPairing: { _ in started = true; await withCheckedContinuation { release = $0 }; return true },
            cancelPairing: { cancelled += 1 }, deviceModel: { "iPhone 12 Pro Max" }),
            sleep: AccountModelTests.quickSleep, defaults: UserDefaults(suiteName: "account-link-start-\(UUID().uuidString)")!)
        link.start()
        try await until("the start is under way") { started && release != nil }          // (the continuation is stored a moment after `started`: waited for, or the resume can come first)
        await account.signOut()                                              // before the start returns
        release?.resume()
        try await until("given up") { cancelled == 1 }
        XCTAssertEqual(link.status, .idle)
    }

    func testGoingToTheBackgroundLeavesTheLinksPairingToFinish() async throws {
        let service = ScriptedAccounts()
        service.on("/api/link", answer(201, #"{"id":"link-0123456789abcdef"}"#))
        service.on("/api/link/\(linkID)", answer(200, #"{"state":"ready","code":"crescent-pair://v2?d=eyJ2IjoyfQ-from-the-computer"}"#))
        let pairing = Pairing()
        pairing.outcome = .pairing(checkNumber: "123 456")
        var active = true
        let link = link(signedIn(service), pairing, active: { active })
        link.start()
        try await until("pairing") { link.status == .pairing }
        active = false
        link.stop()
        try await until("stopped") { !link.isRunning }
        XCTAssertEqual(pairing.cancelled, 0, "the engine keeps waiting for the computer")
        XCTAssertFalse(service.sent("/api/link/\(linkID)").contains { $0.method == "DELETE" })
        pairing.state = .paired                                  // approved while the app was away
        active = true
        link.start()
        try await until("linked") { link.status == .linked }
        try await until("request removed") { service.sent("/api/link/\(linkID)").contains { $0.method == "DELETE" } }
    }

    func testStartingAgainRightAfterTheLoopEndedRuns() async throws {
        let service = ScriptedAccounts()
        service.on("/api/link", answer(201, #"{"id":"link-0123456789abcdef"}"#))
        service.on("/api/link/\(linkID)", answer(200, #"{"state":"waiting"}"#))
        var active = false
        let link = link(signedIn(service), Pairing(), active: { active })
        link.start()                       // ends at once: the app is not in front
        active = true
        link.start()                       // the app came to the front before that task finished
        try await until("looking") { link.status == .waitingForComputer }
        try await Task.sleep(for: .milliseconds(50))
        XCTAssertTrue(link.isRunning, "the newer loop is not cleared by the older one ending")
        link.stop()
    }

    func testAnAnswerThatIsNotAPairingCodeIsIgnored() async throws {
        let service = ScriptedAccounts()
        service.on("/api/link", answer(201, #"{"id":"link-0123456789abcdef"}"#))
        service.on("/api/link/\(linkID)", answer(200, #"{"state":"ready","code":"https://evil.example/pair"}"#))
        let pairing = Pairing()
        let link = link(signedIn(service), pairing)
        link.start()
        try await until("looked a few times") { service.sent("/api/link/\(linkID)").count >= 3 }
        XCTAssertTrue(pairing.codes.isEmpty)
        link.stop()
    }

    // MARK: Pairing only through the account (owner, 2026-12-02): paused after Disconnect (a phone without an account), Try again, a service that does not answer

    func testAPausedLinkAsksNothingUntilItIsResumedAndThePauseOutlivesARelaunch() async throws {
        let service = ScriptedAccounts()
        service.on("/api/link", answer(201, #"{"id":"link-0123456789abcdef"}"#))
        service.on("/api/link/\(linkID)", answer(200, #"{"state":"waiting"}"#))
        let defaults = UserDefaults(suiteName: "account-link-paused-\(UUID().uuidString)")!
        let account = signedIn(service)
        let first = link(account, Pairing(), defaults: defaults)
        first.pause()
        first.start()
        XCTAssertFalse(first.isRunning, "paused: Disconnect must not be followed by a link the next time the app comes to the front")
        let relaunched = link(account, Pairing(), defaults: defaults)
        XCTAssertTrue(relaunched.isPaused, "kept across launches")
        relaunched.start()
        try await Task.sleep(for: .milliseconds(30))
        XCTAssertTrue(service.requests.isEmpty, "no request while paused")
        relaunched.resume()
        XCTAssertFalse(relaunched.isPaused)
        try await until("looking again") { relaunched.status == .waitingForComputer }
        relaunched.stop()
    }

    func testAnAccountsServiceThatDoesNotAnswerIsShownAndALaterAnswerClearsIt() async throws {
        let service = ScriptedAccounts()
        service.on("/api/link", .none)                                       // offline: the ask gets nothing
        service.on("/api/link/\(linkID)", .none)
        let link = link(signedIn(service), Pairing())
        link.start()
        try await until("the ask failed") { link.status == .serviceUnreachable && service.sent("/api/link").count >= 2 }
        service.on("/api/link", answer(201, #"{"id":"link-0123456789abcdef"}"#))
        try await until("asked, then a look got nothing") { service.sent("/api/link/\(linkID)").count >= 2 && link.status == .serviceUnreachable }
        service.on("/api/link/\(linkID)", answer(200, #"{"state":"waiting"}"#))
        try await until("waiting once the service answers") { link.status == .waitingForComputer }
        link.stop()
    }

    func testTryAgainLooksAtOnceInOneLoopAndKeepsTheReason() async throws {
        let service = ScriptedAccounts()
        service.on("/api/link", answer(201, #"{"id":"link-0123456789abcdef"}"#))
        service.on("/api/link/\(linkID)", answer(200, #"{"state":"ready","code":"crescent-pair://v2?d=eyJ2IjoyfQ-from-the-computer"}"#))
        let pairing = Pairing()
        pairing.outcome = .unpaired
        final class Count: @unchecked Sendable { private let lock = NSLock(); private var n = 0
            func add() { lock.withLock { n += 1 } }; var value: Int { lock.withLock { n } } }
        let slept = Count()
        let link = AccountLink(account: signedIn(service), hooks: AccountLink.Hooks(
            isActive: { true }, syncState: { pairing.state }, pairingError: { "Could not reach your computer." },
            startPairing: { code in pairing.codes.append(code); pairing.state = .unpaired; return true },
            cancelPairing: { pairing.cancelled += 1 }, deviceModel: { "iPhone 12 Pro Max" }),
            sleep: { _ in slept.add(); try? await Task.sleep(for: .seconds(60)) },     // a long wait between looks
            defaults: UserDefaults(suiteName: "account-link-again-\(UUID().uuidString)")!)
        link.start()
        try await until("asked") { service.sent("/api/link").count == 1 }
        try await until("waiting between looks") { slept.value == 1 }
        link.tryAgain()
        try await until("looked again without waiting the minute") { service.sent("/api/link/\(linkID)").count >= 1 }
        try await until("retrying") { if case .retrying = link.status { true } else { false } }
        link.tryAgain()
        XCTAssertEqual(link.status, .retrying("Could not reach your computer."), "the reason stays while it looks again")
        try await until("asked for a fresh code") { service.sent("/api/link").count == 2 }
        XCTAssertTrue(link.isRunning)
        link.stop()
    }

    func testTryAgainDoesNothingWhilePaused() async throws {
        let service = ScriptedAccounts()
        let link = link(signedIn(service), Pairing())
        link.pause()
        link.tryAgain()
        try await Task.sleep(for: .milliseconds(30))
        XCTAssertFalse(link.isRunning)
        XCTAssertTrue(service.requests.isEmpty)
    }

}
