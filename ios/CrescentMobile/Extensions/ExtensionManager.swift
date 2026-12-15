import UIKit
import WebKit

/// WebExtensions on iOS 18.4 and later: one `WKWebExtensionController` per
/// Profile, so an extension installed in one Profile cannot see another's tabs
/// or data. Packages are downloaded by Chrome extension ID, verified against that
/// ID (CRX3), unpacked, and loaded through WebKit.
@available(iOS 18.4, *)
@MainActor
final class ExtensionManager: NSObject {
    enum ExtensionError: Error, Equatable, LocalizedError {
        case alreadyInstalled
        case busy
        case invalidID
        case needsReview
        case manifest(String)
        case loadFailed(String)
        case unknownProfile

        var errorDescription: String? {
            switch self {
            case .alreadyInstalled: "This extension is already installed in this Profile."
            case .busy: "This extension is already being added."
            case .invalidID: "That is not a Chrome extension ID or Web Store address."
            case .needsReview: "Review what this extension asks for before turning it on."
            case .manifest(let why): "The extension’s manifest could not be read: \(why)"
            case .loadFailed(let why): "WebKit could not load the extension: \(why)"
            case .unknownProfile: "That Profile no longer exists."
            }
        }
    }

    /// What the person is asked to approve.
    struct Prepared: Identifiable {
        var id: String { extensionID }
        let extensionID: String
        let profileID: UUID
        let name: String
        let version: String
        let permissions: [String]
        let hosts: [String]
        let notes: [String]
        let origin: ExtensionRecord.Origin
        /// A review of an extension already on this phone (added from the desktop's list), not a new download.
        let isReview: Bool
        fileprivate let stagedDirectory: URL
    }

    /// How permission requests from a running extension are answered.
    enum PermissionPolicy { case ask, grantAll, denyAll }

    let store: TabStore
    let engine: WebEngine
    let registry: ExtensionRegistry
    let root: URL
    var source: ExtensionPackageSource
    var permissionPolicy: PermissionPolicy = .ask
    var windows: () -> [BrowserViewController] = { [] }
    /// Why an enabled extension is not running, by record key. Shown next to it in Settings.
    private(set) var loadFailures: [String: String] = [:]

    private var controllers: [UUID: WKWebExtensionController] = [:]
    private var contexts: [String: WKWebExtensionContext] = [:]       // by record key
    private var tabAdapters: [UUID: ExtensionTab] = [:]
    private var windowAdapters: [ObjectIdentifier: ExtensionWindow] = [:]
    private var profileOfController: [ObjectIdentifier: UUID] = [:]
    /// Adds in progress (prepare done, commit or discard not yet), so the same extension cannot be added twice at once.
    private var inFlight: Set<String> = []
    private var stagedPending: Set<URL> = []

    init(store: TabStore, engine: WebEngine, root: URL, source: ExtensionPackageSource = WebStoreSource()) {
        self.store = store
        self.engine = engine
        self.root = root
        self.source = source
        self.registry = ExtensionRegistry(file: root.appendingPathComponent("extensions.json"))
        super.init()
    }

    // MARK: Controllers

    /// The controller every page of a Profile is attached to.
    func controller(for profileID: UUID) -> WKWebExtensionController {
        if let existing = controllers[profileID] { return existing }
        let configuration = WKWebExtensionController.Configuration(identifier: profileID)
        configuration.defaultWebsiteDataStore = engine.profileStores.store(for: profileID)
        let controller = WKWebExtensionController(configuration: configuration)
        controller.delegate = self
        controllers[profileID] = controller
        profileOfController[ObjectIdentifier(controller)] = profileID
        return controller
    }

    func profileID(of controller: WKWebExtensionController) -> UUID? { profileOfController[ObjectIdentifier(controller)] }

    /// Whether a controller exists for the Profile (a deleted Profile must not keep one: it holds the Profile's website data store).
    func hasController(for profileID: UUID) -> Bool { controllers[profileID] != nil }

