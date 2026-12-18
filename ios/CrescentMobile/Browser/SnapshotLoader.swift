import CrescentCore
import Foundation

/// The computer's files, as the loader needs them (a stand-in in tests): one connection to the Hub the phone is paired with.
@MainActor
protocol SnapshotHubConnection: AnyObject {
    /// The vault the Hub keeps files for.
    var vault: String { get }
    /// The sealed file named `hash`, checked against it. `progress` hears the bytes as they come.
    func fetch(hash: String, progress: @escaping @Sendable (_ received: Int64, _ expected: Int64?) -> Void) async -> FileFetch
    /// Every file the Hub keeps, by hash (all its pages).
    func listFiles() async -> Result<[FileEntry], FileFailureError>
    /// Puts a sealed file on the Hub (the Hub checks it is `hash`).
    func putFile(hash: String, sealed: Data) async -> FilePut
}

/// What the loader asks of the rest of the app: the sync state, how to reach the Hub, and what the network is (a stand-in in tests).
@MainActor
protocol SnapshotWorld: AnyObject {
    var syncState: SyncEngine.State { get }
    /// When this phone last heard the Hub answer.
    var lastReached: Date? { get }
    var network: NetworkKind { get }
    /// Changes whenever the network path does.
    var networkEpoch: Int { get }
    /// The hash of every snapshot file the synced tree names (any node: the Trash and the Archive too), or `nil` when the tree cannot be read.
    func hashesNamedByTree() async -> Set<String>?
    /// The vault this phone is a member of (what a file is sealed for), when it is paired.
    var vaultID: String? { get }
    func localNetworkAccess() async -> LocalNetworkAccess
    /// A connection to the Hub, after making sure an address of it answers when `refresh` is true (as a sync does: the addresses it knows, then Bonjour);
    /// `nil` when this phone is not paired with a computer, or none of the Hub's addresses answered.
    func connect(refresh: Bool) async -> SnapshotHubConnection?
    /// As `connect`, and when none of the Hub's addresses answered, why (a Snapshot tab says it, rather than asking an address that is not there).
    func reach(refresh: Bool) async -> HubRoute
    /// The library, and so its files, is on Crescent Cloud: the words name it, and a cellular connection reaches it.
    var onCrescentCloud: Bool { get }
}

extension SnapshotWorld {
    func reach(refresh: Bool) async -> HubRoute { await connect(refresh: refresh).map { .connected($0) } ?? .unavailable }
    var onCrescentCloud: Bool { false }
}

/// What looking for the computer found, for a Snapshot tab.
enum HubRoute {
    /// An address of the computer answered (or one did a moment ago): ask it.
    case connected(SnapshotHubConnection)
    /// The phone looked, and none of the computer's addresses answered: why, as far as the system could tell (`.cancelled`: the network changed meanwhile).
    case unreachable(HTTPFailure?)
    /// This phone has no computer to ask (it is not paired, or its sync database is not open).
    case unavailable
}

/// Gets the copy a Snapshot tab shows: from this phone when it has it, else from the computer (docs/page-snapshots-ios.md, section 4). It never shows anything; it
/// says what the tab should: the page, or the problem.
@MainActor
final class SnapshotLoader {
    enum Result: Equatable {
        /// The page as the shared core wrote it, ready to be checked and shown.
        case page(Data)
        case problem(SnapshotProblem)
    }

    /// A snapshot taken this recently on another device may simply not have reached the computer yet.
    static let arrivingWindow: TimeInterval = 5 * 60
    /// A contact with the computer this recent makes asking it to look for the computer again a waste.
    static let freshContact: TimeInterval = 20
    /// How many times one try starts over because the network path changed under it.
    static let restartsOnANewPath = 3

    private let world: SnapshotWorld
    private let store: SnapshotStore
    private let crypto: CryptoProvider
    private let now: () -> Date

    init(world: SnapshotWorld, store: SnapshotStore, crypto: CryptoProvider = CryptoProvider(), now: @escaping () -> Date = Date.init) {
        self.world = world; self.store = store; self.crypto = crypto; self.now = now
    }

    /// The reference as the file was sealed for.
    static func reference(of capture: SnapshotCapture, _ remote: SnapshotCapture.Remote) -> SnapshotReference {
        SnapshotReference(hash: remote.hash, bytes: remote.bytes, key: remote.key, capturedAt: remote.capturedAtMS, mode: capture.mode.rawValue)
    }

