import CrescentCore
import UIKit
import WebKit

/// Owns every live `TabSession`: one `WKWebView` per live tab, each attached to
/// the isolated website data store of its Profile.
///
/// Sessions stay alive across reorder and Space switches, so pages do not reload.
/// They are dropped (after saving interaction state) only on close, on a Profile
/// change, or under memory pressure, and are rebuilt lazily from that state.
@MainActor
final class WebEngine {
    let store: TabStore
    let settings: AppSettings
    let profileStores: ProfileStores
    let blocker: ContentBlocker
    let states: InteractionStateStore
    /// Files downloaded from pages (Settings › Downloads).
    let downloads: DownloadCenter
    /// The saved copies Snapshot tabs show.
    let snapshotFiles: SnapshotStore
    /// What a Snapshot tab needs to reach the computer for a copy it does not have: the sync state, the network, the Hub. Until the app gives it one, this phone has
    /// no computer.
    var snapshotWorld: SnapshotWorld = NoHubWorld() { didSet { snapshotLoader = nil } }
    private var snapshotLoader: SnapshotLoader?
    private var snapshotLoads: [UUID: SnapshotTabLoad] = [:]

    private(set) var sessions: [UUID: TabSession] = [:]
    /// Lets the extension layer attach its controller to every new page's configuration.
    var configurationHook: ((WKWebViewConfiguration, UUID) -> Void)?
    /// Nodes some window is showing right now; these are never evicted.
    var visibleNodeIDs: () -> Set<UUID> = { [] }

    private var observers: [UUID: (TabSession, TabSession.Event) -> Void] = [:]
    /// Until the blocking rules are compiled and attached, a new page does not start loading.
    private(set) var rulesReady = false
    private var awaitingRules: [UUID: @MainActor () -> Void] = [:]
    /// Off when the saved model must not be touched (it came from a newer app).
    var statePruningEnabled = true

    init(store: TabStore, settings: AppSettings, profileStores: ProfileStores = ProfileStores(),
         blocker: ContentBlocker = ContentBlocker(), states: InteractionStateStore = .standard, downloads: DownloadCenter? = nil,
         snapshotFiles: SnapshotStore = SnapshotStore()) {
        self.downloads = downloads ?? DownloadCenter()
        self.snapshotFiles = snapshotFiles
        self.store = store
        self.settings = settings
        self.profileStores = profileStores
        self.blocker = blocker
        self.states = states
        store.onPrivateTabsRemoved = { [weak self] in self?.privateTabsChanged() }
    }

    /// For tests that build an engine without running `prepare()`: lets pages load at once.
    func markRulesReady() {
        rulesReady = true
        let waiting = awaitingRules
        awaitingRules.removeAll()
        for begin in waiting.values { begin() }
    }

    /// Loads an address a person asked for in a tab: at once when the rules are on. While they are not yet, the tab's first load (queued by `session(for:)`) reads the tab's
    /// address when they are, so this one is left to it: the page is asked for once, with the lists on, not once without them and again with them.
    func load(_ url: URL, in session: TabSession) {
        if rulesReady || awaitingRules[session.nodeID] == nil { session.load(url) }
    }

    /// The compile that `prepare` started and may have left running past its cap.
    private(set) var compilation: Task<Void, Never>?

    /// Starts compiling the blocking rules and lets pages that were waiting load after at most `maxWait`: the real lists take seconds to compile the first time (and again
    /// when an iOS update changes WebKit's format), and a person should not stare at a blank page for that. This returns at the cap; the compile goes on, and each list
    /// is attached to every open tab the moment it is ready (`onListReady`). A page that loaded before is not covered until it is loaded again.
    func prepare(maxWait: Duration = .seconds(2)) async {
        blocker.onListReady = { [weak self] in self?.applySettings() }
        let compiling = Task {
            await self.blocker.prepare()
            self.applySettings()
        }
        compilation = compiling
        await Self.wait(for: compiling, upTo: maxWait)
        applySettings()
        markRulesReady()
    }

    /// Returns when the task is done or the time is up, whichever is first.
    private static func wait(for task: Task<Void, Never>, upTo limit: Duration) async {
        await withCheckedContinuation { (continuation: CheckedContinuation<Void, Never>) in
            let once = Once(continuation)
            Task { await task.value; once.fire() }
            Task { try? await Task.sleep(for: limit); once.fire() }
        }
    }

