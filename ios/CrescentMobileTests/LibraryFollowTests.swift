import CrescentCore
import Security
import XCTest
@testable import Crescent

// Following a library that moved: when the phone asks where it went, what it does with the answer, and what it never asks. The library and its receipts
// are the protocol's vectors (`HostingVectors`), the places it syncs with are `ScriptedPlace`, and the accounts service is a script.

private let ana = HostedOwner(account: "ana-id", realm: .production)
private let bo = HostedOwner(account: "bo-id", realm: .production)

/// A phone approved for the vectors' vault, on Crescent Cloud.
@MainActor
private final class MovingPhone {
    let vectors: HostingVectors
    let cloud: ScriptedPlace
    /// Crescent Cloud as it is when the library comes back to it: under another key.
    let cloudAgain: ScriptedPlace
    /// The computer the library moves to and from, and the addresses the account link has for it.
    let computer: ScriptedPlace
    var linked: [HubEndpoint] = []
    var signedIn: HostedOwner? = ana
    var time = Date()
    var foreground = false
    /// What the accounts service publishes; `nil` when it cannot be read.
    var receipts: [JSON]? = []
    /// How often the receipts were asked for.
    private(set) var asked = 0
    /// The Hub keys an address was asked for.
    private(set) var sought: [Data] = []
    let defaults = UserDefaults(suiteName: "moving-phone-\(UUID().uuidString)")!
    private let directory = makeTempDirectory("moving-phone")
    private let service = "com.crescentbrowser.ios.tests.moving-\(UUID().uuidString)"

    init() throws {
        vectors = try HostingVectors.load()
        let path = "/v2/vaults/\(vectors.vault)"
        cloud = ScriptedPlace(signer: vectors.privateKey("cloud"), prefix: path)
        cloudAgain = ScriptedPlace(signer: vectors.privateKey("cloud2"), prefix: path)
        computer = ScriptedPlace(signer: vectors.privateKey("desktop"), prefix: "")
        cloud.chain = vectors.chain
        cloudAgain.chain = vectors.chain
        computer.chain = vectors.chain
        let status = SecItemAdd([
            kSecClass: kSecClassGenericPassword, kSecAttrService: service, kSecAttrAccount: "device-signing-key", kSecAttrSynchronizable: false,
            kSecValueData: vectors.scalar("phone1"), kSecAttrLabel: "software", kSecAttrAccessible: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly,
        ] as [CFString: Any] as CFDictionary, nil)
        XCTAssertEqual(status, errSecSuccess)
    }

    /// An engine over this phone's files: a second one is what a relaunch makes.
    func engine() -> SyncEngine {
        var configuration = SyncEngine.Configuration(directory: directory, keyService: service, sealService: service + ".seal", allowSecureEnclave: false)
        let second = vectors.key("cloud2")
        configuration.makeHosted = { [cloud, cloudAgain] in $0.publicKey == second ? cloudAgain : cloud }
        configuration.makeSocket = { _ in FakeSocket(events: []) }
        configuration.makeHTTP = { [computer] _ in computer }
        let sync = SyncEngine(configuration: configuration, now: { [unowned self] in time }, defaults: defaults)
        sync.hostedRealm = .production
        sync.signedInOwner = { [unowned self] in signedIn }
        sync.accountEmail = { [unowned self] in signedIn.map { "\($0.account)@example.com" } }
        sync.isForeground = { [unowned self] in foreground }
        sync.publishedReceipts = { [unowned self] in asked += 1; return receipts }
        sync.linkedAddresses = { [unowned self] key in sought.append(key); return linked }
        sync.nearbyAddresses = { _, _ in [] }
        return sync
    }

