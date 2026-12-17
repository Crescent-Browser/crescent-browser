import CrescentCore
import CryptoKit
import Foundation
import Observation
import Security
import UIKit

/// Why a sync was requested. Foreground, network changes and the person's own Sync Now are worth trying at once; a background refresh and the
/// app's own requests (`manual`: the tab bridge queued something) respect the back-off. `poll` is the app asking now and then while it is open
/// (quiet: it waits out a back-off, though never more than `SyncEngine.pollBackoffLimit`, and never asks a sync under way for one more pass).
enum FlushReason: Sendable { case foreground, networkChanged, backgroundRefresh, manual, poll, userAsked }

/// The phone's sync: pairing with the desktop or joining the account's vault on Crescent Cloud, and keeping the shared tree and the
/// outbox in step with that Hub.
///
/// Everything slow or blocking (the Secure Enclave key, the Keychain, the database, the network) happens off the main actor in
/// `SyncCore` and `HubClient`; this class holds only what the screens show. It starts nothing by itself: no key is made and no
/// network is touched until the person pairs, and a phone that never pairs never opens a database.
@MainActor
@Observable
final class SyncEngine {
    enum State: Equatable {
        case unpaired
        /// Waiting for the person to approve on the desktop; both screens show `checkNumber`.
        case pairing(checkNumber: String)
        case paired
        /// The desktop revoked this phone: it can still read what it has, and can no longer write or sync.
        case revoked
        /// An entry in the journal needs a newer version of the app.
        case needsUpdate
    }

    struct Configuration {
        var directory: URL
        var keyService: String
        var sealService: String
        var allowSecureEnclave: Bool
        /// Sets what is kept in the app's settings apart, as the folder and the Keychain services set apart the rest.
        var defaultsSuffix = ""
        /// How an address of a computer is reached (stand-ins in tests).
        var makeHTTP: @Sendable (HubEndpoint) -> (any HubHTTP)? = { URLSessionHubHTTP(endpoint: $0) }
        /// How a vault on Crescent Cloud is reached (stand-ins in tests).
        var makeHosted: @Sendable (HostedHub) -> (any HubHTTP)? = { URLSessionHubHTTP(base: $0.origin) }
        var makeSocket: @Sendable (URLRequest) -> any HubSocket = { URLSessionHubSocket(request: $0) }

        static var standard: Configuration { standard(for: nil) }

        /// The development service has a database, a device key and a seal of its own: nothing made for one service is opened for the other.
        static func standard(for realm: HostedRealm?) -> Configuration {
            let support = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            let suffix = realm == .development ? ".development" : ""
            return Configuration(directory: support.appendingPathComponent(realm == .development ? "Sync-development" : "Sync", isDirectory: true),
                                 keyService: "com.crescentbrowser.ios.device-key" + suffix, sealService: "com.crescentbrowser.ios.core-seal" + suffix,
                                 allowSecureEnclave: SecureEnclave.isAvailable, defaultsSuffix: suffix)
        }
    }

    private(set) var state: State = .unpaired
    private(set) var isSyncing = false
    /// Commands made on this phone that the Hub has not acknowledged (the core's outbox).
    private(set) var queued = 0
    private(set) var lastSynced: Date?
    private(set) var lastError: String?
    /// Why a pairing attempt did not work, for the pairing screen.
    private(set) var pairingError: String?
    private(set) var vaultID: String?
    /// What the tab bridge could not do (a change the core refused, tabs that could not be saved), for the Sync screen.
    private(set) var bridgeProblem: String?
    /// The last Disconnect could not remove everything (`lastError` says what): the Sync screen offers to try again, and nothing pairs meanwhile.
    private(set) var cleanupFailed = false

    // MARK: Which account's Hub this phone is on (owner, 2026-12-06: the Hub is the single source of truth for an account)

    /// The signed-in account's email, read live from the account (set by the app; `nil` signed out). A phone signed in to an account is on that account's Hub, and leaves
    /// it only by signing out.
    @ObservationIgnored var accountEmail: () -> String? = { nil }
    /// The name this phone gives the Hub when it pairs (set by the app from Settings; the default is the phone's model).
    @ObservationIgnored var deviceName: () -> String = { DeviceName.currentDefault() }
    /// Called when this phone learns, while it is signed in, that its computer removed it: the app signs the phone out of the account (`removedByComputer`).
    @ObservationIgnored var onRemovedWhileSignedIn: (() -> Void)?
    /// The account whose Hub this phone is on (its email, lower case), kept across launches. Set when the phone is paired while signed in, or signs in while paired.
    /// Signing out keeps it (and the pairing); a phone with none was paired without an account (an older version's code) and may still disconnect.
    private(set) var hubAccount: String? {
        didSet { if let hubAccount { defaults.set(hubAccount, forKey: key(Self.hubAccountKey)) } else { defaults.removeObject(forKey: key(Self.hubAccountKey)) } }
    }
    private let defaults: UserDefaults
    private static let hubAccountKey = "syncHubAccount"
    private func key(_ name: String) -> String { name + configuration.defaultsSuffix }
    private func save<Value: Encodable>(_ value: Value?, as name: String) {
        if let value, let data = try? JSONEncoder().encode(value) { defaults.set(data, forKey: key(name)) } else { defaults.removeObject(forKey: key(name)) }
    }
    private static func saved<Value: Decodable>(_ type: Value.Type, _ name: String, in defaults: UserDefaults) -> Value? {
        defaults.data(forKey: name).flatMap { try? JSONDecoder().decode(type, from: $0) }
    }

    // MARK: A library on Crescent Cloud

    /// The Crescent Cloud of the accounts service in use (set by the app; `nil` where there is none).
    @ObservationIgnored var hostedRealm: HostedRealm?
    /// Who is signed in, as a vault on Crescent Cloud records it (set by the app; `nil` signed out, or before the service has said the account's id).
    @ObservationIgnored var signedInOwner: () -> HostedOwner? = { nil }
    /// Whether the app is on screen: the change socket is open only then.
    @ObservationIgnored var isForeground: () -> Bool = { UIApplication.shared.applicationState == .active }

    /// This phone's vault is on Crescent Cloud (the core says so).
    private(set) var isHosted = false
    /// Whose it is. Kept across launches, and written before the vault is, so that there is never a vault without its account.
    private(set) var hostedOwner: HostedOwner? { didSet { save(hostedOwner, as: "syncHostedOwner") } }
    /// Who said the library is not where this phone syncs any more (`libraryMoved`).
    enum MovedBy: String, Codable { case service, account }
    private(set) var moved: MovedBy? { didSet { save(moved, as: "syncHostedMoved") } }
    /// Why the last pass with Crescent Cloud could not send or read.
    enum CloudProblem: Equatable { case offline, planEnded, storageFull, deviceLimit, moving, mismatch }
    private(set) var cloudProblem: CloudProblem?

    // MARK: A library that moved

    /// The published receipts of the signed-in account's library, oldest first: `[]` when there are none, `nil` when they could not be read (set by the app).
    @ObservationIgnored var publishedReceipts: () async -> [JSON]? = { nil }
    /// Addresses of the computer with this Hub key that the account link knows (set by the app).
    @ObservationIgnored var linkedAddresses: (_ hubKey: Data) async -> [HubEndpoint] = { _ in [] }
    /// The computers of this vault on the network, for a computer's Hub key (Bonjour; a stand-in in tests).
    @ObservationIgnored var nearbyAddresses: (_ vault: String, _ hubDevice: String) async -> [HubEndpoint] = { await BonjourRoutes.find(vault: $0, hubDevice: $1) }
    /// The library moved to a computer that has not answered this phone yet: it is being looked for.
    private(set) var seekingComputer: Bool { didSet { defaults.set(seekingComputer, forKey: key(Self.seekingKey)) } }
    private static let seekingKey = "syncSeekingComputer"
    /// What `moved` was said of: once the pinned key is another, it is over.
    private var movedFrom: String? { didSet { save(movedFrom, as: "syncMovedFrom") } }
    /// The last pass got an answer the pinned key did not sign, or none: the library may not be where this phone looks.
    private var unreached = false
    /// The last answer was not signed by the pinned key: the place is not listened to until one is.
    private var unproven = false
    private var pinned: String?
    private var following: Task<Bool, Never>?
    private var followFailures = 0
    private var followNotBefore = Date.distantPast