    @MainActor private final class Once {
        private var continuation: CheckedContinuation<Void, Never>?
        init(_ continuation: CheckedContinuation<Void, Never>) { self.continuation = continuation }
        func fire() { continuation?.resume(); continuation = nil }
    }

    // MARK: Blocking, site by site

    /// The sites blocking is off for (docs/content-blocking.md). The app's own; a test brings its own.
    var siteBlocking = SiteBlocking.shared

    /// Gives a tab the lists, or none, for the host it is about to show. A child window made by a page shares its opener's list controller (WebKit hands it a copy of the
    /// opener's configuration, which keeps the same controller): blocking is then off only while every tab on that controller is on a site it is off for, so a link opened in a
    /// new tab can never take the lists off the page that opened it.
    func applySiteBlocking(to session: TabSession, host: String?) {
        guard !session.isSnapshot else { return }
        let controller = session.webView.configuration.userContentController
        var off = siteBlocking.isOff(host: host, profile: session.profileID, isPrivate: session.isPrivate)
        if off {
            for other in sessions.values where other !== session && other.webView.configuration.userContentController === controller {
                if !siteBlocking.isOff(host: other.webView.url?.host, profile: other.profileID, isPrivate: other.isPrivate) { off = false; break }
            }
        }
        blocker.setSiteOff(off, for: controller, settings: settings)
    }

    /// Whether blocking is off for the page a tab shows.
    func isBlockingOff(for session: TabSession) -> Bool {
        siteBlocking.isOff(host: session.webView.url?.host, profile: session.profileID, isPrivate: session.isPrivate)
    }

    /// Turns blocking off or on for the host the tab shows, in its Profile (in memory only, for a private tab), and gives the Profile's tabs on that host the lists for it.
    /// The page is not reloaded here.
    func setBlocking(off: Bool, for session: TabSession) {
        guard let host = session.webView.url?.host else { return }
        siteBlocking.setOff(off, host: host, profile: session.profileID, isPrivate: session.isPrivate)
        reapplySiteBlocking(host: host, profileID: session.profileID)
    }

    /// Re-decides the lists of every live tab of a Profile that shows this host (after a change, a removal from the list, or Clear Browsing Data).
    func reapplySiteBlocking(host: String?, profileID: UUID) {
        for session in sessions.values where session.profileID == profileID && (host == nil || SiteBlocking.key(session.webView.url?.host) == SiteBlocking.key(host)) {
            applySiteBlocking(to: session, host: session.webView.url?.host)
        }
    }

    /// The Profiles' private tabs are closed: what was changed in them is forgotten, and the lists of the tabs left are decided again.
    private func privateBlockingEnded() {
        siteBlocking.endPrivateBrowsing(keeping: Set(store.privateTabs.map(\.profileID)))
        for session in sessions.values { applySiteBlocking(to: session, host: session.webView.url?.host) }
    }

    // MARK: Observers

    @discardableResult
    func observe(_ handler: @escaping (TabSession, TabSession.Event) -> Void) -> UUID {
        let token = UUID()
        observers[token] = handler
        return token
    }

    func removeObserver(_ token: UUID) { observers[token] = nil }

    // MARK: Sessions

    /// The configuration for a new page in a Profile. Every page of a Profile
    /// shares that Profile's single data store object; a private tab, that Profile's private one, and no extension runs in it.
    func makeConfiguration(profileID: UUID, isPrivate: Bool = false) -> WKWebViewConfiguration {
        let config = WKWebViewConfiguration()
        config.websiteDataStore = isPrivate ? profileStores.privateStore(for: profileID) : profileStores.store(for: profileID)
        config.allowsInlineMediaPlayback = true
        config.allowsPictureInPictureMediaPlayback = true
        config.mediaTypesRequiringUserActionForPlayback = [.audio]
        config.defaultWebpagePreferences.allowsContentJavaScript = true
        config.userContentController = WKUserContentController()
        blocker.attach(config.userContentController, settings: settings)
        if !isPrivate { configurationHook?(config, profileID) }
        return config
    }

