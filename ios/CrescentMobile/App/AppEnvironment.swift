import CrescentCore
import UIKit
import Observation

@MainActor
@Observable
final class AddressStorageVersions {
    private var searches: [UUID: Int] = [:]
    private var icons: [UUID: Int] = [:]

    func search(_ profile: UUID) -> Int { searches[profile, default: 0] }
    func icon(_ profile: UUID) -> Int { icons[profile, default: 0] }
    func advanceSearch(_ profile: UUID) -> Int {
        searches[profile, default: 0] += 1
        return search(profile)
    }
    func advanceIcon(_ profile: UUID) -> Int {
        icons[profile, default: 0] += 1
        return icon(profile)
    }
}

/// The graph of long-lived objects shared by every window of the app.
@MainActor
final class AppEnvironment {
    let store: TabStore
    let suggestionClient: SuggestionClient
    let addressDataSet: URL
    let earlierSearches: LocalSearchHistory
    let visitedIcons: VisitedIconStore
    let addressStorageVersions = AddressStorageVersions()
    /// Pictures of the phone's tabs for the tab switcher.
    let snapshots: TabSnapshots
    let settings: AppSettings
    let engine: WebEngine
    /// The sites blocking is off for, per Profile (`SiteBlocking`).
    let siteBlocking: SiteBlocking
    /// Commands from the Share extension waiting to be taken into the model.
    let outbox: Outbox
    /// Pairing and sync with the desktop's Hub, and sync through Crescent Cloud.
    let sync: SyncEngine
    /// Keeps the tabs and Spaces in step with what the desktop shares.
    let bridge: SyncBridge
    /// The Crescent account: sign-in, sign-out, deletion.
    let account: AccountModel
    /// Links this phone to the computer signed in to the same account, with no QR code (`AccountLink`).
    let accountLink: AccountLink
    /// Where the account's library is, and joining it when it is on Crescent Cloud.
    let cloudJoin: CloudJoin
    /// When the account was last asked where the library is, for a phone that has a Hub.
    private var askedForTheLibrary = Date.distantPast
    /// How often the poll asks that; the person coming to the app, or a change of network, asks at once.
    static let libraryCheckInterval: TimeInterval = 90
    /// Files downloaded from pages, in Documents/Downloads (Settings › Downloads, and the Files app).
    var downloads: DownloadCenter { engine.downloads }
    /// A window is showing the first-launch onboarding (only one does).
    var onboardingShowing = false
    /// The blocking plan notices already shown in this run of the app: each takes the screen once.
    @ObservationIgnored var shownPlanBlocks: Set<String> = []
    let network = NetworkMonitor()
    /// Puts back the Hub's files that it lost and this phone still has.
    private(set) var snapshotRepair: SnapshotRepair?
    /// Takes the snapshots this phone made to the computer (off until the owner says the phones are updated: `SnapshotPublishing`).
    private(set) var snapshotUploader: SnapshotUploader?
    /// The Snapshots taken on this phone (the saved copies that Snapshot tabs show).
    let snapshotFiles: SnapshotStore
    let snapshotFile: SnapshotFile
    private let saver: DebouncedSaver
    /// Keeps the open private tabs' addresses, so they are there after the app is closed or the phone restarts (`PrivateTabsFile`).
    let privateTabsSaver: PrivateTabsSaver
    /// Locked Private Browsing: Face ID (or the passcode) in front of the private tabs (`PrivateLock`).
    let privateLock: PrivateLock
    private let privateTabsFile: PrivateTabsFile
    /// The Profiles the model has, so that one that goes takes its website data with it (`profilesChanged`).
    private var knownProfileIDs: Set<UUID> = []
    private var erasingProfileData = false
    private var privateTabsWaitForUnlock = false
    /// The saved model could not be read when the app started: the phone had not been unlocked since it restarted, and the app was started in the background. The
    /// model in memory is an empty one of the app's own making, which is never written over the person's file; nothing that works on the model (sync, the Share
    /// extension's pins, the clean-up of what no tab refers to) runs until the person's is read (`savedModelIsReadable`).
    private(set) var modelWaitsForUnlock = false
    /// Whether the phone has been unlocked since it started (`UIApplication.isProtectedDataAvailable`). A test that starts the app "locked" says so here too, until it unlocks.
    var phoneIsUnlocked: () -> Bool
    /// What starts once the person's model is the one in memory has started.
    private var startedWithTheModel = false
    /// Off when the Snapshot files may not be pruned against the model in memory (it is not the one on disk, which is still the person's).
    private var snapshotsMayBePruned = true
    /// Where builds before the sync bridge queued Share pins until the desktop had them (`importLegacyQueue`).
    private let legacyQueueDirectory: URL
    /// `ExtensionManager` on iOS 18.4 and later, otherwise `nil`.
    private(set) var extensionManager: AnyObject?

    @available(iOS 18.4, *)
    var extensions: ExtensionManager? { extensionManager as? ExtensionManager }

    /// Windows register what they show so the engine never evicts it.
    private var windows: [WeakWindow] = []
    private struct WeakWindow { weak var controller: BrowserViewController? }

    static let shared: AppEnvironment = {
        UITestHooks.prepare()
        // A new install (the app was deleted and put back) starts signed out and unpaired: the Keychain keeps its items when an app is deleted, so they are cleared here, before
        // anything reads them. The old session is ended at the service too (best effort), so the token left behind is not valid for anyone.
        let account = UITestHooks.scenarioAccount(origin: AccountRules.productionOrigin) ?? AccountModel(origin: UITestHooks.accountsOrigin ?? AccountRules.productionOrigin)
        var leftoverSession: String?
        if FreshInstall.isNewInstall() {
            leftoverSession = account.discardLeftoverSession()
            FreshInstall.clearKeychainLeftovers()
        }
        let environment = AppEnvironment(sync: SyncEngine(configuration: .standard(for: account.hostedRealm)), account: account)
        if let leftoverSession { Task { await account.endSession(token: leftoverSession) } }
        UITestHooks.seed(environment.store)
        UITestHooks.applySyncScenario(environment)
        #if DEBUG
        if UITestHooks.addressReview, let space = environment.store.spaces.first {
            let context = EntryContext(profileID: space.profileID, dataSetID: environment.addressDataSet,
                                       isPrivate: false, engine: .engine("google"), mode: .newTab(space.id))
            environment.recordSearch("example.com maps routes", context: context)
            environment.recordSearch("example.com maps", context: context)
        }
        if let hubWorld = UITestHooks.hubSnapshot {
            environment.engine.snapshotWorld = hubWorld
            environment.snapshotUploader?.world = hubWorld
            environment.snapshotRepair?.world = hubWorld
        }
        #endif
        environment.store.removeBlankTabs()                // left by earlier versions, which had a new-tab page
        if UITestHooks.skipsOnboarding { environment.settings.onboardingDone = true }
        if UITestHooks.lockPrivate {
            environment.settings.lockPrivateBrowsing = true
            environment.settings.lockPrivateBrowsingOffered = true
            environment.privateLock.appStarted()
        }
        return environment
    }()