    /// A pairing with a computer that waits for the account that is signed in: the account's library is on Crescent Cloud, or it has not said yet where
    /// it is. The pairing and what it has not sent stay as they are.
    struct Hold: Codable, Equatable { var account: String; var onCloud: Bool }
    private(set) var hold: Hold? { didSet { save(hold, as: "syncHubHold") } }

    static func normalized(_ email: String) -> String { email.trimmingCharacters(in: .whitespacesAndNewlines).lowercased() }
    /// The account this phone is signed in to, as `hubAccount` writes it.
    private var signedInAccount: String? { accountEmail().map(Self.normalized) }

    /// Nothing is sent or read: the phone is on its account's Hub and signed out (a vault on Crescent Cloud: signed in to anyone else), or its pairing is
    /// held for the account signed in. It keeps what it has.
    var isSuspended: Bool {
        guard state == .paired else { return false }
        if isHosted { return hostedOwner == nil || signedInOwner() != hostedOwner }
        if isHeld { return true }
        return hubAccount != nil && signedInAccount == nil
    }

    var isHeld: Bool { !isHosted && hold != nil && hold?.account == signedInAccount }

    /// The library on this phone is on Crescent Cloud and another account is signed in: the two are never mixed.
    var isForAnotherAccount: Bool { isHosted && signedInOwner() != nil && signedInOwner() != hostedOwner }

    /// This phone syncs through a computer and has nothing against it: what is said of a library on Crescent Cloud is over for it.
    var syncsWithComputer: Bool { state == .paired && !isHosted && !isHeld && moved == nil && !seekingComputer }

    /// Whether files may be asked of the Hub, and what it answers used.
    var mayReachHub: Bool { state == .paired && !isSuspended && moved == nil }

    /// A computer's pairing may be given up by a phone paired without an account (an older version's code) and not signed in, and by a signed-in phone whose pairing
    /// cannot go on: it is held for a library elsewhere, or its computer has handed the library on. Every other phone leaves its Hub by signing out.
    var mayDisconnect: Bool {
        guard !isHosted, state == .paired || state == .revoked || state == .needsUpdate else { return false }
        if signedInAccount == nil { return hubAccount == nil }
        return isHeld || moved != nil || seekingComputer
    }

    /// A library on Crescent Cloud can be taken off this iPhone, for one that is to hold another account's.
    var mayRemoveLibrary: Bool { isHosted && (state == .paired || state == .revoked || state == .needsUpdate) }

    /// The Hub this phone was removed from is shown as removed by the computer (signed out, notice) rather than as an offer to reconnect.
    var removedByComputer: Bool { state == .revoked && (isHosted || hubAccount != nil) }

    enum SignInOutcome: Equatable {
        /// Keep the pairing: it is this account's Hub (or the phone has none yet).
        case sameHub
        /// The pairing is another account's, or the computer removed this phone: forget it and join this account's Hub as a new phone.
        case startOver
        /// The phone holds the library another account has on Crescent Cloud: it keeps it, sends none of it, and does not join this account's.
        case otherLibrary
    }

    /// The phone signed in as `email`: whether it carries on with its pairing or starts over.
    func signedIn(as email: String) -> SignInOutcome {
        let account = Self.normalized(email)
        if isHosted {
            guard let owner = signedInOwner(), owner == hostedOwner else { return .otherLibrary }
            return state == .revoked ? .startOver : .sameHub
        }
        switch state {
        case .revoked: return .startOver
        case .paired, .needsUpdate:
            if let owner = hubAccount, owner != account { return .startOver }
            hubAccount = account
        case .unpaired, .pairing: break
        }
        return .sameHub
    }

    /// A phone that is paired while signed in is on that account's Hub.
    private func adoptSignedInAccount() {
        guard !isHosted, hold == nil, hubAccount == nil, state == .paired || state == .needsUpdate, let account = signedInAccount else { return }
        hubAccount = account
    }

    /// A sign-in by an account that a computer's pairing is not already known to belong to. Until the account says where its library is, nothing is sent
    /// or read, and the pairing is neither taken as the account's nor forgotten. Called in the same turn as the sign-in. `false` when there is nothing
    /// to hold.
    @discardableResult
    func holdUntilLibraryIsKnown(for email: String) -> Bool {
        let account = Self.normalized(email)
        let paired = state == .paired || state == .needsUpdate
        guard !isHosted, hubAccount != account, paired || (state == .revoked && hubAccount != nil) else { return false }
        if hold?.account != account { hold = Hold(account: account, onCloud: false) }
        return true
    }

    /// The signed-in account's library is on Crescent Cloud and this phone is paired with a computer: the pairing waits, untouched.
    func holdPairing() {
        guard !isHosted, state == .paired || state == .needsUpdate || state == .revoked, let account = signedInAccount else { return }
        hold = Hold(account: account, onCloud: true)
    }

    func releaseHold() { hold = nil }

    /// The one place this phone learns that its library is not where it was: the place it syncs with said so with its signature (`HUB_MOVED`, or from
    /// Crescent Cloud `NOT_FOUND` and `VAULT_RETIRED`), or the account names no vault or another one. Syncing with that place stops and everything
    /// stays, unsent changes included, until `followIfDue` finds where the library went.
    func libraryMoved(saidBy source: MovedBy) {
        guard state != .unpaired else { return }
        if moved != .service { moved = source; movedFrom = pinned }
        cloudProblem = nil
        lastError = nil
        stopWatchingForChanges()
    }

    /// What the account says about where its library is, for the account whose library this phone holds.
    func accountPlaced(_ place: CloudJoin.Place, for owner: HostedOwner) async {
        guard isHosted, owner == hostedOwner, let session else { return }
        switch place {
        case .elsewhere: libraryMoved(saidBy: .account)
        case .cloud(let hub):
            guard let pinned = await session.client.hosted else { return }
            if hub != pinned { libraryMoved(saidBy: .account) }
            else if moved == .account { moved = nil }          // (what the service itself signed is not taken back by this)
        case .unknown: break
        }
    }

    /// The account signed in changed, or signed out: what was open for the last one closes, and nothing it still has on the way is used.
    func accountChanged() async {
        stopWatchingForChanges()
        cloudProblem = nil
        if isSuspended { await session?.client.interrupt() }
    }

    private func enteredRevoked(from before: State) {
        guard before != .revoked, signedInAccount != nil else { return }
        if isHosted {
            if signedInOwner() == hostedOwner { onRemovedWhileSignedIn?() }
            return
        }
        hubAccount = hubAccount ?? signedInAccount
        onRemovedWhileSignedIn?()
    }

    #if DEBUG
    /// For `-uitest-sync-scenario`: the engine is put in a state with no Hub behind it, through the same path a real change takes.
    func forceForUITest(state forced: State, hubAccount account: String?) {
        let before = state
        state = forced
        hubAccount = account
        if forced == .revoked { enteredRevoked(from: before) }
    }

    /// As above for a library on Crescent Cloud, and for a pairing that is held (screens only).
    func forceForUITest(cloud owner: HostedOwner?, state forced: State, moved: MovedBy? = nil, problem: CloudProblem? = nil) {
        isHosted = owner != nil
        hostedOwner = owner
        state = forced
        self.moved = moved
        cloudProblem = problem
    }

