import CrescentCore
import Security
import XCTest
@testable import Crescent

// The end of a Crescent Cloud plan: what is read from the accounts service and kept, which screen it makes, what it says, and the two ways out of a
// connection that cannot go on (a held pairing, and a library of Crescent Cloud on this iPhone).

private let ana = HostedOwner(account: "ana-id", realm: .production)
private let bo = HostedOwner(account: "bo-id", realm: .production)
private let english = Locale(identifier: "en_US")
private let utc = TimeZone(identifier: "UTC")!
/// 15 January 2027, 08:00 UTC, in milliseconds.
private let ends: Int64 = 1_800_000_000_000

private func session(_ planEnd: String?) -> Data {
    let field = planEnd.map { #","planEnd":\#($0)"# } ?? ""
    return Data(#"{"session":{},"user":{"id":"ana-id","name":"Ana","email":"ana@example.com","plan":"cloud"\#(field)}}"#.utf8)
}

private func parsed(_ json: String) -> PlanEnd? {
    guard case .signedIn(let info) = AccountRules.parseSession(status: 200, session(json)) else { return nil }
    return info.planEnd
}

private func end(_ phase: PlanEnd.Phase, target: String? = nil, moving: Bool = false, short: PlanEnd.Shortage? = nil, dated: Bool = true) -> PlanEnd {
    PlanEnd(phase: phase, endsAt: dated ? Date(timeIntervalSince1970: TimeInterval(ends) / 1000) : nil, target: target, moving: moving,
            movedTo: nil, shortOfSpace: short)
}

private func notice(_ planEnd: PlanEnd?, syncsWithComputer: Bool = false) -> PlanNotice? {
    PlanNotice.make(planEnd, syncsWithComputer: syncsWithComputer, locale: english, timeZone: utc)
}

/// Every phase with and without the things a notice may name.
private let everyEnd: [PlanEnd] = PlanEnd.Phase.all.flatMap { phase in
    [end(phase), end(phase, target: "Studio"), end(phase, target: "Studio", moving: true),
     end(phase, target: "Studio", short: .init(computer: "Studio")), end(phase, short: .init()), end(phase, moving: true, dated: false)]
}

private extension PlanEnd.Phase {
    static let all: [PlanEnd.Phase] = [.planned, .ended, .moved, .returning, .deleted]
}

@MainActor
final class PlanEndTests: XCTestCase {
    private var stores: [AccountStore] = []

    override func tearDown() async throws { stores.forEach { $0.delete() }; stores = [] }

    private func signedIn(_ transport: any AccountTransport, planEnd: PlanEnd? = nil) -> AccountModel {
        let store = AccountStore(origin: URL(string: "https://accounts-test-\(UUID().uuidString.lowercased()).example")!)
        stores.append(store)
        store.save(.init(token: "phone-token", account: AccountInfo(name: "Ana", email: "ana@example.com", plan: .cloud, id: "ana-id", planEnd: planEnd)))
        let account = AccountModel(origin: AccountRules.productionOrigin, transport: transport, store: store, sleep: AccountModelTests.quickSleep)
        account.load()
        return account
    }

    // MARK: Reading and keeping it

    func testTheSessionSaysWhereThePlanStands() throws {
        let read = try XCTUnwrap(parsed("""
        {"phase":"planned","reason":"cancel","endsAt":\(ends),"deleteAt":1,"target":{"id":"i","name":"Studio"},"moving":true,
         "movedTo":{"name":"Laptop","at":2},"problem":{"reason":"insufficient_space","computer":"Den"}}
        """))
        XCTAssertEqual(read, PlanEnd(phase: .planned, endsAt: Date(timeIntervalSince1970: TimeInterval(ends) / 1000), target: "Studio", moving: true,
                                     movedTo: "Laptop", shortOfSpace: .init(computer: "Den")))
        for phase in PlanEnd.Phase.all { XCTAssertEqual(parsed(#"{"phase":"\#(phase.rawValue)"}"#)?.phase, phase) }
        XCTAssertNil(parsed("null"), "nothing is ending")
        XCTAssertNil(parsed(#"{"phase":"none","moving":true}"#))
        XCTAssertNil(parsed(#"{"phase":"sold"}"#), "a phase this version does not know says nothing")
        XCTAssertNil(parsed(#"[1]"#))

        let bare = try XCTUnwrap(parsed(#"{"phase":"ended","endsAt":null,"target":null,"moving":false,"problem":{"reason":"other","computer":"Den"}}"#))
        XCTAssertEqual(bare, PlanEnd(phase: .ended), "a problem this version does not know is not the shortage of space")
        XCTAssertEqual(parsed(#"{"phase":"ended","problem":{"reason":"insufficient_space","computer":null}}"#)?.shortOfSpace, .init(computer: nil))
    }

    func testAComputersNameIsOneLineOfModestLength() {
        XCTAssertEqual(PlanEnd.name("  Ana’s Mac\n"), "Ana’s Mac")
        XCTAssertEqual(PlanEnd.name("A\nB\u{0}C"), "A B C")
        XCTAssertEqual(PlanEnd.name(String(repeating: "x", count: 500))?.count, 64)
        XCTAssertNil(PlanEnd.name("  \n "))
        XCTAssertNil(PlanEnd.name(4))
    }

    func testTheLastAnswerIsKeptForALaunchWithoutNetworkAndReplacedByTheNext() async throws {
        let service = ScriptedAccounts()
        service.on("get-session", AccountResponse(status: 200, body: session(#"{"phase":"ended","target":{"name":"Studio"}}"#)))
        let account = signedIn(service)
        XCTAssertNil(account.account?.planEnd)
        await account.refresh()
        XCTAssertEqual(account.account?.planEnd?.phase, .ended)

        let store = try XCTUnwrap(stores.last)
        let offline = AccountModel(origin: AccountRules.productionOrigin, transport: ScriptedAccounts(), store: store, sleep: AccountModelTests.quickSleep)
        offline.load()
        XCTAssertEqual(offline.account?.planEnd?.target, "Studio", "kept with the session")
        await offline.refresh()          // no answer
        XCTAssertEqual(offline.account?.planEnd?.phase, .ended)

        let later = ScriptedAccounts()
        later.on("get-session", AccountResponse(status: 200, body: session("null")))
        let back = AccountModel(origin: AccountRules.productionOrigin, transport: later, store: store, sleep: AccountModelTests.quickSleep)
        back.load()
        await back.refresh()
        XCTAssertNil(back.account?.planEnd, "what is over is not kept")
    }

    func testASessionSavedBeforeThePlanWasReadStillOpens() throws {
        let old = Data(#"{"name":"Ana","email":"ana@example.com","plan":"cloud","id":"ana-id"}"#.utf8)
        let info = try JSONDecoder().decode(AccountInfo.self, from: old)
        XCTAssertEqual(info.id, "ana-id")
        XCTAssertNil(info.planEnd)
    }

    // MARK: Which screen, and its words

    func testAPlanThatStillRunsIsABannerThatNamesTheDayAndTheComputer() {
        let planned = notice(end(.planned, target: "Studio"))
        XCTAssertEqual(planned, PlanNotice(blocking: false, id: "planPlanned", title: nil,
                                           text: "Your Crescent Cloud plan ends on January 15, 2027. Your synced data moves to Studio."))
        XCTAssertEqual(notice(end(.planned))?.text, "Your Crescent Cloud plan ends on January 15, 2027. "
                       + "Open Crescent Browser on one of your computers and make it your Hub before then.")
        XCTAssertEqual(notice(end(.planned, dated: false))?.text.hasPrefix("Your Crescent Cloud plan is ending."), true)
        XCTAssertEqual(notice(end(.planned, target: "Studio", moving: true)),
                       PlanNotice(blocking: false, id: "planMoving", title: nil, text: "Your synced data is moving to Studio."))
        XCTAssertEqual(notice(end(.planned, moving: true))?.text, "Your synced data is moving to your computer.")
        let short = notice(end(.planned, target: "Studio", moving: true, short: .init(computer: "Studio")))
        XCTAssertEqual(short?.id, "planShort")
        XCTAssertEqual(short?.blocking, false)
        XCTAssertEqual(short?.text, "Studio doesn’t have enough space for your synced data. "
                       + "Open Crescent Browser on one of your computers to choose another one, or free up space there.")
        XCTAssertEqual(notice(end(.planned, short: .init()))?.text.hasPrefix("Your computer doesn’t have enough space"), true)
    }

    func testAPlanThatIsOverTakesTheScreenAndPointsToAComputer() {
        XCTAssertEqual(notice(end(.ended, target: "Studio")),
                       PlanNotice(blocking: true, id: "planEnded", title: "Sync is paused",
                                  text: "Your Crescent Cloud plan has ended. Open Crescent Browser on Studio to make it your Hub. "
                                    + "Your iPhone syncs again once it has."))
        XCTAssertEqual(notice(end(.ended))?.text.contains("Open Crescent Browser on one of your computers to make it your Hub."), true)
        let moving = notice(end(.ended, target: "Studio", moving: true))
        XCTAssertEqual(moving?.id, "planEndedMoving")
        XCTAssertEqual(moving?.text.contains("moving to Studio"), true)
        let short = notice(end(.ended, short: .init(computer: "Den")))
        XCTAssertEqual(short?.id, "planEndedShort")
        XCTAssertEqual(short?.blocking, true)
        XCTAssertEqual(short?.text.contains("Den doesn’t have enough space"), true)
        let deleted = notice(end(.deleted))
        XCTAssertEqual(deleted?.blocking, true)
        XCTAssertEqual(deleted?.title, "Sync is paused")
        XCTAssertEqual(deleted?.text.hasPrefix("Crescent Cloud deleted your synced data."), true)
        XCTAssertEqual(deleted?.text.contains("start a new Hub from its own copy"), true)
        XCTAssertEqual(deleted?.text.contains("Everything on this iPhone stays here."), true)
    }

    func testNothingIsSaidOfAPhoneThatAlreadySyncsWithAComputerOrOfTheSyncStatusesPhases() {
        for planEnd in everyEnd { XCTAssertNil(notice(planEnd, syncsWithComputer: true), "\(planEnd)") }
        XCTAssertNil(notice(nil))
        for planEnd in everyEnd where planEnd.phase == .moved || planEnd.phase == .returning { XCTAssertNil(notice(planEnd), "\(planEnd)") }
    }

    /// App Store rule 3.1.1: what has ended is said; nothing is sold, and no computer is chosen from the phone.
    func testNoPlanTextSellsAnythingOrOffersAChoiceOnThePhone() {
        let statuses = everyEnd.flatMap { planEnd in
            [true, false].map { hosted in
                var input = SyncStatus.Input(engine: .paired, signedIn: true, email: "ana@example.com", link: .idle, linkOwnsPairing: false,
                                             localNetwork: .granted, cleanupFailed: false, cleanupMessage: nil)
                input.hosted = hosted
                input.planEnd = planEnd
                input.seeking = !hosted
                let status = SyncStatus.make(input)
                return status.title + " " + (status.detail ?? "")
            }
        }
        let notices = everyEnd.compactMap { notice($0) }.map { ($0.title ?? "") + " " + $0.text }
        for text in statuses + notices {
            for never in ["buy", "purchase", "subscribe", "subscription", "renew", "upgrade", "price", "pay", "$", "€", "£", "http", "choose a computer"] {
                XCTAssertFalse(text.localizedCaseInsensitiveContains(never), "\(never): \(text)")
            }
        }
    }

    // MARK: The sync status

    private func input(_ engine: SyncEngine.State = .paired, planEnd: PlanEnd?) -> SyncStatus.Input {
        var input = SyncStatus.Input(engine: engine, signedIn: true, email: "ana@example.com", link: .idle, linkOwnsPairing: false,
                                     localNetwork: .granted, cleanupFailed: false, cleanupMessage: nil)
        input.planEnd = planEnd
        return input
    }

    func testAPhoneOnCrescentCloudSaysThatThePlanEndedBeforeWhatTheServiceAnswered() {
        var hosted = input(planEnd: end(.ended, target: "Studio"))
        hosted.hosted = true
        hosted.moved = true
        hosted.problem = .planEnded
        var status = SyncStatus.make(hosted)
        XCTAssertEqual(status.id, "cloudEnded")
        XCTAssertEqual(status.detail, notice(end(.ended, target: "Studio"))?.text)
        XCTAssertEqual(status.actions, [])
        hosted.planEnd = end(.deleted)
        XCTAssertEqual(SyncStatus.make(hosted).id, "cloudDeleted")
        hosted.planEnd = end(.moved)
        status = SyncStatus.make(hosted)
        XCTAssertEqual(status.id, "cloudMoved")
        XCTAssertEqual(status.actions, [.tryAgain])
        hosted.planEnd = end(.ended)
        hosted.signedIn = false
        XCTAssertEqual(SyncStatus.make(hosted).id, "cloudSignedOut", "who it is comes first")
        hosted.signedIn = true
        hosted.otherAccount = true
        XCTAssertEqual(SyncStatus.make(hosted).id, "cloudOtherAccount")
    }

    func testAPhoneThatWentToAComputerSaysSyncingThroughItOnlyOnceItDoes() {
        var moved = end(.moved)
        moved.movedTo = "Studio"
        var computer = input(planEnd: moved)
        computer.seeking = true
        var status = SyncStatus.make(computer)
        XCTAssertEqual(status.id, "syncSeeking")
        XCTAssertEqual(status.title, "Looking for Studio")
        XCTAssertEqual(status.actions, [.tryAgain])
        XCTAssertTrue(status.detail?.contains("stays on this iPhone") ?? false)
        computer.planEnd = nil
        XCTAssertEqual(SyncStatus.make(computer).title, "Looking for your computer")

        computer.seeking = false
        computer.planEnd = moved
        status = SyncStatus.make(computer)
        XCTAssertEqual(status.id, "syncThrough")
        XCTAssertEqual(status.title, "Syncing through Studio")
        XCTAssertNil(status.detail)
        var returning = moved
        returning.phase = .returning
        computer.planEnd = returning
        status = SyncStatus.make(computer)
        XCTAssertEqual(status.id, "syncReturning")
        XCTAssertEqual(status.title, "Syncing through Studio")
        XCTAssertEqual(status.detail, "Until your synced data is back on Crescent Cloud.")
        computer.planEnd = end(.returning)          // (no name: nothing is made up)
        XCTAssertEqual(SyncStatus.make(computer).id, "linkSynced")

        computer.moved = true
        status = SyncStatus.make(computer)
        XCTAssertEqual(status.id, "syncMoved")
        XCTAssertEqual(status.actions, [.tryAgain])
        computer.signedIn = false
        XCTAssertEqual(SyncStatus.make(computer).actions, [.signIn])
    }

    func testAHeldPairingSaysWhatWillHappen() {
        var held = input(planEnd: nil)
        held.heldForCloud = true
        let status = SyncStatus.make(held)
        XCTAssertEqual(status.id, "cloudHeld")
        XCTAssertEqual(status.tone, .waiting)
        XCTAssertEqual(status.actions, [.tryAgain])
        XCTAssertTrue(status.detail?.contains("switches over by itself") ?? false)
        XCTAssertTrue(status.detail?.contains("Nothing is merged or removed") ?? false)
    }

    // MARK: The ways out

    private func environment(_ account: AccountModel) -> (AppEnvironment, SyncEngine) {
        let directory = makeTempDirectory("plan-env")
        let name = "com.crescentbrowser.ios.tests.plan-\(UUID().uuidString)"
        addTeardownBlock {
            for item in [name, name + ".seal"] { SecItemDelete([kSecClass: kSecClassGenericPassword, kSecAttrService: item] as CFDictionary) }
            try? FileManager.default.removeItem(at: directory)
        }
        let sync = SyncEngine(configuration: .init(directory: directory, keyService: name, sealService: name + ".seal", allowSecureEnclave: false),
                              defaults: UserDefaults(suiteName: "plan-env-\(UUID().uuidString)")!)
        let env = makeEnvironment(sync: sync, account: account)
        addTeardownBlock { [link = env.accountLink] in await MainActor.run { link.stop() } }
        return (env, sync)
    }

    func testRemovingTheLibrarySignsOutOfItsOwnAccountAndKeepsThePhonesTabs() async throws {
        let service = ScriptedAccounts()
        service.on("sign-out", AccountResponse(status: 200, body: Data("{}".utf8)))
        let (env, sync) = environment(signedIn(service))
        sync.forceForUITest(cloud: ana, state: .paired)
        XCTAssertTrue(sync.mayRemoveLibrary)
        XCTAssertFalse(sync.mayDisconnect)
        let nodes = env.store.nodes.map(\.id)

        await env.removeLibrary()
        XCTAssertEqual(sync.state, .unpaired)
        XCTAssertFalse(sync.isHosted)
        XCTAssertFalse(env.account.isSignedIn, "or it would ask to join the same library again at once")
        XCTAssertEqual(service.sent("sign-out").count, 1)
        XCTAssertEqual(env.store.nodes.map(\.id), nodes)
        XCTAssertTrue(service.requests.allSatisfy { !$0.path.hasPrefix("/api/hosted-hub") }, "nothing of the library on Crescent Cloud is asked or changed")
    }

    func testRemovingAnotherAccountsLibraryLeavesThisAccountSignedIn() async throws {
        let service = ScriptedAccounts()
        let (env, sync) = environment(signedIn(service))
        sync.forceForUITest(cloud: bo, state: .paired)
        XCTAssertTrue(sync.isForAnotherAccount)
        await env.removeLibrary()
        XCTAssertEqual(sync.state, .unpaired)
        XCTAssertTrue(env.account.isSignedIn)
        XCTAssertTrue(service.sent("sign-out").isEmpty)
    }

    func testNothingOfThePlanIsSaidOverAnotherAccountsLibrary() async throws {
        let service = ScriptedAccounts()
        service.on("get-session", AccountResponse(status: 200, body: session(#"{"phase":"ended"}"#)))
        let (env, sync) = environment(signedIn(service))
        sync.forceForUITest(cloud: bo, state: .paired)
        await env.checkPlan()
        XCTAssertNil(env.planNotice)
        sync.forceForUITest(cloud: ana, state: .paired)
        XCTAssertEqual(env.planNotice?.id, "planEnded")
    }

    func testOnlyALibraryOnCrescentCloudIsRemovedThatWay() async throws {
        let service = ScriptedAccounts()
        let (env, sync) = environment(signedIn(service))
        sync.forceForUITest(state: .paired, hubAccount: "ana@example.com")
        XCTAssertFalse(sync.mayRemoveLibrary)
        await env.removeLibrary()
        XCTAssertEqual(sync.state, .paired)
        XCTAssertTrue(env.account.isSignedIn)
    }

    func testAPairingThatIsHeldOrWaitingHasAWayOut() async throws {
        let (_, sync) = environment(signedIn(ScriptedAccounts()))
        sync.forceForUITest(state: .paired, hubAccount: "ana@example.com")
        XCTAssertFalse(sync.mayDisconnect, "on its account's Hub, a signed-in phone stays")
        sync.forceForUITest(hold: .init(account: "ana@example.com", onCloud: true))
        XCTAssertTrue(sync.mayDisconnect)
        sync.releaseHold()
        sync.forceForUITest(seeking: true)
        XCTAssertTrue(sync.mayDisconnect)
        XCTAssertFalse(sync.syncsWithComputer)
        sync.forceForUITest(seeking: false)
        XCTAssertTrue(sync.syncsWithComputer)
    }

    func testTheConfirmationsSayWhatStaysAndThatNothingIsDeletedOnCrescentCloud() {
        for signedIn in [true, false] {
            for another in [true, false] {
                let text = SyncRemoval.library(signedIn: signedIn, anotherAccount: another)
                XCTAssertTrue(text.contains("stay on this iPhone"), text)
                XCTAssertTrue(text.contains("Nothing is deleted on Crescent Cloud."), text)
                XCTAssertTrue(text.contains("Changes not sent yet"), text)
                XCTAssertEqual(text.contains("signs out"), signedIn && !another, text)
            }
            XCTAssertTrue(SyncRemoval.disconnect(signedIn: signedIn).contains("stay"))
        }
        XCTAssertTrue(SyncRemoval.disconnect(signedIn: true).contains("sets up sync again"))
        XCTAssertTrue(SyncRemoval.disconnect(signedIn: false).contains("stays disconnected"))
    }

    // MARK: At the front

    func testComingToTheFrontReadsTheAccountAgainOnlyWhenSignedIn() async throws {
        let service = ScriptedAccounts()
        service.on("get-session", AccountResponse(status: 200, body: session(#"{"phase":"ended"}"#)))
        let (env, _) = environment(signedIn(service))
        await env.checkPlan()
        XCTAssertEqual(env.planNotice?.id, "planEnded")
        XCTAssertEqual(service.sent("get-session").count, 1)

        let silent = ScriptedAccounts()
        let store = AccountStore(origin: URL(string: "https://accounts-test-\(UUID().uuidString.lowercased()).example")!)
        let signedOut = AccountModel(origin: AccountRules.productionOrigin, transport: silent, store: store, sleep: AccountModelTests.quickSleep)
        let (other, _) = environment(signedOut)
        await other.checkPlan()
        XCTAssertNil(other.planNotice)
        XCTAssertTrue(silent.requests.isEmpty)
    }
}
