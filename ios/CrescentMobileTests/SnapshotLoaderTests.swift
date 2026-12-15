import CrescentCore
import XCTest
import WebKit
@testable import Crescent

/// A Snapshot tab's copy from the computer (docs/page-snapshots-ios.md, section 4): kept first, fetched and checked when it is not, and every way it can fail
/// told apart, with what to do. The Hub is a stand-in; the real one is in `DevHubIntegrationTests` (CrescentCore) and the joint test below.
@MainActor
final class SnapshotLoaderTests: XCTestCase {
    /// A Hub's connection that answers what the test says, in order (the last answer repeats).
    final class Connection: SnapshotHubConnection {
        let vault: String
        var answers: [FileFetch]
        var fetched: [String] = []
        var chunks: [(Int64, Int64?)] = []
        var beforeAnswer: (() -> Void)?
        var listing: Result<[FileEntry], FileFailureError> = .success([])
        var puts: [(String, Data)] = []
        var putAnswer: FilePut = .stored(true)
        /// Each fetch waits for the next gate to open (a download that is under way).
        var gates: [AsyncGate] = []
        init(vault: String, answers: [FileFetch]) { self.vault = vault; self.answers = answers }
        func listFiles() async -> Result<[FileEntry], FileFailureError> { listing }
        func putFile(hash: String, sealed: Data) async -> FilePut { puts.append((hash, sealed)); return putAnswer }
        func fetch(hash: String, progress: @escaping @Sendable (Int64, Int64?) -> Void) async -> FileFetch {
            fetched.append(hash)
            for (got, total) in chunks { progress(got, total) }
            beforeAnswer?()
            if !gates.isEmpty { await gates.removeFirst().wait() }
            return answers.count > 1 ? answers.removeFirst() : answers[0]
        }
    }

    final class World: SnapshotWorld {
        var syncState: SyncEngine.State = .paired
        var lastReached: Date?
        var network: NetworkKind = .local
        var networkEpoch = 0
        var access = LocalNetworkAccess.granted
        var connection: Connection?
        var connects: [Bool] = []
        var probes = 0
        var hashes: Set<String>? = nil
        var hashCalls = 0
        var vaultID: String? = nil
        /// What the upload tests put files on (the uploader asks for the same connection, with more to it).
        var filesConnection: SnapshotHubConnection?
        /// Reaching for the computer takes as long as this gate stays shut.
        var connectGate: AsyncGate?
        func hashesNamedByTree() async -> Set<String>? { hashCalls += 1; return hashes }
        func localNetworkAccess() async -> LocalNetworkAccess { probes += 1; return access }
        func connect(refresh: Bool) async -> SnapshotHubConnection? {
            connects.append(refresh)
            if let connectGate { await connectGate.wait() }
            return filesConnection ?? connection
        }
        /// What looking for the computer finds, in order (the last repeats); empty: as `connect` says.
        var routes: [HubRoute] = []
        func reach(refresh: Bool) async -> HubRoute {
            guard !routes.isEmpty else { return await connect(refresh: refresh).map { .connected($0) } ?? .unavailable }
            connects.append(refresh)
            if let connectGate { await connectGate.wait() }
            return routes.count > 1 ? routes.removeFirst() : routes[0]
        }
    }

    private var vault = ""
    private let crypto = CryptoProvider()
    private let page = Data("<!doctype html><html><head><meta charset=\"utf-8\"><title>T</title></head><body><p>the copy</p></body></html>".utf8)

    override func setUp() async throws { vault = try await PairedPhone.make(bootstrap: true).vault }

    private struct Fixture { var capture: SnapshotCapture; var sealed: SealedFile; var store: SnapshotStore; var world: World; var loader: SnapshotLoader; var connection: Connection }

    private func fixture(takenAgo: TimeInterval = 3600, onHub: Bool = true, answers: [FileFetch]? = nil, now: Date = Date(timeIntervalSince1970: 1_800_000_000)) throws -> Fixture {
        let sealed = try SnapshotSeal.seal(page, vault: vault, crypto: crypto)
        let taken = now.addingTimeInterval(-takenAgo)
        let capture = SnapshotCapture(id: UUID(), capturedAt: taken, mode: .page, bytes: sealed.bytes, site: "example.com",
                                      remote: .init(hash: sealed.hash, bytes: sealed.bytes, key: sealed.key, vault: vault, capturedAtMS: TabStore.milliseconds(taken), onHub: onHub))
        let store = SnapshotStore(directory: makeTempDirectory())
        let world = World()
        let connection = Connection(vault: vault, answers: answers ?? [.bytes(sealed.sealed)])
        world.connection = connection
        return Fixture(capture: capture, sealed: sealed, store: store, world: world, loader: SnapshotLoader(world: world, store: store, crypto: crypto, now: { now }), connection: connection)
    }

    private func problem(_ f: Fixture) async -> SnapshotProblem? {
        if case .problem(let p) = await f.loader.page(for: f.capture) { return p }
        return nil
    }

    // MARK: Kept on this phone

    func testACopyKeptOnThisPhoneOpensAtOnceWhateverTheComputersState() async throws {
        var f = try fixture()
        f.world.syncState = .revoked
        f.world.network = .offline
        try f.store.writeSealed(f.sealed.sealed, id: f.capture.id)
        let result = await f.loader.page(for: f.capture)
        XCTAssertEqual(result, .page(page))
        XCTAssertTrue(f.world.connects.isEmpty, "the computer is not asked for what is here")

        // and the page as written (one only this phone has)
        f.capture.remote = nil
        try f.store.write(page, id: f.capture.id)
        let own = await f.loader.page(for: f.capture)
        XCTAssertEqual(own, .page(page))
    }

