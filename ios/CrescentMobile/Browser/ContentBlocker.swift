import CryptoKit
import WebKit

/// Block Ads, Block Trackers and Block Cookie Banners through
/// `WKContentRuleList` (F-BLOCK). The rules are bundled JSON in
/// `Resources/ContentBlocking`.
///
/// A list in the App Group's `ContentBlocking` folder replaces the bundled one of
/// the same name, so lists can be updated separately from the app (F-BLOCK) once a
/// delivery channel exists. A replacement that does not compile is not used: the
/// bundled list is, so a bad update cannot silently turn blocking off. Until a
/// channel exists the bundled lists are a small seed, not the F-BLOCK filter lists.
enum BlockList: String, CaseIterable, Sendable {
    case ads, trackers
    case cookieBanners = "cookie-banners"

    /// Every list WebKit holds for us starts with this; the rest is the list's name and a hash of its text.
    static let identifierPrefix = "com.crescentbrowser.ios.block."

    /// The name WebKit stores a list's compiled form under. It carries a hash of the list's own text, so a list is compiled when its text is new (a build with other
    /// lists, an update) and looked up, not compiled again, at every other launch; and a stale one is told apart from the current one.
    func identifier(forSource source: String) -> String { identifier(forData: Data(source.utf8)) }

    func identifier(forData data: Data) -> String {
        let digest = SHA256.hash(data: data)
        return "\(Self.identifierPrefix)\(rawValue).\(digest.prefix(8).map { String(format: "%02x", $0) }.joined())"
    }
}

@MainActor
final class ContentBlocker {
    private var compiled: [BlockList: WKContentRuleList] = [:]
    private let store: WKContentRuleListStore
    private let bundle: Bundle
    private let overrideDirectory: URL

    /// Controllers to keep in step with Settings.
    private let controllers = NSHashTable<WKUserContentController>.weakObjects()

    init(bundle: Bundle = .main,
         store: WKContentRuleListStore? = nil,
         overrideDirectory: URL = AppGroup.containerURL.appendingPathComponent("ContentBlocking", isDirectory: true)) {
        self.bundle = bundle
        self.store = store ?? WKContentRuleListStore.default()
        self.overrideDirectory = overrideDirectory
    }

    /// How many lists `prepare` had WebKit compile (a list already compiled is looked up instead).
    private(set) var compileCount = 0

    /// The order lists are made ready in: the trackers first, then the ads, then the cookie banners (the first launch compiles the real lists, which takes seconds each;
    /// this is the order of what protects a person most: not being followed, then the ads, then the banners).
    static let prepareOrder: [BlockList] = [.trackers, .ads, .cookieBanners]

    /// Called each time a list becomes ready, so that open tabs can take it up (the engine applies the settings then).
    var onListReady: (@MainActor () -> Void)?

    #if DEBUG
    /// For tests: runs before each list is made ready. (Not in a Release build: a hook that can hold up the lists has no business there.)
    var beforeList: (@MainActor (BlockList) async -> Void)?
    #endif

    /// The files a list can be made from, best first: an updated copy if there is one, the bundled one, and last of all the few dozen hosts of the seed
    /// (`<name>-seed.json`), which a build with a rule an older iOS cannot compile still has to fall back on, so that blocking is never simply off.
    func sourceFiles(for list: BlockList) -> [URL] {
        var files: [URL] = []
        let updated = overrideDirectory.appendingPathComponent("\(list.rawValue).json")
        if FileManager.default.fileExists(atPath: updated.path) { files.append(updated) }
        for name in [list.rawValue, "\(list.rawValue)-seed"] {
            if let url = bundle.url(forResource: name, withExtension: "json") { files.append(url) }
        }
        return files
    }

    /// The identifier a file's text is stored under. The real lists are megabytes: reading and hashing them is done off the main actor, so a launch does not hold the
    /// first frame for it.
    private nonisolated static func identifier(of file: URL, for list: BlockList) async -> String? {
        await Task.detached(priority: .userInitiated) {
            (try? Data(contentsOf: file, options: .mappedIfSafe)).map { list.identifier(forData: $0) }
        }.value
    }

    private nonisolated static func text(of file: URL) async -> String? {
        await Task.detached(priority: .userInitiated) { try? String(contentsOf: file, encoding: .utf8) }.value
    }

    private var running: Task<Void, Never>?

    /// Makes every list ready. Safe to call again: a list WebKit already holds for the same text is looked up, not compiled. A text that does not compile is passed
    /// over for the next one (the bundled list); a list with none that does is left out, and browsing still works. One run at a time: a call made while another is
    /// running waits for it, then runs on what is there by then (two at once could delete each other's list while cleaning up).
    func prepare() async {
        while let running { await running.value }
        let task = Task {
            await self.makeReady()
            self.running = nil                  // (here, not by the caller: a waiter that woke first would find it set and wait again, for ever)
        }
        running = task
        await task.value
    }