    func context(id: String, profileID: UUID) -> WKWebExtensionContext? { contexts["\(profileID.uuidString)/\(id)"] }

    // MARK: Install

    /// `Extensions/<profile>/<id>`. Both parts are validated, so a damaged value cannot name another place.
    private func directory(for profileID: UUID, id: String) -> URL? {
        guard CRXPackage.isValidID(id) else { return nil }
        return root.appendingPathComponent(profileID.uuidString, isDirectory: true).appendingPathComponent(id, isDirectory: true)
    }

    /// Downloads, verifies and unpacks an extension, then describes what it asks for.
    func prepare(id: String, profileID: UUID, origin: ExtensionRecord.Origin = .manual) async throws -> Prepared {
        guard CRXPackage.isValidID(id) else { throw ExtensionError.invalidID }
        guard store.profile(profileID) != nil else { throw ExtensionError.unknownProfile }
        let key = "\(profileID.uuidString)/\(id)"
        guard !inFlight.contains(key) else { throw ExtensionError.busy }
        guard registry.record(id: id, profileID: profileID) == nil else { throw ExtensionError.alreadyInstalled }
        inFlight.insert(key)
        var handedOver = false
        defer { if !handedOver { inFlight.remove(key) } }

        let data = try await source.fetch(id: id)
        let staged = root.appendingPathComponent("staging", isDirectory: true).appendingPathComponent(UUID().uuidString, isDirectory: true)
        do {
            // Signature check and unpacking are real work on up to 100 MB: off the main thread.
            let manifestData = try await Task.detached(priority: .userInitiated) { () throws -> Data in
                let package = try CRXPackage(data: data, expectedID: id)
                try package.archive.extract(to: staged)
                guard let manifest = try? Data(contentsOf: staged.appendingPathComponent("manifest.json")) else {
                    throw ExtensionError.manifest("manifest.json is missing")
                }
                return manifest
            }.value
            guard store.profile(profileID) != nil else { throw ExtensionError.unknownProfile }   // deleted while we downloaded
            guard let manifest = try JSONSerialization.jsonObject(with: manifestData) as? [String: Any] else {
                throw ExtensionError.manifest("manifest.json is not an object")
            }
            let prepared = try await describe(directory: staged, id: id, profileID: profileID, manifest: manifest, origin: origin, isReview: false)
            stagedPending.insert(staged)
            handedOver = true
            return prepared
        } catch {
            try? FileManager.default.removeItem(at: staged)
            throw error
        }
    }

    private func describe(directory: URL, id: String, profileID: UUID, manifest: [String: Any],
                          origin: ExtensionRecord.Origin, isReview: Bool) async throws -> Prepared {
        let webExtension = try await WKWebExtension(resourceBaseURL: directory)
        var notes = ExtensionCompatibility.notes(manifest: manifest)
        notes += webExtension.errors.map { $0.localizedDescription }
        return Prepared(extensionID: id, profileID: profileID,
                        name: webExtension.displayName ?? (manifest["name"] as? String) ?? id,
                        version: webExtension.displayVersion ?? webExtension.version ?? "",
                        permissions: webExtension.requestedPermissions.map(\.rawValue).sorted(),
                        hosts: Self.hostPatterns(of: webExtension).map(\.description).sorted(),
                        notes: notes, origin: origin, isReview: isReview, stagedDirectory: directory)
    }

    func discard(_ prepared: Prepared) {
        guard !prepared.isReview else { return }     // a review's folder is the installed one
        inFlight.remove("\(prepared.profileID.uuidString)/\(prepared.extensionID)")
        stagedPending.remove(prepared.stagedDirectory)
        try? FileManager.default.removeItem(at: prepared.stagedDirectory)
    }