    func testAPageOnlyThisPhoneHadWhoseFileIsGoneIsMissing() async throws {
        var f = try fixture()
        f.capture.remote = nil
        let none = await problem(f)
        XCTAssertEqual(none, .missing)
        f.capture.remote = .init(hash: f.sealed.hash, bytes: f.sealed.bytes, key: f.sealed.key, vault: vault, capturedAtMS: 1, onHub: false)
        let unsent = await problem(f)
        XCTAssertEqual(unsent, .missing, "not on the Hub yet, so there is nothing to fetch")
        XCTAssertTrue(f.world.connects.isEmpty)
    }

    // MARK: From the computer

    func testACopyNotKeptIsFetchedCheckedOpenedAndKeptSealed() async throws {
        let f = try fixture()
        f.connection.chunks = [(1000, Int64(f.sealed.bytes)), (Int64(f.sealed.bytes), Int64(f.sealed.bytes))]
        var heard: [(Int64, Int64)] = []
        let result = await f.loader.page(for: f.capture) { received, total in heard.append((received, total)) }
        XCTAssertEqual(result, .page(page))
        XCTAssertEqual(f.connection.fetched, [f.sealed.hash])
        XCTAssertEqual(f.store.readSealed(f.capture.id), f.sealed.sealed, "kept as the Hub keeps it, so it can be put back")
        XCTAssertNil(f.store.read(f.capture.id), "and never as a page in the clear")
        XCTAssertEqual(heard.first?.0, 0, "the load starts with nothing and the size from the reference")
        XCTAssertEqual(heard.first?.1, Int64(f.sealed.bytes))
        let count = heard.count
        await Task.yield(); await Task.yield()
        XCTAssertEqual(heard.count, count, "nothing is reported after the copy has arrived: the tab shows it, not a bar")
        // the next time it is here
        f.world.connects = []
        let again = await f.loader.page(for: f.capture)
        XCTAssertEqual(again, .page(page))
        XCTAssertTrue(f.world.connects.isEmpty)
    }

    func testAskingForTheComputerLooksForItOnlyWhenItHasNotAnsweredLately() async throws {
        let now = Date(timeIntervalSince1970: 1_800_000_000)
        let f = try fixture(now: now)
        f.world.lastReached = now.addingTimeInterval(-5)
        _ = await f.loader.page(for: f.capture)
        XCTAssertEqual(f.world.connects, [false], "it answered five seconds ago: no new search")
        let g = try fixture(now: now)
        g.world.lastReached = now.addingTimeInterval(-300)
        _ = await g.loader.page(for: g.capture)
        XCTAssertEqual(g.world.connects, [true])
        let h = try fixture(now: now)
        _ = await h.loader.page(for: h.capture)
        XCTAssertEqual(h.world.connects, [true], "never heard: look")
    }

    // MARK: Every way it can fail (the table of section 4)

    func testNoNetworkAtAll() async throws {
        let f = try fixture(answers: [.failed(.unreachable(.offline))])
        f.world.network = .offline
        let none = await problem(f)
        XCTAssertEqual(none, .offline)
        XCTAssertEqual(f.world.probes, 0, "no need to ask the Local Network switch with no network")
        let g = try fixture(answers: [.failed(.unreachable(.connection))])
        g.world.network = .offline
        let late = await problem(g)
        XCTAssertEqual(late, .offline, "the network went while it asked")
    }

    func testCellularOnlyAndLocalNetworkRefusedAndComputerNotFound() async throws {
        let cell = try fixture(answers: [.failed(.unreachable(.connection))])
        cell.world.network = .cellularOnly
        let cellular = await problem(cell)
        XCTAssertEqual(cellular, .cellularOnly)
        let denied = try fixture(answers: [.failed(.unreachable(.connection))])
        denied.world.access = .denied
        let refused = await problem(denied)
        XCTAssertEqual(refused, .localNetworkRefused)
        XCTAssertEqual(denied.world.probes, 1)
        let both = try fixture(answers: [.failed(.unreachable(.connection))])
        both.world.network = .cellularOnly; both.world.access = .denied
        let first = await problem(both)
        XCTAssertEqual(first, .localNetworkRefused, "a switch that is off is the first thing to fix")
        let nothing = try fixture(answers: [.failed(.unreachable(.connection))])
        let lost = await problem(nothing)
        XCTAssertEqual(lost, .hubNotFound, "on a network, the computer does not answer: asleep, closed, sync off, or another Wi-Fi (the phone cannot tell)")
        let silent = try fixture(answers: [.failed(.unreachable(.timedOut))])
        let quiet = await problem(silent)
        XCTAssertEqual(quiet, .hubNotFound, "never a byte: not found, not slow")
    }