    /// The page of a snapshot. Kept on this phone first, whatever the computer's state; else fetched, checked against its hash, opened with its key and kept.
    /// `progress` hears the bytes as they come (and `(0, total)` when a fetch starts).
    func page(for capture: SnapshotCapture, progress: @escaping @MainActor (_ received: Int64, _ total: Int64) -> Void = { _, _ in }) async -> Result {
        if let written = store.read(capture.id) { return .page(written) }           // a page only this phone has
        guard let remote = capture.remote else { return .problem(.missing) }
        if let page = openKept(capture, remote) { return .page(page) }
        guard remote.onHub else { return .problem(.missing) }          // only this phone has it (not uploaded yet), and its file is gone

        // Not kept here: it comes from the computer, if this phone may ask it.
        switch world.syncState {
        case .unpaired, .pairing, .revoked: return .problem(.revoked)
        case .needsUpdate: return .problem(.syncNeedsUpdate)
        case .paired: break
        }
        var restarts = 0, refetched = false
        let total = Int64(remote.bytes)
        while true {
            if Task.isCancelled { return .problem(.stopped) }
            let epoch = world.networkEpoch
            let stale = world.lastReached.map { now().timeIntervalSince($0) > Self.freshContact } ?? true
            // The tab says so before it goes looking for the computer (which, when it is away, can take a while): never a blank page while it connects.
            progress(0, total)
            let contact = Contact()
            // (a progress report that arrives after the answer must not replace it)
            let attempt = Attempt()
            defer { attempt.over = true }
            let fetched: FileFetch
            switch await world.reach(refresh: stale) {
            case .unavailable:
                // No connection: the state says why (the refresh may just have found the phone needs an update, or was removed); a phone that is paired and
                // still has none could not open its sync database (the keychain before first unlock): it tries again.
                switch world.syncState {
                case .needsUpdate: return .problem(.syncNeedsUpdate)
                case .paired: return .problem(.hubBusy)
                case .unpaired, .pairing, .revoked: return .problem(.revoked)
                }
            case .unreachable(let why):
                // The sync looked and nothing answered: that is the answer (asking the file of an address that is not there would hang for 20 seconds).
                // Told like a fetch that reached nothing, so a path that changed meanwhile starts over the same way.
                if world.syncState == .needsUpdate { return .problem(.syncNeedsUpdate) }
                if world.syncState != .paired { return .problem(.revoked) }
                fetched = .failed(.unreachable(why))
            case .connected(let connection):
                fetched = await connection.fetch(hash: remote.hash) { received, _ in
                    contact.heard()
                    Task { @MainActor in if !attempt.over { progress(min(received, total), total) } }
                }
            }
            NetDiag.note("load \(capture.id.uuidString.prefix(6)): stale=\(stale) -> \(fetched.diagText)")
            switch fetched {
            case .bytes(let sealed):
                if let page = try? SnapshotSeal.open(sealed, vault: remote.vault, reference: Self.reference(of: capture, remote), crypto: crypto) {
                    try? store.writeSealed(sealed, id: capture.id)
                    return .page(page)
                }
                // The Hub gave the file the hash names and it does not open: fetched again once on its own, then it is damaged.
                if refetched { return .problem(.damaged) }
                refetched = true
            case .failed(.mismatch):
                // Not the file the hash names: fetched again once on its own, as one that does not open is.
                if refetched { return .problem(.damaged) }
                refetched = true
            case .failed(let reported):
                var failure = reported
                // The transport gave up on the request (the network path changed under it) and the person did not: that is the computer being out
                // of reach for now, not "Loading stopped" (that is the person's Cancel, which also cancels this task). It starts over on its own;
                // once it has done that as often as it may, it is told as any other failure to reach the computer, which tries itself again.
                if case .unreachable(let why) = failure, why == .cancelled, !Task.isCancelled {
                    if restarts < Self.restartsOnANewPath { restarts += 1; continue }
                    failure = .unreachable(.connection)
                }
                // The network changed under the download: it starts over on its own, up to three times.
                // (a phone that comes out of airplane mode has cellular first, then Wi-Fi: the path changes more than once)
                if case .unreachable = failure, world.networkEpoch != epoch, restarts < Self.restartsOnANewPath, !Task.isCancelled { restarts += 1; continue }
                // (asked whenever there is a network: the system's "no network" for an address on this one can be the Local Network switch)
                var access = LocalNetworkAccess.unknown
                if case .unreachable(let why) = failure, why != .cancelled, why != .localNetworkDenied, world.network != .offline { access = await world.localNetworkAccess() }
                let problem = Self.problem(for: failure, madeContact: contact.made, takenAt: capture.capturedAt, now: now(), network: world.network, access: access,
                                           onCloud: world.onCrescentCloud)
                NetDiag.note("load \(capture.id.uuidString.prefix(6)): \(failure) network=\(world.network) access=\(access) -> \(problem)")
                return .problem(problem)
            }
        }
    }