    /// The live session for a page node, creating it if needed. A session made for another
    /// Profile (the page was moved) is thrown away, never reused.
    @discardableResult
    func session(for nodeID: UUID) -> TabSession? {
        guard let node = store.node(nodeID), node.isPage else { return nil }
        if let existing = sessions[nodeID] {
            if existing.profileID == node.profileID, existing.isSnapshot == (node.capture != nil), existing.snapshotCaptureID == node.capture?.id { return existing }
            discard(nodeID, keepState: false)
        }
        if let capture = node.capture { return snapshotSession(for: node, capture: capture) }
        let isPrivate = store.isPrivate(nodeID)
        let session = TabSession(nodeID: nodeID, profileID: node.profileID,
                                 configuration: makeConfiguration(profileID: node.profileID, isPrivate: isPrivate))
        session.isPrivate = isPrivate
        wire(session)
        sessions[nodeID] = session
        // Nothing is loaded until the blocking rules are attached, so the first request of a
        // launch is already filtered.
        let begin: @MainActor () -> Void = { [weak self, weak session] in
            guard let self, let session, let current = self.store.node(nodeID) else { return }
            if !session.isPrivate, let data = self.states.load(nodeID, profile: session.profileID, matching: current.url),
               session.restore(interactionState: data) {
                // restored without a manual load
            } else if let url = current.url {
                session.load(url)
            }
        }
        if rulesReady { begin() } else { awaitingRules[nodeID] = begin }
        applySettings(to: session)
        return session
    }

    /// A tab for a Snapshot: a viewer web view that shows the saved copy, or says why it cannot. A copy this phone does not have is fetched from the computer
    /// (`SnapshotTabLoad`): the tab says "Loading from your computer…", and tries again by itself when the reason it could not goes away.
    private func snapshotSession(for node: Node, capture: SnapshotCapture) -> TabSession {
        let configuration = SnapshotViewer.makeConfiguration()
        let controller = configuration.userContentController
        let session = TabSession(snapshotNodeID: node.id, profileID: node.profileID, configuration: configuration)
        session.snapshotCaptureID = capture.id
        wire(session)
        sessions[node.id] = session
        applySettings(to: session)
        let loader: SnapshotLoader
        if let existing = snapshotLoader { loader = existing } else {
            loader = SnapshotLoader(world: snapshotWorld, store: snapshotFiles)
            snapshotLoader = loader
        }
        let nodeID = node.id
        let load = SnapshotTabLoad(loader: loader, session: session, capture: { [weak self] in self?.store.node(nodeID)?.capture },
                                   show: { [weak self] page, session in await self?.present(copy: page, in: session, controller: controller) })
        snapshotLoads[node.id] = load
        load.start()
        return session
    }

    /// Shows a copy. What the file says about itself comes first (the core's check): not a Crescent snapshot, or one from a newer Crescent, is never shown.
    private func present(copy data: Data, in session: TabSession, controller: WKUserContentController) async {
        guard let info = try? SnapshotCore.inspect(data) else { session.failSnapshot(.damaged); return }
        guard info.canShow else { session.failSnapshot(.needsUpdate); return }
        guard let html = String(data: data, encoding: .utf8) else { session.failSnapshot(.damaged); return }
        // The blocking rule is attached before the copy loads, never after: a viewer without it shows nothing.
        guard let list = await SnapshotViewer.ruleList() else { session.failSnapshot(.damaged); return }
        controller.add(list)
        session.showSnapshot(html)
    }

    /// The computer, the network or the sync state changed: a Snapshot tab that was waiting for one of them looks again now (see `SnapshotTabLoad.nudge`).
    func nudgeSnapshots(_ reason: SnapshotTabLoad.Nudge = .reachable) { for load in snapshotLoads.values { load.nudge(reason) } }

    /// Try Again on a Snapshot tab.
    func retrySnapshot(_ nodeID: UUID) { snapshotLoads[nodeID]?.retryNow() }

    /// Cancel on a Snapshot tab that is loading from the computer.
    func cancelSnapshotLoad(_ nodeID: UUID) { snapshotLoads[nodeID]?.cancel() }

    /// The work of a Snapshot tab, for tests that wait for it.
    func snapshotLoad(for nodeID: UUID) -> SnapshotTabLoad? { snapshotLoads[nodeID] }

    /// Adopts a web view that WebKit created for `window.open` (it must use the
    /// configuration WebKit supplied so `window.opener` keeps working).
    func adopt(webView: WKWebView, as node: Node) -> TabSession? {
        guard store.node(node.id) != nil else { return nil }
        let session = TabSession(nodeID: node.id, profileID: node.profileID, webView: webView)
        session.isPrivate = store.isPrivate(node.id)
        wire(session)
        sessions[node.id] = session
        applySettings(to: session)
        return session
    }

    func existingSession(for nodeID: UUID) -> TabSession? { sessions[nodeID] }

    var iconStorageVersion: (UUID) -> Int = { _ in 0 }
    var onIconVisit: ((TabSession, URL, Int, Int) -> Void)?