    func testBusySlowStillArrivingAndGone() async throws {
        let busy = try fixture(answers: [.failed(.busy)])
        let busyProblem = await problem(busy)
        XCTAssertEqual(busyProblem, .hubBusy)
        let slow = try fixture(answers: [.failed(.unreachable(.timedOut))])
        slow.connection.chunks = [(100, 1000)]
        let slowProblem = await problem(slow)
        XCTAssertEqual(slowProblem, .tooSlow, "bytes came, then nothing for 20 seconds")
        let slowAndSwitchedOff = try fixture(answers: [.failed(.unreachable(.timedOut))])
        slowAndSwitchedOff.connection.chunks = [(100, 1000)]
        slowAndSwitchedOff.world.access = .denied
        let stalled = await problem(slowAndSwitchedOff)
        XCTAssertEqual(stalled, .tooSlow, "bytes came over a tailnet: the Local Network switch is not why they stopped")
        let fresh = try fixture(takenAgo: 60, answers: [.failed(.notFound)])
        let arriving = await problem(fresh)
        XCTAssertEqual(arriving, .stillArriving, "taken a minute ago on another device: on its way to the computer")
        let old = try fixture(takenAgo: 3 * 3600, answers: [.failed(.notFound)])
        let gone = await problem(old)
        XCTAssertEqual(gone, .fileGone)
        let clock = try fixture(answers: [.failed(.rejected)])
        let notAccepted = await problem(clock)
        XCTAssertEqual(notAccepted, .notAccepted)
        let revoked = try fixture(answers: [.failed(.revoked)])
        let removed = await problem(revoked)
        XCTAssertEqual(removed, .revoked)
        let other = try fixture(answers: [.failed(.refused("BAD_REQUEST"))])
        let odd = await problem(other)
        XCTAssertEqual(odd, .failed)
        // The table's row for a cancel. Only the person's Cancel reaches it (that cancels the task); a transport that gave up on its own is tried
        // again and told as "not reachable" (testTheNetworkChangingUnderADownloadStartsItOverUpToThreeTimes).
        let cancelled = SnapshotLoader.problem(for: .unreachable(.cancelled), madeContact: false, takenAt: Date(), now: Date(), network: .local, access: .unknown)
        XCTAssertEqual(cancelled, .stopped)
    }

    func testTheSyncStateComesFirst() async throws {
        for (state, expected) in [(SyncEngine.State.revoked, SnapshotProblem.revoked), (.unpaired, .revoked), (.needsUpdate, .syncNeedsUpdate)] {
            let f = try fixture()
            f.world.syncState = state
            let got = await problem(f)
            XCTAssertEqual(got, expected, "\(state)")
            XCTAssertTrue(f.world.connects.isEmpty, "a phone the computer removed does not ask it (\(state))")
        }
        let f = try fixture()
        f.world.connection = nil
        let nobody = await problem(f)
        XCTAssertEqual(nobody, .hubBusy, "paired, and the sync database would not open (the keychain before first unlock): it tries again, it is not \"removed\"")
        let g = try fixture()
        g.world.connection = nil
        g.world.syncState = .needsUpdate         // what the refresh found out
        let late = await problem(g)
        XCTAssertEqual(late, .syncNeedsUpdate)
    }

    func testEveryProblemSaysWhatToDo() {
        let all: [SnapshotProblem] = [.missing, .damaged, .needsUpdate, .offline, .cellularOnly, .localNetworkRefused, .hubNotFound, .hubBusy, .tooSlow, .notAccepted,
                                      .stillArriving, .fileGone, .stopped, .revoked, .syncNeedsUpdate, .failed]
        for p in all {
            XCTAssertFalse(p.title.isEmpty); XCTAssertFalse(p.detail.isEmpty); XCTAssertFalse(p.symbol.isEmpty)
        }
        XCTAssertEqual(SnapshotProblem.localNetworkRefused.action, .openSettings)
        XCTAssertEqual(SnapshotProblem.revoked.action, .pairAgain)
        XCTAssertEqual(SnapshotProblem.syncNeedsUpdate.action, .update)
        XCTAssertEqual(SnapshotProblem.needsUpdate.action, .update)
        XCTAssertEqual(SnapshotProblem.offline.action, .retry)
        XCTAssertNil(SnapshotProblem.hubBusy.action, "it tries again by itself")
        XCTAssertTrue(SnapshotProblem.fileGone.offersDelete)
        XCTAssertFalse(SnapshotProblem.offline.offersDelete, "the copy is fine; the computer is away")
        XCTAssertTrue(SnapshotProblem.hubNotFound.retriesItself)
        XCTAssertFalse(SnapshotProblem.fileGone.retriesItself)
        XCTAssertEqual(SnapshotProblem.cellularOnly.title, "Join the same Wi-Fi as your computer")
    }

    // MARK: A file that does not open

    func testABadFileIsFetchedAgainOnceThenItIsDamaged() async throws {
        let other = try SnapshotSeal.seal(Data("another file".utf8), vault: vault, crypto: crypto)
        var f = try fixture()
        // the Hub's file has the right bytes for another key: it does not open with this capture's key
        f.capture.remote?.key = other.key
        let twice = await problem(f)
        XCTAssertEqual(twice, .damaged)
        XCTAssertEqual(f.connection.fetched.count, 2, "once more on its own, then it says so")
        XCTAssertNil(f.store.readSealed(f.capture.id), "and nothing bad is kept")
        // a bad first answer and a good second one
        let g = try fixture()
        g.connection.answers = [.bytes(Data("not the file".utf8)), .bytes(g.sealed.sealed)]
        let good = await g.loader.page(for: g.capture)
        XCTAssertEqual(good, .page(page))
        XCTAssertEqual(g.connection.fetched.count, 2)
    }

    func testAKeptCopyThatDoesNotOpenIsDroppedAndFetchedAgain() async throws {
        let f = try fixture()
        var damaged = f.sealed.sealed; damaged[20] ^= 1
        try f.store.writeSealed(damaged, id: f.capture.id)
        let result = await f.loader.page(for: f.capture)
        XCTAssertEqual(result, .page(page))
        XCTAssertEqual(f.store.readSealed(f.capture.id), f.sealed.sealed, "replaced by the good one")
    }