    func forceForUITest(hold forced: Hold) { hold = forced }
    func forceForUITest(seeking: Bool) { seekingComputer = seeking }
    #endif

    private struct Session {
        let core: SyncCore
        let client: HubClient
        let deviceID: String
        let keyStorage: DeviceKey.Storage
        let publicKey: Data
    }

    private let configuration: Configuration
    private var session: Session?
    private var opening: Task<Session?, Never>?
    private var active: Task<SyncReport?, Never>?
    private var pairing: Task<Void, Never>?
    /// A pairing is starting (the key, the first request): the camera reads the same code every two seconds, and the account link may deliver
    /// one at the same time; a second start must not race the first to the desktop.
    private var startingPairing = false
    private var failures = 0
    private var retryNotBefore = Date.distantPast
    /// The back-off as the poll keeps it: as `retryNotBefore`, never longer than `pollBackoffLimit`.
    private var pollNotBefore = Date.distantPast
    private var rerunRequested = false
    /// Whether the last pass reached the paired Hub, and when it did not, why (what `HubClient.reach` said).
    private(set) var lastPass: (reached: Bool, failure: HTTPFailure?)?
    /// Snapshot tabs waiting for the pass under way to end (they need an address of the Hub, not one more pass).
    private var passWaiters: [CheckedContinuation<Void, Never>] = []
    /// Watches for the Hub's Bonjour advertisement while it cannot be reached (see `watchForHub`).
    private var watcher: HubDiscovery?
    private var watchedHubPresent: Bool?
    /// Called when the Hub's advertisement appears on the network while the app is open and the Hub was out of reach (it was started, or the computer
    /// woke): the app syncs at once instead of at its next poll.
    var onHubAppeared: (() -> Void)?
    private var lastDiscovery = Date.distantPast
    /// Bumped by `disconnect()`: work that started before it must not touch the state after it.
    private var generation = 0
    /// The change socket of a vault on Crescent Cloud, while the app is on screen.
    private var changes: Task<Void, Never>?
    /// The change socket is open and the pinned key signed its upgrade: the service says when the library changed. `isWatchingForChanges` is not this,
    /// as it holds too while a lost connection waits to be opened again.
    @ObservationIgnored private(set) var isHearingChanges = false
    /// When a pass last ended with nothing left to do; `nil` after one that did not.
    @ObservationIgnored private var workedAt: Date?
    private var joining = false
    private let now: () -> Date
    /// Called after a run that reached the paired Hub (what it pulled may have changed the synced tree).
    var onSynced: (() -> Void)?
    /// How the last sync reached the desktop (same Wi-Fi or the person's tailnet), for the Sync screen. `nil` until one has.
    private(set) var connectedOver: RouteKind?
    /// When this phone last heard the Hub answer with its own signature (a sync, or a file): "Last connected to your computer …" where a snapshot cannot load.
    private(set) var lastReached: Date?

    init(configuration: Configuration = .standard, now: @escaping () -> Date = Date.init, defaults: UserDefaults = .standard) {
        self.configuration = configuration
        self.now = now
        self.defaults = defaults
        let suffix = configuration.defaultsSuffix
        self.hubAccount = defaults.string(forKey: Self.hubAccountKey + suffix)
        self.hostedOwner = Self.saved(HostedOwner.self, "syncHostedOwner" + suffix, in: defaults)
        self.moved = Self.saved(MovedBy.self, "syncHostedMoved" + suffix, in: defaults)
        self.movedFrom = Self.saved(String.self, "syncMovedFrom" + suffix, in: defaults)
        self.seekingComputer = defaults.bool(forKey: Self.seekingKey + suffix)
        self.hold = Self.saved(Hold.self, "syncHubHold" + suffix, in: defaults)
    }

    private var databaseURL: URL { configuration.directory.appendingPathComponent("core.sqlite") }

    /// The open core, for the code that maps the synced tree to the tab model and for tests. `nil` before the phone has a key and a database.
    var core: SyncCore? { session?.core }

    /// Opens the database if this phone has one (it has paired before). Does nothing for a phone that never paired.
    func start() async {
        guard session == nil, FileManager.default.fileExists(atPath: databaseURL.path) else { return }
        _ = await openSession()
    }

    /// The backup bundle of the vault as this phone has it (see `SyncBackup`). Needs a paired phone.
    func makeBackup() async throws -> Data {
        guard state == .paired, let core = session?.core else { throw SyncBackup.Failure.noBackupYet }
        return try await SyncBackup.data(from: core)
    }

    /// Where the Secure Enclave key lives, for the screen that explains it. `nil` before the phone has a key.
    var keyDescription: String? {
        guard let storage = session?.keyStorage else { return nil }
        return storage == .secureEnclave ? "Secure Enclave" : "Keychain"
    }

    // MARK: Opening

    private func openSession() async -> Session? {
        if let session { return session }
        if let opening { return await opening.value }
        let configuration = self.configuration
        let realm = hostedRealm
        let startedIn = generation
        let task = Task { () -> Session? in
            do {
                let (key, crypto, handle, store) = try await Task.detached(priority: .userInitiated) { () throws -> (DeviceKey, CryptoProvider, UInt64, SQLiteStore) in
                    let key = try DeviceKeyStore(service: configuration.keyService, allowSecureEnclave: configuration.allowSecureEnclave).loadOrCreate()
                    let crypto = CryptoProvider()
                    let handle = crypto.register(key)
                    let store = try SQLiteStore(url: configuration.directory.appendingPathComponent("core.sqlite"),
                                                sealer: KeychainSealer(service: configuration.sealService))
                    return (key, crypto, handle, store)
                }.value
                let core = try await SyncCore.open(crypto: crypto, store: store)
                let set = try await core.setDeviceKey(handle: handle, publicKey: key.publicKeyX963)
                guard set.isOK, let device = set["device"]?.string else { throw CoreError.badAnswer }
                let client = HubClient(core: core, crypto: crypto, keyHandle: handle, deviceID: device, makeHTTP: configuration.makeHTTP,
                                       realm: realm, makeHosted: configuration.makeHosted, makeSocket: configuration.makeSocket)
                try await client.restore()
                return Session(core: core, client: client, deviceID: device, keyStorage: key.storage, publicKey: key.publicKeyX963)
            } catch {
                self.lastError = "Sync could not start: \(error)"
                return nil
            }
        }
        opening = task
        let opened = await task.value
        opening = nil
        guard startedIn == generation else {          // disconnected while opening
            if let opened { await opened.core.close() }
            return nil
        }
        session = opened
        if let opened {
            await refresh()
            // A pairing the person left waiting (the app was relaunched, or killed): pick it up where it was, with the number to compare and the polling for the
            // desktop's answer. (`refresh` has already put the state at `.pairing` with no number when the client holds an attempt.) Not if the phone was
            // disconnected meanwhile.
            if startedIn == generation, let pending = await opened.client.pendingPairing, startedIn == generation {
                switch state {
                case .unpaired, .pairing:
                    state = .pairing(checkNumber: pending.checkNumber)
                    startPolling(opened)
                default: break
                }
            }
        }
        return opened
    }

