import XCTest
@testable import Crescent

/// What the Sync, account and onboarding screens say and offer, now that the phone connects only through the Crescent account (owner, 2026-12-02).
@MainActor
final class SyncStatusTests: XCTestCase {
    private func status(_ engine: SyncEngine.State = .unpaired, signedIn: Bool = true, link: AccountLink.Status = .waitingForComputer,
                        owns: Bool = false, suspended: Bool = false, removed: Bool = false, localNetwork: LocalNetworkAccess = .unknown,
                        cleanupFailed: Bool = false) -> SyncStatus {
        SyncStatus.make(.init(engine: engine, signedIn: signedIn, email: "ana@example.com", link: link, linkOwnsPairing: owns, suspended: suspended,
                              removedByComputer: removed, localNetwork: localNetwork, cleanupFailed: cleanupFailed,
                              cleanupMessage: "the sync database could not be removed."))
    }

    func testAPairedPhoneIsConnectedWhateverTheAccountSays() {
        for signedIn in [true, false] {
            for network in [LocalNetworkAccess.denied, .granted, .unknown] {
                let shown = status(.paired, signedIn: signedIn, link: .serviceUnreachable, localNetwork: network)
                XCTAssertEqual(shown.id, "linkSynced", "signed in \(signedIn), \(network)")
                XCTAssertEqual(shown.actions, [], "nothing to connect: Sync now (and, for a phone with no account, Disconnect) are the screen's own")
            }
        }
    }

    func testAPhoneThatNeedsAnUpdateIsToldSoEvenSignedOut() {
        XCTAssertEqual(status(.needsUpdate).id, "syncNeedsUpdate")
        XCTAssertEqual(status(.needsUpdate, signedIn: false).id, "syncNeedsUpdate", "not a sign-in prompt")
        XCTAssertEqual(status(.needsUpdate, signedIn: false).actions, [])
    }

    func testARemovedPhoneOffersToReconnectAsANewPhone() {
        let signedIn = status(.revoked)
        XCTAssertEqual(signedIn.id, "syncRemoved")
        XCTAssertEqual(signedIn.actions, [.reconnectAsNewPhone])
        XCTAssertTrue(signedIn.detail?.contains("new phone") == true)
        let signedOut = status(.revoked, signedIn: false)
        XCTAssertEqual(signedOut.actions, [.reconnectAsNewPhone])
        XCTAssertTrue(signedOut.detail?.contains("after you sign in") == true, signedOut.detail ?? "")
    }

    func testADisconnectThatDidNotFinishIsShownBeforeAnythingThatWouldConnect() {
        for signedIn in [true, false] {
            let shown = status(.unpaired, signedIn: signedIn, localNetwork: .denied, cleanupFailed: true)
            XCTAssertEqual(shown.id, "syncCleanupFailed")
            XCTAssertEqual(shown.actions, [.retryDisconnect], "signed in or not: what can still start a disconnect can finish it")
            XCTAssertEqual(shown.detail, "the sync database could not be removed.")
        }
    }

    // MARK: One Hub per account (owner, 2026-12-06)

    func testAPhoneSignedOutOfItsAccountsHubAsksToSignInAndSaysItStopped() {
        let shown = status(.paired, signedIn: false, suspended: true)
        XCTAssertEqual(shown.id, "syncSignedOut")
        XCTAssertEqual(shown.title, "Sign in to keep syncing")
        XCTAssertEqual(shown.detail, "This phone stays on your computer’s Hub while you’re signed out, but it isn’t syncing. Your tabs, Spaces and pins stay on this phone. Sign in with the same account to carry on.")
        XCTAssertEqual(shown.actions, [.signIn])
    }

    func testAPhoneItsComputerRemovedIsSignedOutAndToldSoInPlainWords() {
        for signedIn in [true, false] {
            let shown = status(.revoked, signedIn: signedIn, removed: true)
            XCTAssertEqual(shown.id, "syncSignedOutByComputer")
            XCTAssertEqual(shown.title, "Your computer signed this phone out")
            XCTAssertEqual(shown.detail, "Everything on this phone stays here. Sign in again to rejoin your computer.")
            XCTAssertEqual(shown.actions, signedIn ? [] : [.signIn], "no Reconnect button: signing in again is the way back")
            XCTAssertFalse(shown.actions.contains(.reconnectAsNewPhone))
        }
    }

    func testNoStateOffersAConnectButtonOrACancelOnTheLinksOwnPairing() {
        XCTAssertEqual(status(.pairing(checkNumber: ""), link: .pairing, owns: true).actions, [], "the link's pairing is not cancellable: the phone is on its account's Hub")
        // (a link that used to be paused shows what it is doing: waiting for the computer)
        XCTAssertEqual(status(.unpaired).id, "linkWaiting")
    }

    func testAPairingFromACodeShowsItsNumberAndTheLinksSaysConnecting() {
        let fromACode = status(.pairing(checkNumber: "123 456"), signedIn: false)
        XCTAssertEqual(fromACode.id, "syncCheckNumber", "an older version's attempt: the computer asks to compare the number")
        XCTAssertEqual(fromACode.checkNumber, "123 456")
        XCTAssertEqual(fromACode.actions, [.cancelPairing])
        XCTAssertEqual(status(.pairing(checkNumber: "")).checkNumber, "…", "restored before the number is read")
        let ours = status(.pairing(checkNumber: "123 456"), link: .pairing, owns: true)
        XCTAssertEqual(ours.id, "linkPairing")
        XCTAssertEqual(ours.checkNumber, "123 456", "the window on the computer shows the same number")
        XCTAssertEqual(ours.actions, [], "and it cannot be cancelled: the phone is on its account's Hub")
    }

