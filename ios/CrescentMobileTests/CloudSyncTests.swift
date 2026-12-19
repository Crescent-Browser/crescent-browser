import CrescentCore
import CryptoKit
import Security
import XCTest
@testable import Crescent

// Crescent Cloud in the app: asking to join, syncing, and what the phone keeps to itself. The accounts service is a script (`ScriptedAccounts`); the
// sync service is the package's stand-in (`HostedFixture`: a real Hub behind SPEC 10's signed paths and answers).

private let accountsOrigin = URL(string: "https://accounts.crescentbrowser.com")!
private func answer(_ status: Int, _ text: String = "{}") -> AccountResponse { AccountResponse(status: status, body: Data(text.utf8)) }
private let ana = HostedOwner(account: "ana-id", realm: .production)
private let bo = HostedOwner(account: "bo-id", realm: .production)
private let requestID = "3f2504e0-4f89-41d3-9a0c-0305e82c3301"
private let lookupPath = AccountRules.hostedPath
private let enrollPath = AccountRules.enrollmentPath
private let pollPath = AccountRules.enrollmentPath + "/" + requestID
private let asked = answer(200, #"{"id":"3f2504e0-4f89-41d3-9a0c-0305e82c3301"}"#)
private let pending = answer(200, #"{"state":"pending","expiresAt":9999999999999}"#)
private let approval = answer(200, #"{"state":"ready","expiresAt":9999999999999,"record":{"seq":2},"membership":[{"seq":1},{"seq":2}]}"#)
private let notHosted = answer(404, #"{"error":"not_hosted"}"#)

private let someVault = "AAAAAAAAAAAAAAAAAAAAAA"
private let someKey = P256.Signing.PrivateKey().publicKey.x963Representation.base64EncodedString()
private let onCrescentCloud = answer(200, #"{"vault":"\#(someVault)","hubPublicKey":"\#(someKey)"}"#)

/// The accounts service with something happening while one answer is on its way.
private final class InterruptedAccounts: AccountTransport, @unchecked Sendable {
    let script = ScriptedAccounts()
    private let lock = NSLock()
    private var hook: (path: String, run: @Sendable () async -> Void)?

    func during(_ path: String, _ run: @escaping @Sendable () async -> Void) { lock.withLock { hook = (path, run) } }

    func send(_ request: AccountRequest) async -> AccountResponse {
        let answer = await script.send(request)
        let run = lock.withLock { () -> (@Sendable () async -> Void)? in
            guard let hook, hook.path == request.path else { return nil }
            self.hook = nil
            return hook.run
        }
        await run?()
        return answer
    }
}

/// Signed in as Ana, with its own Keychain item.
@MainActor
private func signedInAccount(_ transport: any AccountTransport, stores: inout [AccountStore], id: String? = "ana-id", plan: AccountPlan = .cloud,
                             origin: URL = accountsOrigin) -> AccountModel {
    let store = AccountStore(origin: URL(string: "https://accounts-test-\(UUID().uuidString.lowercased()).example")!)
    stores.append(store)
    store.save(.init(token: "phone-token", account: AccountInfo(name: "Ana", email: "ana@example.com", plan: plan, id: id)))
    let account = AccountModel(origin: origin, transport: transport, store: store, sleep: AccountModelTests.quickSleep)
    account.load()
    return account
}

@MainActor
private func waitUntil(_ what: String, timeout: TimeInterval = 10, file: StaticString = #filePath, line: UInt = #line,
                       _ condition: () -> Bool) async throws {
    let deadline = Date().addingTimeInterval(timeout)
    while Date() < deadline {
        if condition() { return }
        try await Task.sleep(for: .milliseconds(5))
    }
    XCTFail("Timed out waiting for \(what)", file: file, line: line)
}

private func body(_ request: AccountRequest) -> [String: String] {
    request.body.flatMap { try? JSONSerialization.jsonObject(with: $0) as? [String: String] } ?? [:]
}

// MARK: - Asking to join

@MainActor
final class CloudJoinTests: XCTestCase {
    private var stores: [AccountStore] = []
    override func tearDown() async throws { stores.forEach { $0.delete() }; stores = [] }

    /// What the sync engine would be asked.
    private final class Engine {
        var identity: (device: String, publicKey: String)? = ("DEVICE", "abc")
        var outcome = HostedJoin.joined
        var joined: [(hub: HostedHub, record: JSON, membership: [JSON], expiresAt: Int64, owner: HostedOwner)] = []
    }

    private func join(_ account: AccountModel, _ engine: Engine,
                      defaults: UserDefaults = UserDefaults(suiteName: "cloud-join-\(UUID().uuidString)")!) -> CloudJoin {
        CloudJoin(account: account, hooks: CloudJoin.Hooks(
            identity: { engine.identity },
            join: { hub, record, membership, expiresAt, owner in
                engine.joined.append((hub, record, membership, expiresAt, owner))
                return engine.outcome
            }), defaults: defaults)
    }

    func testTheAccountSaysWhereTheLibraryIs() throws {
        func place(_ status: Int, _ text: String) -> CloudJoin.Place { CloudJoin.place(status: status, Data(text.utf8), realm: .production) }
        let hub = try XCTUnwrap(HostedHub(realm: .production, vault: someVault, publicKey: someKey))
        XCTAssertEqual(CloudJoin.place(status: 200, onCrescentCloud.body, realm: .production), .cloud(hub))
        XCTAssertEqual(place(404, #"{"error":"not_hosted"}"#), .elsewhere)
        XCTAssertEqual(place(404, #"{"error":"not_found"}"#), .elsewhere)
        XCTAssertEqual(place(404, ""), .unknown(onCloud: false), "a 404 that does not say so is not an answer")
        XCTAssertEqual(place(503, #"{"error":"hosted_unavailable"}"#), .unknown(onCloud: true))
        XCTAssertEqual(place(503, ""), .unknown(onCloud: false))
        XCTAssertEqual(place(200, #"{"vault":"../x","hubPublicKey":"abc"}"#), .unknown(onCloud: true))
        for status in [0, 401, 429, 500] { XCTAssertEqual(place(status, "{}"), .unknown(onCloud: false), "\(status)") }
    }

    func testOnlyTheAccountsServicesHaveACrescentCloud() {
        XCTAssertEqual(AccountRules.hostedRealm(for: accountsOrigin), .production)
        XCTAssertEqual(AccountRules.hostedRealm(for: URL(string: "https://accounts-dev.crescentbrowser.com")!), .development)
        XCTAssertNil(AccountRules.hostedRealm(for: URL(string: "http://localhost:8790")!))
    }

    func testAPhoneAsksToJoinAndJoinsOnceAComputerLetsItIn() async throws {
        let service = ScriptedAccounts()
        service.on(lookupPath, onCrescentCloud)
        service.on(enrollPath, asked)
        service.on(pollPath, pending, approval)
        let engine = Engine()
        let cloud = join(signedInAccount(service, stores: &stores), engine)

        var theirs = await cloud.step()
        XCTAssertTrue(theirs)
        XCTAssertEqual(cloud.status, .waiting)
        let request = try XCTUnwrap(service.sent(enrollPath).first)
        XCTAssertEqual(request.method, "POST")
        XCTAssertEqual(request.token, "phone-token")
        XCTAssertEqual(body(request)["device"], "DEVICE")
        XCTAssertEqual(body(request)["publicKey"], "abc")
        XCTAssertNotNil(body(request)["nonce"]?.wholeMatch(of: /[0-9a-f]{32}/))
        XCTAssertEqual(body(request).count, 3)

        theirs = await cloud.step()
        XCTAssertTrue(theirs)
        XCTAssertEqual(cloud.status, .waiting)
        XCTAssertTrue(engine.joined.isEmpty)

        _ = await cloud.step()
        let joined = try XCTUnwrap(engine.joined.first)
        XCTAssertEqual(joined.hub.vault, someVault)
        XCTAssertEqual(joined.record, JSON.object(["seq": .int(2)]))
        XCTAssertEqual(joined.membership.count, 2)
        XCTAssertEqual(joined.expiresAt, 9_999_999_999_999)
        XCTAssertEqual(joined.owner, ana)
        XCTAssertEqual(cloud.status, .idle)
        XCTAssertEqual(service.sent(enrollPath).count, 1, "one request, asked about twice")
    }

    func testAPhoneThePlanHasNoRoomForIsToldAndAsksAgainOnlyWhenThePersonSaysSo() async throws {
        let service = ScriptedAccounts()
        service.on(lookupPath, onCrescentCloud)
        service.on(enrollPath, asked)
        service.on(pollPath, answer(200, #"{"state":"refused","error":"device_limit"}"#))
        let engine = Engine()
        let cloud = join(signedInAccount(service, stores: &stores), engine)
        _ = await cloud.step()
        _ = await cloud.step()
        XCTAssertEqual(cloud.status, .deviceLimit)
        _ = await cloud.step()
        XCTAssertEqual(service.sent(enrollPath).count, 1, "a full plan is not asked again by itself")
        cloud.tryAgain()
        _ = await cloud.step()
        XCTAssertEqual(service.sent(enrollPath).count, 2)
        XCTAssertEqual(body(service.sent(enrollPath)[0])["nonce"], body(service.sent(enrollPath)[1])["nonce"], "the same request, which takes no second place among the account's")
        XCTAssertTrue(engine.joined.isEmpty)
    }

    func testARelaunchAsksAboutTheSameRequestAndALostAnswerIsAskedAgainTheSameWay() async throws {
        let service = ScriptedAccounts()
        service.on(lookupPath, onCrescentCloud)
        service.on(enrollPath, .none, asked)          // the first answer never arrives
        service.on(pollPath, pending)
        let defaults = UserDefaults(suiteName: "cloud-join-\(UUID().uuidString)")!
        let account = signedInAccount(service, stores: &stores)
        let engine = Engine()
        var cloud = join(account, engine, defaults: defaults)
        _ = await cloud.step()
        XCTAssertEqual(cloud.status, .unreachable)

        cloud = join(account, engine, defaults: defaults)
        _ = await cloud.step()
        XCTAssertEqual(cloud.status, .waiting)
        let requests = service.sent(enrollPath)
        XCTAssertEqual(requests.count, 2)
        XCTAssertEqual(body(requests[0])["nonce"], body(requests[1])["nonce"], "the service makes one request of it")

        cloud = join(account, engine, defaults: defaults)
        _ = await cloud.step()
        XCTAssertEqual(service.sent(enrollPath).count, 2, "the request it has is asked about, not made again")
        XCTAssertEqual(service.sent(pollPath).count, 1)
    }

    func testARequestThatRanOutWaitsForThePersonToTryAgain() async throws {
        let service = ScriptedAccounts()
        service.on(lookupPath, onCrescentCloud)
        service.on(enrollPath, asked)
        service.on(pollPath, answer(404, #"{"error":"not_found"}"#), pending)
        let engine = Engine()
        let cloud = join(signedInAccount(service, stores: &stores), engine)
        _ = await cloud.step()
        _ = await cloud.step()
        XCTAssertEqual(cloud.status, .expired)
        let polls = service.sent(pollPath).count
        _ = await cloud.step()
        _ = await cloud.step()
        XCTAssertEqual(service.sent(enrollPath).count, 1)
        XCTAssertEqual(service.sent(pollPath).count, polls, "nothing is asked until the person says so")
        cloud.tryAgain()
        _ = await cloud.step()
        XCTAssertTrue(cloud.isWaiting)
        let requests = service.sent(enrollPath)
        XCTAssertEqual(requests.count, 2)
        XCTAssertNotEqual(body(requests[0])["nonce"], body(requests[1])["nonce"], "a new request")
        cloud.tryAgain()
        XCTAssertTrue(cloud.isWaiting, "a request still waiting is left as it is")
    }

    func testCancellingStopsWaitingAndIsRememberedUntilThePersonTriesAgain() async throws {
        let service = ScriptedAccounts()
        service.on(lookupPath, onCrescentCloud)
        service.on(enrollPath, asked)
        service.on(pollPath, approval)
        let defaults = UserDefaults(suiteName: "cloud-join-\(UUID().uuidString)")!
        let account = signedInAccount(service, stores: &stores)
        let engine = Engine()
        let cloud = join(account, engine, defaults: defaults)
        _ = await cloud.step()
        cloud.cancel()
        XCTAssertEqual(cloud.status, .cancelled)
        for _ in 0..<200 where !service.requests.contains(where: { $0.method == "DELETE" }) { await Task.yield() }
        XCTAssertEqual(service.requests.filter { $0.method == "DELETE" }.map(\.path), [pollPath], "the request is taken back, so that no computer lets this phone in later")
        _ = await cloud.step()
        XCTAssertTrue(engine.joined.isEmpty, "an approval that comes anyway is not taken")
        XCTAssertFalse(service.requests.contains { $0.method == "GET" && $0.path == pollPath })
        let relaunched = join(account, engine, defaults: defaults)
        XCTAssertEqual(relaunched.status, .cancelled)
    }

    func testCancellingWhileTheApprovalIsOnItsWayKeepsItOut() async throws {
        let service = InterruptedAccounts()
        service.script.on(lookupPath, onCrescentCloud)
        service.script.on(enrollPath, asked)
        service.script.on(pollPath, approval)
        let engine = Engine()
        let cloud = join(signedInAccount(service, stores: &stores), engine)
        _ = await cloud.step()
        service.during(pollPath) { await cloud.cancel() }
        _ = await cloud.step()
        XCTAssertTrue(engine.joined.isEmpty)
        XCTAssertEqual(cloud.status, .cancelled)
    }

    func testWhatTheServiceRefusesAtTheRequestIsToldApart() async throws {
        let cases: [(AccountResponse, CloudJoin.Status)] = [
            (answer(403, #"{"error":"enrollment_closed"}"#), .planEnded), (answer(429, #"{"error":"too_many_requests"}"#), .busy),
            (answer(400, #"{"error":"invalid_request"}"#), .unverified), (answer(500), .unreachable),
            (answer(200, #"{"id":"../../sign-out"}"#), .unreachable),
        ]
        for (refusal, expected) in cases {
            let service = ScriptedAccounts()
            service.on(lookupPath, onCrescentCloud)
            service.on(enrollPath, refusal)
            let cloud = join(signedInAccount(service, stores: &stores), Engine())
            _ = await cloud.step()
            XCTAssertEqual(cloud.status, expected, "\(refusal.status)")
        }
    }

    func testWhatTheCheckOfAnApprovalFindsIsToldApart() async throws {
        let cases: [(HostedJoin, CloudJoin.Status)] = [
            (.expired, .expired), (.unverified("BAD_SIGNATURE"), .unverified), (.refused("DEVICE_LIMIT"), .deviceLimit),
            (.refused("ENTITLEMENT_INACTIVE"), .planEnded), (.refused("DEVICE_REVOKED"), .unverified), (.refused("UNAVAILABLE"), .unreachable),
            (.unreachable, .unreachable),
        ]
        for (outcome, expected) in cases {
            let service = ScriptedAccounts()
            service.on(lookupPath, onCrescentCloud)
            service.on(enrollPath, asked)
            service.on(pollPath, approval)
            let engine = Engine()
            engine.outcome = outcome
            let cloud = join(signedInAccount(service, stores: &stores), engine)
            _ = await cloud.step()
            _ = await cloud.step()
            XCTAssertEqual(cloud.status, expected, "\(outcome)")
            XCTAssertEqual(engine.joined.count, 1)
            // an approval that may still be good is tried again; one that is not waits for the person
            _ = await cloud.step()
            let again = outcome == .unreachable || outcome == .refused("UNAVAILABLE") || outcome == .refused("ENTITLEMENT_INACTIVE")
            XCTAssertEqual(engine.joined.count, again ? 2 : 1, "\(outcome)")
        }
    }

    func testAnApprovalWithSomethingMissingIsNotUsed() async throws {
        for broken in [#"{"state":"ready","expiresAt":9,"record":{}}"#, #"{"state":"ready","membership":[],"record":{}}"#,
                       #"{"state":"ready","expiresAt":9,"membership":[]}"#] {
            let service = ScriptedAccounts()
            service.on(lookupPath, onCrescentCloud)
            service.on(enrollPath, asked)
            service.on(pollPath, answer(200, broken))
            let engine = Engine()
            let cloud = join(signedInAccount(service, stores: &stores), engine)
            _ = await cloud.step()
            _ = await cloud.step()
            XCTAssertEqual(cloud.status, .unverified, broken)
            XCTAssertTrue(engine.joined.isEmpty)
        }
    }

    func testAnAccountThatIsNotOnCrescentCloudIsLeftToItsComputer() async throws {
        let service = ScriptedAccounts()
        service.on(lookupPath, notHosted)
        let cloud = join(signedInAccount(service, stores: &stores), Engine())
        let theirs = await cloud.step()
        XCTAssertFalse(theirs)
        XCTAssertEqual(cloud.status, .idle)
        XCTAssertTrue(service.sent(enrollPath).isEmpty)
    }

    func testWithoutAnAnswerOnlyAnAccountThatMayBeOnCrescentCloudWaits() async throws {
        let cases: [(AccountPlan, AccountResponse, Bool)] = [
            (.free, .none, false), (.cloud, .none, true), (.free, answer(503, #"{"error":"hosted_unavailable"}"#), true),
        ]
        for (plan, lookup, waits) in cases {
            let service = ScriptedAccounts()
            service.on(lookupPath, lookup)
            let cloud = join(signedInAccount(service, stores: &stores, plan: plan), Engine())
            let theirs = await cloud.step()
            XCTAssertEqual(theirs, waits, "\(plan) \(lookup.status)")
            XCTAssertEqual(cloud.status, waits ? .unreachable : .idle)
        }
    }

    func testASessionSavedWithoutTheAccountsIdAsksForItFirst() async throws {
        let service = ScriptedAccounts()
        service.on("get-session", .none)
        let cloud = join(signedInAccount(service, stores: &stores, id: nil), Engine())
        let theirs = await cloud.step()
        XCTAssertTrue(theirs, "a Crescent Cloud plan waits for the id rather than join a computer")
        XCTAssertTrue(service.sent(lookupPath).isEmpty)

        let second = ScriptedAccounts()
        second.on("get-session", answer(200, #"{"session":{},"user":{"id":"ana-id","email":"ana@example.com","plan":"cloud"}}"#))
        second.on(lookupPath, onCrescentCloud)
        second.on(enrollPath, asked)
        let account = signedInAccount(second, stores: &stores, id: nil)
        let other = join(account, Engine())
        _ = await other.step()
        XCTAssertEqual(account.hostedOwner, ana)
        XCTAssertTrue(other.isWaiting)
    }

    func testAnswersForAnAccountThatSignedOutMeanwhileAreNotUsed() async throws {
        for path in [lookupPath, enrollPath, pollPath] {
            let service = InterruptedAccounts()
            service.script.on(lookupPath, onCrescentCloud)
            service.script.on(enrollPath, asked)
            service.script.on(pollPath, approval)
            service.script.on("sign-out", answer(200))
            let account = signedInAccount(service, stores: &stores)
            let engine = Engine()
            let cloud = join(account, engine)
            if path == pollPath { _ = await cloud.step() }
            service.during(path) { await account.signOut() }
            let before = cloud.status
            _ = await cloud.step()
            XCTAssertFalse(account.isSignedIn)
            XCTAssertTrue(engine.joined.isEmpty, path)
            XCTAssertEqual(cloud.status, before, "\(path): nothing changed for an answer that is for nobody")
        }
    }

    func testAReplyThatComesAfterSignOutIsNotHandedBack() async throws {
        let service = InterruptedAccounts()
        service.script.on("sign-out", answer(200))
        service.script.on(lookupPath, onCrescentCloud)
        let account = signedInAccount(service, stores: &stores)
        service.during(lookupPath) { await account.signOut() }
        let reply = await account.sendSignedIn(method: "GET", path: lookupPath)
        XCTAssertNil(reply)
    }

    func testTheAccountLinkAsksNoComputerWhileTheLibraryIsOnCrescentCloud() async throws {
        for (lookup, asksAComputer) in [(onCrescentCloud, false), (notHosted, true)] {
            let service = ScriptedAccounts()
            service.on(lookupPath, lookup)
            service.on(enrollPath, asked)
            service.on(pollPath, pending)
            service.on("/api/link", answer(201, #"{"id":"link-0123456789abcdef"}"#))
            service.on("/api/link/link-0123456789abcdef", answer(200, #"{"state":"waiting"}"#))
            let account = signedInAccount(service, stores: &stores)
            let cloud = join(account, Engine())
            let link = AccountLink(account: account, hooks: AccountLink.Hooks(
                isActive: { true }, syncState: { .unpaired }, pairingError: { nil }, startPairing: { _ in false }, cancelPairing: {},
                deviceModel: { "iPhone" }), cloud: cloud, sleep: AccountModelTests.quickSleep,
                defaults: UserDefaults(suiteName: "cloud-link-\(UUID().uuidString)")!)
            link.start()
            if asksAComputer {
                try await waitUntil("the computer is asked") { !service.sent("/api/link").isEmpty }
            } else {
                try await waitUntil("looked a few times") { service.sent(pollPath).count >= 3 }
                XCTAssertTrue(service.sent("/api/link").isEmpty)
                XCTAssertEqual(link.status, .idle)
            }
            link.stop()
        }
    }
}

// MARK: - The sync engine

/// A phone's sync engine with a device key of its own, approved for the stand-in service's vault.
@MainActor
private final class CloudPhone {
    let fixture: HostedFixture
    var owner: HostedOwner? = ana
    var email: String? = "ana@example.com"
    var foreground = false
    var sockets: FakeSockets?
    var now: () -> Date = Date.init
    let defaults = UserDefaults(suiteName: "cloud-phone-\(UUID().uuidString)")!
    private let directory = makeTempDirectory("cloud-phone")
    private let service = "com.crescentbrowser.ios.tests.cloud-\(UUID().uuidString)"

    init() async throws {
        let scalar = P256.Signing.PrivateKey().rawRepresentation
        fixture = try await HostedFixture.make(scalar: scalar)
        let status = SecItemAdd([
            kSecClass: kSecClassGenericPassword, kSecAttrService: service, kSecAttrAccount: "device-signing-key", kSecAttrSynchronizable: false,
            kSecValueData: scalar, kSecAttrLabel: "software", kSecAttrAccessible: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly,
        ] as [CFString: Any] as CFDictionary, nil)
        XCTAssertEqual(status, errSecSuccess)
    }

    /// An engine over this phone's files: a second one is what a relaunch makes.
    func engine(realm: HostedRealm? = .production) -> SyncEngine {
        var configuration = SyncEngine.Configuration(directory: directory, keyService: service, sealService: service + ".seal", allowSecureEnclave: false)
        configuration.makeHosted = { [hosted = fixture.service] _ in hosted }
        let sockets = sockets
        configuration.makeSocket = { sockets?.make($0) ?? FakeSocket(events: []) }
        let sync = SyncEngine(configuration: configuration, now: { [unowned self] in now() }, defaults: defaults)
        sync.hostedRealm = realm
        sync.signedInOwner = { [unowned self] in owner }
        sync.accountEmail = { [unowned self] in email }
        sync.isForeground = { [unowned self] in foreground }
        return sync
    }

    static var soon: Int64 { Int64(Date().timeIntervalSince1970 * 1000) + 600_000 }

    func join(_ sync: SyncEngine, as asking: HostedOwner = ana) async -> HostedJoin {
        _ = await sync.hostedIdentity()
        return await sync.joinHosted(fixture.hub, record: fixture.record, membership: fixture.membership, expiresAt: Self.soon, owner: asking)
    }

    /// An engine that has joined.
    func joined(file: StaticString = #filePath, line: UInt = #line) async -> SyncEngine {
        let sync = engine()
        let outcome = await join(sync)
        XCTAssertEqual(outcome, .joined, file: file, line: line)
        return sync
    }

    /// Something the person did on the phone, waiting to be sent.
    func write(_ sync: SyncEngine, _ id: String = "p") async throws {
        let core = try XCTUnwrap(sync.core)
        let result = try await core.command(HostedFixture.newProfile(id, "Made on the phone"))
        XCTAssertTrue(result.isOK, result.text)
        await sync.bridgeQueued()
    }

    func remove() {
        for name in [service, service + ".seal"] { SecItemDelete([kSecClass: kSecClassGenericPassword, kSecAttrService: name] as CFDictionary) }
        try? FileManager.default.removeItem(at: directory)
    }
}

@MainActor
final class CloudSyncEngineTests: XCTestCase {
    private var phones: [CloudPhone] = []
    private var stores: [AccountStore] = []

    override func tearDown() async throws {
        phones.forEach { $0.remove() }; phones = []
        stores.forEach { $0.delete() }; stores = []
    }

    private func phone() async throws -> CloudPhone {
        let phone = try await CloudPhone()
        phones.append(phone)
        return phone
    }

    func testAnApprovedPhoneSyncsThroughCrescentCloudAndTheAccountTokenNeverGoesThere() async throws {
        let phone = try await phone()
        let fixture = phone.fixture
        let sync = phone.engine()
        let service = ScriptedAccounts()
        let membership = JSON.array(fixture.membership).text
        service.on(lookupPath, answer(200, #"{"vault":"\#(fixture.hub.vault)","hubPublicKey":"\#(fixture.hub.publicKey.base64EncodedString())"}"#))
        service.on(enrollPath, asked)
        service.on(pollPath, answer(200, #"{"state":"ready","expiresAt":\#(CloudPhone.soon),"record":\#(fixture.record.text),"membership":\#(membership)}"#))
        let cloud = CloudJoin(account: signedInAccount(service, stores: &stores), hooks: CloudJoin.Hooks(
            identity: { await sync.hostedIdentity() },
            join: { hub, record, membership, expiresAt, owner in
                await sync.joinHosted(hub, record: record, membership: membership, expiresAt: expiresAt, owner: owner)
            }), defaults: phone.defaults)

        _ = await cloud.step()
        XCTAssertTrue(cloud.isWaiting)
        XCTAssertEqual(body(try XCTUnwrap(service.sent(enrollPath).first))["device"], fixture.phoneID)
        XCTAssertTrue(fixture.service.requests.isEmpty, "nothing is asked of the sync service before an approval")
        _ = await cloud.step()

        XCTAssertEqual(sync.state, .paired)
        XCTAssertTrue(sync.isHosted)
        XCTAssertEqual(sync.hostedOwner, ana)
        XCTAssertFalse(sync.mayDisconnect, "it leaves by signing out")
        XCTAssertEqual(sync.connectedOver, .cloud)
        XCTAssertNotNil(sync.lastSynced)
        XCTAssertNil(sync.cloudProblem)
        XCTAssertEqual(cloud.status, .idle)

        try await fixture.desktopWrites(HostedFixture.newProfile("d", "Made on the computer"))
        try await phone.write(sync)
        _ = await sync.sync(reason: .userAsked)
        XCTAssertEqual(sync.queued, 0)
        let pulled = try await XCTUnwrap(sync.core).node("d")
        XCTAssertTrue(pulled.text.contains("Made on the computer"), pulled.text)

        XCTAssertFalse(fixture.service.requests.isEmpty)
        for request in fixture.service.requests {
            XCTAssertNil(request.headers.keys.first { $0.lowercased() == "authorization" || $0.lowercased() == "cookie" }, request.path)
            let everything = request.path + request.headers.map { "\($0.key): \($0.value)" }.joined() + String(decoding: request.body, as: UTF8.self)
            XCTAssertFalse(everything.contains("phone-token"), request.path)
        }
        XCTAssertEqual(fixture.service.rejected, 0)
        let backup = try await sync.makeBackup()          // (the backup file of a library on Crescent Cloud, as of one on a computer)
        XCTAssertFalse(backup.isEmpty)
    }

    func testARelaunchKeepsTheVaultAndWhoseItIs() async throws {
        let phone = try await phone()
        _ = await phone.joined()
        let again = phone.engine()
        XCTAssertEqual(again.hostedOwner, ana, "before anything is opened")
        await again.start()
        XCTAssertTrue(again.isHosted)
        XCTAssertEqual(again.state, .paired)
        XCTAssertFalse(again.isSuspended)
    }

    func testAnApprovalForAnAccountNoLongerSignedInIsNotInstalled() async throws {
        let phone = try await phone()
        let sync = phone.engine()
        phone.owner = bo
        var outcome = await phone.join(sync)
        XCTAssertEqual(outcome, .unreachable)
        XCTAssertTrue(phone.fixture.service.requests.isEmpty, "nothing is even asked")

        // and one whose account signs out while the service is answering
        phone.owner = ana
        phone.fixture.service.during = { _ in
            await MainActor.run { phone.owner = nil; phone.email = nil }
            await sync.accountChanged()
        }
        outcome = await phone.join(sync)
        XCTAssertEqual(outcome, .unreachable)
        XCTAssertFalse(phone.fixture.service.requests.isEmpty)
        XCTAssertEqual(sync.state, .unpaired)
        XCTAssertFalse(sync.isHosted)
        XCTAssertNil(sync.hostedOwner)
        let status = try await XCTUnwrap(sync.core).status()
        XCTAssertNil(status["vault"]?.string)
    }

    func testAnotherAccountNeitherSendsNorReadsTheLibraryOnThisPhone() async throws {
        for (owner, email) in [(Optional(bo), Optional("bo@example.com")), (nil, nil)] {
            let phone = try await phone()
            let sync = await phone.joined()
            try await phone.write(sync)
            phone.owner = owner
            phone.email = email
            await sync.accountChanged()
            let before = phone.fixture.service.requests.count

            XCTAssertTrue(sync.isSuspended)
            XCTAssertEqual(sync.isForAnotherAccount, owner != nil)
            XCTAssertFalse(sync.mayReachHub)
            XCTAssertFalse(sync.mayDisconnect)
            let report = await sync.sync(reason: .userAsked)
            XCTAssertNil(report)
            let route = await sync.fileRoute(refresh: true)
            guard case .unavailable = route else { return XCTFail("\(route)") }
            if let email { XCTAssertEqual(sync.signedIn(as: email), .otherLibrary, "not forgotten, and not joined to this account") }
            XCTAssertEqual(sync.queued, 1, "what was not sent is kept")
            XCTAssertEqual(phone.fixture.service.requests.count, before)

            phone.owner = ana
            phone.email = "ana@example.com"
            _ = await sync.sync(reason: .userAsked)
            XCTAssertEqual(sync.queued, 0, "its own account sends it")
        }
    }

    func testAnAnswerThatArrivesAfterTheAccountChangedChangesNothing() async throws {
        let phone = try await phone()
        let sync = await phone.joined()
        try await phone.fixture.desktopWrites(HostedFixture.newProfile("late", "Late"))
        let synced = sync.lastSynced
        phone.fixture.service.during = { _ in
            await MainActor.run { phone.owner = bo; phone.email = "bo@example.com" }
            await sync.accountChanged()
        }
        let report = await sync.sync(reason: .userAsked)
        XCTAssertNil(report)
        XCTAssertEqual(sync.lastSynced, synced)
        XCTAssertNil(sync.lastError)
        let node = try await XCTUnwrap(sync.core).node("late")
        XCTAssertFalse(node.text.contains("Late"), node.text)
    }

    func testWritesAreKeptWhileThePlanIsInactiveOrStorageIsFullAndSentLater() async throws {
        for (code, status, problem) in [("ENTITLEMENT_INACTIVE", 403, SyncEngine.CloudProblem.planEnded), ("STORAGE_FULL", 507, .storageFull),
                                        ("DEVICE_LIMIT", 403, .deviceLimit), ("MOVE_IN_PROGRESS", 409, .moving)] {
            let phone = try await phone()
            let sync = await phone.joined()
            try await phone.write(sync)
            phone.fixture.service.rule = { $0.method == "POST" && $0.path.hasSuffix("/v2/ops") ? .signed(status, #"{"error":"\#(code)"}"#) : nil }
            _ = await sync.sync(reason: .userAsked)
            XCTAssertEqual(sync.cloudProblem, problem, code)
            XCTAssertEqual(sync.queued, 1, code)
            XCTAssertEqual(sync.state, .paired, code)
            XCTAssertNil(sync.moved)
            phone.fixture.service.rule = nil
            _ = await sync.sync(reason: .userAsked)
            XCTAssertEqual(sync.queued, 0, code)
            XCTAssertNil(sync.cloudProblem, code)
        }
    }

    func testALibraryBeingMovedIsWaitedOutAndNothingIsDropped() async throws {
        let phone = try await phone()
        var time = Date()
        phone.now = { time }
        let sync = await phone.joined()
        try await phone.write(sync)
        let core = try XCTUnwrap(sync.core)
        let waiting = try await core.outboxNext(max: 10).text
        let service = phone.fixture.service
        // a paused vault takes no writes, and still answers reads
        service.rule = { $0.method == "POST" && $0.path.hasSuffix("/v2/ops") ? .signed(409, #"{"error":"MOVE_IN_PROGRESS"}"#) : nil }
        _ = await sync.sync(reason: .userAsked)
        XCTAssertEqual(sync.cloudProblem, .moving)
        XCTAssertNil(sync.lastError, "the status says it in words")
        XCTAssertNil(sync.moved, "not moved: the move may yet be cancelled")
        XCTAssertEqual(sync.state, .paired)
        var kept = try await core.outboxNext(max: 10).text
        XCTAssertEqual(kept, waiting, "the very same change still waits")

        var asked = service.requests.count
        _ = await sync.sync(reason: .manual)
        XCTAssertEqual(service.requests.count, asked, "the app's own requests wait out the back-off")
        time += SyncEngine.pollBackoffLimit + 1
        _ = await sync.sync(reason: .poll)
        XCTAssertGreaterThan(service.requests.count, asked, "and it is tried again")
        XCTAssertEqual(sync.cloudProblem, .moving)
        kept = try await core.outboxNext(max: 10).text
        XCTAssertEqual(kept, waiting)

        service.rule = nil
        asked = service.requests.count
        time += SyncEngine.pollBackoffLimit + 1
        _ = await sync.sync(reason: .poll)
        XCTAssertNil(sync.cloudProblem, "it clears by itself")
        XCTAssertEqual(sync.queued, 0)
    }

    func testNoAnswerIsOfflineAndNothingIsLost() async throws {
        let phone = try await phone()
        let sync = await phone.joined()
        try await phone.write(sync)
        phone.fixture.service.rule = { _ in .unreachable }
        _ = await sync.sync(reason: .userAsked)
        XCTAssertEqual(sync.cloudProblem, .offline)
        XCTAssertEqual(sync.queued, 1)
        XCTAssertNil(sync.moved)
    }

    func testALibraryTheServiceSaysMovedStopsTheSyncAndKeepsEverything() async throws {
        for (code, status) in [("HUB_MOVED", 410), ("NOT_FOUND", 404), ("VAULT_RETIRED", 410)] {
            let phone = try await phone()
            do {
                let sync = await phone.joined()
                try await phone.write(sync)
                phone.fixture.service.rule = { _ in .signed(status, #"{"error":"\#(code)"}"#) }
                _ = await sync.sync(reason: .userAsked)
                XCTAssertEqual(sync.moved, .service, code)
                XCTAssertEqual(sync.queued, 1, code)
                XCTAssertEqual(sync.state, .paired, code)

                phone.fixture.service.rule = nil
                let before = phone.fixture.service.requests.count
                let report = await sync.sync(reason: .userAsked)
                XCTAssertNil(report)
                XCTAssertFalse(sync.mayReachHub)
                XCTAssertEqual(phone.fixture.service.requests.count, before, "\(code): nothing more goes there")
                XCTAssertEqual(LiveSnapshotWorld(sync: sync, network: NetworkMonitor()).syncState, .unpaired)

                await sync.accountPlaced(.cloud(phone.fixture.hub), for: ana)
                XCTAssertEqual(sync.moved, .service, "what the service signed is not taken back by the account")
            }
            let asked = phone.fixture.service.requests.count
            let again = phone.engine()          // a relaunch
            XCTAssertEqual(again.moved, .service, "kept across a relaunch")
            await again.start()
            _ = await again.sync(reason: .userAsked)
            XCTAssertEqual(again.queued, 1, "what was not sent is still there")
            XCTAssertEqual(again.state, .paired)
            XCTAssertEqual(phone.fixture.service.requests.count, asked)
        }
    }

    func testAnAccountThatNamesAnotherVaultStopsTheSyncUntilItNamesThisOneAgain() async throws {
        let phone = try await phone()
        let sync = await phone.joined()
        let other = try XCTUnwrap(HostedHub(realm: .production, vault: someVault, publicKey: someKey))
        await sync.accountPlaced(.elsewhere, for: bo)
        XCTAssertNil(sync.moved, "what another account says is nothing to this one")
        await sync.accountPlaced(.unknown(onCloud: false), for: ana)
        XCTAssertNil(sync.moved)
        for place in [CloudJoin.Place.elsewhere, .cloud(other)] {
            await sync.accountPlaced(place, for: ana)
            XCTAssertEqual(sync.moved, .account, "\(place)")
            let report = await sync.sync(reason: .userAsked)
            XCTAssertNil(report)
            await sync.accountPlaced(.cloud(phone.fixture.hub), for: ana)
            XCTAssertNil(sync.moved)
        }
    }

    func testWhatWasMadeForOneServiceIsNotOpenedByTheOther() async throws {
        let production = SyncEngine.Configuration.standard(for: .production)
        let development = SyncEngine.Configuration.standard(for: .development)
        XCTAssertEqual(production.directory, SyncEngine.Configuration.standard.directory)
        XCTAssertNotEqual(production.directory, development.directory)
        XCTAssertNotEqual(production.keyService, development.keyService)
        XCTAssertNotEqual(production.sealService, development.sealService)
        XCTAssertNotEqual(production.defaultsSuffix, development.defaultsSuffix)

        let phone = try await phone()
        _ = await phone.joined()
        let before = phone.fixture.service.requests.count
        let wrong = phone.engine(realm: .development)
        phone.owner = ana          // (even with the account's owner as it was)
        await wrong.start()
        _ = await wrong.sync(reason: .userAsked)
        XCTAssertEqual(phone.fixture.service.requests.count, before, "not one request")
        XCTAssertNil(wrong.moved, "a vault on another service is not a vault that moved")
    }

    func testTheChangeSocketIsOpenOnlyWhileTheAppIsOnScreen() async throws {
        let phone = try await phone()
        let sockets = FakeSockets(crypto: phone.fixture.service.crypto, handle: phone.fixture.service.handle) { [.opened(status: 101, signature: $0)] }
        phone.sockets = sockets
        let sync = await phone.joined()
        XCTAssertFalse(sync.isWatchingForChanges)
        XCTAssertTrue(sockets.made.isEmpty, "not from the background")

        phone.foreground = true
        _ = await sync.sync(reason: .userAsked)
        XCTAssertTrue(sync.isWatchingForChanges)
        try await waitUntil("the socket") { !sockets.made.isEmpty }
        let upgrade = try XCTUnwrap(sockets.requests.first)
        XCTAssertEqual(upgrade.url?.absoluteString, "wss://sync.crescentbrowser.com/v2/vaults/\(phone.fixture.hub.vault)/v2/watch")
        XCTAssertNil(upgrade.value(forHTTPHeaderField: "Authorization"))

        sync.stopWatchingForChanges()
        phone.foreground = false
        XCTAssertFalse(sync.isWatchingForChanges)
        let made = sockets.made.count
        _ = await sync.sync(reason: .userAsked)
        XCTAssertFalse(sync.isWatchingForChanges)
        XCTAssertEqual(sockets.made.count, made)
    }

    /// A counting stand-in: every read of the journal is one more time the vault was woken.
    private func reads(_ phone: CloudPhone) -> Int {
        phone.fixture.service.requests.filter { $0.method == "GET" && $0.path.contains("/v2/ops") }.count
    }

    func testAnOpenSocketTheServiceSignedStandsInForThePoll() async throws {
        let phone = try await phone()
        var time = Date()
        phone.now = { time }
        final class Line: @unchecked Sendable { var answers = true }
        let line = Line()
        let sockets = FakeSockets(crypto: phone.fixture.service.crypto, handle: phone.fixture.service.handle, staysOpen: true) {
            line.answers ? [.opened(status: 101, signature: $0)] : []
        }
        phone.sockets = sockets
        let sync = await phone.joined()
        XCTAssertFalse(sync.isHearingChanges)
        phone.foreground = true
        _ = await sync.sync(reason: .userAsked)
        try await waitUntil("the signed upgrade and its pass") { sync.isHearingChanges && !sync.isSyncing }
        try await Task.sleep(for: .milliseconds(100))

        var before = reads(phone)
        _ = await sync.sync(reason: .poll)
        XCTAssertEqual(reads(phone), before, "the socket says when there is something new")

        // something to send is sent on the poll
        try await phone.write(sync)
        _ = await sync.sync(reason: .poll)
        XCTAssertGreaterThan(reads(phone), before)
        XCTAssertEqual(sync.queued, 0)

        // a while without a pass is a reason to ask anyway
        before = reads(phone)
        time += SyncEngine.livePollInterval - 1
        _ = await sync.sync(reason: .poll)
        XCTAssertEqual(reads(phone), before)
        time += 2
        _ = await sync.sync(reason: .poll)
        XCTAssertGreaterThan(reads(phone), before)

        // so is a pass that failed: the back-off applies, as it does without a socket
        phone.fixture.service.rule = { _ in .unreachable }
        _ = await sync.sync(reason: .userAsked)
        phone.fixture.service.rule = nil
        before = reads(phone)
        _ = await sync.sync(reason: .poll)
        XCTAssertEqual(reads(phone), before, "backing off")
        time += SyncEngine.pollBackoffLimit + 1
        _ = await sync.sync(reason: .poll)
        XCTAssertGreaterThan(reads(phone), before)

        // the connection is lost, and the next one never gets an answer: a watch is under way, and nothing is heard
        before = reads(phone)
        _ = await sync.sync(reason: .poll)
        XCTAssertEqual(reads(phone), before)
        line.answers = false
        try XCTUnwrap(sockets.made.last).close()
        try await waitUntil("the loss") { !sync.isHearingChanges }
        XCTAssertTrue(sync.isWatchingForChanges)
        _ = await sync.sync(reason: .poll)
        XCTAssertGreaterThan(reads(phone), before, "the poll is back at once")
        sync.stopWatchingForChanges()
    }

    func testASocketTheServiceDidNotSignLeavesThePollAsItWas() async throws {
        let phone = try await phone()
        let sockets = FakeSockets(crypto: phone.fixture.service.crypto, handle: phone.fixture.service.handle, staysOpen: true) { _ in
            [.opened(status: 101, signature: Data(count: 64).base64EncodedString()), .message]
        }
        phone.sockets = sockets
        let sync = await phone.joined()
        phone.foreground = true
        _ = await sync.sync(reason: .userAsked)
        try await waitUntil("the socket to be refused") { sockets.made.first?.isClosed == true && !sync.isSyncing }
        XCTAssertFalse(sync.isHearingChanges)
        let before = reads(phone)
        _ = await sync.sync(reason: .poll)
        XCTAssertGreaterThan(reads(phone), before)
        sync.stopWatchingForChanges()
    }

    func testAComputersPairingWaitsUntilTheAccountSaysWhereItsLibraryIs() async throws {
        let defaults = UserDefaults(suiteName: "cloud-hold-\(UUID().uuidString)")!
        var email: String? = "ana@example.com"
        let sync = SyncEngine(defaults: defaults)
        sync.accountEmail = { email }
        sync.forceForUITest(state: .paired, hubAccount: "ana@example.com")
        XCTAssertFalse(sync.holdUntilLibraryIsKnown(for: "Ana@example.com"), "this account's own pairing")
        sync.forceForUITest(state: .paired, hubAccount: nil)
        XCTAssertTrue(sync.holdUntilLibraryIsKnown(for: "ana@example.com"))
        XCTAssertTrue(sync.isHeld)
        XCTAssertTrue(sync.isSuspended)
        XCTAssertFalse(sync.mayReachHub)
        let report = await sync.sync(reason: .userAsked)
        XCTAssertNil(report)
        XCTAssertEqual(sync.hold, .init(account: "ana@example.com", onCloud: false))
        sync.holdPairing()
        XCTAssertEqual(sync.hold, .init(account: "ana@example.com", onCloud: true))
        XCTAssertNil(sync.hubAccount, "not taken as this account's")
        XCTAssertEqual(SyncEngine(defaults: defaults).hold, sync.hold, "kept across a relaunch")
        email = nil
        XCTAssertFalse(sync.isHeld, "held for that account, not for the signed-out phone")
        email = "ana@example.com"
        XCTAssertTrue(sync.isHeld)
        sync.releaseHold()
        XCTAssertFalse(sync.isSuspended)
    }
}

// MARK: - Signing in on a phone that has a computer

@MainActor
final class CloudEnvironmentTests: XCTestCase {
    private var stores: [AccountStore] = []
    private var cleanups: [() -> Void] = []

    override func tearDown() async throws {
        stores.forEach { $0.delete() }; stores = []
        cleanups.forEach { $0() }; cleanups = []
    }

    /// A phone paired with a computer, whose account is signed in as Ana. Nothing it keeps is the app's own.
    private func paired(_ hubAccount: String?, _ lookup: AccountResponse) -> (AppEnvironment, SyncEngine, ScriptedAccounts) {
        let service = ScriptedAccounts()
        service.on(lookupPath, lookup)
        service.on("/api/link", .none)
        let directory = makeTempDirectory("cloud-env")
        let name = "com.crescentbrowser.ios.tests.cloud-env-\(UUID().uuidString)"
        cleanups.append {
            for item in [name, name + ".seal"] { SecItemDelete([kSecClass: kSecClassGenericPassword, kSecAttrService: item] as CFDictionary) }
            try? FileManager.default.removeItem(at: directory)
        }
        let sync = SyncEngine(configuration: .init(directory: directory, keyService: name, sealService: name + ".seal", allowSecureEnclave: false),
                              defaults: UserDefaults(suiteName: "cloud-env-\(UUID().uuidString)")!)
        let env = makeEnvironment(sync: sync, account: signedInAccount(service, stores: &stores))
        sync.forceForUITest(state: .paired, hubAccount: hubAccount)
        cleanups.append { [link = env.accountLink] in MainActor.assumeIsolated { link.stop() } }
        return (env, sync, service)
    }

    func testAnAccountOnCrescentCloudNeverReplacesAComputersPairing() async throws {
        for hubAccount in [nil, "bo@example.com"] {
            let (env, sync, service) = paired(hubAccount, onCrescentCloud)
            await env.accountSignedIn()
            XCTAssertEqual(sync.state, .paired)
            XCTAssertEqual(sync.hubAccount, hubAccount, "neither forgotten nor taken as this account's")
            XCTAssertEqual(sync.hold, .init(account: "ana@example.com", onCloud: true))
            XCTAssertTrue(sync.isSuspended)
            XCTAssertTrue(service.sent(enrollPath).isEmpty, "and it does not ask to join beside it")
        }
    }

    func testAPairingWaitsInTheSameTurnAsTheSignIn() async throws {
        let (env, sync, _) = paired("bo@example.com", onCrescentCloud)
        XCTAssertFalse(sync.isHeld)
        env.account.onSignedIn?()
        XCTAssertTrue(sync.isHeld, "before anything else has had a turn to sync")
        XCTAssertTrue(sync.isSuspended)
        try await waitUntil("where the library is") { sync.hold?.onCloud == true }
    }

    func testAPairingOfTheSameAccountIsHeldOnceItsLibraryIsOnCrescentCloud() async throws {
        let (env, sync, _) = paired("ana@example.com", onCrescentCloud)
        XCTAssertFalse(sync.isSuspended)
        await env.followLibrary(immediately: true)
        XCTAssertEqual(sync.hold, .init(account: "ana@example.com", onCloud: true))
        XCTAssertEqual(sync.state, .paired)
    }

    func testAPairingHeldForAnotherAccountStaysEvenIfThatLibraryLaterGoesElsewhere() async throws {
        let (env, sync, service) = paired("bo@example.com", onCrescentCloud)
        await env.accountSignedIn()
        service.on(lookupPath, notHosted)          // (the script's next answer)
        await env.followLibrary(immediately: true)
        await env.followLibrary(immediately: true)
        XCTAssertTrue(sync.isHeld)
        XCTAssertEqual(sync.state, .paired)
        XCTAssertEqual(sync.hubAccount, "bo@example.com")
    }

    func testAnAccountNotOnCrescentCloudKeepsOrStartsOverItsPairingAsBefore() async throws {
        do {
            let (env, sync, _) = paired(nil, notHosted)
            await env.accountSignedIn()
            XCTAssertFalse(sync.isHeld)
            XCTAssertEqual(sync.state, .paired)
            XCTAssertEqual(sync.hubAccount, "ana@example.com")
        }
        do {
            let (env, sync, _) = paired("bo@example.com", notHosted)
            await env.accountSignedIn()
            XCTAssertFalse(sync.isHeld)
            XCTAssertEqual(sync.state, .unpaired, "another account's computer: this one starts over, as before")
        }
    }

    func testWithoutAnAnswerThePairingStaysHeld() async throws {
        let (env, sync, _) = paired("bo@example.com", .none)
        await env.accountSignedIn()
        XCTAssertEqual(sync.hold, .init(account: "ana@example.com", onCloud: false))
        XCTAssertEqual(sync.state, .paired)
        XCTAssertEqual(sync.hubAccount, "bo@example.com")
    }
}

// MARK: - What the screens say

@MainActor
final class CloudStatusTests: XCTestCase {
    private func input(_ engine: SyncEngine.State = .unpaired, signedIn: Bool = true, link: AccountLink.Status = .idle) -> SyncStatus.Input {
        SyncStatus.Input(engine: engine, signedIn: signedIn, email: "ana@example.com", link: link, linkOwnsPairing: false,
                         localNetwork: .unknown, cleanupFailed: false, cleanupMessage: nil)
    }

    func testAskingToJoinSaysWhereThingsStand() {
        var shown = input()
        shown.cloud = .waiting
        var status = SyncStatus.make(shown)
        XCTAssertEqual(status.id, "cloudWaiting")
        XCTAssertEqual(status.title, "Waiting for your Mac")
        XCTAssertTrue(status.detail?.contains("lets this iPhone in by itself, with nothing to approve") ?? false, status.detail ?? "")
        XCTAssertEqual(status.actions, [.cancelJoin])

        let cases: [(CloudJoin.Status, String, [SyncStatus.Action])] = [
            (.joining, "cloudJoining", []), (.expired, "cloudExpired", [.tryAgain]), (.cancelled, "cloudCancelled", [.tryAgain]),
            (.unverified, "cloudUnverified", [.tryAgain]), (.planEnded, "cloudPlanEnded", []), (.deviceLimit, "cloudDeviceLimit", [.tryAgain]),
            (.busy, "cloudBusy", []), (.unreachable, "cloudUnreachable", [.tryAgain]),
        ]
        for (cloud, id, actions) in cases {
            shown.cloud = cloud
            status = SyncStatus.make(shown)
            XCTAssertEqual(status.id, id)
            XCTAssertEqual(status.actions, actions, id)
        }
        shown.cloud = .idle
        XCTAssertEqual(SyncStatus.make(shown).id, "linkWaiting", "not on Crescent Cloud: the computer's words")
        shown.plan = .cloud
        XCTAssertEqual(SyncStatus.make(shown).id, "cloudLooking")
        shown.signedIn = false
        XCTAssertEqual(SyncStatus.make(shown).id, "syncSignIn")
    }

    func testAPhoneOnCrescentCloudSaysWhereItStands() {
        var base = input(.paired)
        base.hosted = true
        func made(_ change: (inout SyncStatus.Input) -> Void) -> SyncStatus {
            var shown = base
            change(&shown)
            return SyncStatus.make(shown)
        }
        XCTAssertEqual(made { _ in }.id, "cloudSynced")
        XCTAssertEqual(made { $0.syncing = true }.id, "cloudSyncing")
        XCTAssertEqual(made { $0.problem = .offline }.title, "Offline")
        XCTAssertEqual(made { $0.problem = .planEnded }.id, "cloudSyncPlanEnded")
        XCTAssertTrue(made { $0.problem = .planEnded }.detail?.contains("stays on this iPhone") ?? false)
        XCTAssertEqual(made { $0.problem = .storageFull }.id, "cloudStorageFull")
        let moving = made { $0.problem = .moving }
        XCTAssertEqual(moving.id, "cloudMoving")
        XCTAssertEqual(moving.tone, .waiting)
        XCTAssertEqual(moving.actions, [])
        XCTAssertTrue(moving.detail?.contains("stays on this iPhone") ?? false)
        XCTAssertEqual(made { $0.problem = .deviceLimit }.title, "Device limit reached")
        XCTAssertEqual(made { $0.problem = .mismatch }.id, "cloudMismatch")
        XCTAssertEqual(made { $0.moved = true }.title, "Your library moved")
        XCTAssertTrue(made { $0.moved = true }.detail?.contains("keeps everything") ?? false)
        XCTAssertEqual(made { $0.moved = true; $0.problem = .offline }.id, "cloudMoved")
        XCTAssertEqual(made { $0.engine = .revoked }.title, "A computer removed this iPhone")
        XCTAssertEqual(made { $0.engine = .revoked }.actions, [.reconnectAsNewPhone])
        XCTAssertEqual(made { $0.engine = .revoked; $0.signedIn = false }.actions, [.signIn])
        XCTAssertEqual(made { $0.signedIn = false }.id, "cloudSignedOut")
        XCTAssertEqual(made { $0.signedIn = false }.actions, [.signIn])
        XCTAssertEqual(made { $0.otherAccount = true; $0.problem = .offline; $0.moved = true }.id, "cloudOtherAccount")
        XCTAssertEqual(made { $0.otherAccount = true }.actions, [])
        XCTAssertEqual(made { $0.engine = .needsUpdate }.id, "syncNeedsUpdate")

        var held = input(.paired)
        held.heldForCloud = true
        XCTAssertEqual(SyncStatus.make(held).id, "cloudHeld")
        XCTAssertTrue(SyncStatus.make(held).detail?.contains("Nothing is merged or removed") ?? false)
        held.heldForCloud = false
        XCTAssertEqual(SyncStatus.make(held).id, "cloudChecking")
    }

    /// App Store rule 3.1.1: what has ended or run out is said; nothing is sold.
    func testNoCloudTextSellsAnything() {
        var texts: [String] = []
        let joins: [CloudJoin.Status] = [.idle, .waiting, .joining, .expired, .cancelled, .unverified, .planEnded, .deviceLimit,
                                         .busy, .unreachable]
        for cloud in joins {
            var shown = input()
            shown.cloud = cloud
            shown.plan = .cloud
            let status = SyncStatus.make(shown)
            texts.append(status.title + " " + (status.detail ?? ""))
        }
        for engine in [SyncEngine.State.paired, .revoked, .needsUpdate] {
            for problem in [SyncEngine.CloudProblem.offline, .planEnded, .storageFull, .deviceLimit, .moving, .mismatch] {
                for moved in [false, true] {
                    var shown = input(engine)
                    shown.hosted = true
                    shown.problem = problem
                    shown.moved = moved
                    let status = SyncStatus.make(shown)
                    texts.append(status.title + " " + (status.detail ?? ""))
                }
            }
        }
        for code in ["UNAVAILABLE", "UNAUTHORIZED", "DEVICE_SEQ_GAP", "VERSION_UNSUPPORTED", "SOMETHING"] { texts.append(SyncEngine.friendlyCloud(code)) }
        for text in texts {
            for word in ["buy", "purchase", "price", "subscri", "upgrade", "renew", "pay", "trial", "$", "http", "crescentbrowser.com"] {
                XCTAssertFalse(text.lowercased().contains(word), "\(word): \(text)")
            }
        }
    }
}