    /// Reads the core's status into what the screens show. The core is the authority on whether this phone is paired or revoked.
    private func refresh() async {
        guard let session, let status = try? await session.core.status() else { return }
        queued = Int(status["outbox"]?.int ?? 0)
        vaultID = status["vault"]?.string
        isHosted = status["hostedHub"]?.bool == true
        pinned = status["hubPublicKey"]?.string
        // (a stop between the core following a move and the app noting it: what was said of the old place is over)
        if moved != nil, let movedFrom, let pinned, movedFrom != pinned { moved = nil }
        if isHosted { hold = nil; seekingComputer = false }
        let role = status["role"]?.string
        if case .pairing = state, role != "member", role != "revoked" { return }
        let before = state
        switch role {
        case "revoked": state = .revoked; enteredRevoked(from: before)
        case "member":
            if state != .needsUpdate { state = .paired }
            adoptSignedInAccount()
        default:
            if await session.client.pairingInProgress { if case .pairing = state {} else { state = .pairing(checkNumber: "") } }
            else {          // (no Hub: nothing is the account's)
                state = .unpaired; hubAccount = nil; hold = nil; moved = nil; cloudProblem = nil; seekingComputer = false
                if !joining { hostedOwner = nil }
            }
        }
    }

    /// The tab bridge put commands in the core's outbox: the count on the screen is refreshed.
    func bridgeQueued() async { await refresh() }

    func bridgeReported(_ problem: String?) { bridgeProblem = problem }

    // MARK: Pairing (#67)

    /// From a pairing code (the account link's) to a paired phone. Returns when the request is with the desktop (state `.pairing`); approval is awaited in
    /// the background. A wrong code, a spent code or an unreachable desktop sets `pairingError`. A phone that is already paired (or was
    /// revoked) must be disconnected first.
    /// Returns `false` when this call did not start an attempt: another one is starting or waiting for the desktop (a scanned code and the
    /// account link and an attempt left by an older version must never cancel each other), or the phone is paired already.
    @discardableResult
    func startPairing(code: String) async -> Bool {
        guard !startingPairing else { return false }
        if case .pairing = state { return false }
        startingPairing = true
        defer { startingPairing = false }
        pairing?.cancel()
        pairingError = nil
        if state == .paired || state == .revoked || state == .needsUpdate {
            pairingError = "This phone is already paired with a computer."
            return false
        }
        if cleanupFailed { return false }            // (a Disconnect that did not finish: the old identity may still be here)
        guard let session = await openSession() else { pairingError = lastError ?? "Sync could not start."; return true }
        if case .pairing = state { return false }          // (opening the session picked up an attempt the person left waiting: that one is on the screen)
        let name = DeviceName.forSending(deviceName())
        do {
            let trimmed = code.trimmingCharacters(in: .whitespacesAndNewlines)
            // the code's own addresses first; the network (Bonjour) only if none of them answers, and only for a code that says the Hub advertises
            var findMore: (@Sendable () async -> [HubEndpoint])?
            if let info = PairingCodeInfo(code: trimmed), info.hasBonjourRoute {
                findMore = { await BonjourRoutes.find(vault: info.vault, hubDevice: info.hubDevice, timeout: 4) }
            }
            let started = try await session.client.pairStart(code: trimmed, deviceName: name, findMore: findMore)
            switch started {
            case .pending(let number):
                state = .pairing(checkNumber: number)
                startPolling(session)
            case .failed(let errorCode, let message):
                pairingError = Self.friendly(errorCode, message)
                if case .pairing = state { state = .unpaired }
            case .approved, .denied:
                break
            }
        } catch {
            pairingError = "Pairing failed: \(error)"
            if case .pairing = state { state = .unpaired }
        }
        return true
    }

    private func startPolling(_ session: Session) {
        pairing?.cancel()
        pairing = Task { await self.awaitApproval(session) }
    }

    /// Ends an unfinished pairing. If the desktop had already approved, the phone is paired and stays so.
    func cancelPairing() async {
        pairing?.cancel()
        pairing = nil
        _ = try? await session?.client.cancelPairing()
        await refresh()
        if case .pairing = state { state = .unpaired }
    }

    private func awaitApproval(_ session: Session) async {
        var unreachable = 0
        let startedIn = generation
        while !Task.isCancelled, generation == startedIn {
            do {
                switch try await session.client.pairPoll() {
                case .approved:
                    await refresh()
                    await sync(reason: .manual)
                    return
                case .denied:
                    pairingError = "Your computer refused this phone."
                    await refresh(); if case .pairing = state { state = .unpaired }
                    return
                case .pending(let number):
                    unreachable = 0
                    if case .pairing(let shown) = state, shown != number { state = .pairing(checkNumber: number) }
                case .failed(let code, let message):
                    if code == "CANCELLED" || Task.isCancelled { return }          // (a cancelled poll must not forget an attempt that has replaced its own)
                    if code == "UNAVAILABLE", unreachable < 30 { unreachable += 1 }
                    else {
                        pairingError = Self.friendly(code, message)
                        if case .pairing = state { state = .unpaired }
                        try? await session.client.forget()
                        return
                    }
                }
            } catch {
                if Task.isCancelled { return }
                pairingError = "Pairing failed: \(error)"
                if case .pairing = state { state = .unpaired }
                return
            }
            try? await Task.sleep(for: .seconds(1))
        }
    }

    static func friendly(_ code: String, _ message: String) -> String {
        switch code {
        case "UNAVAILABLE": return "Couldn’t reach your computer. Are both on the same Wi-Fi, or on your own tailnet, and is Crescent Browser open?"
        case "UNAUTHORIZED", "NOT_FOUND", "EXPIRED": return "The code from your computer expired or was already used. Asking for a new one."
        case "BAD_REQUEST", "BAD_JSON": return "Your computer sent a code this app can’t read. Update Crescent on both."
        case "VERSION_UNSUPPORTED": return "This app and your computer speak different versions of sync. Update the one that is older."
        case "RECOVERY_REQUIRED": return "Save the Recovery Kit in Crescent Browser on your computer first."
        case "RATE_LIMITED": return "Too many attempts. Wait a moment and try again."
        case "ALREADY_PAIRED": return "This phone is already paired with a computer."
        case "DEVICE_REVOKED": return "Your computer removed this phone."
        case "DEVICE_SEQ_GAP", "COMMAND_REUSED": return "Your computer and this phone disagree about what was sent. Remove this phone in Crescent Browser on your computer, then sign in here again."
        default: return message.isEmpty ? "Sync did not work (\(code))." : message
        }
    }

    // MARK: Joining a vault on Crescent Cloud

    /// This phone's id and public key, for asking to join: made now if the phone has none.
    func hostedIdentity() async -> (device: String, publicKey: String)? {
        guard !cleanupFailed, let session = await openSession() else { return nil }
        return (session.deviceID, session.publicKey.base64EncodedString())
    }

    /// Installs an approval, for the account that asked for it and is still signed in (`HubClient.joinHosted` checks the rest), and fetches the library.
    func joinHosted(_ hub: HostedHub, record: JSON, membership: [JSON], expiresAt: Int64, owner: HostedOwner) async -> HostedJoin {
        guard state == .unpaired, !cleanupFailed, !joining, signedInOwner() == owner, hub.realm == owner.realm,
              let session = await openSession(), state == .unpaired else { return .unreachable }
        let startedIn = generation
        joining = true
        hostedOwner = owner
        var outcome = HostedJoin.unreachable
        do {
            outcome = try await session.client.joinHosted(hub, record: record, membership: membership, expiresAt: expiresAt) { [weak self] in
                await self?.stillAsking(owner, since: startedIn) ?? false
            }
        }
        catch { lastError = "Sync could not start: \(error)" }
        joining = false
        guard generation == startedIn else { return .unreachable }
        await refresh()
        if !isHosted { hostedOwner = nil }
        if outcome == .joined { moved = nil; cloudProblem = nil; lastError = nil; await sync(reason: .manual) }
        return outcome
    }

    /// The account that asked to join is still the one signed in, and the phone was not disconnected meanwhile.
    private func stillAsking(_ owner: HostedOwner, since startedIn: Int) -> Bool { generation == startedIn && signedInOwner() == owner }

    // MARK: The change socket

    private var mayWatch: Bool { isHosted && mayReachHub && !unproven && isForeground() }