    /// Whether this phone is paired with a computer right now (a tab that was told it was not asks again when this changes).
    var syncState: SyncEngine.State { world.syncState }
    var onCrescentCloud: Bool { world.onCrescentCloud }

    /// What a failed fetch means to the person (pure, so every row of the table can be tested).
    static func problem(for failure: FileFailure, madeContact: Bool, takenAt: Date, now: Date, network: NetworkKind, access: LocalNetworkAccess,
                        onCloud: Bool = false) -> SnapshotProblem {
        switch failure {
        case .unreachable(let why):
            if why == .cancelled { return .stopped }
            if network == .offline { return .offline }
            // (bytes came: whatever carried them works, so the switch is not why they stopped)
            if why == .timedOut && madeContact { return .tooSlow }
            // (before "offline": with the switch off, the system answers a request on this network as if there were no network at all)
            if why == .localNetworkDenied || access == .denied { return .localNetworkRefused }
            if why == .offline { return .offline }
            if network == .cellularOnly && !onCloud { return .cellularOnly }
            return .hubNotFound
        case .rejected: return .notAccepted
        case .revoked: return .revoked
        case .notFound: return now.timeIntervalSince(takenAt) < arrivingWindow ? .stillArriving : .fileGone
        case .busy: return .hubBusy
        case .mismatch: return .damaged
        case .tooLarge, .storageFull, .refused: return .failed
        }
    }

    /// The sealed copy this phone keeps, opened; one that does not open is dropped (it is fetched again).
    private func openKept(_ capture: SnapshotCapture, _ remote: SnapshotCapture.Remote) -> Data? {
        guard let sealed = store.readSealed(capture.id) else { return nil }
        if let page = try? SnapshotSeal.open(sealed, vault: remote.vault, reference: Self.reference(of: capture, remote), crypto: crypto) { return page }
        store.removeSealed(capture.id)
        return nil
    }

    /// One try at a fetch: over once it has an answer.
    @MainActor private final class Attempt { var over = false }

    /// Whether any byte arrived (the progress callback runs on the transport's queue).
    private final class Contact: @unchecked Sendable {
        private let lock = NSLock()
        private var value = false
        func heard() { lock.lock(); value = true; lock.unlock() }
        var made: Bool { lock.lock(); defer { lock.unlock() }; return value }
    }
}

/// The work of one Snapshot tab: it asks the loader for the copy, shows it, and when the reason it cannot goes away by itself (the network, the computer coming
/// back), tries again by itself, with a back-off, and at once when something it was waiting for changes (`nudge`). A person's Try Again is `retryNow`.
@MainActor
final class SnapshotTabLoad {
    /// How many times it tries again by itself before it waits for a tap or for something to change (about five minutes).
    static let maxAttempts = 12
    static func delay(afterAttempts count: Int) -> Duration { .seconds(min(30, Int(pow(2.0, Double(min(count, 5)))))) }

    /// Why the app is waking tabs that wait.
    enum Nudge {
        /// A sync reached the computer, or the network changed: what waits for the network or the computer looks again.
        case reachable
        /// The app came to the front: as `reachable`, and a snapshot whose file was gone looks once more (another phone may have put it back).
        case foreground
    }

    private let loader: SnapshotLoader
    private weak var session: TabSession?
    private let capture: () -> SnapshotCapture?
    private let show: (Data, TabSession) async -> Void
    private let sleep: (Duration) async -> Void
    private var task: Task<Void, Never>?
    private var waiting: Task<Void, Never>?
    private var attempts = 0
    /// Something changed while a try was under way: the next wait is skipped, so the change is not slept through.
    private var nudgedWhileRunning = false
    /// Which run is the current one. A run that was cancelled or replaced may still be finishing: it must not clear the flag of, or report progress to, the new one.
    private var generation = 0
    private(set) var running = false