    func testTheNetworkChangingUnderADownloadStartsItOverUpToThreeTimes() async throws {
        let f = try fixture(answers: [.failed(.unreachable(.connection)), .bytes(try SnapshotSeal.seal(page, vault: vault, crypto: crypto).sealed)])
        f.connection.beforeAnswer = { [unowned f = f.world] in f.networkEpoch += 1 }
        f.connection.answers = [.failed(.unreachable(.connection)), .bytes(f.sealed.sealed)]
        let result = await f.loader.page(for: f.capture)
        XCTAssertEqual(result, .page(page), "the Wi-Fi changed mid-download: it began again on its own")
        XCTAssertEqual(f.connection.fetched.count, 2)

        let g = try fixture(answers: [.failed(.unreachable(.connection))])
        g.connection.beforeAnswer = { [unowned w = g.world] in w.networkEpoch += 1 }
        let still = await problem(g)
        XCTAssertEqual(still, .hubNotFound, "three times at most: after that it is as it would be")
        XCTAssertEqual(g.connection.fetched.count, 4, "the first try and three more")

        // A phone out of airplane mode has cellular and then Wi-Fi: two changes in a row, and the third try is the one that gets through.
        let h = try fixture(answers: [])
        h.connection.answers = [.failed(.unreachable(.cancelled)), .failed(.unreachable(.cancelled)), .bytes(h.sealed.sealed)]
        h.connection.beforeAnswer = { [unowned w = h.world] in w.networkEpoch += 1 }
        let carried = await h.loader.page(for: h.capture)
        XCTAssertEqual(carried, .page(page), "cellular, then Wi-Fi: it began again on each change and got through")
        XCTAssertEqual(h.connection.fetched.count, 3)

        // Given up on by the transport with no change of path that the loader saw (a late cancel, or a path that keeps changing): the same, and when
        // the tries are used up it is "your computer isn't reachable", which tries itself again, never "Loading stopped" (that is the person's Cancel).
        let i = try fixture(answers: Array(repeating: .failed(.unreachable(.cancelled)), count: 4))
        let gaveUp = await problem(i)
        XCTAssertEqual(gaveUp, .hubNotFound)
        XCTAssertEqual(i.connection.fetched.count, 4, "the first try and three more")
    }

    // MARK: When the phone looked for the computer and nothing answered

    /// The sync looked for the computer and none of its addresses answered: that is the answer. The file is not asked of an address that is not there (on the
    /// owner's iPhone a dead tailnet address hung that request for 20 seconds more), and what the system said is told apart.
    func testALookThatReachedNothingIsTheAnswer() async throws {
        let f = try fixture()
        f.world.routes = [.unreachable(.timedOut)]
        let lost = await problem(f)
        XCTAssertEqual(lost, .hubNotFound, "an address that never answered: not found, not slow")
        XCTAssertTrue(f.connection.fetched.isEmpty, "no file is asked of an address that did not answer")
        f.world.routes = [.unreachable(.localNetworkDenied)]
        let asked = f.world.probes
        let refused = await problem(f)
        XCTAssertEqual(refused, .localNetworkRefused)
        XCTAssertEqual(f.world.probes, asked, "the system already said why: no need to ask it")
        f.world.routes = [.unreachable(.offline)]; f.world.access = .denied
        let switchedOff = await problem(f)
        XCTAssertEqual(switchedOff, .localNetworkRefused, "with the switch off, the system says \"no network\" for an address on this one")
        f.world.access = .granted
        let offline = await problem(f)
        XCTAssertEqual(offline, .offline)
        f.world.routes = [.unreachable(.connection)]; f.world.network = .cellularOnly
        let cellular = await problem(f)
        XCTAssertEqual(cellular, .cellularOnly)
        f.world.network = .offline; f.world.access = .denied
        let airplane = await problem(f)
        XCTAssertEqual(airplane, .offline, "no network at all comes first: the switch cannot be the reason")
        XCTAssertTrue(f.connection.fetched.isEmpty)
    }

    /// Out of airplane mode the phone has cellular first and Wi-Fi a moment later: a look that the change cut short starts over on the new path, and does
    /// not start over for ever.
    func testALookThatTheNetworkChangedUnderStartsOver() async throws {
        let f = try fixture()
        f.world.routes = [.unreachable(.cancelled), .connected(f.connection)]
        let result = await f.loader.page(for: f.capture)
        XCTAssertEqual(result, .page(page))
        XCTAssertEqual(f.world.connects.count, 2)
        let g = try fixture()
        g.world.routes = [.unreachable(.cancelled)]
        let gaveUp = await problem(g)
        XCTAssertEqual(gaveUp, .hubNotFound, "never \"Loading stopped\": that is the person's Cancel")
        XCTAssertEqual(g.world.connects.count, SnapshotLoader.restartsOnANewPath + 1)
    }

    /// A try nobody asked for (the back-off ran out, the computer or the network changed) leaves the problem on screen until the copy starts to arrive: on the
    /// iPhone the tab went "Loading…", the problem, "Loading…" again while the reason lasted. A person's Try Again says "Loading…" at once.
    func testATryNobodyAskedForKeepsTheProblemOnScreenButTryAgainSaysLoading() async throws {
        let f = try fixture(answers: [.failed(.unreachable(.connection))])
        let nap = AsyncGate()
        let (session, load, _) = try tab(f) { _ in await nap.wait() }
        load.start()
        for _ in 0..<50 where session.snapshotProblem == nil { await Task.yield() }
        XCTAssertEqual(session.snapshotProblem, .hubNotFound)
        let connecting = AsyncGate()
        f.world.connectGate = connecting
        f.connection.answers = [.bytes(f.sealed.sealed)]
        load.nudge(.reachable)          // the computer came back: the tab looks again by itself
        nap.open()
        for _ in 0..<50 { await Task.yield() }
        XCTAssertEqual(f.world.connects.count, 2, "the second try is under way")
        XCTAssertEqual(session.snapshotProblem, .hubNotFound, "and the problem stays on screen while it connects")
        connecting.open()
        await load.settled()
        XCTAssertEqual(session.snapshotState, .shown)

        let g = try fixture(answers: [.failed(.unreachable(.connection))])
        let asleep = AsyncGate()
        let (tapped, tappedLoad, _) = try tab(g) { _ in await asleep.wait() }
        tappedLoad.start()
        for _ in 0..<50 where tapped.snapshotProblem == nil { await Task.yield() }
        let slow = AsyncGate()
        g.world.connectGate = slow
        g.connection.answers = [.bytes(g.sealed.sealed)]
        tappedLoad.retryNow()           // Try Again, while it sleeps between two quiet tries
        for _ in 0..<50 { await Task.yield() }
        XCTAssertEqual(tapped.snapshotState, .loading(received: 0, total: Int64(g.sealed.bytes)), "the tap shows at once")
        slow.open(); asleep.open()
        await tappedLoad.settled()
        XCTAssertEqual(tapped.snapshotState, .shown)
    }