    /// While the app is on screen, listens for the service saying the library changed, and syncs when it does. One connection; a lost one is opened
    /// again after a back-off.
    func watchForChanges() {
        guard changes == nil, mayWatch, let session else { return }
        let startedIn = generation
        changes = Task { [weak self] in
            var lost = 0
            while !Task.isCancelled, let self, self.generation == startedIn, self.mayWatch {
                if let hints = await session.client.watch() {
                    // (the first hint is the signed upgrade itself; the stream ends with the connection)
                    for await _ in hints {
                        lost = 0
                        guard !Task.isCancelled, self.mayWatch else { break }
                        self.isHearingChanges = true
                        let pass = Task { await self.sync(reason: .manual) }          // (closing the socket does not cut a sync off)
                        _ = await pass.value
                    }
                }
                guard !Task.isCancelled else { return }
                self.isHearingChanges = false
                lost += 1
                try? await Task.sleep(for: .seconds(min(Self.pollBackoffLimit, Self.backoff(afterFailures: lost))))
            }
            if !Task.isCancelled { self?.changes = nil }
        }
    }

    var isWatchingForChanges: Bool { changes != nil }

    /// The app left the screen, or there is nothing to listen to any more.
    func stopWatchingForChanges() {
        changes?.cancel()
        changes = nil
        isHearingChanges = false
    }

    /// How long the change socket stands in for the app's own poll before Crescent Cloud is asked anyway.
    static let livePollInterval: TimeInterval = 300

    /// Asking now would only wake the vault: the socket says when there is something new, there is nothing to send, and the last pass worked, not long
    /// ago. (A computer's Hub has no change socket, and is polled.)
    private var pollHasNothingToAsk: Bool {
        guard isHearingChanges, queued == 0, let workedAt else { return false }
        return now().timeIntervalSince(workedAt) < Self.livePollInterval
    }

    // MARK: Syncing (#68)

    /// Pulls what the desktop changed, then sends what this phone queued. Safe to call often: calls overlap into one, and a call made
    /// during a run asks for one more pass (what was queued since may need it). After a failure the quiet triggers (a background refresh,
    /// a manual retry) wait out a back-off while a foreground or a network change tries at once.
    @discardableResult
    func sync(reason: FlushReason) async -> SyncReport? {
        let report = await pass(reason: reason)
        // what the pass met may mean the library moved: look where it went, and sync there
        if await followIfDue(userAsked: reason == .userAsked) { return await pass(reason: .manual) }
        return report
    }

    private func pass(reason: FlushReason) async -> SyncReport? {
        if let following { _ = await following.value }          // (a pass never runs while the phone is changing places)
        if session == nil { await start() }          // a cold launch: the database may still be opening
        guard state == .paired, let session else { return nil }
        guard !isSuspended else { return nil }          // signed out of the account whose Hub this is: the pairing waits, nothing is sent or read
        guard moved == nil else { return nil }          // (the library is not there any more: nothing is sent to where it was)
        adoptSignedInAccount()
        if reason == .poll, pollHasNothingToAsk { return nil }
        let impatient = reason == .foreground || reason == .networkChanged || reason == .userAsked
        if let active {
            // A poll asks what the pass under way is already asking: one more pass for it would make a sync that cannot reach the Hub run for ever.
            if reason != .poll { rerunRequested = true }
            return await active.value
        }
        if !impatient, now() < (reason == .poll ? pollNotBefore : retryNotBefore) { return nil }
        let task = startRun(session, reason: reason)
        return await withTaskCancellationHandler { await task.value } onCancel: { task.cancel() }
    }

    private func startRun(_ session: Session, reason: FlushReason) -> Task<SyncReport?, Never> {
        let discovery = reason != .backgroundRefresh          // (iOS does not give a background refresh the Local Network)
        let task = Task { await self.run(session, discovery: discovery) }
        active = task
        return task
    }

    private func run(_ session: Session, discovery: Bool) async -> SyncReport? {
        isSyncing = true
        var last: SyncReport?
        var continuations = 0
        let startedIn = generation
        repeat {
            rerunRequested = false
            lastPass = nil
            last = await syncOnce(session, discovery: discovery)
            workedAt = if let last, last.finishedCleanly, last.complete { now() } else { nil }
            await returnToVerified(session, reached: last?.verified == true || lastPass?.reached == true, startedIn: startedIn)
            endPass()          // (after the client is back where it will be asked: a tab told "connected" asks the address the pass left it on)
            await refresh()
            // What was pulled (or the first bootstrap) may have changed the synced tree: the tab model follows it.
            if last?.ok == true, generation == startedIn { onSynced?() }
            if generation == startedIn { watchForHub(!isHosted && discovery && lastPass?.reached == false, session) }
            // The work was cut off by its budget, not by a failure: carry on at once, a few times.
            if let last, last.ok, last.more, !last.complete, continuations < 8, !Task.isCancelled { continuations += 1; rerunRequested = true }
        } while rerunRequested && !Task.isCancelled && generation == startedIn
        // No suspension from the last check to here: a caller that arrives later starts a new run.
        isSyncing = false
        active = nil
        endPass()          // (a tab that came between the last pass and here waits for no pass: it has that one's outcome)
        if generation == startedIn { watchForChanges() }
        return last
    }

    nonisolated static func answeredAsTheHub(_ reach: HubClient.Reach) -> Bool { if case .answered = reach { true } else { false } }

    private func endPass() {
        let waiting = passWaiters
        passWaiters = []
        waiting.forEach { $0.resume() }
    }

    /// What a Snapshot tab needs before it asks for a file: an address of the Hub that answers. The pass under way when there is one (it is not asked for
    /// another: polls and network changes would keep a tab waiting through pass after pass), else a new one, at once (a person is waiting).
    private func passForFiles(_ session: Session) async -> (reached: Bool, failure: HTTPFailure?)? {
        if active == nil { _ = startRun(session, reason: .foreground) }
        await withCheckedContinuation { passWaiters.append($0) }
        return lastPass
    }

    /// The addresses a pass tries, in order: the one that last answered as the Hub first (not the one in use, which is only the last one tried and
    /// after a failed pass is a dead one), then the one in use, then the ones the pairing code named.
    nonisolated static func routes(verified: HubEndpoint?, current: HubEndpoint?, saved: [HubEndpoint]) -> [HubEndpoint] {
        var ordered: [HubEndpoint] = []
        for endpoint in [verified, current].compactMap({ $0 }) + saved where !ordered.contains(endpoint) { ordered.append(endpoint) }
        return ordered
    }

    /// Where the client goes back to after a pass: where the Hub last answered, when the pass reached nothing and this is still the same connection (a
    /// disconnect in between must not be undone). Being cancelled is no reason to stay on an address that did not answer.
    nonisolated static func endpointAfterPass(reached: Bool, verified: HubEndpoint?, sameGeneration: Bool) -> HubEndpoint? {
        guard !reached, sameGeneration else { return nil }
        return verified
    }

    /// A pass that reached nothing leaves the client on the last address it tried, which is one that did not answer (a tailnet address with Tailscale
    /// off, say): the next call (a snapshot's file) and the next pass would start there and wait out its timeout. They start where the Hub last answered.
    private func returnToVerified(_ session: Session, reached: Bool, startedIn: Int) async {
        let verified = reached ? nil : await session.client.verifiedEndpoint()
        guard let target = Self.endpointAfterPass(reached: reached, verified: verified, sameGeneration: generation == startedIn) else { return }
        if await session.client.endpoint != target { await session.client.setEndpoint(target) }
    }

