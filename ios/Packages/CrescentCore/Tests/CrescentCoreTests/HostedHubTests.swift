import CryptoKit
import Foundation
import XCTest
@testable import CrescentCore

/// The phone and Crescent Cloud: what has to be true before a vault is installed, what is believed afterwards, and what stays on the phone whatever
/// the service says. The service here is the native Hub behind SPEC 10's signed paths and answers.
final class HostedHubTests: XCTestCase {

    // MARK: What a vault on Crescent Cloud is

    func testTheTwoServicesHaveTheirOwnOriginsAndTheVaultIsPartOfThePath() throws {
        let key = CryptoProvider().generateSoftwareKey().publicKey.base64EncodedString()
        let vault = "AAAAAAAAAAAAAAAAAAAAAA"
        let production = try XCTUnwrap(HostedHub(realm: .production, vault: vault, publicKey: key))
        let development = try XCTUnwrap(HostedHub(realm: .development, vault: vault, publicKey: key))
        XCTAssertEqual(production.origin.absoluteString, "https://sync.crescentbrowser.com")
        XCTAssertEqual(development.origin.absoluteString, "https://sync-dev.crescentbrowser.com")
        XCTAssertEqual(production.target("/v2/ops?after=3&limit=1000"), "/v2/vaults/\(vault)/v2/ops?after=3&limit=1000")
    }

    func testAVaultOrKeyThatIsNotWhatItSaysIsNoHub() {
        let key = CryptoProvider().generateSoftwareKey().publicKey
        let good = "AAAAAAAAAAAAAAAAAAAAAA"
        XCTAssertNotNil(HostedHub(realm: .production, vault: good, publicKey: key.base64EncodedString()))
        for vault in ["", "AAAA", good + "A", "AAAAAAAAAAAAAAAAAAAAA/", "AAAAAAAAAAAAAAAAAAAAA+", "../../v2/pair/request0", "AAAAAAAAAAAAAAAAAAAAAB"] {
            XCTAssertNil(HostedHub(realm: .production, vault: vault, publicKey: key.base64EncodedString()), vault)
        }
        for bad in ["", "not base64", Data(repeating: 4, count: 65).base64EncodedString(), key.prefix(64).base64EncodedString(), key.base64EncodedString() + "\n"] {
            XCTAssertNil(HostedHub(realm: .production, vault: good, publicKey: bad), bad)
        }
    }

    func testTheDeviceCodeIsTheOneTheDesktopShows() {
        XCTAssertEqual(HostedDeviceCode.code(publicKey: "abc"), "BA78-16BF-8F01")   // chromium/crescent/cloud_account_smoke.cc
    }

    func testTheLimitsOfAVaultsCallsAreThoseOfTheCallNotOfItsPrefix() {
        let prefix = "/v2/vaults/AAAAAAAAAAAAAAAAAAAAAA"
        XCTAssertEqual(HubLimits.responseLimit(forPath: prefix + "/v2/bootstrap"), 48 << 20)
        XCTAssertEqual(HubLimits.responseLimit(forPath: prefix + "/v2/ops?after=0&limit=1000"), 1 << 20)
        XCTAssertEqual(HubLimits.responseLimit(forPath: prefix + "/v2/snapshot"), 48 << 20)
    }

    // MARK: Joining

    func testAnApprovedPhoneJoinsSignsTheWholePathAndSyncsBothWays() async throws {
        let fixture = try await HostedFixture.make()
        let phone = fixture.client()
        let outcome = try await fixture.join(phone)
        XCTAssertEqual(outcome, .joined)
        var status = try await fixture.phone.status()
        XCTAssertEqual(status["role"]?.string, "member")
        XCTAssertEqual(status["hostedHub"]?.bool, true)
        XCTAssertEqual(status["vault"]?.string, fixture.hub.vault)
        XCTAssertEqual(status["hubPublicKey"]?.string, fixture.hub.publicKey.base64EncodedString())

        var report = try await phone.sync()
        XCTAssertTrue(report.ok && report.complete && report.verified, "\(report)")
        _ = try await fixture.phone.command(HostedFixture.newProfile("p", "Made on the phone"))
        report = try await phone.sync()
        XCTAssertEqual(report.sent, 1, "\(report)")
        status = try await fixture.phone.status()
        XCTAssertEqual(status["outbox"]?.int, 0)
        try await fixture.syncDesktop()
        let desktop = try await fixture.desktop.node("p")
        XCTAssertTrue(desktop.text.contains("Made on the phone"), "what the phone sent reached the vault's computer: \(desktop.text)")

        let prefix = "/v2/vaults/\(fixture.hub.vault)/v2/"
        XCTAssertFalse(fixture.service.requests.isEmpty)
        XCTAssertTrue(fixture.service.requests.allSatisfy { $0.path.hasPrefix(prefix) }, "\(fixture.service.requests.map(\.path))")
        XCTAssertEqual(fixture.service.rejected, 0, "every request was signed over the whole path")
    }

    func testARequestCarriesTheDeviceSignatureAndNoOtherCredential() async throws {
        let fixture = try await HostedFixture.make()
        let phone = fixture.client()
        try await fixture.joined(phone)
        _ = try await phone.sync()
        _ = try await fixture.phone.command(HostedFixture.newProfile("p", "P"))
        _ = try await phone.sync()
        let allowed: Set = ["Crescent-Protocol", "Crescent-Device", "Crescent-Timestamp", "Crescent-Nonce", "Crescent-Signature", "Content-Type"]
        for request in fixture.service.requests {
            XCTAssertTrue(Set(request.headers.keys).isSubset(of: allowed), "\(request.path): \(request.headers.keys)")
        }
    }