    init(loader: SnapshotLoader, session: TabSession, capture: @escaping () -> SnapshotCapture?, show: @escaping (Data, TabSession) async -> Void,
         sleep: @escaping (Duration) async -> Void = { try? await Task.sleep(for: $0) }) {
        self.loader = loader; self.session = session; self.capture = capture; self.show = show; self.sleep = sleep
    }

    /// Starts (or starts over, after a tap or a change). `quietly`: a try nobody asked for, which leaves a problem that goes away by itself on screen until
    /// the copy starts to arrive (see `run`).
    func start(quietly: Bool = false) {
        stop()
        running = true
        nudgedWhileRunning = false
        let mine = generation
        task = Task { [weak self] in await self?.run(mine, quietly: quietly) }
    }

    /// The person tapped Try Again: look now, whatever the problem was, and say so ("Loading…"), even when it was asleep between two quiet tries.
    func retryNow() {
        guard let session, session.snapshotState != .shown else { return }
        if running, waiting == nil, session.snapshotProblem == nil { return }          // a try is under way, and the tab says so
        attempts = 0
        start()
    }

    /// Something changed that a tab might have been waiting for. It wakes a tab that sleeps between two tries, and starts one whose problem goes away by itself;
    /// a problem that does not (the person stopped the load, the copy is damaged, the file is gone) is left alone, so a sync every fifteen seconds never
    /// downloads a damaged file again and again or undoes a Cancel.
    func nudge(_ reason: Nudge = .reachable) {
        if let waiting { waiting.cancel(); return }
        guard !running else { nudgedWhileRunning = true; return }          // (a try is under way: its next sleep is skipped)
        guard let problem = session?.snapshotProblem else { return }
        // "Removed" and "waiting for an update" are said from the sync state of the moment (at launch it is "not paired" until the database has opened): they
        // are over once the phone is paired
        let sayingTheWrongThing = (problem == .revoked || problem == .syncNeedsUpdate) && loader.syncState == .paired
        guard problem.retriesItself || (reason == .foreground && problem == .fileGone) || sayingTheWrongThing else { return }
        attempts = 0
        start(quietly: true)
    }

    /// The person stopped a load that is under way.
    func cancel() {
        stop()
        session?.failSnapshot(.stopped)
    }

    func stop() {
        generation += 1
        task?.cancel(); waiting?.cancel()
        task = nil; waiting = nil; running = false
    }

    /// Waits until the first look at the copy is over (it shows the page, or a problem that waits for something): for tests.
    func settled() async { await task?.value }

    /// Whether a try has said "Loading…" yet.
    @MainActor private final class Shown { var value: Bool; init(_ value: Bool) { self.value = value } }

    private func run(_ mine: Int, quietly: Bool) async {
        defer { if generation == mine { running = false } }
        var quiet = quietly
        while !Task.isCancelled, generation == mine, let session, let held = capture(), held.id == session.snapshotCaptureID {
            // A try nobody asked for (the back-off ran out, the network or the computer changed) leaves the problem on screen until the copy starts to arrive:
            // "Loading…" and the problem took turns every few seconds while the reason lasted. A person's tap, and a first look, say "Loading…" at once.
            let shown = Shown(quiet && session.snapshotProblem?.retriesItself == true ? false : true)
            let result = await loader.page(for: held) { [weak self, weak session] received, total in
                guard self?.generation == mine, let session else { return }
                if !shown.value {
                    guard received > 0 else { return }
                    shown.value = true
                    session.loadingSnapshot(received: 0, total: total)
                }
                session.loadingSnapshot(received: received, total: total)
            }
            guard !Task.isCancelled, generation == mine else { return }
            switch result {
            case .page(let page):
                attempts = 0
                await show(page, session)
                return
            case .problem(let problem):
                session.failSnapshot(problem, onCloud: loader.onCrescentCloud)
                guard problem.retriesItself, attempts < Self.maxAttempts else { return }
                attempts += 1
                quiet = true
                if nudgedWhileRunning { nudgedWhileRunning = false; continue }          // the network or the computer changed during that try: look again at once
                let delay = Self.delay(afterAttempts: attempts)
                let nap = Task { [sleep] in await sleep(delay) }
                waiting = nap
                await nap.value
                if generation == mine { waiting = nil }
            }
        }
    }
}