    /// A pass with Crescent Cloud: one address, no computer to find.
    private func syncHosted(_ session: Session) async -> SyncReport? {
        let startedIn = generation
        let report: SyncReport
        do { report = try await session.client.sync() } catch {
            lastPass = (true, nil)
            fail("Sync failed: \(error)")
            var failed = SyncReport(); failed.ok = false; failed.error = "UNAVAILABLE"; failed.message = lastError
            return failed
        }
        guard generation == startedIn, report.error != "CANCELLED", !isSuspended else { return nil }          // (for an account that is not signed in any more)
        lastPass = (report.verified || report.error != "UNAVAILABLE", nil)
        if report.verified { connectedOver = .cloud; lastReached = now() }
        noteVerified(report.verified, unsigned: report.unproven, gone: report.gone != nil)
        apply(report)
        return report
    }

    private func syncOnce(_ session: Session, discovery: Bool) async -> SyncReport? {
        if isHosted { return await syncHosted(session) }
        let startedIn = generation
        let client = session.client
        let started = now()
        let known = Self.routes(verified: await client.verifiedEndpoint(), current: await client.endpoint, saved: await client.savedEndpoints())
        // A phone that came from Crescent Cloud and knows no address of its computer is looking for it. Said here as well as when the move is followed: a
        // stop can fall between the core following and the app writing that down.
        if known.isEmpty, hostedOwner != nil { seekingComputer = true }
        // Bonjour looks too when the known addresses have not answered within half a second (they may all be old ones: the computer got a new address, or
        // this is another network), at most every half minute and never in the background. It is waited for only when none of them answers.
        var bonjour: Task<[HubEndpoint], Never>?
        if discovery, now().timeIntervalSince(lastDiscovery) > 30, let vault = vaultID, let hubDevice = await client.hubDeviceID {
            bonjour = Task { [weak self] in
                try? await Task.sleep(for: .milliseconds(500))
                guard !Task.isCancelled, let self else { return [] }
                self.lastDiscovery = self.now()
                return await self.nearbyAddresses(vault, hubDevice)
            }
        }
        defer { bonjour?.cancel() }
        var reach = await client.reach(known)
        // (the computer the library moved to has no address here yet: the account link may know one, on this network or the person's own tailnet)
        if seekingComputer, !Self.answeredAsTheHub(reach), signedInOwner() != nil, hubAccount == signedInAccount, let key = await client.hubKey {
            let linked = await linkedAddresses(key).filter { !known.contains($0) }
            if !linked.isEmpty, !Task.isCancelled, generation == startedIn { reach = await client.reach(linked) }
        }
        // (an answer the Hub could not sign may be another computer's Hub on an address this one used to have: Bonjour may know where it is now)
        if !Self.answeredAsTheHub(reach), let bonjour, !Task.isCancelled, generation == startedIn {
            let found = await bonjour.value.filter { !known.contains($0) }
            if !found.isEmpty, !Task.isCancelled, generation == startedIn {
                let second = await client.reach(found)
                switch (reach, second) {
                case (_, .answered): reach = second
                case (.none(let first), .none(let again)): reach = .none(HTTPFailure.mostTelling(first, again))
                case (.none, .unverified): reach = second
                default: break          // the first unverified answer stands, and is still the address in use
                }
                if case .unverified(let first) = reach, case .unverified = second, second != reach { await client.setEndpoint(first) }
            }
        }
        guard !Task.isCancelled, generation == startedIn else { return nil }
        NetDiag.note("pass: tried \(known.map(\.diagText)) bonjour=\(bonjour != nil) -> \(reach) in \(String(format: "%.1f", now().timeIntervalSince(started))) s")
        let endpoint: HubEndpoint
        switch reach {
        case .answered(let answered), .unverified(let answered): endpoint = answered
        case .none(let why):
            lastPass = (false, why)
            var failed = SyncReport()          // a failed run is a report that says so, not "nothing to do" (a background refresh must not tell iOS it worked)
            failed.ok = false; failed.error = "UNAVAILABLE"
            // The network changed while the addresses were asked: that says nothing about the new one (the next pass is already asked for), and is no failure to back off from.
            if why == .cancelled { failed.message = "the network changed"; return failed }
            noteVerified(false, unsigned: false, gone: false)
            // (a computer the library has just moved to is being looked for, and the status says so: that is no failure to show)
            fail(seekingComputer ? nil : known.isEmpty && bonjour == nil ? "No route to your desktop is known." : Self.friendly("UNAVAILABLE", ""))
            failed.message = lastError
            return failed
        }
        let synced: SyncReport
        do { synced = try await client.sync() } catch {
            lastPass = (true, nil)          // (the Hub answered; it is this phone's own database that failed)
            fail("Sync failed: \(error)")
            var failed = SyncReport(); failed.ok = false; failed.error = "UNAVAILABLE"; failed.message = lastError
            return failed
        }
        guard generation == startedIn else { return nil }
        // (an address answered: what the Hub then said, a clock it cannot check included, is for the file call to tell, not "not reachable")
        lastPass = (true, nil)
        if synced.verified { await client.rememberEndpoint(); connectedOver = RouteKind.of(host: endpoint.host); lastReached = now() }
        NetDiag.note("pass: synced over \(endpoint.diagText): ok=\(synced.ok) verified=\(synced.verified) error=\(synced.error ?? "-")")
        if synced.error != "CANCELLED" {
            noteVerified(synced.verified, unsigned: synced.unproven, gone: synced.gone != nil)
            apply(synced)
        }
        return synced
    }

    static func cloudProblem(_ report: SyncReport) -> CloudProblem? {
        switch report.stopped?["error"]?.string ?? report.error {
        case "ENTITLEMENT_INACTIVE": .planEnded
        case "STORAGE_FULL": .storageFull
        case "DEVICE_LIMIT": .deviceLimit
        case "MOVE_IN_PROGRESS": .moving          // (paused for a move home: it takes no writes until the move ends)
        case "HUB_MISMATCH": .mismatch
        case "UNAVAILABLE": report.verified ? nil : .offline
        default: nil
        }
    }

    /// What one pass's report changes.
    private func apply(_ report: SyncReport) {
        if report.gone != nil { libraryMoved(saidBy: .service); return }
        if isHosted { cloudProblem = Self.cloudProblem(report) }
        if report.revoked {
            let before = state
            state = .revoked
            lastError = isHosted ? "A computer removed this iPhone." : "Your computer removed this phone."
            stopWatchingForChanges()
            enteredRevoked(from: before)
        } else if let blocked = report.blocked {
            if blocked["code"]?.string == "UPDATE_REQUIRED" {
                state = .needsUpdate
                lastError = isHosted ? "Your library uses a newer version of sync. Update Crescent to keep syncing."
                    : "Your desktop uses a newer version of sync. Update Crescent to keep syncing."
            } else {
                lastError = "Sync stopped at an entry this phone could not verify (\(blocked["code"]?.string ?? "unknown"))."
            }
        } else if isHosted, cloudProblem != nil {
            fail(nil)          // (the status says which; what was not sent is tried again after the back-off)
        } else if let stopped = report.stopped {
            let code = stopped["error"]?.string ?? "UNAVAILABLE"
            lastError = isHosted ? Self.friendlyCloud(code) : Self.friendly(code, "Your desktop refused this phone's changes.")
        } else if report.ok, report.retry {
            fail(isHosted ? "Crescent Cloud is busy. Sync will try again shortly." : "Your desktop is busy. Sync will try again shortly.")
        } else if report.ok {
            failures = 0; retryNotBefore = .distantPast; pollNotBefore = .distantPast
            if report.complete { lastSynced = now(); lastError = nil }
        } else {
            let code = report.error ?? "UNAVAILABLE"
            fail(isHosted ? Self.friendlyCloud(code) : Self.friendly(code, report.message ?? ""))
        }
        // (a place that signs nothing may be a vault that is gone: the poll waits as long as everything else, so as not to keep it awake)
        if report.unproven { pollNotBefore = retryNotBefore }
    }