    /// `directory` lets tests use an isolated, throwaway container.
    init(snapshotFile: SnapshotFile = .standard,
         snapshotFiles: SnapshotStore = SnapshotStore(),
         settings: AppSettings = AppSettings(),
         outbox: Outbox = .shared,
         sync: SyncEngine = SyncEngine(),
         states: InteractionStateStore = .standard,
         blocker: ContentBlocker = ContentBlocker(),
         enableExtensions: Bool = true,
         extensionsRoot: URL? = nil,
         legacyQueue: URL? = nil,
         tabSnapshots: TabSnapshots? = nil,
         account: AccountModel? = nil,
         downloads: DownloadCenter? = nil,
         privateTabsFile: PrivateTabsFile? = nil,
         authenticator: DeviceOwnerAuthenticating? = nil,
         readProtectedData: @escaping () -> Bool = { UIApplication.shared.isProtectedDataAvailable },
         siteBlocking: SiteBlocking = .shared,
         removeAddressIndex: @escaping LocalIndexDeletion.RemoveFile = { try FileManager.default.removeItem(at: $0) }) {
        suggestionClient = UITestHooks.suggestionClient ?? SuggestionClient()
        addressDataSet = snapshotFile.url
        earlierSearches = LocalSearchHistory(dataSetID: snapshotFile.url, removeFile: removeAddressIndex)
        visitedIcons = VisitedIconStore(dataSetID: snapshotFile.url, removeFile: removeAddressIndex)
        self.siteBlocking = siteBlocking
        phoneIsUnlocked = readProtectedData
        let protectedDataAvailable = readProtectedData()
        self.snapshots = tabSnapshots ?? TabSnapshots()
        let account = account ?? AccountModel()
        self.account = account
        let cloudJoin = CloudJoin(account: account, hooks: CloudJoin.Hooks(
            identity: { [unowned sync] in await sync.hostedIdentity() },
            join: { [unowned sync] hub, record, membership, expiresAt, owner in
                await sync.joinHosted(hub, record: record, membership: membership, expiresAt: expiresAt, owner: owner)
            }))
        self.cloudJoin = cloudJoin
        let accountLink = AccountLink(account: account, hooks: AccountLink.Hooks(
            isActive: { UIApplication.shared.applicationState == .active },
            syncState: { [unowned sync] in sync.state },
            pairingError: { [unowned sync] in sync.pairingError },
            startPairing: { [unowned sync] code in await sync.startPairing(code: code) },
            cancelPairing: { [unowned sync] in await sync.cancelPairing() },
            deviceModel: { DeviceName.currentModel() }), cloud: cloudJoin)
        self.accountLink = accountLink
        self.snapshotFile = snapshotFile
        self.snapshotFiles = snapshotFiles
        self.legacyQueueDirectory = legacyQueue ?? AppGroup.containerURL.appendingPathComponent("sync-queue", isDirectory: true)
        self.outbox = outbox
        self.sync = sync
        self.settings = settings
        // What was on disk decides whether we may write over it: a newer app's file, or one we could
        // not set aside, is left alone and this run keeps its model in memory only.
        var persistence = true
        var initial: ModelSnapshot?
        switch snapshotFile.loadResult(protectedDataAvailable: protectedDataAvailable) {
        case .loaded(let snapshot): initial = snapshot
        case .missing: break
        case .unreadable(let kept):
            persistence = kept
            // The model was set aside for recovery and a fresh one takes its place: the Snapshot files that only it named go aside with it (they are not an
            // orphan's to delete: the next launch, with the fresh model, would find nothing naming them). If they cannot be moved, nothing is pruned this run.
            if kept, !snapshotFiles.setAside(stamp: Int(Date().timeIntervalSince1970)) { snapshotsMayBePruned = false }
        case .newerVersion: persistence = false
        case .locked:
            // not read, not written over, and what it names is not pruned: it is read when the phone is unlocked
            persistence = false
            modelWaitsForUnlock = true
        }
        let store = TabStore(snapshot: initial)
        self.store = store
        knownProfileIDs = Set(store.profiles.map(\.id))
        // (the phone's own folder; a test's model file in a folder of its own keeps its private tabs beside it)
        let privateFile = privateTabsFile ?? (snapshotFile.url == SnapshotFile.standard.url
            ? PrivateTabsFile.standard
            : PrivateTabsFile(url: snapshotFile.url.deletingLastPathComponent().appendingPathComponent("private-tabs.json")))
        let privateSaver = PrivateTabsSaver(file: privateFile) { [weak store] in store?.privateTabRecords ?? [] }
        self.privateTabsSaver = privateSaver
        privateSaver.isEnabled = persistence
        self.privateTabsFile = privateFile
        if persistence {
            if let kept = privateFile.load() {
                store.restorePrivateTabs(kept)
                if store.privateTabRecords.count != kept.count { privateSaver.schedule() }          // (some were of a Profile that is gone: the file says what is open)
            } else {
                // unreadable now (the phone was restarted and not yet unlocked, and the app was started in the background): the file is not written over, and
                // is read when the phone is unlocked
                privateSaver.isEnabled = false
                privateTabsWaitForUnlock = true          // (`start` waits for the unlock)
            }
        } else if modelWaitsForUnlock {
            privateTabsWaitForUnlock = true          // (their Profiles are in the model that is not read yet: both are read when the phone is unlocked, the model first)
        }
        let lock = PrivateLock(settings: settings, authenticator: authenticator ?? UITestHooks.authenticator ?? LocalAuthenticator(),
                               hasPrivatePages: { [weak store] in store?.hasPrivatePages ?? false })
        self.privateLock = lock
        lock.appStarted()          // (private tabs kept from the last run start locked)
        store.onPrivateTabsChanged = { [weak privateSaver, weak lock] in privateSaver?.schedule(); lock?.privateTabsChanged() }
        let bridge = SyncBridge(store: store, engine: sync)
        self.bridge = bridge
        self.engine = WebEngine(store: store, settings: settings, blocker: blocker, states: states, downloads: downloads, snapshotFiles: snapshotFiles)
        self.engine.siteBlocking = siteBlocking
        let saver = DebouncedSaver(file: snapshotFile) { [weak store] in store?.snapshot }
        self.saver = saver
        self.engine.iconStorageVersion = { [weak self] profile in self?.addressStorageVersions.icon(profile) ?? 0 }
        self.engine.onIconVisit = { [weak self] session, page, navigation, version in
            self?.rememberVisitedIcon(session, page: page, navigation: navigation, generation: version)
        }
        saver.isEnabled = persistence
        self.engine.statePruningEnabled = persistence
        // (what a sync pulled may be a snapshot's reference, and a sync that reached the computer is the computer being there for a Snapshot tab that waits for it)
        let world = LiveSnapshotWorld(sync: sync, network: network)
        self.engine.snapshotWorld = world
        let repair = SnapshotRepair(store: store, files: snapshotFiles, world: world)
        self.snapshotRepair = repair
        let uploader = SnapshotUploader(store: store, files: snapshotFiles, world: world)
        self.snapshotUploader = uploader
        uploader.onUploaded = { [weak bridge] in bridge?.remoteChanged() }                 // the file is up: the pin can name it now
        uploader.onStatusChange = { [weak self] in self?.windows.compactMap(\.controller).forEach { $0.snapshotStatusChanged() } }
        sync.onSynced = { [weak bridge, weak webEngine = self.engine] in
            bridge?.remoteChanged(); webEngine?.nudgeSnapshots()
            Task { @MainActor in
                await repair.runIfDue()          // a computer that lost its files gets them back from the phone that has them
                await uploader.nudge(.reachable)           // and the computer is there for what this phone took while it was away
            }
        }
        engine.downloads.onEvent = { [weak self] item, event, page in self?.noteDownload(item, event, page: page) }
        // An install from before onboarding existed (it has tabs, or paired) never sees it; a new one records that it has not finished it.
        if !settings.hasOnboardingRecord {
            let database = SyncEngine.Configuration.standard(for: account.hostedRealm).directory.appendingPathComponent("core.sqlite")
            settings.onboardingDone = initial != nil || modelWaitsForUnlock || FileManager.default.fileExists(atPath: database.path)
        }
        // The tabs and the agreement with the Hub are one file: a change to either is saved, and the bridge saves at once after each pass (and
        // says so on the Sync screen if it could not).
        store.onCheckpointChange = { saver.schedule() }
        bridge.persist = { [weak saver] in saver.map { $0.isEnabled ? $0.flushNow() : true } ?? true }
        bridge.hasSnapshotCopy = { snapshotFiles.contains($0.id) }
        uploader.persist = { [weak saver] in saver.map { $0.isEnabled ? $0.flushNow() : true } ?? true }          // (a key is never only in memory when the page is dropped)
        bridge.onQueued = { [weak sync] in Task { _ = await sync?.sync(reason: .manual) } }
        // The Hub is the single source of truth for an account (owner, 2026-12-06): a phone signed in to an account is on that account's Hub and leaves only by
        // signing out. The engine reads who is signed in from the account; a new sign-in decides whether the phone keeps its pairing; a phone its computer removed is signed out.
        sync.deviceName = { settings.deviceName }
        sync.accountEmail = { [weak account] in account?.account?.email }
        sync.hostedRealm = account.hostedRealm
        sync.signedInOwner = { [weak account] in account?.hostedOwner }
        sync.onRemovedWhileSignedIn = { [weak self] in Task { await self?.accountRemovedByComputer() } }
        // What a phone whose library moved asks the account for (`SyncEngine.followIfDue`): the receipts, and where its new computer is.
        sync.publishedReceipts = { [weak account] in
            guard let account else { return nil }
            return await HostingReceipts.all { await account.sendSignedIn(method: "GET", path: $0) }
        }
        let lookup = ComputerLookup(account: account, deviceModel: { DeviceName.currentModel() })
        sync.linkedAddresses = { await lookup.addresses(of: $0) }
        account.onSignedIn = { [weak self] in
            // (in the same turn as the sign-in, before anything can sync: a computer's pairing waits until this account says where its library is)
            if let self, let email = self.account.account?.email { self.sync.holdUntilLibraryIsKnown(for: email) }
            Task { await self?.accountSignedIn() }
        }
        account.onSignedOut = { [weak self, weak accountLink] in
            Task { await accountLink?.signedOut(); await self?.sync.accountChanged() }
        }
        account.onIdentityChanged = { [weak self] in Task { await self?.accountIdentified() } }
        // A file no tab, pin or archived tab refers to goes. Not while the saved model is off limits (a newer app's, or one that could not be set
        // aside): then the model in memory is not the person's, and the files are still wanted by the one on disk.
        if persistence, snapshotsMayBePruned { snapshotFiles.prune(keeping: store.captureIDs) }
        store.onChange = { [weak self] change in
            saver.schedule()
            // (and after what the Hub did: a snapshot it removed, replaced or deleted leaves its file behind)
            if [.remove, .archive, .space, .profile].contains(change.kind) || change.origin == .sync, saver.isEnabled, self?.snapshotsMayBePruned == true, let store = self?.store {
                snapshotFiles.prune(keeping: store.captureIDs)
            }
            self?.bridge.storeChanged(change)
            self?.engine.reconcile()
            // A page that is in another Profile now keeps no picture of what the old one showed (the card for a signed-in page of Work must not outlive Work's data in
            // Personal's switcher): the picture is taken again from the page loaded in its new Profile.
            for id in change.changedProfile { self?.snapshots.remove(id) }
            if change.kind == .profile { self?.profilesChanged() }
            self?.forwardToExtensions(change)
            // Pictures for the tab switcher exist only for open tabs: anything that stopped being one loses its picture.
            switch change.kind {
            case .remove, .archive, .move, .pin, .space, .profile, .split, .unsplit:
                self?.pruneTabPictures()
            default: break
            }
        }
        privateSaver.onWritten = { [weak self] in                 // a private tab went (however): its picture goes with it
            guard let self else { return }
            self.snapshots.prune(keeping: self.pagesWithCards())
        }
        if #available(iOS 18.4, *), enableExtensions {
            let manager = ExtensionManager(store: store, engine: engine, root: extensionsRoot ?? AppGroup.directory("Extensions"))
            manager.windows = { [weak self] in self?.windows.compactMap(\.controller) ?? [] }
            engine.configurationHook = { [unowned manager] config, profileID in
                config.webExtensionController = manager.controller(for: profileID)
            }
            if let crx = UITestHooks.stubCRX { manager.source = FileSource(file: crx) }
            extensionManager = manager
        }
        engine.visibleNodeIDs = { [weak self] in
            Set(self?.windows.compactMap { $0.controller?.visibleNodeIDs }.flatMap { $0 } ?? [])
        }
    }

    func register(_ controller: BrowserViewController) {
        windows.removeAll { $0.controller == nil }
        windows.append(WeakWindow(controller: controller))
        windowsChanged()
    }

    /// (the readout of every window says how many there are: `-uitest-layout-badge`)
    private func windowsChanged() {
        #if DEBUG
        let controllers = windows.compactMap(\.controller)
        let positions = controllers.map(\.tabPositionReadout)
        controllers.forEach { $0.windowCountChanged(positions) }
        #endif
    }

    /// Another window that is showing this page right now, if any. A `WKWebView`
    /// can sit in only one window, so a page is shown in exactly one.
    func window(showing nodeID: UUID, other controller: BrowserViewController) -> BrowserViewController? {
        windows.compactMap(\.controller).first { $0 !== controller && $0.visibleNodeIDs.contains(nodeID) }
    }

    /// A download began, finished or failed: the window showing the page it came from says so, or, when no window shows that page (the
    /// person moved on, or the tab was only for the file), the window in front.
    func noteDownload(_ item: DownloadCenter.Item, _ event: DownloadCenter.Event, page: UUID?) {
        let controllers = windows.compactMap(\.controller)
        let window = page.flatMap { page in controllers.first { $0.visibleNodeIDs.contains(page) } }
            ?? controllers.first { $0.view.window?.isKeyWindow == true } ?? controllers.first
        window?.noteDownload(item, event)
    }

    /// Brings every window's bottom bar back, e.g. when "Collapse Bottom Bar" is turned off.
    func expandBars() { windows.compactMap(\.controller).forEach { $0.expandBar() } }

    /// Other windows showing any of these pages.
    func windowsShowing(_ ids: Set<UUID>, other controller: BrowserViewController) -> [BrowserViewController] {
        windows.compactMap(\.controller).filter { $0 !== controller && !Set($0.visibleNodeIDs).isDisjoint(with: ids) }
    }

    /// Pages some window shows, so a window can pick one that is free.
    var shownNodeIDs: Set<UUID> {
        Set(windows.compactMap(\.controller).flatMap(\.visibleNodeIDs))
    }

    func pagesShownOutside(_ state: WindowState) -> Set<UUID> {
        Set(windows.compactMap(\.controller).filter { $0.state !== state }.flatMap(\.visibleNodeIDs))
    }

    var hasWindows: Bool { windows.contains { $0.controller != nil } }

    /// A window stopped showing private tabs: the lock closes, unless another window is still in private browsing (Safari locks "when you leave Private Browsing").
    func windowLeftPrivate(_ controller: BrowserViewController) {
        // (a window of another scene that is not on screen does not keep the lock open)
        let onScreen: (BrowserViewController) -> Bool = {
            guard let scene = $0.view.window?.windowScene else { return false }
            return scene.activationState == .foregroundActive || scene.activationState == .foregroundInactive
        }
        guard !windows.compactMap(\.controller).contains(where: { $0 !== controller && $0.state.isPrivate && onScreen($0) }) else { return }
        privateLock.leftPrivateBrowsing()
    }

    func unregister(_ controller: BrowserViewController) {
        windows.removeAll { $0.controller == nil || $0.controller === controller }
        windowsChanged()
    }

    /// A Profile that is no longer in the model (the desktop deleted it) takes its cookies, site data and caches with it, at once, even while the Hub still holds it in its
    /// Trash: deleting a Profile is permanent on the desktop and nothing there can restore it (owner, 2026-11-28). The Profiles that were seen to go are kept
    /// on a list (`AppSettings.profilesToErase`) until their data is gone, so that one WebKit would not let go of is erased at the next launch. Only those: the
    /// website data of a Profile the model merely does not have (a model that was set aside, or could not be read) is never touched.
    private func profilesChanged() {
        let now = Set(store.profiles.map(\.id))
        let gone = knownProfileIDs.subtracting(now)
        knownProfileIDs = now
        siteBlocking.removeAll(profiles: gone)          // (only a Profile that went: one the model merely does not have, a model set aside, keeps its sites)
        // (a Profile that is back, the desktop restored it, leaves the list at once: it must not wait for a later pass, which could run on a model that is not the person's)
        if !settings.profilesToErase.isDisjoint(with: now) { settings.profilesToErase.subtract(now) }
        guard !gone.isEmpty else { return }
        clearEarlierSearches(in: gone)
        clearVisitedIcons(in: gone)
        // (their extensions go first: an extension controller holds the Profile's website data store, and WebKit will not erase it while it does)
        if #available(iOS 18.4, *) { extensions?.profilesDeleted(gone) }
        settings.profilesToErase.formUnion(gone)
        eraseDataOfProfilesThatWent()
    }

    /// Erases the website data of the Profiles on the list that are still gone (one that is back, the desktop restored it, keeps its data and leaves the list).
    /// One run at a time; a call during a run does nothing (the next change or launch tries again what is left).
    @discardableResult
    func eraseDataOfProfilesThatWent() -> Task<Void, Never>? {
        let back = settings.profilesToErase.filter { store.profile($0) != nil }
        if !back.isEmpty { settings.profilesToErase.subtract(back) }
        let ids = settings.profilesToErase
        guard !ids.isEmpty, !erasingProfileData else { return nil }
        erasingProfileData = true
        return Task { @MainActor [weak self] in
            for id in ids {
                guard let self else { return }
                guard self.store.profile(id) == nil else { continue }
                // Retry the local indexes before clearing the persisted deletion marker.
                let searches = self.clearEarlierSearches(in: [id])
                let icons = self.clearVisitedIcons(in: [id])
                let searchesGone = await searches.value
                let iconsGone = await icons.value
                let siteDataGone = await self.engine.eraseWebsiteData(ofRemoved: id)
                if searchesGone && iconsGone && siteDataGone { self.settings.profilesToErase.remove(id) }
            }
            self?.erasingProfileData = false
            // (a Profile that went while this ran was skipped: the ones just tried, and refused, stay for the next launch, not for another round now)
            if let self, !self.settings.profilesToErase.subtracting(ids).isEmpty { self.eraseDataOfProfilesThatWent() }
        }
    }

    private func forwardToExtensions(_ change: ChangeRecord) {
        guard #available(iOS 18.4, *), let manager = extensions else { return }
        switch change.kind {
        case .add: change.ids.forEach(manager.tabOpened)
        case .navigate: change.ids.forEach { manager.tabChanged($0, [.URL, .title]) }
        case .archive, .remove: manager.tabsGone(change.ids)
        case .move: manager.tabsMoved(change.ids + change.changedProfile)          // (a folder that moved Profile took its pages with it: each is told)
        default: break
        }
        change.extensionPinnedChanges.forEach { manager.tabChanged($0, .pinned) }
    }

    /// Flush triggers (#68): app foreground, a network change, and a background refresh.
    func startSync() {
        // The Hub's advertisement appeared while it could not be reached (Crescent started on the computer, the computer woke): sync now, not at the next poll.
        sync.onHubAppeared = { [weak self] in Task { await self?.deliver(reason: .networkChanged) } }
        network.onChange = { [weak self] online in
            guard online else { return }
            // Pages that failed for lack of a network are tried again where the person can see them.
            self?.windows.compactMap(\.controller).forEach { $0.networkRestored() }
            Task { @MainActor in
                // First, what was sent to the computer on the old path is given up on (a request made while the phone had only cellular, say,
                // would otherwise wait out its timeout, and everything behind it with it); then everything that waits for the computer starts again.
                await self?.sync.networkPathChanged()
                self?.engine.nudgeSnapshots()
                Task { await self?.snapshotUploader?.nudge(.reachable) }
                Task { await self?.deliver(reason: .networkChanged) }          // (apart: tab changes made offline do not wait for the uploads)
            }
        }
        network.start()
        poller.start()
    }

    /// While the app is open the phone asks the desktop for news every 15 seconds (see `ForegroundPoller`). Crescent Cloud says when there is something
    /// new, so the engine lets most of these go while it is listening to it.
    private(set) lazy var poller = ForegroundPoller(
        isActive: { UIApplication.shared.applicationState == .active },
        action: { [weak self] in
            guard let self, self.sync.state == .paired else { return }
            await self.deliver(reason: .poll)
        })

    func start() async {
        account.load()
        waitForTheUnlock()
        startSync()
        // (the cap on how long restored tabs wait for the blocking rules runs from here, beside sync opening its database, not after it: a slow database must not hold the
        // first pages longer than the cap)
        async let prepared: Void = engine.prepare(maxWait: UITestHooks.waitForBlockLists ? .seconds(90) : .seconds(2))
        await sync.start()
        // (a session an earlier version saved says who by email only: a vault on Crescent Cloud is kept by the account's id)
        if account.isSignedIn, account.hostedRealm != nil, account.hostedOwner == nil { Task { await account.refresh() } }
        resumeLinkAfterAnEarlierDisconnect()
        await prepared
        await startWithTheModel()
    }

    /// What starts once the model in memory is the person's: at launch, or, when the phone had not been unlocked then, when the saved model is read. Once.
    private func startWithTheModel() async {
        guard !modelWaitsForUnlock, !startedWithTheModel else { return }
        startedWithTheModel = true
        eraseDataOfProfilesThatWent()          // (those WebKit would not let go of in the last run)
        if #available(iOS 18.4, *) { await extensions?.loadInstalled() }
        applyInactiveArchive()
        pruneTabPictures()
        importOutbox()      // delivery waits for the scene to become active
    }

    /// The pages that have a card in the tab switcher, and so a picture: the phone's tabs, the private ones, and the pins and Favorites that are open (a page loaded now: a
    /// pin that is not open has no card, and what it showed last is not kept).
    func pagesWithCards() -> Set<UUID> {
        var ids = Set((store.phoneTabs() + store.privateTabs).map(\.id))
        for node in store.nodes where node.isPage && (node.section == .pinned || node.section == .favorite) && (node.keepsPlacedCard == true || engine.existingSession(for: node.id) != nil) { ids.insert(node.id) }
        return ids
    }

    /// Pictures exist only for pages that have a card: open tabs (a private tab's too, while it is open) and open pins. Not while the private tabs are still to be read, after
    /// the phone restarted and before it was unlocked: they are not in the store yet, and their pictures are not to go for that.
    private func pruneTabPictures() {
        // (nor while the saved model is off limits: the model in memory is not the person's, and the pictures are those of the tabs in the one on disk)
        guard !privateTabsWaitForUnlock, saver.isEnabled else { return }
        snapshots.prune(keeping: pagesWithCards())
    }

    private func waitForTheUnlock() {
        phoneWasUnlocked()          // (it may be unlocked already)
        guard modelWaitsForUnlock || privateTabsWaitForUnlock else { return }
        NotificationCenter.default.addObserver(forName: UIApplication.protectedDataDidBecomeAvailableNotification, object: nil, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated { self?.phoneWasUnlocked() }
        }
    }

    /// What the app could not read when it started, because the phone had not been unlocked since it restarted, is read now: the model first (the private tabs belong to
    /// its Profiles), then the private tabs. Asked again when a window opens and when the app syncs, so that no work starts on the empty model of the locked run.
    func phoneWasUnlocked() {
        let waited = modelWaitsForUnlock
        savedModelIsReadable()
        keptPrivateTabsAreReadable()
        if waited, !modelWaitsForUnlock { Task { await startWithTheModel() } }
    }

    /// The saved model could not be read when the app started (the phone had not been unlocked since it restarted): the person's model is read now and takes the
    /// place of the empty one this run began with, and from now on it is saved. A file that cannot be read with the phone unlocked is dealt with as at the start (set
    /// aside with its Snapshot files), and one from a newer app is left alone.
    func savedModelIsReadable() {
        guard modelWaitsForUnlock else { return }
        var model: ModelSnapshot?
        var persistence = true
        switch snapshotFile.loadResult(protectedDataAvailable: phoneIsUnlocked()) {
        case .locked: return
        case .loaded(let snapshot): model = snapshot
        case .missing: break
        case .unreadable(let kept):
            persistence = kept
            if kept, !snapshotFiles.setAside(stamp: Int(Date().timeIntervalSince1970)) { snapshotsMayBePruned = false }
        case .newerVersion: persistence = false
        }
        modelWaitsForUnlock = false
        saver.isEnabled = persistence
        engine.statePruningEnabled = persistence
        if !persistence { privateTabsWaitForUnlock = false }          // (as at the start: no model of the person's, no private tabs of its Profiles)
        guard let model else { return }
        knownProfileIDs = Set(model.profiles.map(\.id))          // (the empty model's Profile did not go: it was never the person's)
        store.replaceModel(with: model)
        store.removeBlankTabs()                // (left by earlier versions, as at the start)
    }

    /// The phone was unlocked after the app started with the private tabs' file unreadable: the tabs come back (before any opened in the meantime), and from
    /// now on they are saved again. After the model: the tabs are of its Profiles.
    func keptPrivateTabsAreReadable() {
        guard !modelWaitsForUnlock, privateTabsWaitForUnlock, let kept = privateTabsFile.load() else { return }
        privateTabsWaitForUnlock = false
        store.restorePrivateTabs(kept)
        privateTabsSaver.isEnabled = true
        privateTabsSaver.schedule()
        privateLock.appStarted()          // (tabs that came back after the unlock start locked too)
    }

    /// Settings › Clear Browsing Data for some Profiles: their private tabs are closed (their pages go), then their cookies, site data and cache (and their
    /// private cookies), the closed tabs of their Spaces, and the tab-switcher pictures of their tabs. Zoom levels, which are not kept per Profile, only when every
    /// Profile is cleared. Open tabs and pins stay. A Profile that is gone meanwhile (sync deleted it) is left out, not made again.
    func clearBrowsingData(profileIDs: [UUID]) async {
        let ids = profileIDs.filter { store.profile($0) != nil }
        guard !ids.isEmpty else { return }
        let set = Set(ids)
        let searches = clearEarlierSearches(in: set)
        let icons = clearVisitedIcons(in: set)
        let pictures = (store.nodes + store.privateTabs).filter { set.contains($0.profileID) }.map(\.id)
        store.closePrivateTabs(in: set)
        await engine.profileStores.clearData(profileIDs: ids)
        _ = await searches.value
        _ = await icons.value
        store.clearArchive(profileIDs: set)
        for id in pictures { snapshots.remove(id) }
        if set.count == store.profiles.count { SiteZoom.shared.removeAll() }
        siteBlocking.removeAll(profiles: set)          // (the sites blocking was turned off for are browsing data too: they say where the person has been)
        for id in set { engine.reapplySiteBlocking(host: nil, profileID: id) }
    }

    private func rememberVisitedIcon(_ session: TabSession, page: URL, navigation: Int, generation: Int) {
        let profile = session.profileID
        guard !modelWaitsForUnlock, !session.isPrivate, !session.isSnapshot,
              addressStorageVersions.icon(profile) == generation,
              store.profile(profile) != nil, let canonical = VisitedIconCapture.canonicalPage(page) else { return }
        let context = EntryContext(profileID: profile, dataSetID: addressDataSet, isPrivate: false,
                                   engine: settings.searchEngine, mode: .edit(session.nodeID))
        Task { @MainActor [weak self, weak session] in
            guard let self, await visitedIcons.cachedIcon(for: page, context: context, now: Date(), generation: generation) == nil,
                  let session, UIApplication.shared.applicationState == .active, session.canPresent(),
                  session.iconVisitGeneration == navigation, session.webView.url.flatMap(VisitedIconCapture.canonicalPage) == canonical,
                  addressStorageVersions.icon(profile) == generation,
                  engine.existingSession(for: session.nodeID) === session else { return }
            guard let bytes = await VisitedIconCapture.load(from: session.webView, page: page),
                  session.iconVisitGeneration == navigation, session.webView.url.flatMap(VisitedIconCapture.canonicalPage) == canonical,
                  addressStorageVersions.icon(profile) == generation,
                  engine.existingSession(for: session.nodeID) === session else { return }
            await visitedIcons.record(page: page, icon: bytes, context: context, at: Date(), generation: generation)
        }
    }

    @discardableResult
    private func clearVisitedIcons(in profiles: Set<UUID>) -> Task<Bool, Never> {
        let clears = profiles.map { ($0, addressStorageVersions.advanceIcon($0)) }
        return Task {
            var complete = true
            for (profile, generation) in clears {
                if !(await visitedIcons.clear(profile: profile, generation: generation)) { complete = false }
            }
            return complete
        }
    }

    @discardableResult
    func prepareAddressIndexes() -> Task<Void, Never>? {
        guard phoneIsUnlocked() else { return nil }
        phoneWasUnlocked()
        guard !modelWaitsForUnlock else { return nil }
        let now = Date()
        return Task {
            await earlierSearches.retryPendingDeletions()
            await visitedIcons.pruneExpired(now: now)
            eraseDataOfProfilesThatWent()
        }
    }

    func recordSearch(_ terms: String, context: EntryContext) {
        guard !context.isPrivate, !modelWaitsForUnlock,
              context.dataSetID == addressDataSet, store.profile(context.profileID) != nil else { return }
        let generation = addressStorageVersions.search(context.profileID)
        let now = Date()
        Task { await earlierSearches.recordSubmitted(terms, context: context, at: now, generation: generation) }
    }

    @discardableResult
    func clearEarlierSearches(in profiles: Set<UUID>) -> Task<Bool, Never> {
        let clears = profiles.map { ($0, addressStorageVersions.advanceSearch($0)) }
        return Task {
            var complete = true
            for (profile, generation) in clears {
                if !(await earlierSearches.clear(profile: profile, generation: generation)) { complete = false }
            }
            return complete
        }
    }

    /// Writes everything that must survive the app being killed.
    func persistNow() {
        engine.saveAllStates()
        saver.flushNow()
        privateTabsSaver.flushNow()
    }

    func applyInactiveArchive() {
        guard let interval = settings.archiveInterval.seconds else { return }
        store.archiveInactive(olderThan: interval, excluding: Set(windows.compactMap { $0.controller?.visibleNodeIDs }.flatMap { $0 }))
    }

    /// Where a shared pin goes. The Space the person chose, if it is still in the Profile they chose (a Space the desktop moved to another Profile since is not where they
    /// meant it to go), else a Space of the **same Profile** (so a page never lands in another Profile), else the current Space.
    func destination(for command: OutboxCommand) -> Space? {
        if let id = command.spaceID, let space = store.space(id), command.profileID == nil || command.profileID == space.profileID { return space }
        if let profileID = command.profileID, store.profile(profileID) != nil {
            if let last = store.lastSpaceID.flatMap(store.space), last.profileID == profileID { return last }
            return store.spaces(in: profileID).first
        }
        return store.lastSpaceID.flatMap(store.space) ?? store.spaces.first
    }

    /// Takes commands the Share extension left into the model. The sync bridge sends the new pin to the desktop (the pin's id is the command's
    /// id, SPEC 6.6a), and finds it again if the app stops before it has. The order makes every crash harmless:
    ///  1. resolve the destination once;
    ///  2. pin, with the command's id as the pin's id, so a replay cannot pin twice;
    ///  3. write the snapshot, and only if that succeeded
    ///  4. remove the extension's file (the replay source).
    func importOutbox() {
        guard !modelWaitsForUnlock else { return }          // (the pins go into the person's model, not the empty one of a run that started with the phone locked: the files wait)
        importLegacyQueue()
        for (original, file) in outbox.pending() {
            switch original.kind {
            case .pinURL:
                guard original.isAcceptable else { try? outbox.remove(file); continue }
                guard let space = destination(for: original) else { continue }
                var command = original.bounded()
                command.spaceID = space.id
                command.profileID = space.profileID
                if store.node(command.id) == nil {
                    store.addPin(url: command.url, title: command.title ?? "", in: space.id, id: command.id, origin: .share)
                }
                guard saver.flushNow() else { continue }
                do { try outbox.remove(file) } catch { continue }
            }
        }
    }

    /// Builds before the sync bridge queued each Share pin in `sync-queue/` before pinning it and removed it once the desktop had it. Whatever is
    /// still there is taken the same way, by its own id: pinned if the pin never got made, and sent as its own command (SPEC 6.6a) either way.
    /// (No such build left development, so this is a courtesy to a tester's phone, not a migration of anything shipped.)
    private func importLegacyQueue() {
        guard FileManager.default.fileExists(atPath: legacyQueueDirectory.path) else { return }
        let legacy = Outbox(directory: legacyQueueDirectory)
        for (original, file) in legacy.pending() where original.kind == .pinURL {
            guard original.isAcceptable else { try? legacy.remove(file); continue }
            if store.node(original.id) == nil {
                guard let space = destination(for: original) else { continue }
                let command = original.bounded()
                store.addPin(url: command.url, title: command.title ?? "", in: space.id, id: command.id, origin: .share)
            } else {
                store.updateSyncCheckpoint { $0.shareIDs.insert(original.id.uuidString) }
            }
            guard saver.flushNow() else { continue }
            try? legacy.remove(file)
        }
    }

    // MARK: Connecting to the computer (only through the account: AccountLink)

    /// Disconnect, for a phone that was paired without an account (an older version's code) and is not signed in (`SyncEngine.mayDisconnect`): the link is paused first, so a
    /// foreground while the engine forgets the computer cannot join it again as a new phone; it stays paused until the person signs in.
    /// A signed-in phone has no Disconnect: it is on its account's Hub and leaves only by signing out.
    @discardableResult
    func disconnectFromComputer() async -> Bool {
        accountLink.pause()
        cloudJoin.reset()
        return await sync.disconnect()
    }

    /// "Try Disconnect Again" for a cleanup that did not finish. A signed-in phone is not leaving its Hub: it forgets the old identity and joins again as a new phone.
    @discardableResult
    func retryDisconnect() async -> Bool {
        if account.isSignedIn { return await reconnectAsNewPhone() }
        return await disconnectFromComputer()
    }

    /// "Remove this library from this iPhone", for a library on Crescent Cloud, so that the iPhone can sync another account's. Tabs, Spaces and pins stay on the
    /// iPhone; nothing is deleted on Crescent Cloud. A phone signed in to the library's own account is signed out, or it would ask to join the same one again.
    func removeLibrary() async {
        guard sync.mayRemoveLibrary else { return }
        if account.isSignedIn, !sync.isForAnotherAccount { await account.signOut() }
        accountLink.pause()
        cloudJoin.reset()
        guard await sync.disconnect() else { return }
        if account.isSignedIn { accountLink.resume() }
    }

    /// What to say about the account's Crescent Cloud plan, from the last answer of the accounts service. Nothing of it for a phone that holds another
    /// account's library.
    var planNotice: PlanNotice? {
        guard !sync.isForAnotherAccount else { return nil }
        return PlanNotice.make(account.account?.planEnd, syncsWithComputer: sync.syncsWithComputer)
    }

    /// Reads the account again, where the plan's end is said, and shows what it says. What was known before is shown first, network or none.
    func checkPlan() async {
        showPlanNotice()
        guard account.isSignedIn, account.hostedRealm != nil else { return }
        await account.refresh()
        showPlanNotice()
    }

    private func showPlanNotice() { windows.compactMap(\.controller).forEach { $0.showPlanBlockIfNeeded() } }

    /// A phone the computer removed, or one signed in to another account than its pairing's, joins again as a new one: forget the old identity, then look for the
    /// computer (signed out: once signed in).
    @discardableResult
    func reconnectAsNewPhone() async -> Bool {
        accountLink.pause()
        cloudJoin.reset()
        guard await sync.disconnect() else { return false }
        accountLink.resume()
        return true
    }

    /// A phone an earlier build left disconnected (Disconnect, or a cancelled pairing: the link was paused, kept across launches) but still signed in is not out of its
    /// account's Hub (owner, 2026-12-06): it connects again, as a new phone, at launch. Not while a Disconnect's cleanup is unfinished (that has its own retry).
    func resumeLinkAfterAnEarlierDisconnect() {
        if account.isSignedIn, accountLink.isPaused, sync.state == .unpaired, !sync.cleanupFailed { accountLink.resume() }
    }

    /// A new sign-in: the phone keeps the pairing it has when it is this account's Hub, and otherwise starts over on this account's. It never starts over
    /// on, or merges with, a library on Crescent Cloud: a computer's pairing is held, and a vault on Crescent Cloud stays with the account that has it.
    func accountSignedIn() async {
        guard let email = account.account?.email else { return }
        await sync.accountChanged()
        if sync.holdUntilLibraryIsKnown(for: email) {
            accountLink.resume()
            await followLibrary(immediately: true)
            return
        }
        await carryOn(as: email)
    }

    private func carryOn(as email: String) async {
        switch sync.signedIn(as: email) {
        case .sameHub, .otherLibrary: accountLink.resume()
        case .startOver: await reconnectAsNewPhone()
        }
    }

    /// The service said the signed-in account's id, which the session did not have.
    func accountIdentified() async {
        if sync.isHosted { await accountSignedIn() } else { await followLibrary(immediately: true); accountLink.tryAgain() }
    }

    /// Asks the account where its library is, for a phone that already has a Hub: one that left this phone's vault on Crescent Cloud stops the sync, and a
    /// computer's pairing waits while the account's library is on Crescent Cloud.
    func followLibrary(immediately: Bool, userAsked: Bool = false) async {
        guard account.isSignedIn, sync.state != .unpaired else { return }
        guard account.hostedRealm != nil else {          // (no Crescent Cloud goes with this accounts service: nothing to wait for)
            if sync.isHeld, let email = account.account?.email { sync.releaseHold(); await carryOn(as: email) }
            return
        }
        guard immediately || Date().timeIntervalSince(askedForTheLibrary) >= Self.libraryCheckInterval else { return }
        askedForTheLibrary = Date()
        if account.hostedOwner == nil { await account.refresh() }
        guard let found = await cloudJoin.locate(), let email = account.account?.email else { return }
        if sync.isHosted {
            await sync.accountPlaced(found.place, for: found.owner)
        } else {
            switch found.place {
            case .cloud: sync.holdPairing()
            case .elsewhere:
                guard sync.isHeld, let hold = sync.hold else { break }
                // A pairing held for another account because that account's library was on Crescent Cloud stays held: the library going elsewhere later is no
                // reason to forget the pairing, and what it has not sent, without being asked.
                guard !hold.onCloud || sync.hubAccount == nil || sync.hubAccount == hold.account else { break }
                sync.releaseHold()
                await carryOn(as: email)
            case .unknown: break
            }
        }
        // the account says the library is somewhere else: go there, if the move can be checked
        if await sync.followIfDue(userAsked: userAsked) { await deliver(reason: .manual) }
    }

    /// This phone's sync is with Crescent Cloud: it holds a library there, or is asking to join one. The screens then do not speak of a computer's Hub.
    var syncsThroughCrescentCloud: Bool { sync.isHosted || cloudJoin.status != .idle }

    /// Try Again, from the sync status.
    func lookAgain() {
        cloudJoin.tryAgain()
        accountLink.tryAgain()
        Task { await followLibrary(immediately: true, userAsked: true) }
    }

    /// The computer removed this phone while it was signed in: it is signed out of the account (what is on the phone stays), and the Sync and account screens say so
    /// until it signs in again, which joins as a new phone.
    func accountRemovedByComputer() async {
        await account.signOut()
    }

    /// Cancel on a pairing from a code (an older version's). The account link's own pairing cannot be cancelled: the phone is on its account's Hub.
    func cancelPairing() async {
        guard !accountLink.ownsPairing else { return }
        await sync.cancelPairing()
    }

    /// Brings in anything the Share extension left, puts it in the outbox, and syncs. Every delivery trigger goes
    /// through here, so a pin shared while the app was suspended is never missed.
    @discardableResult
    func deliver(reason: FlushReason) async -> SyncReport? {
        // (the saved model may be readable now, and nothing is sent or taken from the Hub on the empty model of a run that started with the phone locked)
        phoneWasUnlocked()
        guard !modelWaitsForUnlock else { return nil }
        if reason == .foreground { engine.nudgeSnapshots(.foreground); Task { await snapshotUploader?.nudge() } }      // (the person may have come back from Settings, or from joining the computer's Wi-Fi)
        if reason == .foreground { accountLink.start() }     // signed in and not paired yet: look for the computer on this account
        if reason == .foreground { Task { await checkPlan() } }
        if reason == .foreground || reason == .networkChanged || reason == .userAsked || reason == .poll {
            // (beside the sync, not before it: a computer on this network must not wait for the internet)
            Task { await followLibrary(immediately: reason != .poll) }
        }
        importOutbox()
        await sync.start()
        await bridge.run()
        return await sync.sync(reason: reason)
    }
}