    private func wire(_ session: TabSession) {
        let nodeID = session.nodeID
        let profileID = session.profileID
        session.iconStorageVersion = { [weak self] in self?.iconStorageVersion(profileID) ?? 0 }
        session.onIconVisit = { [weak self] session, page, navigation, version in
            self?.onIconVisit?(session, page, navigation, version)
        }
        session.willNavigateMainFrame = { [weak self, weak session] url in
            guard let self, let session else { return }
            self.applySiteBlocking(to: session, host: url?.host)
        }
        session.openLinksInCrescent = { [weak self] in self?.settings.appLinks == .crescent }
        session.acceptLanguage = { [weak self] in self?.settings.languages.joined(separator: ", ") }
        session.canPresent = { [weak self] in self?.visibleNodeIDs().contains(nodeID) ?? false }
        session.onDownload = { [weak self, weak session] download in
            guard let self else { return }
            self.downloads.track(download, page: nodeID, isPrivate: session?.isPrivate ?? false)
            // A tab opened only for this file (a link that opens a new tab, a file's address typed into a new tab) has nothing to show and
            // would fetch the file again whenever it is reopened: it goes, as in Safari. A pin goes back to its saved address.
            guard session?.hasCommitted == false, let node = self.store.node(nodeID) else { return }
            if node.section == .today { self.store.remove(nodeID) } else { self.store.resetToSavedURL(nodeID) }
        }
        session.onEvent = { [weak self, weak session] event in
            guard let self, let session else { return }
            switch event {
            case .state:
                self.store.recordNavigation(session.nodeID, url: session.url, title: session.title)
            case .createChild(let configuration, _, let reply):
                self.openChild(of: session, configuration: configuration, reply: reply)
            default:
                break
            }
            for handler in self.observers.values { handler(session, event) }
        }
    }

    /// `window.open` / `target=_blank`: a new Today tab next to the opener, in the opener's
    /// **current** Profile. WebKit hands us the opener's configuration; it is only used if it
    /// carries that Profile's data store, so a moved page cannot open a child that still
    /// uses its old Profile's cookies.
    private func openChild(of parent: TabSession, configuration: WKWebViewConfiguration,
                           reply: (WKWebView?) -> Void) {
        guard let parentNode = store.node(parent.nodeID), parent.profileID == parentNode.profileID else { reply(nil); return }
        // A private tab's child is private too, with the same private data store; any other page's, a Today tab of its Space.
        let child: Node?
        if parent.isPrivate {
            guard configuration.websiteDataStore === profileStores.privateStore(for: parentNode.profileID) else { reply(nil); return }
            child = store.addPrivateTab(url: nil, profileID: parentNode.profileID)
        } else {
            guard configuration.websiteDataStore === profileStores.store(for: parentNode.profileID),
                  let spaceID = parentNode.spaceID ?? childSpace(forFavoriteOf: parentNode.profileID) else { reply(nil); return }
            child = store.addTab(url: nil, in: spaceID)
        }
        guard let child else { reply(nil); return }
        let view = WKWebView(frame: .zero, configuration: configuration)
        guard adopt(webView: view, as: child) != nil else { reply(nil); return }
        reply(view)
        // Tell windows after the reply so the web view is already returned to WebKit.
        DispatchQueue.main.async { [weak self] in
            MainActor.assumeIsolated {
                guard let self else { return }
                for handler in self.observers.values { handler(parent, .didOpenChild(child.id)) }
            }
        }
    }

    /// A Favorite belongs to the Profile, not to a Space: its children go to the Space in view.
    private func childSpace(forFavoriteOf profileID: UUID) -> UUID? {
        if let last = store.lastSpaceID.flatMap(store.space), last.profileID == profileID { return last.id }
        return store.spaces(in: profileID).first?.id
    }

    /// Drops a live page. `keepState` saves its history first so it can return.
    func discard(_ nodeID: UUID, keepState: Bool) {
        awaitingRules[nodeID] = nil
        snapshotLoads.removeValue(forKey: nodeID)?.stop()
        guard let session = sessions.removeValue(forKey: nodeID) else {
            if !keepState { states.remove(nodeID) }
            return
        }
        if keepState, !session.isPrivate, let data = session.captureInteractionState() {
            states.save(data, for: nodeID, profile: session.profileID, url: store.node(nodeID)?.url)
        }
        if !keepState { states.remove(nodeID) }
        let controller = session.webView.configuration.userContentController
        session.teardown()
        // (a child window shares its opener's list controller, and the lists stayed on it for the opener's sake: with the opener gone it is decided again for the tabs left)
        for other in sessions.values where other.webView.configuration.userContentController === controller { applySiteBlocking(to: other, host: other.webView.url?.host) }
    }