    static func friendlyCloud(_ code: String) -> String {
        switch code {
        case "UNAVAILABLE", "RATE_LIMITED": "Couldn’t reach Crescent Cloud. Sync will try again shortly."
        case "UNAUTHORIZED": "Crescent Cloud didn’t accept this iPhone’s request. Check that the date and time are set automatically."
        case "DEVICE_SEQ_GAP", "COMMAND_REUSED": "Crescent Cloud and this iPhone disagree about what was sent. Remove this iPhone in Crescent Browser on your computer, then sign in here again."
        case "VERSION_UNSUPPORTED": "Update Crescent on this iPhone to keep syncing."
        default: "Sync did not work (\(code))."
        }
    }

    /// Back-off after repeated failure: 2, 4, 8 … seconds, at most five minutes.
    static func backoff(afterFailures count: Int) -> TimeInterval { min(300, pow(2, Double(min(count, 9)))) }
    /// The longest the poll waits while the app is open. A pass that reaches nothing costs at most `HubClient.reachWindow` now, and a person looking at
    /// the app expects it to notice the computer coming back without leaving it and coming back (five minutes of back-off did that).
    static let pollBackoffLimit: TimeInterval = 30

    private func fail(_ message: String?) {
        failures += 1
        retryNotBefore = now().addingTimeInterval(Self.backoff(afterFailures: failures))
        pollNotBefore = now().addingTimeInterval(min(Self.pollBackoffLimit, Self.backoff(afterFailures: failures)))
        lastError = message
    }

    // MARK: Following a library that moved

    /// What a pass says about where the library is.
    private func noteVerified(_ verified: Bool, unsigned: Bool, gone: Bool) {
        unreached = !verified
        unproven = unsigned
        if unsigned { stopWatchingForChanges() }          // (a vault that is not there any more is not to be kept awake)
        guard verified, !gone else { return }
        followFailures = 0; followNotBefore = .distantPast
        seekingComputer = false
    }

    /// Whose receipts may be asked for: the account this phone's library belongs to, while it is signed in. Nothing is asked for anyone else.
    private var followingOwner: HostedOwner? {
        guard state == .paired, let owner = signedInOwner() else { return nil }
        if isHosted { return owner == hostedOwner ? owner : nil }
        return hubAccount == nil || hubAccount == signedInAccount ? owner : nil
    }

    /// Something says the library may not be where this phone syncs: the place said so or could not be verified, the account says so, or a
    /// computer's pairing waits for a library on Crescent Cloud.
    private var mayHaveMoved: Bool { moved != nil || unreached || (isHeld && hold?.onCloud == true) }

    /// How long after a look that found nothing the next one waits: 1, 2, 4 … minutes, at most half an hour.
    static func followBackoff(afterFailures count: Int) -> TimeInterval { min(1800, 30 * pow(2, Double(min(count, 9)))) }

    /// Looks for where the library went, when there is reason to and it is time, and goes there. `true` when the phone now syncs somewhere else.
    @discardableResult
    func followIfDue(userAsked: Bool = false) async -> Bool {
        if let following { return await following.value }
        guard mayHaveMoved, let owner = followingOwner, userAsked || now() >= followNotBefore else { return false }
        let task = Task { await self.follow(for: owner) }
        following = task
        let followed = await task.value
        following = nil
        return followed
    }

    private func follow(for owner: HostedOwner) async -> Bool {
        let startedIn = generation
        if let active { _ = await active.value }          // (a pass under way ends where it began)
        guard generation == startedIn, followingOwner == owner, let session, let vault = vaultID else { return false }
        followFailures += 1
        followNotBefore = now().addingTimeInterval(Self.followBackoff(afterFailures: followFailures))
        guard let receipts = await publishedReceipts(), !receipts.isEmpty, generation == startedIn, followingOwner == owner else { return false }
        // The library is this account's wherever it goes: noted before the core's pin moves, so that there is never a library without its account.
        if isHosted { hubAccount = signedInAccount } else { hostedOwner = owner }
        let result: HostingFollow
        do {
            result = try await session.client.follow(receipts) { [weak self] key in await self?.addresses(of: key, vault: vault) ?? [] }
        } catch {
            if generation == startedIn { lastError = "Sync could not follow your library: \(error)" }          // (not said of a phone disconnected meanwhile)
            return false
        }
        guard generation == startedIn else { return false }
        switch result {
        case .toCloud:
            seekingComputer = false
            stopWatchingForHub()
        case .toComputer:
            seekingComputer = true
            connectedOver = nil
            lastDiscovery = .distantPast
            stopWatchingForChanges()
        case .unchanged:
            // the receipts end where this phone already looks: what a signature said of that place is taken back, and it is asked again
            if moved == .service { moved = nil }
        case .refused("DEVICE_REVOKED"):
            await refresh()
        case .noChain, .refused:
            break
        }
        switch result {
        case .toCloud, .toComputer:
            moved = nil; movedFrom = nil; cloudProblem = nil; hold = nil; lastError = nil; lastPass = nil
            unreached = false; unproven = false
            followFailures = 0; followNotBefore = .distantPast; failures = 0; retryNotBefore = .distantPast; pollNotBefore = .distantPast
            await refresh()
            return true
        default:
            return false
        }
    }

    /// Where the computer with this Hub key may be: Bonjour on this network, then what the account link says.
    private func addresses(of hubKey: Data, vault: String) async -> [HubEndpoint] {
        let nearby = isForeground() ? await nearbyAddresses(vault, DeviceID.of(publicKey: hubKey)) : []
        return nearby.isEmpty ? await linkedAddresses(hubKey) : nearby
    }

    // MARK: Files

    /// A connection for the Hub's files (SPEC 8.8): `refresh` first makes sure an address of the Hub answers, the way a sync does (the addresses it knows, then
    /// Bonjour), and when none did, says why instead of handing over a connection to an address that is not there. `.unavailable` when this phone has no
    /// computer to ask.
    func fileRoute(refresh: Bool) async -> HubRoute {
        guard mayReachHub else { return .unavailable }
        if session == nil { await start() }
        var pass: (reached: Bool, failure: HTTPFailure?)?
        var looked = false
        if refresh, state == .paired, let session { pass = await passForFiles(session); looked = true }
        guard mayReachHub, let session, let vault = vaultID else { return .unavailable }
        if let pass, !pass.reached { return .unreachable(pass.failure) }
        if looked, pass == nil { return .unreachable(.cancelled) }          // the pass was cut short (cancelled, or the phone was disconnected): look again
        return .connected(HubFileConnection(client: session.client, vault: vault, engine: self))
    }

    /// As `fileRoute`, for what only needs a connection (the uploader, the repair): `nil` when there is none, or the Hub could not be reached.
    func fileConnection(refresh: Bool) async -> SnapshotHubConnection? {
        if case .connected(let connection) = await fileRoute(refresh: refresh) { return connection }
        return nil
    }

    /// Addresses of the computer on this network (not a tailnet's), for asking the system whether Local Network access is on.
    func localNetworkAddresses() async -> [HubEndpoint] {
        guard let client = session?.client else { return [] }
        let known = Self.routes(verified: await client.verifiedEndpoint(), current: await client.endpoint, saved: await client.savedEndpoints())
        return known.filter(\.isOnLocalNetwork)
    }

    // MARK: Watching for the Hub