    /// Try Again during a quiet try (the problem, and its button, are on screen while it looks): the tap is not dropped, it says "Loading…" and starts over.
    func testTryAgainDuringAQuietTryIsNotDropped() async throws {
        let f = try fixture(answers: [.failed(.unreachable(.connection))])
        let (session, load, _) = try tab(f)
        load.start()
        for _ in 0..<50 where session.snapshotProblem == nil { await Task.yield() }
        let connecting = AsyncGate()
        f.world.connectGate = connecting
        load.nudge(.reachable)          // (asleep or finished: either way a quiet try starts)
        for _ in 0..<50 { await Task.yield() }
        XCTAssertTrue(load.running)
        XCTAssertEqual(session.snapshotProblem, .hubNotFound, "a quiet try is under way")
        f.connection.answers = [.bytes(f.sealed.sealed)]
        load.retryNow()
        for _ in 0..<50 { await Task.yield() }
        XCTAssertEqual(session.snapshotState, .loading(received: 0, total: Int64(f.sealed.bytes)), "the tap shows")
        connecting.open()
        await load.settled()
        XCTAssertEqual(session.snapshotState, .shown)
    }

    func testTheWordsForAPhoneOffTheComputersWiFi() {
        XCTAssertEqual(SnapshotProblem.cellularOnly.title, "Join the same Wi-Fi as your computer")
        XCTAssertFalse(SnapshotProblem.cellularOnly.detail.contains("Join"), "the title says it; the line under it does not say it again")
    }

    // MARK: A tab that waits for the reason to go away

    private func tab(_ f: Fixture, sleeps: @escaping (Duration) async -> Void = { _ in }) throws -> (TabSession, SnapshotTabLoad, [Data]) {
        let session = TabSession(snapshotNodeID: UUID(), profileID: UUID(), configuration: SnapshotViewer.makeConfiguration())
        session.snapshotCaptureID = f.capture.id
        let load = SnapshotTabLoad(loader: f.loader, session: session, capture: { f.capture }, show: { page, session in session.showSnapshot(String(decoding: page, as: UTF8.self)) }, sleep: sleeps)
        return (session, load, [])
    }

    func testATabLoadsAgainByItselfWhenTheComputerComesBackAndShowsTheCopy() async throws {
        let f = try fixture(answers: [.failed(.unreachable(.connection)), .failed(.unreachable(.connection)), .failed(.busy), .bytes(try SnapshotSeal.seal(page, vault: vault, crypto: crypto).sealed)])
        f.connection.answers = [.failed(.unreachable(.connection)), .failed(.unreachable(.connection)), .failed(.busy), .bytes(f.sealed.sealed)]
        var waited: [Duration] = []
        let (session, load, _) = try tab(f) { waited.append($0) }
        load.start()
        await load.settled()
        XCTAssertEqual(session.snapshotState, .shown, "three tries, and the fourth opened it")
        XCTAssertEqual(waited, [.seconds(2), .seconds(4), .seconds(8)], "with the back-off between")
        XCTAssertFalse(load.running)
    }

    func testATabThatCannotBeHelpedByWaitingStopsAndOneThatCanKeepsGoing() async throws {
        let gone = try fixture(takenAgo: 7200, answers: [.failed(.notFound)])
        var naps = 0
        let (session, load, _) = try tab(gone) { _ in naps += 1 }
        load.start(); await load.settled()
        XCTAssertEqual(session.snapshotProblem, .fileGone)
        XCTAssertEqual(naps, 0, "the file is gone: no amount of waiting brings it back")
        XCTAssertEqual(gone.connection.fetched.count, 1)

        let away = try fixture(answers: [.failed(.unreachable(.connection))])
        var tries = 0
        let (awaySession, awayLoad, _) = try tab(away) { _ in tries += 1 }
        awayLoad.start(); await awayLoad.settled()
        XCTAssertEqual(awaySession.snapshotProblem, .hubNotFound)
        XCTAssertEqual(tries, SnapshotTabLoad.maxAttempts, "it tries a few times by itself and then waits for a tap or for the computer")
        XCTAssertFalse(awayLoad.running)
        // the computer is back: told so, it looks at once
        away.connection.answers = [.bytes(away.sealed.sealed)]
        awayLoad.retryNow()
        await awayLoad.settled()
        XCTAssertEqual(awaySession.snapshotState, .shown)
    }

    func testTryAgainAndANudgeWakeATabThatIsAsleepBetweenTries() async throws {
        let f = try fixture(answers: [.failed(.unreachable(.connection))])
        let release = AsyncGate()
        let (session, load, _) = try tab(f) { _ in await release.wait() }
        load.start()
        for _ in 0..<50 where session.snapshotProblem == nil { await Task.yield() }
        for _ in 0..<50 { await Task.yield() }
        XCTAssertEqual(session.snapshotProblem, .hubNotFound)
        f.connection.answers = [.bytes(f.sealed.sealed)]
        load.retryNow()                       // the computer came back while it slept: it does not wait out the back-off
        release.open()
        await load.settled()
        XCTAssertEqual(session.snapshotState, .shown)
    }