    private func makeReady() async {
        var current: Set<String> = []
        for list in Self.prepareOrder {
            #if DEBUG
            await beforeList?(list)
            #endif
            var ready: WKContentRuleList?
            for file in sourceFiles(for: list) {
                guard let identifier = await Self.identifier(of: file, for: list) else { continue }
                if let rules = await ruleList(identifier: identifier, file: file) {
                    ready = rules
                    current.insert(identifier)
                    break
                }
                NSLog("Crescent: could not compile %@ from %@", list.rawValue, file.lastPathComponent)
            }
            compiled[list] = ready                  // (nil: a list that has gone, or that no longer compiles, is not kept from an earlier run)
            if ready != nil { onListReady?() }
        }
        await removeStaleLists(keeping: current)
    }

    /// WebKit's compiled list for the file's text: looked up if it holds one, else compiled (and then held under that name).
    private func ruleList(identifier: String, file: URL) async -> WKContentRuleList? {
        if let found = await lookUp(identifier) { return found }
        guard let text = await Self.text(of: file) else { return nil }
        compileCount += 1
        return try? await store.compileContentRuleList(forIdentifier: identifier, encodedContentRuleList: text)
    }

    /// The list WebKit holds under this identifier, or nil if it holds none (or cannot read it).
    private func lookUp(_ identifier: String) async -> WKContentRuleList? {
        await withCheckedContinuation { continuation in
            store.lookUpContentRuleList(forIdentifier: identifier) { list, _ in continuation.resume(returning: list) }
        }
    }

    private func availableIdentifiers() async -> [String] {
        await withCheckedContinuation { continuation in
            store.getAvailableContentRuleListIdentifiers { continuation.resume(returning: $0 ?? []) }
        }
    }

    /// Lists of ours that WebKit still holds under another identifier (an older text, an older build): they only take room.
    private func removeStaleLists(keeping current: Set<String>) async {
        for identifier in await availableIdentifiers() where identifier.hasPrefix(BlockList.identifierPrefix) && !current.contains(identifier) {
            try? await store.removeContentRuleList(forIdentifier: identifier)
        }
    }

    var compiledLists: Set<BlockList> { Set(compiled.keys) }

    /// What WebKit holds for us now (the identifiers of our lists in its store).
    func heldIdentifiers() async -> [String] {
        (await availableIdentifiers()).filter { $0.hasPrefix(BlockList.identifierPrefix) }.sorted()
    }

    func enabledLists(_ settings: AppSettings) -> [BlockList] {
        var lists: [BlockList] = []
        if settings.blockAds { lists.append(.ads) }
        if settings.blockTrackers { lists.append(.trackers) }
        if settings.blockCookieBanners { lists.append(.cookieBanners) }
        return lists
    }

    /// Whether blocking is off for the page a controller's tab shows (the per-site switch, `SiteBlocking`). Weak keys: a tab that goes takes its entry with it.
    private final class Site { var isOff = false }
    private let sites = NSMapTable<WKUserContentController, Site>.weakToStrongObjects()

    /// Registers a controller and applies the enabled lists to it. (A page's child window shares its opener's controller and is not attached again.)
    func attach(_ controller: WKUserContentController, settings: AppSettings) {
        guard !controllers.contains(controller) else { apply(to: controller, settings: settings); return }
        controllers.add(controller)
        apply(to: controller, settings: settings)
        CookieScrollFix.install(on: controller) { [weak self, weak controller, weak settings] in
            guard let self, let controller, let settings else { return false }
            return settings.blockCookieBanners && !self.isSiteOff(for: controller)
        }
    }

    /// Takes the lists off a tab whose page is on a site blocking is off for, and puts them back on one that is not. Called before each top-level navigation starts.
    func setSiteOff(_ off: Bool, for controller: WKUserContentController, settings: AppSettings) {
        let site = sites.object(forKey: controller) ?? Site()
        sites.setObject(site, forKey: controller)
        guard site.isOff != off else { return }
        site.isOff = off
        apply(to: controller, settings: settings)
    }

    func isSiteOff(for controller: WKUserContentController) -> Bool { sites.object(forKey: controller)?.isOff ?? false }

    func refreshAll(settings: AppSettings) {
        for controller in controllers.allObjects { apply(to: controller, settings: settings) }
    }

    private func apply(to controller: WKUserContentController, settings: AppSettings) {
        controller.removeAllContentRuleLists()
        guard !isSiteOff(for: controller) else { return }
        for list in enabledLists(settings) {
            if let rules = compiled[list] { controller.add(rules) }
        }
    }
}