    /// While the app is open and the Hub could not be reached, the phone watches the network for the Hub's Bonjour advertisement. It appearing (Crescent
    /// started on the computer, the computer woke, the Hub restarted) is the moment to sync, not the next poll, which may be half a minute away. An
    /// advertisement already there when watching starts is not news: only one that appears after it.
    private func watchForHub(_ on: Bool, _ session: Session) {
        // (a pass may run with the app in the background: a network change, an upload; iOS refuses a browse there, and nothing would stop it)
        guard on, UIApplication.shared.applicationState == .active else { stopWatchingForHub(); return }
        guard watcher == nil, let vault = vaultID else { return }
        let hint = BonjourHint.hint(vault: vault)
        Task { @MainActor [weak self] in
            let hubDevice = await session.client.hubDeviceID
            guard let self, self.watcher == nil, self.session?.deviceID == session.deviceID, self.lastPass?.reached == false else { return }
            let discovery = HubDiscovery()
            self.watchedHubPresent = nil
            let started = Date()
            discovery.onChange = { [weak self, weak discovery] in
                guard let self, let discovery, self.watcher === discovery else { return }
                let present = discovery.hubs.contains { BonjourRoutes.matches($0.txt, hint: hint, hubDevice: hubDevice) }
                // What the browse finds in its first second was already there (the browser can say "ready", with nothing, before its first results).
                let settled = Date().timeIntervalSince(started) > Self.watchSettle
                let appeared = present && settled && self.watchedHubPresent != true
                self.watchedHubPresent = present
                if appeared { NetDiag.note("watch: the Hub's advertisement appeared"); self.onHubAppeared?() }
            }
            self.watcher = discovery
            discovery.start()
            NetDiag.note("watch: started")
        }
    }

    static let watchSettle: TimeInterval = 1

    /// The app left the screen, or the Hub answered: no more watching (iOS refuses a browse in the background anyway).
    func stopWatchingForHub() {
        guard let watcher else { return }
        watcher.stop()
        self.watcher = nil
        watchedHubPresent = nil
        NetDiag.note("watch: stopped")
    }

    func noteReached() { lastReached = now() }

    /// The network path changed: whatever is still waiting for the computer on the old path is given up on, so it starts again on this one.
    func networkPathChanged() async { await session?.client.pathChanged() }

    /// The hash of every snapshot file the synced tree names, on any node (the Trash and the Archive too, which can be brought back), as the core has it now.
    func snapshotHashesNamedByTree() async -> Set<String>? {
        guard let core = session?.core, let view = try? await core.viewJSON() else { return nil }
        return Set((view["state"]?["nodes"]?.array ?? []).compactMap { $0["capture"]?["hash"]?.string })
    }

    // MARK: Disconnecting

    /// Forgets this desktop on this phone: the database, the device key and the key that seals the database go, so the phone is a new device if
    /// it pairs again. (The desktop still lists the old one until it revokes it.) Returns `false`, leaving the phone as it was, if a key could not
    /// be removed.
    @discardableResult
    func disconnect() async -> Bool {
        generation += 1                    // work already running must not touch the state any more
        pairing?.cancel(); pairing = nil
        stopWatchingForChanges()
        let running = active
        running?.cancel()
        if let running { _ = await running.value }
        opening?.cancel()
        if let opening { _ = await opening.value }
        if let session {
            await session.core.close()
            self.session = nil
        }
        active = nil; isSyncing = false
        // Each thing removed is checked: a phone whose database or device key is still there is not disconnected, and says so (a file that was never there is gone).
        let fm = FileManager.default
        var leftBehind: [String] = []
        for suffix in ["", "-wal", "-shm", ".lock"] {
            let path = databaseURL.path + suffix
            guard fm.fileExists(atPath: path) else { continue }
            do { try fm.removeItem(atPath: path) } catch { leftBehind.append("the sync database") }
        }
        if !DeviceKeyStore(service: configuration.keyService, allowSecureEnclave: configuration.allowSecureEnclave).delete() { leftBehind.append("this phone's sync key") }
        let status = SecItemDelete([kSecClass: kSecClassGenericPassword, kSecAttrService: configuration.sealService, kSecAttrAccount: "store-seal-key"] as CFDictionary)
        failures = 0; retryNotBefore = .distantPast; pollNotBefore = .distantPast; rerunRequested = false; lastPass = nil
        stopWatchingForHub()
        endPass()
        state = .unpaired
        hubAccount = nil
        isHosted = false; hostedOwner = nil; moved = nil; movedFrom = nil; cloudProblem = nil; hold = nil; joining = false
        seekingComputer = false; unreached = false; unproven = false; following = nil; followFailures = 0; followNotBefore = .distantPast
        queued = 0; lastSynced = nil; lastError = nil; pairingError = nil; vaultID = nil; bridgeProblem = nil; connectedOver = nil
        if status != errSecSuccess && status != errSecItemNotFound { leftBehind.append("the key that seals the sync database") }
        cleanupFailed = !leftBehind.isEmpty
        if !leftBehind.isEmpty {
            lastError = "Disconnected, but \(Set(leftBehind).sorted().joined(separator: " and ")) could not be removed. Try Disconnect again."
            return false
        }
        return true
    }
}

/// The phone's file calls to its Hub, as a Snapshot tab asks for them.
@MainActor
final class HubFileConnection: SnapshotHubConnection {
    let vault: String
    private let client: HubClient
    private weak var engine: SyncEngine?

    init(client: HubClient, vault: String, engine: SyncEngine) { self.client = client; self.vault = vault; self.engine = engine }

    /// An answer for a phone that has since signed out, changed account or learned that its library moved is not used.
    private var mayUse: Bool { engine?.mayReachHub ?? false }

    func fetch(hash: String, progress: @escaping @Sendable (Int64, Int64?) -> Void) async -> FileFetch {
        guard mayUse else { return .failed(.unreachable(.cancelled)) }
        let result = await client.getFile(hash: hash, progress: progress)
        guard mayUse else { return .failed(.unreachable(.cancelled)) }
        // a signed answer, even "not found", says the computer is there
        if case .failed(let failure) = result, case .unreachable = failure { return result }
        if case .failed(.rejected) = result { return result }
        engine?.noteReached()
        return result
    }

    func listFiles() async -> Result<[FileEntry], FileFailureError> {
        guard mayUse else { return .failure(FileFailureError(.unreachable(.cancelled))) }
        let result = await client.listFiles()
        return mayUse ? result : .failure(FileFailureError(.unreachable(.cancelled)))
    }

    func putFile(hash: String, sealed: Data) async -> FilePut {
        guard mayUse else { return .failed(.unreachable(.cancelled)) }
        let result = await client.putFile(hash: hash, sealed: sealed)
        return mayUse ? result : .failed(.unreachable(.cancelled))
    }
}

/// What a Snapshot tab learns from the phone as it is: the sync engine, the network monitor and the Local Network switch.
@MainActor
final class LiveSnapshotWorld: SnapshotWorld {
    private let sync: SyncEngine
    private let monitor: NetworkMonitor

    init(sync: SyncEngine, network: NetworkMonitor) { self.sync = sync; self.monitor = network }

    /// (a phone signed out of its account's Hub does not reach it: snapshots on it say "not connected", as for a phone with no computer)
    var syncState: SyncEngine.State { sync.isSuspended || sync.moved != nil ? .unpaired : sync.state }
    var onCrescentCloud: Bool { sync.isHosted }
    var lastReached: Date? { sync.lastReached }
    var network: NetworkKind { monitor.kind }
    var networkEpoch: Int { monitor.epoch }
    func hashesNamedByTree() async -> Set<String>? { await sync.snapshotHashesNamedByTree() }
    var vaultID: String? { sync.vaultID }
    /// (Crescent Cloud is on the internet: the Local Network switch has nothing to do with it)
    func localNetworkAccess() async -> LocalNetworkAccess {
        sync.isHosted ? .granted : await LocalNetworkAccess.check(near: await sync.localNetworkAddresses())
    }
    func connect(refresh: Bool) async -> SnapshotHubConnection? { await sync.fileConnection(refresh: refresh) }
    func reach(refresh: Bool) async -> HubRoute { await sync.fileRoute(refresh: refresh) }
}