    func testCancellingALoadStopsItAndSaysSo() async throws {
        let f = try fixture(answers: [.failed(.unreachable(.connection))])
        let release = AsyncGate()
        let (session, load, _) = try tab(f) { _ in await release.wait() }
        load.start()
        for _ in 0..<50 { await Task.yield() }
        load.cancel()
        release.open()
        XCTAssertEqual(session.snapshotProblem, .stopped)
        XCTAssertFalse(load.running)
        XCTAssertEqual(SnapshotProblem.stopped.action, .retry, "and the person can ask again")
    }

    // MARK: Review findings

    /// A nudge (a sync that reached the computer, every fifteen seconds) must not restart what waiting cannot mend, or undo a Cancel.
    func testANudgeLeavesAStoppedOrDamagedOrGoneCopyAlone() async throws {
        let damaged = try fixture()
        let other = try SnapshotSeal.seal(Data("another file".utf8), vault: vault, crypto: crypto)
        var capture = damaged.capture
        capture.remote?.key = other.key
        let (session, load, _) = try tab(Fixture(capture: capture, sealed: damaged.sealed, store: damaged.store, world: damaged.world, loader: damaged.loader, connection: damaged.connection))
        load.start(); await load.settled()
        XCTAssertEqual(session.snapshotProblem, .damaged)
        let fetches = damaged.connection.fetched.count
        for _ in 0..<5 { load.nudge(.reachable); load.nudge(.foreground) }
        await load.settled()
        XCTAssertEqual(damaged.connection.fetched.count, fetches, "a damaged file is not downloaded again at every sync")

        let gate = AsyncGate()
        let f = try fixture(answers: [.failed(.unreachable(.connection))])
        f.connection.gates = [gate]
        let (cancelled, cancelledLoad, _) = try tab(f)
        cancelledLoad.start()
        for _ in 0..<50 { await Task.yield() }
        cancelledLoad.cancel()
        gate.open()
        await cancelledLoad.settled()
        XCTAssertEqual(cancelled.snapshotProblem, .stopped)
        cancelledLoad.nudge(.reachable); cancelledLoad.nudge(.foreground)
        for _ in 0..<20 { await Task.yield() }
        XCTAssertEqual(cancelled.snapshotProblem, .stopped, "Cancel sticks")
        XCTAssertEqual(f.connection.fetched.count, 1)

        // a gone file looks once more when the app comes to the front (another device may have put it back), not at every sync
        let gone = try fixture(takenAgo: 7200, answers: [.failed(.notFound)])
        let (goneSession, goneLoad, _) = try tab(gone)
        goneLoad.start(); await goneLoad.settled()
        XCTAssertEqual(goneSession.snapshotProblem, .fileGone)
        goneLoad.nudge(.reachable); await goneLoad.settled()
        XCTAssertEqual(gone.connection.fetched.count, 1)
        gone.connection.answers = [.bytes(gone.sealed.sealed)]
        goneLoad.nudge(.foreground); await goneLoad.settled()
        XCTAssertEqual(goneSession.snapshotState, .shown, "it was back")
    }

    /// Cancel, then Try Again, while the first download is still finishing: the old one must not clear the new one's flag, or the next nudge cancels the download.
    func testAnOldLoadFinishingDoesNotDisturbTheNewOne() async throws {
        let first = AsyncGate(), second = AsyncGate()
        let f = try fixture(answers: [.bytes(try SnapshotSeal.seal(page, vault: vault, crypto: crypto).sealed)])
        f.connection.answers = [.failed(.unreachable(.connection)), .failed(.unreachable(.connection)), .failed(.unreachable(.connection))]
        f.connection.gates = [first, second]
        let (session, load, _) = try tab(f)
        load.start()
        for _ in 0..<50 { await Task.yield() }          // the first download is under way
        load.cancel()
        load.retryNow()                                  // Try Again
        for _ in 0..<50 { await Task.yield() }
        XCTAssertEqual(f.connection.fetched.count, 2)
        first.open()                                      // the cancelled one finishes now
        for _ in 0..<50 { await Task.yield() }
        XCTAssertTrue(load.running, "the new download is still the current one")
        load.nudge(.reachable)
        for _ in 0..<20 { await Task.yield() }
        XCTAssertEqual(f.connection.fetched.count, 2, "and a nudge does not start a third")
        second.open()
        await load.settled()
        XCTAssertNotNil(session.snapshotProblem)
    }

    /// While the app reaches for the computer (which, when it is away, can take a while), the tab says so: it is never blank.
    func testTheTabSaysItIsConnectingBeforeItHasAConnection() async throws {
        let f = try fixture()
        let gate = AsyncGate()
        f.world.connectGate = gate
        let (session, load, _) = try tab(f)
        load.start()
        for _ in 0..<50 { await Task.yield() }
        XCTAssertEqual(session.snapshotState, .loading(received: 0, total: Int64(f.sealed.bytes)), "Connecting…, with Cancel, not a blank page")
        gate.open()
        await load.settled()
        XCTAssertEqual(session.snapshotState, .shown)
    }

    func testAFileThatIsNotTheOneTheHashNamesIsFetchedAgainOnceToo() async throws {
        let f = try fixture(answers: [.failed(.mismatch), .failed(.mismatch)])
        let twice = await problem(f)
        XCTAssertEqual(twice, .damaged)
        XCTAssertEqual(f.connection.fetched.count, 2)
        let g = try fixture(answers: [.failed(.mismatch), .bytes(try SnapshotSeal.seal(page, vault: vault, crypto: crypto).sealed)])
        g.connection.answers = [.failed(.mismatch), .bytes(g.sealed.sealed)]
        let result = await g.loader.page(for: g.capture)
        XCTAssertEqual(result, .page(page))
    }