    func joined(file: StaticString = #filePath, line: UInt = #line) async throws -> SyncEngine {
        let sync = engine()
        _ = await sync.hostedIdentity()
        let hub = try XCTUnwrap(HostedHub(realm: .production, vault: vectors.vault, publicKey: vectors.key("cloud").base64EncodedString()))
        let expires = Int64(Date().timeIntervalSince1970 * 1000) + 600_000
        let outcome = await sync.joinHosted(hub, record: vectors.phoneRecord, membership: vectors.chain, expiresAt: expires, owner: ana)
        XCTAssertEqual(outcome, .joined, file: file, line: line)
        return sync
    }

    /// Something the person did on the phone, waiting to be sent.
    func write(_ sync: SyncEngine, _ id: String = "waiting") async throws {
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
final class LibraryFollowTests: XCTestCase {
    private var phones: [MovingPhone] = []

    override func tearDown() async throws { phones.forEach { $0.remove() }; phones = [] }

    private func phone() throws -> MovingPhone {
        let phone = try MovingPhone()
        phones.append(phone)
        return phone
    }

    func testARetiredVaultSendsThePhoneLookingForTheComputerAndNothingIsLost() async throws {
        let phone = try phone()
        do {
            let sync = try await phone.joined()
            try await phone.write(sync)
            phone.cloud.gone = true
            phone.receipts = [phone.vectors.up, phone.vectors.home]
            _ = await sync.sync(reason: .userAsked)

            XCTAssertEqual(phone.asked, 1)
            XCTAssertFalse(sync.isHosted)
            XCTAssertEqual(sync.state, .paired)
            XCTAssertTrue(sync.seekingComputer)
            XCTAssertNil(sync.moved)
            XCTAssertNil(sync.lastError, "looking for the computer is no failure to show")
            XCTAssertEqual(sync.queued, 1)
            XCTAssertEqual(sync.hubAccount, "ana-id@example.com", "the computer's pairing is this account's")
            XCTAssertEqual(phone.sought, [phone.vectors.key("desktop")], "the account is asked where that computer is, and no other")
            XCTAssertTrue(sync.mayDisconnect, "a computer that cannot be found must not keep the phone for ever")
            XCTAssertFalse(sync.mayRemoveLibrary)
        }
        let again = phone.engine()          // a relaunch
        await again.start()
        XCTAssertNil(again.lastError)
        XCTAssertFalse(again.isHosted)
        XCTAssertTrue(again.seekingComputer)
        XCTAssertEqual(again.queued, 1)
    }

    func testAPhoneThatWentToAComputerFollowsTheLibraryBackToCrescentCloudAndSendsWhatWaitedOnce() async throws {
        let phone = try phone()
        let vectors = phone.vectors
        let sync = try await phone.joined()
        try await phone.write(sync)
        phone.cloud.gone = true
        phone.receipts = [vectors.up, vectors.home]
        _ = await sync.sync(reason: .userAsked)
        XCTAssertFalse(sync.isHosted)

        phone.receipts = [vectors.up, vectors.home, try vectors.move(after: vectors.home, from: "desktop", to: "cloud2", member: "desktop")]
        _ = await sync.sync(reason: .userAsked)
        XCTAssertTrue(sync.isHosted)
        XCTAssertFalse(sync.seekingComputer)
        XCTAssertEqual(sync.hostedOwner, ana)
        XCTAssertEqual(sync.queued, 0)
        XCTAssertEqual(phone.cloudAgain.sent.count, 1)
        XCTAssertTrue(phone.cloud.sent.isEmpty)
        _ = await sync.sync(reason: .userAsked)
        XCTAssertEqual(phone.cloudAgain.sent.count, 1, "once")
    }

    func testASignedAnswerThatTheLibraryMovedIsFollowedToo() async throws {
        let phone = try phone()
        let sync = try await phone.joined()
        phone.cloud.moved = true
        phone.receipts = [phone.vectors.up, phone.vectors.home]
        _ = await sync.sync(reason: .userAsked)
        XCTAssertFalse(sync.isHosted)
        XCTAssertTrue(sync.seekingComputer)
        XCTAssertNil(sync.moved, "what was said of the place left behind is over")
    }

    func testReceiptsThatDoNotVerifyLeaveThePhoneWhereItWas() async throws {
        let phone = try phone()
        let sync = try await phone.joined()
        try await phone.write(sync)
        var forged = try XCTUnwrap(phone.vectors.home.object)
        var payload = try XCTUnwrap(forged["payload"]?.object)
        payload["destination"] = .string(phone.vectors.key("cloud2").base64EncodedString())
        forged["payload"] = .object(payload)
        phone.cloud.gone = true
        phone.receipts = [phone.vectors.up, .object(forged)]
        _ = await sync.sync(reason: .userAsked)
        XCTAssertTrue(sync.isHosted)
        XCTAssertFalse(sync.seekingComputer)
        XCTAssertEqual(sync.queued, 1)

        phone.cloud.gone = false
        _ = await sync.sync(reason: .userAsked)
        XCTAssertEqual(phone.cloud.sent.count, 1, "the place it had still has its pin")
        XCTAssertTrue(phone.cloudAgain.requests.isEmpty)
    }

    func testNothingIsAskedOfTheAccountWhileSignedOutOrInAnotherAccount() async throws {
        for other in [nil, bo] {
            let phone = try phone()
            let sync = try await phone.joined()
            phone.cloud.gone = true
            phone.receipts = nil          // (the accounts service did not answer)
            _ = await sync.sync(reason: .userAsked)
            XCTAssertEqual(phone.asked, 1)

            phone.signedIn = other
            await sync.accountChanged()
            phone.time += 86_400
            _ = await sync.sync(reason: .userAsked)
            let followed = await sync.followIfDue(userAsked: true)
            XCTAssertFalse(followed)
            XCTAssertEqual(phone.asked, 1, "\(String(describing: other?.account))")

            phone.signedIn = ana
            await sync.accountChanged()
            _ = await sync.sync(reason: .userAsked)
            XCTAssertEqual(phone.asked, 2, "its own account asks again")
        }
    }

    func testALookThatFindsNothingWaitsLongerEachTime() async throws {
        XCTAssertEqual(SyncEngine.followBackoff(afterFailures: 1), 60)
        XCTAssertEqual(SyncEngine.followBackoff(afterFailures: 2), 120)
        XCTAssertEqual(SyncEngine.followBackoff(afterFailures: 40), 1800)

        let phone = try phone()
        let sync = try await phone.joined()
        phone.cloud.gone = true
        _ = await sync.sync(reason: .manual)
        XCTAssertEqual(phone.asked, 1)
        _ = await sync.sync(reason: .manual)
        XCTAssertEqual(phone.asked, 1)
        phone.time += 59
        _ = await sync.sync(reason: .manual)
        XCTAssertEqual(phone.asked, 1)
        phone.time += 2
        _ = await sync.sync(reason: .manual)
        XCTAssertEqual(phone.asked, 2)
        phone.time += 119
        _ = await sync.sync(reason: .manual)
        XCTAssertEqual(phone.asked, 2)
        phone.time += 2
        _ = await sync.sync(reason: .manual)
        XCTAssertEqual(phone.asked, 3)
        _ = await sync.sync(reason: .userAsked)
        XCTAssertEqual(phone.asked, 4, "a person who asks is not made to wait")
    }

    func testAVaultThatProvesNothingIsNotKeptAwake() async throws {
        let phone = try phone()
        phone.foreground = true
        let sync = try await phone.joined()
        sync.watchForChanges()
        XCTAssertTrue(sync.isWatchingForChanges)
        phone.cloud.gone = true
        _ = await sync.sync(reason: .userAsked)
        XCTAssertFalse(sync.isWatchingForChanges, "no change socket to a vault that proves nothing")
        sync.watchForChanges()
        XCTAssertFalse(sync.isWatchingForChanges)
        phone.cloud.gone = false
        _ = await sync.sync(reason: .userAsked)
        XCTAssertTrue(sync.isWatchingForChanges, "and it is listened to again once it signs its answers")
        sync.stopWatchingForChanges()
    }

    func testNothingIsAskedOfTheAccountWhileThePlaceAnswersAsItShould() async throws {
        let phone = try phone()
        let sync = try await phone.joined()
        _ = await sync.sync(reason: .userAsked)
        XCTAssertEqual(phone.asked, 0, "the place answered, signed")
    }

    // MARK: On the computer it moved to

    private let atHome = HubEndpoint(host: "192.168.1.20", port: 8790)

    /// A phone that followed its library off Crescent Cloud and has found the computer.
    private func phoneAtTheComputer() async throws -> (MovingPhone, SyncEngine) {
        let phone = try phone()
        let sync = try await phone.joined()
        try await phone.write(sync)
        phone.cloud.gone = true
        phone.receipts = [phone.vectors.up, phone.vectors.home]
        _ = await sync.sync(reason: .userAsked)
        XCTAssertTrue(sync.seekingComputer)
        phone.linked = [atHome]
        _ = await sync.sync(reason: .userAsked)
        return (phone, sync)
    }

    func testTheComputerIsSyncedWithOnceTheAccountHasAnAddressOfIt() async throws {
        let (phone, sync) = try await phoneAtTheComputer()
        XCTAssertEqual(phone.sought, [phone.vectors.key("desktop"), phone.vectors.key("desktop")], "asked again until one answered")
        XCTAssertFalse(sync.seekingComputer, "it answered")
        XCTAssertTrue(sync.syncsWithComputer)
        XCTAssertNil(sync.lastError)
        XCTAssertEqual(sync.queued, 0)
        XCTAssertEqual(phone.computer.sent.count, 1)
        XCTAssertTrue(phone.cloud.sent.isEmpty)
    }

    func testAComputerThatHandsTheLibraryOnIsFollowedFrom() async throws {
        let (phone, sync) = try await phoneAtTheComputer()
        let vectors = phone.vectors
        phone.computer.moved = true
        phone.receipts = nil
        _ = await sync.sync(reason: .userAsked)
        XCTAssertEqual(sync.moved, .service, "the computer said so, signed")
        XCTAssertTrue(sync.mayDisconnect)

        phone.receipts = [vectors.up, vectors.home, try vectors.move(after: vectors.home, from: "desktop", to: "cloud2", member: "desktop")]
        _ = await sync.sync(reason: .userAsked)
        XCTAssertTrue(sync.isHosted)
        XCTAssertNil(sync.moved)
    }

    func testAPairingHeldForALibraryOnCrescentCloudFollowsItThere() async throws {
        let (phone, sync) = try await phoneAtTheComputer()
        let vectors = phone.vectors
        let asked = phone.asked
        sync.holdPairing()          // (the account says its library is on Crescent Cloud; the computer still answers)
        XCTAssertTrue(sync.isHeld)
        phone.receipts = [vectors.up, vectors.home, try vectors.move(after: vectors.home, from: "desktop", to: "cloud2", member: "desktop")]
        _ = await sync.sync(reason: .userAsked)
        XCTAssertEqual(phone.asked, asked + 1)
        XCTAssertTrue(sync.isHosted)
        XCTAssertFalse(sync.isHeld)
    }

    func testAPhoneThatWentToAComputerAsksNothingForAnotherAccount() async throws {
        let phone = try phone()
        let sync = try await phone.joined()
        phone.cloud.gone = true
        phone.receipts = [phone.vectors.up, phone.vectors.home]
        _ = await sync.sync(reason: .userAsked)
        XCTAssertFalse(sync.isHosted)
        let asked = phone.asked

        phone.signedIn = bo
        await sync.accountChanged()
        _ = await sync.sync(reason: .userAsked)
        let followed = await sync.followIfDue(userAsked: true)
        XCTAssertFalse(followed)
        XCTAssertEqual(phone.asked, asked)

        phone.signedIn = ana
        await sync.accountChanged()
        _ = await sync.sync(reason: .userAsked)
        XCTAssertEqual(phone.asked, asked + 1, "its own account asks again")
    }

    // MARK: A stop, or a sign-out, part of the way

    func testTheLibrarysAccountIsNotedBeforeTheCoreIsAskedToMoveIt() async throws {
        let phone = try phone()
        let sync = try await phone.joined()
        // (a receipt the chain this phone knows cannot carry: the core asks for a longer one, from the computer, in the middle of following)
        var later = try XCTUnwrap(phone.vectors.home.object)
        var payload = try XCTUnwrap(later["payload"]?.object)
        payload["membershipIndex"] = 4
        later["payload"] = .object(payload)
        var noted: String?
        sync.linkedAddresses = { [unowned sync] _ in noted = sync.hubAccount; return [] }
        phone.cloud.gone = true
        phone.receipts = [phone.vectors.up, .object(later)]
        _ = await sync.sync(reason: .userAsked)
        XCTAssertEqual(noted, "ana-id@example.com", "so that there is never a library on a computer without its account")
        XCTAssertTrue(sync.isHosted, "and nothing moved")
    }

    func testAPhoneThatNeverWasOnCrescentCloudIsNotedAsItsAccountsWhenItFollowsThere() async throws {
        let phone = try phone()
        let vectors = phone.vectors
        do {
            let sync = try await phone.joined()
            phone.cloud.gone = true
            phone.receipts = [vectors.up, vectors.home]
            _ = await sync.sync(reason: .userAsked)
            try await phone.write(sync)
        }
        phone.defaults.removeObject(forKey: "syncHostedOwner")          // (as on a phone that was paired with its computer to begin with)
        let again = phone.engine()
        await again.start()
        XCTAssertNil(again.hostedOwner)
        phone.receipts = [vectors.up, vectors.home, try vectors.move(after: vectors.home, from: "desktop", to: "cloud2", member: "desktop")]
        _ = await again.sync(reason: .userAsked)
        XCTAssertTrue(again.isHosted)
        XCTAssertEqual(again.hostedOwner, ana)
        XCTAssertFalse(again.isSuspended)
        XCTAssertEqual(again.queued, 0)
        XCTAssertEqual(phone.cloudAgain.sent.count, 1)
    }

    func testAStopBeforeTheAppNotedThatItWentToAComputerStillLeavesItLookingForIt() async throws {
        let phone = try phone()
        do {
            let sync = try await phone.joined()
            phone.cloud.gone = true
            phone.receipts = [phone.vectors.up, phone.vectors.home]
            _ = await sync.sync(reason: .userAsked)
            try await phone.write(sync)          // (something that only a computer it reaches can take)
        }
        phone.defaults.removeObject(forKey: "syncSeekingComputer")          // (the core had followed, and the app had not written this yet)
        let again = phone.engine()
        await again.start()
        XCTAssertFalse(again.seekingComputer)
        phone.linked = [atHome]
        _ = await again.sync(reason: .userAsked)
        XCTAssertEqual(again.queued, 0, "the account was asked where the computer is, and it was reached")
        XCTAssertEqual(phone.computer.sent.count, 1)
    }

    func testAStopBeforeTheAppNotedThatItFollowedTakesBackWhatWasSaidOfTheOldPlace() async throws {
        let phone = try phone()
        let noted = ["syncHostedMoved", "syncMovedFrom"]
        do {
            let sync = try await phone.joined()
            phone.cloud.moved = true
            phone.receipts = nil
            _ = await sync.sync(reason: .userAsked)
            XCTAssertEqual(sync.moved, .service)
            let before = noted.map { phone.defaults.object(forKey: $0) }
            phone.receipts = [phone.vectors.up, phone.vectors.home]
            _ = await sync.sync(reason: .userAsked)
            XCTAssertNil(sync.moved)
            for (key, value) in zip(noted, before) { phone.defaults.set(try XCTUnwrap(value), forKey: key) }
        }
        let again = phone.engine()
        await again.start()
        XCTAssertNil(again.moved)
    }

    func testAPollLeavesAVaultThatSignsNothingAlone() async throws {
        let phone = try phone()
        let sync = try await phone.joined()
        phone.cloud.gone = true
        for _ in 0 ..< 6 { _ = await sync.sync(reason: .userAsked) }          // (failures enough for the wait to pass a poll's usual half minute)
        let requests = phone.cloud.requests.count
        phone.time += SyncEngine.pollBackoffLimit + 1
        _ = await sync.sync(reason: .poll)
        XCTAssertEqual(phone.cloud.requests.count, requests)
    }

    // MARK: What the account is asked

    /// What `GET /api/hosted-hub/handover?after=<index>` answers, as the accounts service writes it; the phone reads `moves` and `more`.
    private func handover(_ moves: [String], more: Bool, listedAs name: String = "moves") -> AccountResponse {
        let text = #"{"hosting":"cloud","relationship":"owner","vault":"a-vault","hubPublicKey":"a-key","\#(name)":[\#(moves.joined(separator: ","))],"more":\#(more)}"#
        return AccountResponse(status: 200, body: Data(text.utf8))
    }

    func testReceiptsAreReadPageByPage() async {
        func page(_ indexes: [Int], more: Bool) -> AccountResponse {
            handover(indexes.map { #"{"payload":{"index":\#($0)}}"# }, more: more)
        }
        func read(_ answers: [String: AccountResponse]) async -> (receipts: [Int64]?, asked: [String]) {
            var asked: [String] = []
            let all = await HostingReceipts.all { path in asked.append(path); return answers[path] }
            return (all.map { $0.compactMap { $0["payload"]?["index"]?.int } }, asked)
        }
        let base = "/api/hosted-hub/handover"
        var got = await read(["\(base)?after=0": page([1, 2], more: true), "\(base)?after=2": page([3], more: false)])
        XCTAssertEqual(got.receipts, [1, 2, 3])
        XCTAssertEqual(got.asked, ["\(base)?after=0", "\(base)?after=2"])

        got = await read(["\(base)?after=0": handover([#"{"payload":{"index":1}}"#], more: false, listedAs: "receipts")])
        XCTAssertNil(got.receipts, "the list is `moves`: an answer without it is not read as a library that never moved")

        got = await read(["\(base)?after=0": AccountResponse(status: 404, body: Data(#"{"error":"not_found"}"#.utf8))])
        XCTAssertEqual(got.receipts, [], "a library that never moved")
        got = await read(["\(base)?after=0": AccountResponse(status: 500, body: Data())])
        XCTAssertNil(got.receipts)
        got = await read([:])          // signed out
        XCTAssertNil(got.receipts)
        got = await read(["\(base)?after=0": page([1], more: true), "\(base)?after=1": page([1], more: true)])
        XCTAssertNil(got.receipts, "a page that does not move on is not asked for again and again")
        XCTAssertEqual(got.asked.count, 2)
    }

    func testTheAppAsksTheAccountsServiceForTheReceipts() async throws {
        let service = ScriptedAccounts()
        service.on("/api/hosted-hub/handover?after=0", handover([#"{"payload":{"index":1}}"#], more: false))
        let store = AccountStore(origin: URL(string: "https://accounts-test-\(UUID().uuidString.lowercased()).example")!)
        defer { store.delete() }
        store.save(.init(token: "phone-token", account: AccountInfo(name: "Ana", email: "ana@example.com", plan: .cloud, id: "ana-id")))
        let account = AccountModel(origin: AccountRules.productionOrigin, transport: service, store: store, sleep: AccountModelTests.quickSleep)
        account.load()
        let env = makeEnvironment(sync: SyncEngine(configuration: .init(directory: makeTempDirectory("asks"), keyService: "asks", sealService: "asks.seal",
                                                                         allowSecureEnclave: false),
                                                   defaults: UserDefaults(suiteName: "asks-\(UUID().uuidString)")!), account: account)
        defer { env.accountLink.stop() }
        let receipts = await env.sync.publishedReceipts()
        XCTAssertEqual(receipts?.compactMap { $0["payload"]?["index"]?.int }, [1])
    }

    func testAQueryReachesTheAccountsServiceAsAQuery() async {
        final class Capture: URLProtocol, @unchecked Sendable {
            nonisolated(unsafe) static var seen: [URL] = []
            override class func canInit(with request: URLRequest) -> Bool { true }
            override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
            override func startLoading() {
                Self.seen.append(request.url!)
                client?.urlProtocol(self, didReceive: HTTPURLResponse(url: request.url!, statusCode: 200, httpVersion: nil, headerFields: [:])!, cacheStoragePolicy: .notAllowed)
                client?.urlProtocol(self, didLoad: Data("{}".utf8))
                client?.urlProtocolDidFinishLoading(self)
            }
            override func stopLoading() {}
        }
        Capture.seen = []
        let transport = URLSessionAccountTransport(origin: URL(string: "https://accounts.crescentbrowser.com")!, protocolClasses: [Capture.self])
        _ = await transport.send(AccountRequest(method: "GET", path: "/api/hosted-hub/handover?after=8", body: nil, token: "t"))
        XCTAssertEqual(Capture.seen.map(\.absoluteString), ["https://accounts.crescentbrowser.com/api/hosted-hub/handover?after=8"])
    }

    func testOnlyACodeForThePinnedKeyGivesAnAddress() async throws {
        let vectors = try HostingVectors.load()
        func ready(_ key: String) -> AccountResponse {
            let code = JSON.object(["vault": .string(vectors.vault), "hub": .string(vectors.key(key).base64EncodedString()),
                                    "routes": [["k": "ip", "host": "192.168.1.20", "port": 8790]]]).serialized().base64EncodedString()
                .replacingOccurrences(of: "+", with: "-").replacingOccurrences(of: "/", with: "_").replacingOccurrences(of: "=", with: "")
            return AccountResponse(status: 200, body: Data(#"{"state":"ready","code":"crescent-pair://v2?d=\#(code)"}"#.utf8))
        }
        let id = "link-0123456789abcdef"
        let service = ScriptedAccounts()
        service.on("/api/link", AccountResponse(status: 201, body: Data(#"{"id":"\#(id)"}"#.utf8)))
        service.on("/api/link/\(id)", AccountResponse(status: 200, body: Data(#"{"state":"waiting"}"#.utf8)), ready("stranger"),
                   AccountResponse(status: 200, body: Data()), ready("desktop"), AccountResponse(status: 200, body: Data()))
        let store = AccountStore(origin: URL(string: "https://accounts-test-\(UUID().uuidString.lowercased()).example")!)
        defer { store.delete() }
        store.save(.init(token: "phone-token", account: AccountInfo(name: "Ana", email: "ana@example.com", plan: .cloud, id: "ana-id")))
        let account = AccountModel(origin: AccountRules.productionOrigin, transport: service, store: store, sleep: AccountModelTests.quickSleep)
        account.load()
        let lookup = ComputerLookup(account: account, deviceModel: { "iPhone" })
        let key = vectors.key("desktop")

        var found = await lookup.addresses(of: key)          // asks to be linked
        XCTAssertEqual(found, [])
        found = await lookup.addresses(of: key)              // no computer has answered
        XCTAssertEqual(found, [])
        XCTAssertEqual(service.sent("/api/link").count, 1, "one request, asked about")
        found = await lookup.addresses(of: key)              // another computer answers
        XCTAssertEqual(found, [])
        _ = await lookup.addresses(of: key)
        found = await lookup.addresses(of: key)
        XCTAssertEqual(found, [HubEndpoint(host: "192.168.1.20", port: 8790)])
        XCTAssertEqual(service.requests.filter { $0.method == "DELETE" }.count, 2, "a code is taken back once it is read")
    }
}