    /// Installs what the person approved and loads it into the Profile. A prepared extension can be
    /// committed once; an extension reviewed after arriving from the desktop is granted and turned on.
    @discardableResult
    func commit(_ prepared: Prepared) async throws -> ExtensionRecord {
        if prepared.isReview { return try await approveReview(prepared) }
        let key = "\(prepared.profileID.uuidString)/\(prepared.extensionID)"
        guard stagedPending.remove(prepared.stagedDirectory) != nil else { throw ExtensionError.busy }
        defer { inFlight.remove(key) }
        let fm = FileManager.default
        func abandon() { try? fm.removeItem(at: prepared.stagedDirectory) }
        guard store.profile(prepared.profileID) != nil else { abandon(); throw ExtensionError.unknownProfile }
        guard registry.record(id: prepared.extensionID, profileID: prepared.profileID) == nil,
              let final = directory(for: prepared.profileID, id: prepared.extensionID) else { abandon(); throw ExtensionError.alreadyInstalled }
        do {
            try fm.createDirectory(at: final.deletingLastPathComponent(), withIntermediateDirectories: true)
            try? fm.removeItem(at: final)
            try fm.moveItem(at: prepared.stagedDirectory, to: final)
        } catch { abandon(); throw error }

        // From the desktop's list nothing is granted and nothing runs until the person reviews it here.
        let synced = prepared.origin == .synced
        let record = ExtensionRecord(id: prepared.extensionID, profileID: prepared.profileID, name: prepared.name,
                                     version: prepared.version, enabled: !synced, origin: prepared.origin,
                                     directoryName: prepared.extensionID, installedAt: Date(),
                                     notes: prepared.notes + (synced ? ["Added from your desktop. Review what it asks for to turn it on."] : []),
                                     grantedPermissions: synced ? [] : prepared.permissions,
                                     grantedHosts: synced ? [] : prepared.hosts, approved: !synced)
        // Persist first, load second, and undo both if either fails.
        do { try registry.upsert(record) } catch { try? fm.removeItem(at: final); throw error }
        if record.enabled {
            do { try await load(record) } catch {
                try? registry.remove(id: record.id, profileID: record.profileID)
                try? fm.removeItem(at: final)
                throw error
            }
        }
        return record
    }

    /// Prepare and commit in one step, for installs the person already approved elsewhere.
    @discardableResult
    func install(id: String, profileID: UUID, origin: ExtensionRecord.Origin = .manual) async throws -> ExtensionRecord {
        let prepared = try await prepare(id: id, profileID: profileID, origin: origin)
        return try await commit(prepared)
    }

    // MARK: Review (extensions that arrived from the desktop)