    func testRepairPutsBackOnlyWhatTheTreeStillNamesAndAsksAnOlderComputerOnlyOnce() async throws {
        let store = TabStore()
        let files = SnapshotStore(directory: makeTempDirectory())
        let world = World()
        let connection = Connection(vault: vault, answers: [])
        world.connection = connection
        var sealed: [SealedFile] = []
        for n in 0..<2 {
            let file = try SnapshotSeal.seal(Data("page \(n)".utf8), vault: vault, crypto: crypto)
            sealed.append(file)
            let capture = SnapshotCapture(id: UUID(), capturedAt: Date(), mode: .page, bytes: file.bytes, site: "s",
                                          remote: .init(hash: file.hash, bytes: file.bytes, key: file.key, vault: vault, capturedAtMS: 1, onHub: true))
            _ = store.addSnapshot(of: nil, url: URL(string: "https://example.com/\(n)")!, title: "", capture: capture, in: store.spaces[0].id)
            try files.writeSealed(file.sealed, id: capture.id)
        }
        // the computer deleted the second one on purpose (a purged pin, Delete all): the tree no longer names it
        world.hashes = [sealed[0].hash]
        connection.listing = .success([])
        let repair = SnapshotRepair(store: store, files: files, world: world)
        let sent = await repair.runIfDue()
        XCTAssertEqual(sent, [sealed[0].hash], "only what is still named")
        // nothing this phone keeps is named any more: the tree is not read again at every sync
        let idle = World()
        idle.connection = connection
        idle.hashes = []
        let quiet = SnapshotRepair(store: store, files: files, world: idle)
        _ = await quiet.runIfDue(); _ = await quiet.runIfDue(); _ = await quiet.runIfDue()
        XCTAssertEqual(idle.hashCalls, 1, "once, then left alone for the interval")
        // a tree that cannot be read is not a reason to send anything
        let blind = World()
        blind.connection = connection
        blind.hashes = nil
        connection.puts = []
        let none = await SnapshotRepair(store: store, files: files, world: blind).runIfDue()
        XCTAssertEqual(none, [])
        XCTAssertTrue(connection.puts.isEmpty)
        // a computer that refuses the list (an older one with no such route) is not asked at every sync
        let refusing = World()
        refusing.connection = Connection(vault: vault, answers: [])
        (refusing.connection)?.listing = .failure(FileFailureError(.refused("NOT_FOUND")))
        refusing.hashes = [sealed[0].hash]
        let later = SnapshotRepair(store: store, files: files, world: refusing)
        _ = await later.runIfDue()
        let again = await later.runIfDue(now: Date().addingTimeInterval(60))
        XCTAssertEqual(again, [])
        XCTAssertEqual(refusing.connects.count, 1, "asked once, then left alone for a while")
    }

    /// At launch the phone says "not paired" until its database has opened: a tab that asked then and was told it was removed must not keep saying so.
    func testATabToldItWasRemovedAtLaunchLoadsOnceThePhoneIsPaired() async throws {
        let f = try fixture()
        f.world.syncState = .unpaired
        let (session, load, _) = try tab(f)
        load.start(); await load.settled()
        XCTAssertEqual(session.snapshotProblem, .revoked)
        load.nudge(.reachable); await load.settled()
        XCTAssertEqual(session.snapshotProblem, .revoked, "still not paired: nothing to try")
        XCTAssertEqual(f.connection.fetched.count, 0)
        f.world.syncState = .paired                      // the first sync opened the database
        load.nudge(.reachable); await load.settled()
        XCTAssertEqual(session.snapshotState, .shown)
        // and the same for "waiting for an update" once it is not
        let g = try fixture()
        g.world.syncState = .needsUpdate
        let (updating, updateLoad, _) = try tab(g)
        updateLoad.start(); await updateLoad.settled()
        XCTAssertEqual(updating.snapshotProblem, .syncNeedsUpdate)
        g.world.syncState = .paired
        updateLoad.nudge(.reachable); await updateLoad.settled()
        XCTAssertEqual(updating.snapshotState, .shown)
    }

    /// A change that arrives while a try is under way is not slept through.
    func testANudgeDuringATryIsNotSleptThrough() async throws {
        let gate = AsyncGate()
        let f = try fixture(answers: [.failed(.unreachable(.connection))])
        f.connection.answers = [.failed(.unreachable(.connection)), .bytes(f.sealed.sealed)]
        f.connection.gates = [gate]
        var waited: [Duration] = []
        let (session, load, _) = try tab(f) { waited.append($0) }
        load.start()
        for _ in 0..<50 { await Task.yield() }
        load.nudge(.reachable)                           // the network came back while the try was still going
        gate.open()
        await load.settled()
        XCTAssertEqual(session.snapshotState, .shown)
        XCTAssertTrue(waited.isEmpty, "it looked again at once instead of sleeping")
    }

    // MARK: Putting back what the computer lost