    func testASignedOutPhoneIsAskedToSignInAndNothingElse() {
        for link in [AccountLink.Status.idle, .waitingForComputer, .serviceUnreachable, .retrying("x")] {
            let shown = status(.unpaired, signedIn: false, link: link, localNetwork: .denied)
            XCTAssertEqual(shown.id, "syncSignIn")
            XCTAssertEqual(shown.actions, [.signIn])
            XCTAssertTrue(shown.detail?.contains("browse without signing in") == true)
        }
    }

    func testOnlyAConfirmedLocalNetworkRefusalIsShown() {
        XCTAssertEqual(status(localNetwork: .denied).id, "syncLocalNetwork")
        XCTAssertEqual(status(localNetwork: .denied).actions, [.openSettings])
        XCTAssertEqual(status(localNetwork: .unknown).id, "linkWaiting", "unknown is not a refusal (a tailnet route needs no Local Network)")
        XCTAssertEqual(status(localNetwork: .granted).id, "linkWaiting")
    }

    func testRetryingAndAnUnreachableServiceAreToldApart() {
        let retrying = status(link: .retrying("Couldn’t reach your computer."))
        XCTAssertEqual(retrying.id, "linkRetrying")
        XCTAssertTrue(retrying.detail?.hasPrefix("Couldn’t reach your computer.") == true)
        XCTAssertEqual(retrying.actions, [.tryAgain])
        let service = status(link: .serviceUnreachable)
        XCTAssertEqual(service.id, "linkServiceProblem")
        XCTAssertEqual(service.actions, [.tryAgain])
    }

    func testWaitingSaysWhatToDoOnTheComputer() {
        for link in [AccountLink.Status.idle, .waitingForComputer, .linked] {
            let shown = status(link: link)
            XCTAssertEqual(shown.id, "linkWaiting")
            XCTAssertEqual(shown.actions, [.tryAgain])
            let detail = shown.detail ?? ""
            for words in ["sign in as ana@example.com", "Phone sync", "Recovery Kit", "Only one Profile", "tailnet"] {
                XCTAssertTrue(detail.contains(words), "\(words) in: \(detail)")
            }
        }
    }

    func testNoTextSaysMacOrAsksToScan() {
        let states: [SyncEngine.State] = [.unpaired, .pairing(checkNumber: "1"), .paired, .revoked, .needsUpdate]
        let links: [AccountLink.Status] = [.idle, .waitingForComputer, .pairing, .linked, .retrying("r"), .serviceUnreachable]
        for engine in states {
            for link in links {
                for signedIn in [true, false] {
                    for network in [LocalNetworkAccess.denied, .unknown] {
                        let shown = status(engine, signedIn: signedIn, link: link, owns: link == .pairing, suspended: engine == .paired && !signedIn,
                                           removed: engine == .revoked, localNetwork: network)
                        let text = shown.title + " " + (shown.detail ?? "")
                        XCTAssertFalse(text.contains("Mac"), text)
                        XCTAssertFalse(text.lowercased().contains("scan"), text)
                        XCTAssertFalse(text.lowercased().contains("qr"), text)
                    }
                }
            }
        }
    }
}

/// Disconnect pauses the link before the engine forgets the computer, and a Disconnect that did not finish keeps it paused and keeps the phone from pairing.
@MainActor
final class DisconnectPausesTheLinkTests: XCTestCase {
    func testDisconnectPausesTheLinkAndAFailedOneBlocksPairingUntilItFinishes() async throws {
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("crescent-disconnect-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let service = "com.crescentbrowser.ios.tests.\(UUID().uuidString)"
        let database = directory.appendingPathComponent("core.sqlite")
        try Data("x".utf8).write(to: database)
        try FileManager.default.setAttributes([.immutable: true], ofItemAtPath: database.path)
        let engine = SyncEngine(configuration: .init(directory: directory, keyService: service, sealService: service + ".seal", allowSecureEnclave: false))
        let env = makeEnvironment(sync: engine)
        defer {
            try? FileManager.default.setAttributes([.immutable: false], ofItemAtPath: database.path)
            try? FileManager.default.removeItem(at: directory)
            DeviceKeyStore(service: service, allowSecureEnclave: false).delete()
            KeychainSealerCleanup.delete(service: service + ".seal")
            env.accountLink.resume()                      // (the link keeps its pause in the test host's defaults)
            env.accountLink.stop()
        }
        let finished = await env.disconnectFromComputer()
        XCTAssertFalse(finished)
        XCTAssertTrue(env.accountLink.isPaused, "a foreground now must not join the computer again")
        XCTAssertTrue(engine.cleanupFailed)
        let started = await engine.startPairing(code: "crescent-pair://v2?d=x")
        XCTAssertFalse(started, "nothing pairs while the old connection is half removed")
        XCTAssertEqual(SyncStatus.make(.init(engine: engine.state, signedIn: true, email: nil, link: .idle, linkOwnsPairing: false,
                                             localNetwork: .unknown, cleanupFailed: engine.cleanupFailed, cleanupMessage: engine.lastError)).id,
                       "syncCleanupFailed")
        try FileManager.default.setAttributes([.immutable: false], ofItemAtPath: database.path)
        let again = await env.disconnectFromComputer()
        XCTAssertTrue(again)
        XCTAssertFalse(engine.cleanupFailed)
        XCTAssertTrue(env.accountLink.isPaused, "still paused: the person disconnected")
    }
}