    /// Describes what an installed-but-unapproved extension asks for, from its files on this phone.
    func prepareReview(id: String, profileID: UUID) async throws -> Prepared {
        guard let record = registry.record(id: id, profileID: profileID), let dir = directory(for: profileID, id: id) else {
            throw ExtensionError.loadFailed("not installed")
        }
        guard let data = try? Data(contentsOf: dir.appendingPathComponent("manifest.json")),
              let manifest = try JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            throw ExtensionError.manifest("manifest.json is missing")
        }
        return try await describe(directory: dir, id: id, profileID: profileID, manifest: manifest, origin: record.origin, isReview: true)
    }

    private func approveReview(_ prepared: Prepared) async throws -> ExtensionRecord {
        guard var record = registry.record(id: prepared.extensionID, profileID: prepared.profileID) else { throw ExtensionError.loadFailed("not installed") }
        let previous = record
        record.approved = true
        record.enabled = true
        record.grantedPermissions = prepared.permissions
        record.grantedHosts = prepared.hosts
        record.notes = record.notes.filter { !$0.hasPrefix("Added from your desktop") }
        try registry.upsert(record)
        do { try await load(record) } catch { try? registry.upsert(previous); throw error }
        return record
    }

    // MARK: Remove, enable, reconcile

    func remove(id: String, profileID: UUID) async {
        let key = "\(profileID.uuidString)/\(id)"
        if let context = contexts[key], let controller = controllers[profileID] {
            await eraseStoredData(of: context, in: controller)
            try? controller.unload(context)
        }
        contexts[key] = nil
        loadFailures[key] = nil
        try? registry.remove(id: id, profileID: profileID)
        if let dir = directory(for: profileID, id: id) { try? FileManager.default.removeItem(at: dir) }
    }

    /// Deletes what WebKit stored for the extension (its `storage`, caches), so adding it again starts clean.
    private func eraseStoredData(of context: WKWebExtensionContext, in controller: WKWebExtensionController) async {
        let types = WKWebExtensionController.allExtensionDataTypes
        let record: WKWebExtension.DataRecord? = await withCheckedContinuation { continuation in
            controller.fetchDataRecord(ofTypes: types, for: context) { continuation.resume(returning: $0) }
        }
        guard let record else { return }
        await withCheckedContinuation { (continuation: CheckedContinuation<Void, Never>) in
            controller.removeData(ofTypes: types, from: [record]) { continuation.resume() }
        }
    }

    func setEnabled(_ enabled: Bool, id: String, profileID: UUID) async throws {
        guard let current = registry.record(id: id, profileID: profileID) else { return }
        if enabled, !current.approved { throw ExtensionError.needsReview }
        var record = current
        record.enabled = enabled
        try registry.upsert(record)                       // persisted before it takes effect
        if enabled {
            do { try await load(record) } catch { try? registry.upsert(current); throw error }
        } else {
            unload(record)
        }
    }

    /// Make a Profile's installed set match what the desktop syncs. Missing extensions are added
    /// **switched off and ungranted**: the desktop approved *its* copy, not what this phone's package
    /// asks for. Enabled state is applied only to extensions the person has reviewed here; synced
    /// extensions that are gone from the list are removed.
    func reconcile(profileID: UUID, desired: [(id: String, enabled: Bool)]) async {
        for item in desired {
            guard let record = registry.record(id: item.id, profileID: profileID) else {
                _ = try? await install(id: item.id, profileID: profileID, origin: .synced)
                continue
            }
            if record.approved, record.enabled != item.enabled { try? await setEnabled(item.enabled, id: item.id, profileID: profileID) }
        }
        let wanted = Set(desired.map(\.id))
        for record in registry.records(for: profileID) where record.origin == .synced && !wanted.contains(record.id) {
            await remove(id: record.id, profileID: profileID)
        }
    }

    /// Loads every enabled extension at launch.
    func loadInstalled() async {
        for record in registry.records where record.enabled && record.approved {
            guard store.profile(record.profileID) != nil else { continue }
            do { try await load(record) } catch {
                loadFailures[record.key] = error.localizedDescription
                NSLog("Crescent: could not load extension %@: %@", record.id, String(describing: error))
            }
        }
    }

    /// Stops every extension and lets go of the controllers, as when the app is quitting. Installed
    /// extensions and their files stay; `loadInstalled()` starts them again.
    func unloadAll() {
        for (key, context) in contexts {
            if let profile = UUID(uuidString: String(key.prefix(36))) { try? controllers[profile]?.unload(context) }
        }
        contexts.removeAll()
        controllers.removeAll()
        profileOfController.removeAll()
        tabAdapters.removeAll()
    }

    /// Forgets the extensions of the Profiles that were seen to go (the model had them and no longer does: `AppEnvironment.profilesChanged`). Only those: a Profile the
    /// model merely does not have (a model from a newer app, or one set aside after it could not be read, and a temporary one in its place) keeps its extensions.
    func profilesDeleted(_ profileIDs: Set<UUID>) {
        for profileID in profileIDs { profileDeleted(profileID) }
        // (a Profile with no extension has a controller too, and the controller holds the Profile's website data store: WebKit will not erase it while it does)
        for profileID in profileIDs { controllers[profileID] = nil }
        profileOfController = profileOfController.filter { !profileIDs.contains($0.value) }
    }

    /// Forget a deleted Profile's extensions.
    func profileDeleted(_ profileID: UUID) {
        for record in registry.records(for: profileID) { unload(record) }
        try? registry.removeAll(profileID: profileID)
        try? FileManager.default.removeItem(at: root.appendingPathComponent(profileID.uuidString, isDirectory: true))
        controllers[profileID] = nil
        for (id, adapter) in tabAdapters where adapter.profileID == profileID { tabAdapters[id] = nil }
    }

    // MARK: Loading

    private func load(_ record: ExtensionRecord) async throws {
        let key = record.key
        if contexts[key] != nil { return }
        guard let dir = directory(for: record.profileID, id: record.id) else { throw ExtensionError.invalidID }
        let webExtension = try await WKWebExtension(resourceBaseURL: dir)
        let context = WKWebExtensionContext(for: webExtension)
        // The public runtime id is the extension's own id, as in Chrome. Each Profile has its own
        // controller, so the same id in two Profiles does not clash.
        context.uniqueIdentifier = record.id
        // A stable origin so storage the extension keeps survives a relaunch.
        context.baseURL = URL(string: "webkit-extension://\(Self.stableHost(for: key))")!
        #if DEBUG
        context.isInspectable = true          // (development builds only)
        #endif
        for permission in record.grantedPermissions {
            context.setPermissionStatus(.grantedExplicitly, for: WKWebExtension.Permission(rawValue: permission))
        }
        for pattern in record.grantedHosts {
            if let match = try? WKWebExtension.MatchPattern(string: pattern) {
                context.setPermissionStatus(.grantedExplicitly, for: match)
            }
        }
        do { try controller(for: record.profileID).load(context) } catch { throw ExtensionError.loadFailed(error.localizedDescription) }
        contexts[key] = context
        loadFailures[key] = nil
    }

    private func unload(_ record: ExtensionRecord) {
        if let context = contexts.removeValue(forKey: record.key) { try? controllers[record.profileID]?.unload(context) }
    }

    private static func hostPatterns(of webExtension: WKWebExtension) -> Set<WKWebExtension.MatchPattern> {
        webExtension.allRequestedMatchPatterns.subtracting(webExtension.optionalPermissionMatchPatterns)
    }

    private static func stableHost(for key: String) -> String {
        var hash = Array(repeating: UInt8(0), count: 16)
        for (index, byte) in key.utf8.enumerated() { hash[index % 16] = hash[index % 16] &* 31 &+ byte &+ UInt8(index & 0xFF) }
        hash[6] = (hash[6] & 0x0F) | 0x50
        hash[8] = (hash[8] & 0x3F) | 0x80
        return NSUUID(uuidBytes: hash).uuidString.lowercased()
    }

    /// Remember what the person allowed at run time (an optional permission or a site), so it is
    /// not asked again after the context is rebuilt.
    func recordGrant(context: WKWebExtensionContext, permissions: [String] = [], hosts: [String] = []) {
        guard let controller = context.webExtensionController, let profile = profileID(of: controller),
              var record = registry.record(id: context.uniqueIdentifier, profileID: profile) else { return }
        record.grantedPermissions = Array(Set(record.grantedPermissions).union(permissions)).sorted()
        record.grantedHosts = Array(Set(record.grantedHosts).union(hosts)).sorted()
        try? registry.upsert(record)
    }

    // MARK: Adapters

    func tab(_ nodeID: UUID) -> ExtensionTab {
        let profile = store.node(nodeID)?.profileID ?? UUID()
        // An adapter belongs to one Profile. If the page moved, the old one is not reused.
        if let existing = tabAdapters[nodeID], existing.profileID == profile { return existing }
        let adapter = ExtensionTab(nodeID: nodeID, profileID: profile, manager: self)
        tabAdapters[nodeID] = adapter
        return adapter
    }

    func window(_ controller: BrowserViewController) -> ExtensionWindow {
        let key = ObjectIdentifier(controller)
        if let existing = windowAdapters[key] { return existing }
        let adapter = ExtensionWindow(controller: controller, manager: self)
        windowAdapters[key] = adapter
        return adapter
    }

    /// Windows currently showing one of this Profile's Spaces.
    func windows(for profileID: UUID) -> [BrowserViewController] {
        windows().filter { store.space($0.state.spaceID)?.profileID == profileID }
    }

    func focusedWindow(for profileID: UUID) -> BrowserViewController? {
        let candidates = windows(for: profileID)
        return candidates.first { $0.view.window?.isKeyWindow == true } ?? candidates.first
    }

    // MARK: Events from the browser

    func windowOpened(_ controller: BrowserViewController) {
        if let profile = store.space(controller.state.spaceID)?.profileID { self.controller(for: profile).didOpenWindow(window(controller)) }
    }

    func windowClosed(_ controller: BrowserViewController) {
        if let profile = store.space(controller.state.spaceID)?.profileID { self.controller(for: profile).didCloseWindow(window(controller)) }
        windowAdapters[ObjectIdentifier(controller)] = nil
    }

    func tabActivated(_ nodeID: UUID, previous: UUID?, in controller: BrowserViewController) {
        guard let node = store.node(nodeID) else { return }
        let ctl = self.controller(for: node.profileID)
        ctl.didFocusWindow(window(controller))
        // A previous tab from another Profile is not this controller's to hear about.
        let before = previous.flatMap { store.node($0)?.profileID == node.profileID ? tab($0) : nil }
        ctl.didActivateTab(tab(nodeID), previousActiveTab: before)
    }

    func tabOpened(_ nodeID: UUID) {
        guard let node = store.node(nodeID), node.isPage else { return }
        controller(for: node.profileID).didOpenTab(tab(nodeID))
    }

    /// Pages that were closed, archived or deleted: tell the Profile they belonged to, and let go of them.
    func tabsGone(_ ids: [UUID]) {
        for id in ids {
            guard let adapter = tabAdapters.removeValue(forKey: id), store.profile(adapter.profileID) != nil else { continue }
            controller(for: adapter.profileID).didCloseTab(adapter, windowIsClosing: false)
        }
    }

    /// Pages that changed Profile: the old Profile's extensions see them close, the new one's see them open.
    func tabsMoved(_ ids: [UUID]) {
        for id in ids {
            guard let node = store.node(id), node.isPage, let old = tabAdapters[id], old.profileID != node.profileID else { continue }
            tabAdapters[id] = nil
            if store.profile(old.profileID) != nil { controller(for: old.profileID).didCloseTab(old, windowIsClosing: false) }
            tabOpened(id)
        }
    }

    func tabChanged(_ nodeID: UUID, _ properties: WKWebExtension.TabChangedProperties) {
        guard let node = store.node(nodeID), tabAdapters[nodeID] != nil else { return }
        controller(for: node.profileID).didChangeTabProperties(properties, for: tab(nodeID))
    }

    /// One menu entry per enabled extension of the tab's Profile: its toolbar action
    /// (which opens its popup), then anything it added with the contextMenus API.
    func menuItems(for nodeID: UUID) -> [UIMenuElement] {
        guard let node = store.node(nodeID) else { return [] }
        let tab = tab(nodeID)
        var elements: [UIMenuElement] = []
        for record in registry.records(for: node.profileID).filter({ $0.enabled && $0.approved }) {
            guard let context = context(id: record.id, profileID: record.profileID) else { continue }
            let action = context.action(for: tab)
            var title = action?.label ?? ""
            if title.isEmpty { title = record.name }
            if let badge = action?.badgeText, !badge.isEmpty { title += "  \(badge)" }
            let entry = UIAction(title: title,
                                 image: action?.icon(for: CGSize(width: 30, height: 30)) ?? UIImage(systemName: "puzzlepiece.extension"),
                                 attributes: (action?.isEnabled ?? true) ? [] : .disabled) { _ in
                context.performAction(for: tab)
            }
            let extra = context.menuItems(for: tab)
            elements.append(extra.isEmpty ? entry : UIMenu(title: record.name, children: [entry] + extra))
        }
        return elements
    }
}