    func testAnAnswerSignedByAnotherKeyInstallsNothing() async throws {
        let fixture = try await HostedFixture.make()
        let other = CryptoProvider().generateSoftwareKey().publicKey.base64EncodedString()
        let named = try XCTUnwrap(HostedHub(realm: .production, vault: fixture.hub.vault, publicKey: other))   // the account named another key
        let outcome = try await fixture.join(fixture.client(), hub: named)
        XCTAssertEqual(outcome, .unverified("BAD_SIGNATURE"))
        try await assertNothingInstalled(fixture)
    }

    func testAnUnsignedAnswerInstallsNothing() async throws {
        let fixture = try await HostedFixture.make()
        let body = try await fixture.service.bootstrapBody()
        fixture.service.rule = { _ in .unsigned(200, body) }
        var outcome = try await fixture.join(fixture.client())
        XCTAssertEqual(outcome, .unverified("BAD_SIGNATURE"))
        fixture.service.rule = { _ in .unsigned(401, #"{"error":"UNAUTHORIZED"}"#) }
        outcome = try await fixture.join(fixture.client())
        XCTAssertEqual(outcome, .refused("UNAUTHORIZED"), "shown, not believed")
        fixture.service.rule = { _ in .unreachable }
        outcome = try await fixture.join(fixture.client())
        XCTAssertEqual(outcome, .unreachable)
        fixture.service.rule = { _ in .signed(403, #"{"error":"DEVICE_REVOKED"}"#) }
        outcome = try await fixture.join(fixture.client())
        XCTAssertEqual(outcome, .refused("DEVICE_REVOKED"))
        try await assertNothingInstalled(fixture)
    }

    func testAGrantForAnotherDeviceInstallsNothing() async throws {
        let fixture = try await HostedFixture.make()
        let grant = try await fixture.approveAnotherDevice()
        let outcome = try await fixture.join(fixture.client(), record: grant.record, membership: grant.membership)
        XCTAssertEqual(outcome, .unverified("BAD_MEMBERSHIP"))
        try await assertNothingInstalled(fixture)
    }

    func testAGrantForAnotherVaultInstallsNothing() async throws {
        let fixture = try await HostedFixture.make()
        let named = try XCTUnwrap(HostedHub(realm: .production, vault: "AAAAAAAAAAAAAAAAAAAAAA", publicKey: fixture.hub.publicKey.base64EncodedString()))
        fixture.service.answersAnyVault = true                // the service is willing: the records themselves must say which vault they are
        let outcome = try await fixture.join(fixture.client(), hub: named)
        XCTAssertEqual(outcome, .unverified("BAD_MEMBERSHIP"))
        try await assertNothingInstalled(fixture)
    }

    func testAChainThatWentBackSinceTheApprovalInstallsNothing() async throws {
        let fixture = try await HostedFixture.make()
        let asApproved = try await fixture.service.bootstrapBody()
        // The approving computer saw one record more than the service now shows (a device added or removed after this one).
        let later = try await fixture.approveAnotherDevice()
        fixture.service.rule = { _ in .signed(200, asApproved) }
        let outcome = try await fixture.join(fixture.client(), membership: later.membership)
        XCTAssertEqual(outcome, .unverified("BAD_MEMBERSHIP"))
        try await assertNothingInstalled(fixture)
    }

    func testAnApprovalWithNoChainInstallsNothing() async throws {
        let fixture = try await HostedFixture.make()
        let outcome = try await fixture.join(fixture.client(), membership: [])
        XCTAssertEqual(outcome, .unverified("BAD_MEMBERSHIP"))
        try await assertNothingInstalled(fixture)
    }

    func testACheckpointThatDoesNotAgreeWithItselfInstallsNothing() async throws {
        let fixture = try await HostedFixture.make()
        let answer = try await fixture.service.bootstrapBody()
        let genuine = try XCTUnwrap(try JSON(parsing: Data(answer.utf8)).object)
        let changes: [[String: JSON]] = [["head": .int(-1)], ["after": .int(3)], ["head": .int(1), "after": .int(2)], ["head": "9"]]
        for change in changes {
            let body = JSON.object(genuine.merging(change) { _, new in new }).text
            fixture.service.rule = { _ in .signed(200, body) }
            let outcome = try await fixture.join(fixture.client())
            XCTAssertEqual(outcome, .unverified("BAD_REQUEST"), JSON.object(change).text)
        }
        try await assertNothingInstalled(fixture)
    }

    func testAnApprovalThatRanOutIsNotUsed() async throws {
        let fixture = try await HostedFixture.make()
        let phone = fixture.client()
        var outcome = try await fixture.join(phone, expiresAt: fixture.clock.now)
        XCTAssertEqual(outcome, .expired)
        XCTAssertTrue(fixture.service.requests.isEmpty, "nothing is asked with an approval that is over")
        // and one that runs out while the service is answering
        let clock = fixture.clock
        fixture.service.before = { _ in clock.now += 60_000 }
        outcome = try await fixture.join(phone, expiresAt: fixture.clock.now + 30_000)
        XCTAssertEqual(outcome, .expired)
        try await assertNothingInstalled(fixture)
    }

    func testAnAnswerReplayedFromAnEarlierTryInstallsNothing() async throws {
        let fixture = try await HostedFixture.make()
        let phone = fixture.client()
        fixture.service.loseNextAnswer = true                 // signed, kept by whoever is in between, never delivered
        var outcome = try await fixture.join(phone)
        XCTAssertEqual(outcome, .unreachable)
        let old = try XCTUnwrap(fixture.service.lost)
        fixture.service.rule = { _ in .raw(old) }
        outcome = try await fixture.join(phone)
        XCTAssertEqual(outcome, .unverified("BAD_SIGNATURE"), "an answer is signed over the request it answers")
        try await assertNothingInstalled(fixture)
    }

    func testAnApprovalCannotBeUsedASecondTime() async throws {
        let fixture = try await HostedFixture.make()
        let phone = fixture.client()
        var outcome = try await fixture.join(phone)
        XCTAssertEqual(outcome, .joined)
        let asked = fixture.service.requests.count
        outcome = try await fixture.join(phone)
        XCTAssertEqual(outcome, .unverified("NOT_READY"))
        outcome = try await fixture.join(fixture.client())
        XCTAssertEqual(outcome, .unverified("NOT_READY"))
        XCTAssertEqual(fixture.service.requests.count, asked)
    }

    func testAPhonePairedWithAComputerIsNeverMovedToCrescentCloud() async throws {
        let paired = try await PairedFixture.make()
        let hosted = try await HostedFixture.make()
        let before = try await paired.phone.status()
        let phone = HubClient(core: paired.phone, crypto: paired.phoneCrypto, keyHandle: paired.phoneHandle, deviceID: paired.phoneID,
                              realm: .production, makeHosted: { [service = hosted.service] _ in service })
        await phone.pinHubKey(paired.desktopPublicKey)
        let outcome = try await phone.joinHosted(hosted.hub, record: hosted.record, membership: hosted.membership, expiresAt: Int64.max)
        XCTAssertEqual(outcome, .unverified("NOT_READY"))
        let after = try await paired.phone.status()
        XCTAssertEqual(after, before)
        let key = await phone.hubKey
        XCTAssertEqual(key, paired.desktopPublicKey)
        let joined = await phone.hosted
        XCTAssertNil(joined)
        XCTAssertTrue(hosted.service.requests.isEmpty)
    }

    // MARK: Production and development stay apart

    func testAVaultSavedForOneServiceIsNeverOpenedByAnAppOfTheOther() async throws {
        let fixture = try await HostedFixture.make()
        try await fixture.joined(fixture.client())
        _ = try await fixture.client().restoredAndSynced()
        let asked = fixture.service.requests.count
        for realm in [HostedRealm.development, nil] {
            let other = fixture.client(realm: realm)
            try await other.restore()
            let hub = await other.hosted
            XCTAssertNil(hub)
            let answer = await other.call("GET", "/v2/bootstrap")
            XCTAssertTrue(answer.unavailable)
            let report = try await other.sync()
            XCTAssertFalse(report.ok)
            XCTAssertNil(report.gone, "a vault on another service is not a vault that is gone")
        }
        XCTAssertEqual(fixture.service.requests.count, asked, "not one request was made")
        let again = fixture.client()
        try await again.restore()
        let hub = await again.hosted
        XCTAssertEqual(hub, fixture.hub)
        let report = try await again.sync()
        XCTAssertTrue(report.ok, "\(report)")
    }

    // MARK: Syncing

    func testNoComputersAddressIsUsedForAVaultOnCrescentCloud() async throws {
        let fixture = try await HostedFixture.make()
        let made = MadeTransports(signing: .unsigned)
        let phone = HubClient(core: fixture.phone, crypto: fixture.phoneCrypto, keyHandle: fixture.phoneHandle, deviceID: fixture.phoneID,
                              makeHTTP: { made.make(for: $0) }, realm: .production, makeHosted: { [service = fixture.service] _ in service },
                              clock: { [clock = fixture.clock] in clock.now })
        let outcome = try await fixture.join(phone)
        XCTAssertEqual(outcome, .joined)
        await phone.setEndpoint(HubEndpoint(host: "192.168.1.5", port: 7443))
        let reached = await phone.reach([HubEndpoint(host: "192.168.1.5", port: 7443)])
        XCTAssertEqual(reached, .none(nil))
        let report = try await phone.sync()
        XCTAssertTrue(report.ok, "\(report)")
        XCTAssertTrue(made.hubs.isEmpty)
    }

    func testChangesAreKeptWhileThePlanHasEndedAndSentAfterwards() async throws {
        try await assertKeptThenSent(code: "ENTITLEMENT_INACTIVE", status: 403)
    }

    func testChangesAreKeptWhileTheVaultIsFullAndSentAfterwards() async throws {
        try await assertKeptThenSent(code: "STORAGE_FULL", status: 507)
    }

    private func assertKeptThenSent(code: String, status: Int, file: StaticString = #filePath, line: UInt = #line) async throws {
        let fixture = try await HostedFixture.make()
        let phone = fixture.client()
        try await fixture.joined(phone)
        _ = try await phone.sync()
        _ = try await fixture.phone.command(HostedFixture.newProfile("p", "Kept"))
        fixture.service.rule = { request in request.method == "POST" && request.path.hasSuffix("/v2/ops") ? .signed(status, "{\"error\":\"\(code)\"}") : nil }
        var report = try await phone.sync()
        XCTAssertEqual(report.stopped?["error"]?.string, code, file: file, line: line)
        XCTAssertNil(report.gone, file: file, line: line)
        var state = try await fixture.phone.status()
        XCTAssertEqual(state["outbox"]?.int, 1, "the change stays on the phone", file: file, line: line)
        XCTAssertEqual(state["role"]?.string, "member", file: file, line: line)
        fixture.service.rule = nil                             // the plan is back, or there is room again
        report = try await phone.sync()
        XCTAssertEqual(report.sent, 1, "\(report)", file: file, line: line)
        state = try await fixture.phone.status()
        XCTAssertEqual(state["outbox"]?.int, 0, file: file, line: line)
    }

    func testALibraryThatMovedIsNoticedAndEverythingStaysOnThePhone() async throws {
        for (code, status) in [("HUB_MOVED", 410), ("NOT_FOUND", 404), ("VAULT_RETIRED", 410)] {
            for call in ["/v2/ops?", "/v2/ops", "/v2/bootstrap"] {
                let fixture = try await HostedFixture.make()
                let phone = fixture.client()
                try await fixture.joined(phone)
                if call != "/v2/bootstrap" {
                    _ = try await phone.sync()
                    _ = try await fixture.phone.command(HostedFixture.newProfile("p", "Not sent yet"))
                }
                let before = try await fixture.phone.status()
                fixture.service.rule = { request in
                    let hit = call == "/v2/ops?" ? request.path.contains(call) : request.path.hasSuffix(call) && (call != "/v2/ops" || request.method == "POST")
                    return hit ? .signed(status, "{\"error\":\"\(code)\"}") : nil
                }
                let report = try await phone.sync()
                XCTAssertEqual(report.gone, code, "\(code) on \(call): \(report)")
                XCTAssertFalse(report.ok)
                XCTAssertFalse(report.finishedCleanly)
                let after = try await fixture.phone.status()
                XCTAssertEqual(after["outbox"]?.int, before["outbox"]?.int, "\(code) on \(call)")
                XCTAssertEqual(after["vault"]?.string, fixture.hub.vault)
                XCTAssertEqual(after["role"]?.string, "member")
            }
        }
    }

    func testAnUnsignedAnswerNeverSaysTheLibraryMoved() async throws {
        let fixture = try await HostedFixture.make()
        let phone = fixture.client()
        try await fixture.joined(phone)
        _ = try await phone.sync()
        fixture.service.rule = { _ in .unsigned(404, #"{"error":"NOT_FOUND"}"#) }
        let report = try await phone.sync()
        XCTAssertNil(report.gone)
        XCTAssertEqual(report.error, "UNAVAILABLE")
    }

    func testAJournalOlderThanWhatThePhoneHasIsRefusedAndNothingIsSentToIt() async throws {
        let fixture = try await HostedFixture.make()
        let phone = fixture.client()
        try await fixture.joined(phone)
        _ = try await phone.sync()
        _ = try await fixture.phone.command(HostedFixture.newProfile("one", "One"))
        _ = try await phone.sync()
        _ = try await phone.sync()
        _ = try await fixture.phone.command(HostedFixture.newProfile("two", "Two"))
        let cursor = try await fixture.phone.status()["cursor"]?.int ?? 0
        XCTAssertGreaterThan(cursor, 0)
        fixture.service.rule = { _ in .signed(200, #"{"head":0,"compactedThrough":0,"entries":[]}"#) }
        let asked = fixture.service.requests.count
        let report = try await phone.sync()
        XCTAssertEqual(report.error, "HUB_MISMATCH", "\(report)")
        XCTAssertFalse(fixture.service.requests.dropFirst(asked).contains { $0.method == "POST" && $0.path.hasSuffix("/v2/ops") })
        let outbox = try await fixture.phone.status()["outbox"]?.int
        XCTAssertEqual(outbox, 1)
    }

    func testAnOlderCheckpointIsRefusedWhenThePhoneHasToStartAgain() async throws {
        let fixture = try await HostedFixture.make()
        let phone = fixture.client()
        try await fixture.joined(phone)
        _ = try await phone.sync()
        let old = try await fixture.service.bootstrapBody()
        _ = try await fixture.phone.command(HostedFixture.newProfile("one", "One"))
        _ = try await phone.sync()
        _ = try await phone.sync()
        fixture.service.rule = { request in request.path.contains("/v2/ops?") ? .signed(410, #"{"error":"STALE_CURSOR"}"#) : .signed(200, old) }
        let report = try await phone.sync()
        XCTAssertEqual(report.error, "HUB_MISMATCH", "\(report)")
    }

    func testAPhoneRemovedFromTheVaultIsToldSo() async throws {
        let fixture = try await HostedFixture.make()
        let phone = fixture.client()
        try await fixture.joined(phone)
        _ = try await phone.sync()
        fixture.service.rule = { _ in .signed(403, #"{"error":"DEVICE_REVOKED"}"#) }
        let report = try await phone.sync()
        XCTAssertTrue(report.revoked)
        XCTAssertNil(report.gone)
        let status = try await fixture.phone.status()
        XCTAssertEqual(status["role"]?.string, "revoked")
    }

    func testAnAnswerThatArrivesAfterAnInterruptionIsNotUsed() async throws {
        let fixture = try await HostedFixture.make()
        let phone = fixture.client()
        try await fixture.joined(phone)
        _ = try await phone.sync()
        try await fixture.desktopWrites(HostedFixture.newProfile("late", "Written by the computer"))
        let before = try await fixture.phone.status()["cursor"]?.int
        fixture.service.during = { request in if request.path.contains("/v2/ops?") { await phone.interrupt() } }
        var report = try await phone.sync()
        XCTAssertEqual(report.error, "CANCELLED", "\(report)")
        XCTAssertEqual(report.applied, 0)
        var cursor = try await fixture.phone.status()["cursor"]?.int
        XCTAssertEqual(cursor, before, "the late answer was not applied")
        fixture.service.during = nil
        report = try await phone.sync()
        XCTAssertGreaterThan(report.applied, 0, "\(report)")
        cursor = try await fixture.phone.status()["cursor"]?.int
        XCTAssertNotEqual(cursor, before)

        // a command answered after it is not taken off the outbox: it is sent again, and the Hub takes it once
        _ = try await fixture.phone.command(HostedFixture.newProfile("mine", "Mine"))
        fixture.service.during = { request in if request.method == "POST" && request.path.hasSuffix("/v2/ops") { await phone.interrupt() } }
        report = try await phone.sync()
        XCTAssertEqual(report.error, "CANCELLED", "\(report)")
        var outbox = try await fixture.phone.status()["outbox"]?.int
        XCTAssertEqual(outbox, 1)
        fixture.service.during = nil
        _ = try await phone.sync()
        _ = try await phone.sync()
        outbox = try await fixture.phone.status()["outbox"]?.int
        XCTAssertEqual(outbox, 0)
    }

    // MARK: The change socket

    func testTheChangeSocketSpeaksOnlyAfterTheServiceSignedItsUpgrade() async throws {
        let fixture = try await HostedFixture.make()
        let sockets = FakeSockets(crypto: fixture.service.crypto, handle: fixture.service.handle) { signature in
            [.message, .opened(status: 101, signature: signature), .message, .message, .closed]
        }
        let phone = fixture.client(sockets: sockets)
        try await fixture.joined(phone)
        let watched = await phone.watch()
        var hints = 0
        for await _ in try XCTUnwrap(watched) { hints += 1 }
        XCTAssertEqual(hints, 3, "one for the connection and one for each message after it; the message before counts for nothing")
        let request = try XCTUnwrap(sockets.requests.first)
        XCTAssertEqual(request.url?.absoluteString, "wss://sync.crescentbrowser.com/v2/vaults/\(fixture.hub.vault)/v2/watch")
        XCTAssertNotNil(request.value(forHTTPHeaderField: "Crescent-Signature"))
        XCTAssertEqual(request.value(forHTTPHeaderField: "Crescent-Device"), fixture.phoneID)
        XCTAssertNil(request.value(forHTTPHeaderField: "Authorization"))
        XCTAssertNil(request.value(forHTTPHeaderField: "Cookie"))
        XCTAssertTrue(sockets.made[0].isClosed)
    }

    func testAChangeSocketTheServiceDidNotSignSaysNothingAndIsClosed() async throws {
        let fixture = try await HostedFixture.make()
        let stranger = CryptoProvider(), key = stranger.generateSoftwareKey()
        let cases: [(String, FakeSockets)] = [
            ("another key", FakeSockets(crypto: stranger, handle: key.handle) { [.opened(status: 101, signature: $0), .message] }),
            ("no signature", FakeSockets(crypto: fixture.service.crypto, handle: fixture.service.handle) { _ in [.opened(status: 101, signature: nil), .message] }),
            ("not an upgrade", FakeSockets(crypto: fixture.service.crypto, handle: fixture.service.handle) { [.opened(status: 200, signature: $0), .message] }),
        ]
        let joiner = fixture.client()
        try await fixture.joined(joiner)
        for (name, sockets) in cases {
            let phone = fixture.client(sockets: sockets)
            try await phone.restore()
            let watched = await phone.watch()
            var hints = 0
            for await _ in try XCTUnwrap(watched) { hints += 1 }
            XCTAssertEqual(hints, 0, name)
            XCTAssertTrue(sockets.made[0].isClosed, name)
        }
    }

    func testOnlyOneChangeSocketAtATimeAndForgettingClosesIt() async throws {
        let fixture = try await HostedFixture.make()
        let sockets = FakeSockets(crypto: fixture.service.crypto, handle: fixture.service.handle) { [.opened(status: 101, signature: $0)] }
        let phone = fixture.client(sockets: sockets)
        try await fixture.joined(phone)
        let first = await phone.watch()
        _ = first
        let second = await phone.watch()
        _ = second
        XCTAssertTrue(sockets.made[0].isClosed)
        XCTAssertFalse(sockets.made[1].isClosed)
        await phone.pathChanged()
        XCTAssertTrue(sockets.made[1].isClosed, "a change of network closes it; its owner opens another")
        let third = await phone.watch()
        _ = third
        try await phone.forget()
        XCTAssertTrue(sockets.made[2].isClosed)
        let none = await phone.watch()
        XCTAssertNil(none)
    }

    func testAPhoneWithAComputersHubHasNoChangeSocket() async throws {
        let paired = try await PairedFixture.make()
        let phone = HubClient(core: paired.phone, crypto: paired.phoneCrypto, keyHandle: paired.phoneHandle, deviceID: paired.phoneID, realm: .production)
        try await phone.restore()
        let watched = await phone.watch()
        XCTAssertNil(watched)
    }

    private func assertNothingInstalled(_ fixture: HostedFixture, file: StaticString = #filePath, line: UInt = #line) async throws {
        let status = try await fixture.phone.status()
        XCTAssertNil(status["vault"]?.string, "no vault", file: file, line: line)
        XCTAssertNil(status["hubPublicKey"]?.string, "no pinned key", file: file, line: line)
        XCTAssertEqual(status["hostedHub"]?.bool, false, file: file, line: line)
    }
}

private extension HubClient {
    /// A launch: restore, then one pass.
    func restoredAndSynced() async throws -> SyncReport {
        try await restore()
        return try await sync()
    }
}

/// A phone with a key and no vault, the vault it was approved for (made by a computer's core), and the service that holds it.
final class HostedClock: @unchecked Sendable {
    private let lock = NSLock()
    private var value: Int64 = 1_000_000
    var now: Int64 {
        get { lock.lock(); defer { lock.unlock() }; return value }
        set { lock.lock(); value = newValue; lock.unlock() }
    }
}

struct HostedFixture {
    let phone: SyncCore
    let phoneCrypto: CryptoProvider
    let phoneHandle: UInt64
    let phoneID: String
    let desktop: SyncCore
    let service: HostedService
    let hub: HostedHub
    /// What the approving computer sent: this phone's record, and the chain as it then was.
    let record: JSON
    let membership: [JSON]
    let clock = HostedClock()

    static func newProfile(_ id: String, _ name: String) -> JSON {
        ["actor": ["type": "user"], "ops": [["op": "node.create", "id": .string(id), "type": "profile", "parent": "root", "pos": "i", "meta": ["name": .string(name)]]]]
    }

    static func make() async throws -> HostedFixture {
        let dcrypto = CryptoProvider(), pcrypto = CryptoProvider(), scrypto = CryptoProvider()
        let scalar = P256.Signing.PrivateKey().rawRepresentation
        let dkey = dcrypto.generateSoftwareKey(), pkey = try pcrypto.importScalar(scalar), skey = scrypto.generateSoftwareKey()
        let desktop = try await SyncCore.open(crypto: dcrypto, store: SQLiteStore(inMemory: MemorySealer()))
        let phone = try await SyncCore.open(crypto: pcrypto, store: SQLiteStore(inMemory: MemorySealer()))
        _ = try await desktop.setDeviceKey(handle: dkey.handle, publicKey: dkey.publicKey)
        let set = try await phone.setDeviceKey(handle: pkey.handle, publicKey: pkey.publicKey)
        let journal = try SyncHub(crypto: CryptoProvider(), store: SQLiteStore(inMemory: nil))
        let created = try await desktop.createVault()
        let record = try XCTUnwrap(created["record"])
        let madeVault = try await journal.call("createVault", args: [record], now: 1_000_000)
        precondition(madeVault.isOK, madeVault.text)
        let kit = try await desktop.createRecoveryKit()
        let added = try await journal.call("appendMember", args: [kit["record"]!], now: 1_000_000)
        precondition(added.isOK, added.text)
        let vault = try XCTUnwrap(record["vault"]?.string)
        let service = HostedService(journal: journal, crypto: scrypto, handle: skey.handle, vault: vault,
                                    device: set["device"]!.string!, devicePublicKey: pkey.publicKey)
        try await sync(desktop, with: journal)
        _ = try await desktop.confirmKitSaved()
        let hub = try XCTUnwrap(HostedHub(realm: .production, vault: vault, publicKey: skey.publicKey.base64EncodedString()))
        let grant = try await approve(desktop: desktop, journal: journal, scalar: scalar, device: set["device"]!.string!)
        return HostedFixture(phone: phone, phoneCrypto: pcrypto, phoneHandle: pkey.handle, phoneID: set["device"]!.string!, desktop: desktop,
                             service: service, hub: hub, record: grant.record, membership: grant.membership)
    }

    private static func sync(_ desktop: SyncCore, with journal: SyncHub) async throws {
        let status = try await desktop.status()
        let pulled = try await journal.call("pull", args: [status["device"]!, status["cursor"] ?? 0, 1000], now: 1_000_000)
        _ = try await desktop.applyJournal(entries: JSON.object(["entries": pulled["entries"] ?? []]).text)
    }

    /// The computer approves a device by its key. The record is made the way a pairing approval makes one, with a second core that holds its own copy of
    /// the key (a core releases its key handle when it goes), so the device under test stays untouched.
    private static func approve(desktop: SyncCore, journal: SyncHub, scalar: Data, device: String) async throws -> (record: JSON, membership: [JSON]) {
        let crypto = CryptoProvider(), key = try crypto.importScalar(scalar)
        let shadow = try await SyncCore.open(crypto: crypto, store: SQLiteStore(inMemory: MemorySealer()))
        _ = try await shadow.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
        let begun = try await desktop.pairingBegin(options: ["routes": [["k": "bonjour"]], "now": 1_000_000])
        let made = try await shadow.pairingMakeRequest(code: begun["url"]!.string!, deviceName: "Phone", platform: "ios")
        let requested = try await desktop.pairingRequest(made["request"]!.text, now: 1_000_100)
        let id = requested["pairingId"]!.string!
        let decided = try await desktop.pairingDecide(id: id, approve: true, now: 1_000_200)
        let record = try XCTUnwrap(decided["record"])
        let added = try await journal.call("appendMember", args: [record], now: 1_000_000)
        precondition(added.isOK, added.text)
        _ = try await desktop.pairingPublish(id: id)
        try await sync(desktop, with: journal)
        let boot = try await journal.call("bootstrap", args: [.string(device)], now: 1_000_000)
        return (record, try XCTUnwrap(boot["membership"]?.array))
    }

    /// Another device's approval in the same vault.
    func approveAnotherDevice() async throws -> (record: JSON, membership: [JSON]) {
        let key = P256.Signing.PrivateKey()
        return try await Self.approve(desktop: desktop, journal: service.journal, scalar: key.rawRepresentation,
                                      device: DeviceID.of(publicKey: key.publicKey.x963Representation))
    }

    func syncDesktop() async throws { try await Self.sync(desktop, with: service.journal) }

    /// The vault's computer makes a change and the service's journal takes it.
    func desktopWrites(_ command: JSON) async throws {
        _ = try await desktop.command(command)
        for envelope in try await desktop.outboxNext(max: 100)["envelopes"]?.array ?? [] {
            let receipt = try await service.journal.call("append", args: [envelope], now: 1_000_000)
            _ = try await desktop.outboxResult(commandID: envelope["commandId"]?.string ?? "", receipt: receipt.text)
        }
        try await syncDesktop()
    }

    func client(realm: HostedRealm? = .production, sockets: FakeSockets? = nil) -> HubClient {
        HubClient(core: phone, crypto: phoneCrypto, keyHandle: phoneHandle, deviceID: phoneID, realm: realm,
                  makeHosted: { [service] _ in service },
                  makeSocket: { [sockets] in
                      if let sockets { return sockets.make($0) }
                      return URLSessionHubSocket(request: $0)
                  },
                  clock: { [clock] in clock.now })
    }

    /// Joins with the approval as it was given, and fails the test if that did not work.
    func joined(_ client: HubClient, file: StaticString = #filePath, line: UInt = #line) async throws {
        let outcome = try await join(client)
        XCTAssertEqual(outcome, .joined, file: file, line: line)
    }

    func join(_ client: HubClient, hub named: HostedHub? = nil, record other: JSON? = nil, membership chain: [JSON]? = nil,
              expiresAt: Int64? = nil) async throws -> HostedJoin {
        try await client.joinHosted(named ?? hub, record: other ?? record, membership: chain ?? membership, expiresAt: expiresAt ?? clock.now + 600_000)
    }
}

/// Crescent Cloud's side of SPEC 10 for one vault and one device: it takes only requests whose signature covers the whole `/v2/vaults/<vault>` path,
/// answers from the native Hub, and signs every answer with its own key. `rule` lets a test put another answer in.
final class HostedService: HubHTTP, @unchecked Sendable {
    enum Reply { case signed(Int, String), unsigned(Int, String), raw(HTTPResponse), unreachable }

    let journal: SyncHub
    let crypto: CryptoProvider
    let handle: UInt64
    private let vault: String
    private let device: String
    private let devicePublicKey: Data
    private let lock = NSLock()
    private var stored: [HTTPRequest] = []
    private var refused = 0
    private var replaced: (@Sendable (HTTPRequest) -> Reply?)?
    private var hook: (@Sendable (HTTPRequest) -> Void)?
    private var meanwhile: (@Sendable (HTTPRequest) async -> Void)?
    private var anyVault = false
    private var lose = false
    private var dropped: HTTPResponse?

    init(journal: SyncHub, crypto: CryptoProvider, handle: UInt64, vault: String, device: String, devicePublicKey: Data) {
        self.journal = journal; self.crypto = crypto; self.handle = handle; self.vault = vault; self.device = device; self.devicePublicKey = devicePublicKey
    }

    private func locked<T>(_ body: () -> T) -> T { lock.lock(); defer { lock.unlock() }; return body() }
    var requests: [HTTPRequest] { locked { stored } }
    /// Requests the service would not take: a wrong path or signature.
    var rejected: Int { locked { refused } }
    var rule: (@Sendable (HTTPRequest) -> Reply?)? { get { locked { replaced } } set { locked { replaced = newValue } } }
    var before: (@Sendable (HTTPRequest) -> Void)? { get { locked { hook } } set { locked { hook = newValue } } }
    /// Run while the answer is on its way.
    var during: (@Sendable (HTTPRequest) async -> Void)? { get { locked { meanwhile } } set { locked { meanwhile = newValue } } }
    var answersAnyVault: Bool { get { locked { anyVault } } set { locked { anyVault = newValue } } }
    var loseNextAnswer: Bool { get { locked { lose } } set { locked { lose = newValue } } }
    var lost: HTTPResponse? { locked { dropped } }

    private static func hex(_ data: Data) -> String { SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined() }

    private func signed(_ status: Int, _ body: String, for request: HTTPRequest) -> HTTPResponse {
        let data = Data(body.utf8)
        let text = ["crescent/v2/response", request.headers["Crescent-Signature"] ?? "", String(status), Self.hex(data)].joined(separator: "\n")
        let signature = (try? crypto.sign(handle: handle, message: Data(text.utf8)))?.base64EncodedString() ?? ""
        return HTTPResponse(status: status, headers: ["crescent-hub-signature": signature], body: data)
    }

    func bootstrapBody() async throws -> String {
        try await journal.call("bootstrap", args: [.string(device)], now: 1_000_000).text
    }

    private func isSignedByTheDevice(_ request: HTTPRequest) -> Bool {
        guard let signature = request.headers["Crescent-Signature"].flatMap({ Data(base64Encoded: $0) }),
              let timestamp = request.headers["Crescent-Timestamp"], let nonce = request.headers["Crescent-Nonce"], request.headers["Crescent-Device"] == device else { return false }
        let text = ["crescent/v2/request", request.method, request.path, Self.hex(request.body), timestamp, nonce, device].joined(separator: "\n")
        return CryptoProvider.verify(publicKey: devicePublicKey, message: Data(text.utf8), signature: signature)
    }

    func send(_ request: HTTPRequest) async -> HTTPResponse {
        locked { stored.append(request) }
        before?(request)
        if let reply = rule?(request) {
            switch reply {
            case .signed(let status, let body): return signed(status, body, for: request)
            case .unsigned(let status, let body): return HTTPResponse(status: status, headers: [:], body: Data(body.utf8))
            case .raw(let response): return response
            case .unreachable: return .unreachable
            }
        }
        let call: String
        if let range = request.path.range(of: "^/v2/vaults/[A-Za-z0-9_-]{22}", options: .regularExpression),
           answersAnyVault || request.path[range] == "/v2/vaults/\(vault)", isSignedByTheDevice(request) {
            call = String(request.path[range.upperBound...])
        } else {
            locked { refused += 1 }
            return HTTPResponse(status: 401, headers: [:], body: Data(#"{"error":"UNAUTHORIZED"}"#.utf8))
        }
        let response = signed(200, await answer(request, call), for: request)
        await during?(request)
        if loseNextAnswer { locked { lose = false; dropped = response }; return .unreachable }
        return response
    }

    private func answer(_ request: HTTPRequest, _ call: String) async -> String {
        let now: Int64 = 1_000_000
        let parts = URLComponents(string: call)
        let body = (try? JSON(parsing: request.body)) ?? .null
        do {
            switch (request.method, parts?.path ?? "") {
            case ("GET", "/v2/bootstrap"): return try await bootstrapBody()
            case ("GET", "/v2/ops"):
                let query = Dictionary(uniqueKeysWithValues: (parts?.queryItems ?? []).map { ($0.name, Int64($0.value ?? "") ?? 0) })
                return try await journal.call("pull", args: [.string(device), .int(query["after"] ?? 0), .int(query["limit"] ?? 1000)], now: now).text
            case ("POST", "/v2/ops"): return try await journal.call("append", args: [body], now: now).text
            case ("POST", "/v2/ack"): return try await journal.call("ack", args: [.string(device), body], now: now).text
            default: return "{}"
            }
        } catch {
            return #"{"error":"UNAVAILABLE"}"#
        }
    }
}

/// Change sockets that say what a test tells them to, once connected.
final class FakeSocket: HubSocket, @unchecked Sendable {
    private let events: [HubSocketEvent]
    private let lock = NSLock()
    private var closed = false
    var isClosed: Bool { lock.lock(); defer { lock.unlock() }; return closed }

    init(events: [HubSocketEvent]) { self.events = events }

    func connect() -> AsyncStream<HubSocketEvent> {
        AsyncStream { continuation in
            for event in events { continuation.yield(event) }
            continuation.finish()
        }
    }

    func close() { lock.lock(); closed = true; lock.unlock() }
}

final class FakeSockets: @unchecked Sendable {
    private let crypto: CryptoProvider
    private let handle: UInt64
    private let script: @Sendable (String) -> [HubSocketEvent]
    private let lock = NSLock()
    private var sockets: [FakeSocket] = []
    private var asked: [URLRequest] = []
    var made: [FakeSocket] { lock.lock(); defer { lock.unlock() }; return sockets }
    var requests: [URLRequest] { lock.lock(); defer { lock.unlock() }; return asked }

    /// `script` is given the upgrade's signature (SPEC 10.2: over the request's signature, status 101 and an empty body), made by this key.
    init(crypto: CryptoProvider, handle: UInt64, script: @escaping @Sendable (String) -> [HubSocketEvent]) {
        self.crypto = crypto; self.handle = handle; self.script = script
    }

    func make(_ request: URLRequest) -> FakeSocket {
        let empty = SHA256.hash(data: Data()).map { String(format: "%02x", $0) }.joined()
        let text = ["crescent/v2/response", request.value(forHTTPHeaderField: "Crescent-Signature") ?? "", "101", empty].joined(separator: "\n")
        let signature = (try? crypto.sign(handle: handle, message: Data(text.utf8)))?.base64EncodedString() ?? ""
        let socket = FakeSocket(events: script(signature))
        lock.lock(); sockets.append(socket); asked.append(request); lock.unlock()
        return socket
    }
}