    func testAFileTheComputerLostIsPutBackFromThePhoneThatKeepsIt() async throws {
        let store = TabStore()
        let space = store.spaces[0].id
        let files = SnapshotStore(directory: makeTempDirectory())
        let world = World()
        let connection = Connection(vault: vault, answers: [])
        world.connection = connection
        var sealed: [SealedFile] = []
        for n in 0..<3 {
            let file = try SnapshotSeal.seal(Data("page \(n)".utf8), vault: vault, crypto: crypto)
            sealed.append(file)
            let capture = SnapshotCapture(id: UUID(), capturedAt: Date(), mode: .page, bytes: file.bytes, site: "s\(n)",
                                          remote: .init(hash: file.hash, bytes: file.bytes, key: file.key, vault: vault, capturedAtMS: 1, onHub: true))
            _ = store.addSnapshot(of: nil, url: URL(string: "https://example.com/\(n)")!, title: "\(n)", capture: capture, in: space)
            if n != 2 { try files.writeSealed(file.sealed, id: capture.id) }          // the third was never fetched: this phone has nothing to put back
        }
        // the computer has the second one only
        connection.listing = .success([FileEntry(hash: sealed[1].hash, bytes: sealed[1].bytes)])
        world.hashes = Set(sealed.map(\.hash))          // the tree names all three
        let repair = SnapshotRepair(store: store, files: files, world: world)
        let sent = await repair.runIfDue()
        XCTAssertEqual(sent, [sealed[0].hash], "only what the computer lacks and this phone has")
        XCTAssertEqual(connection.puts.map(\.0), [sealed[0].hash])
        XCTAssertEqual(connection.puts.first?.1, sealed[0].sealed, "the very file, so its hash is still the snapshot's")
        // and not again, until it is time
        connection.puts = []
        let again = await repair.runIfDue()
        XCTAssertEqual(again, [])
        XCTAssertTrue(connection.puts.isEmpty)
        let later = await repair.runIfDue(now: Date().addingTimeInterval(3600))
        XCTAssertEqual(later, [sealed[0].hash], "an hour on it looks again")
    }

    func testRepairLeavesTheComputerAloneWhenItCannotBeTrustedToHaveAnswered() async throws {
        let store = TabStore()
        let files = SnapshotStore(directory: makeTempDirectory())
        let world = World()
        let connection = Connection(vault: vault, answers: [])
        world.connection = connection
        let file = try SnapshotSeal.seal(Data("p".utf8), vault: vault, crypto: crypto)
        let capture = SnapshotCapture(id: UUID(), capturedAt: Date(), mode: .page, bytes: file.bytes, site: "s",
                                      remote: .init(hash: file.hash, bytes: file.bytes, key: file.key, vault: vault, capturedAtMS: 1, onHub: true))
        _ = store.addSnapshot(of: nil, url: URL(string: "https://example.com/")!, title: "", capture: capture, in: store.spaces[0].id)
        try files.writeSealed(file.sealed, id: capture.id)
        world.hashes = [file.hash]
        let repair = SnapshotRepair(store: store, files: files, world: world)
        connection.listing = .failure(FileFailureError(.unreachable(.connection)))
        let busy = await repair.runIfDue()
        XCTAssertEqual(busy, [], "a list it could not read is not an empty list (and the computer was not reached, so it looks again soon)")
        XCTAssertTrue(connection.puts.isEmpty)
        world.syncState = .revoked
        let revoked = await repair.runIfDue()
        XCTAssertEqual(revoked, [])
        world.syncState = .paired
        connection.listing = .success([])
        connection.putAnswer = .failed(.storageFull)
        let full = await repair.runIfDue()
        XCTAssertEqual(full, [], "a computer with no room is not made to take it")
        XCTAssertEqual(connection.puts.count, 1, "it was offered once")
        connection.putAnswer = .stored(true)
        let soon = await repair.runIfDue(now: Date().addingTimeInterval(60))
        XCTAssertEqual(soon, [], "and left alone for a while")
        let later = await repair.runIfDue(now: Date().addingTimeInterval(3600))
        XCTAssertEqual(later, [file.hash], "then it has room, and the phone puts the file back")
    }

    func testTheBarAndNoticeWordsAreTheAppsOwn() {
        XCTAssertEqual(SnapshotNoticeView.progressText(received: 2_400_000, total: 8_100_000), "2.4 of 8.1 MB")
        XCTAssertEqual(SnapshotNoticeView.progressText(received: 0, total: 8_100_000), "Connecting…")
        XCTAssertEqual(SnapshotNoticeView.progressText(received: 300_000, total: 800_000), "300 of 800 KB")
        let now = Date(timeIntervalSince1970: 1_800_000_000)
        XCTAssertEqual(SnapshotNoticeView.lastConnectedText(now.addingTimeInterval(-300), now: now), "Last connected to your computer 5 minutes ago")
    }
}

/// A gate a test opens: `wait()` returns once `open()` has been called (a back-off that waits for the test).
actor AsyncGate {
    private var isOpen = false
    private var waiters: [CheckedContinuation<Void, Never>] = []
    func wait() async {
        if isOpen { return }
        await withCheckedContinuation { waiters.append($0) }
    }
    nonisolated func open() { Task { await self.release() } }
    private func release() { isOpen = true; waiters.forEach { $0.resume() }; waiters = [] }
}

/// A report of progress that arrives after the load it belongs to is over must not replace what the tab says.
@MainActor
final class SnapshotProgressTests: XCTestCase {
    func testLateProgressNeverReplacesAProblemButANewLoadBeginsAgain() {
        let session = TabSession(snapshotNodeID: UUID(), profileID: UUID(), configuration: SnapshotViewer.makeConfiguration())
        session.loadingSnapshot(received: 0, total: 1000)
        XCTAssertEqual(session.snapshotState, .loading(received: 0, total: 1000))
        session.loadingSnapshot(received: 400, total: 1000)
        XCTAssertEqual(session.snapshotState, .loading(received: 400, total: 1000))
        session.failSnapshot(.stopped)
        session.loadingSnapshot(received: 700, total: 1000)          // it was already on its way when the person cancelled
        XCTAssertEqual(session.snapshotProblem, .stopped)
        session.loadingSnapshot(received: 0, total: 1000)            // Try Again
        XCTAssertEqual(session.snapshotState, .loading(received: 0, total: 1000))
        session.showSnapshot("<p>copy</p>")
        session.loadingSnapshot(received: 0, total: 1000)
        XCTAssertEqual(session.snapshotState, .shown, "and once the copy is shown, nothing takes its place")
    }
}