    /// Persists every live page's state; call when the app goes to the background.
    func saveAllStates() {
        for (id, session) in sessions where !session.isPrivate {
            if let data = session.captureInteractionState() {
                states.save(data, for: id, profile: session.profileID, url: store.node(id)?.url)
            }
        }
        if statePruningEnabled {
            states.prune(keeping: Dictionary(store.nodes.filter(\.isPage).map { ($0.id, $0.profileID) },
                                              uniquingKeysWith: { first, _ in first }))
        }
    }

    /// Releases pages nobody is looking at; they reload from saved state when shown.
    func evictHidden() {
        saveAllStates()
        let keep = visibleNodeIDs()
        // (a private page keeps nothing it could come back from: it stays)
        for (id, session) in sessions where !keep.contains(id) && !session.isPrivate { discard(id, keepState: true) }
    }

    /// Private tabs went (`TabStore.onPrivateTabsRemoved`, however they went: closed, a tab opened only for a download, with their Profile): their pages go,
    /// and their Profile's website data too once it has none left (the store is let go of).
    func privateTabsChanged() {
        for (id, session) in sessions where session.isPrivate && (store.privateTabs.isEmpty || store.node(id) == nil) { discard(id, keepState: false) }
        profileStores.endPrivateBrowsing(keeping: Set(store.privateTabs.map(\.profileID)))          // (a Profile with no private tab left drops its private cookies, whichever other Profile still has one)
        privateBlockingEnded()
    }

    /// Removes sessions for nodes that are gone, and any session whose page now belongs to
    /// another Profile (with its saved history): it reloads in the new Profile when shown.
    func reconcile() {
        let live = Dictionary((store.nodes + store.privateTabs).filter(\.isPage).map { ($0.id, $0.profileID) }, uniquingKeysWith: { first, _ in first })
        for (id, session) in sessions {
            guard let profile = live[id] else { discard(id, keepState: false); continue }
            if session.profileID != profile { discard(id, keepState: false); continue }
            // the pin's snapshot is another one now (taken again elsewhere), or none (the desktop removed it), or the pin has one and this web view is
            // the live page: this web view shows the wrong thing (a live page under a "saved copy" strip runs a site's scripts with the Profile's data)
            let capture = store.node(id)?.capture
            if session.isSnapshot != (capture != nil) || session.snapshotCaptureID != capture?.id { discard(id, keepState: false) }
        }
    }

    // MARK: A Profile that is gone

    /// A Profile was deleted (the desktop did it): its website data goes, cookies, storage and caches. WebKit refuses while a web view still uses the store,
    /// and the pages are let go of a moment after `reconcile`, so this tries again (a Profile that is back, the desktop restored it, is not erased). Returns whether
    /// the data is gone; if not, the caller keeps the Profile on its list for the next launch.
    func eraseWebsiteData(ofRemoved profileID: UUID) async -> Bool {
        for attempt in 1...5 {
            guard store.profile(profileID) == nil else { return false }
            if await profileStores.destroy(profileID: profileID, stillGone: { [store] in store.profile(profileID) == nil }) { return true }
            try? await Task.sleep(for: eraseRetryDelay * attempt)
        }
        return false
    }

    /// The wait before the second try of `eraseWebsiteData`, growing with each (a test makes it short).
    var eraseRetryDelay: Duration = .milliseconds(400)

    // MARK: Settings

    func applySettings() {
        blocker.refreshAll(settings: settings)
        for session in sessions.values { applySettings(to: session) }
    }

    private func applySettings(to session: TabSession) {
        guard !session.isSnapshot else { return }          // a copy has no history to swipe through
        session.webView.allowsBackForwardNavigationGestures = settings.swipeToNavigate
    }
}

/// The world of a phone with no computer: nothing to reach, nothing to wait for.
@MainActor
final class NoHubWorld: SnapshotWorld {
    var syncState: SyncEngine.State { .unpaired }
    var lastReached: Date? { nil }
    var network: NetworkKind { .local }
    var networkEpoch: Int { 0 }
    func hashesNamedByTree() async -> Set<String>? { nil }
    var vaultID: String? { nil }
    func localNetworkAccess() async -> LocalNetworkAccess { .unknown }
    func connect(refresh: Bool) async -> SnapshotHubConnection? { nil }
}
