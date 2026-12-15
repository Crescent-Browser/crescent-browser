import Foundation
import Observation

/// Search providers offered in Settings. `%s` is replaced by the query.
struct SearchEngine: Identifiable, Hashable, Sendable {
    let id: String
    let name: String
    let template: String

    static let all: [SearchEngine] = [
        .init(id: "google", name: "Google", template: "https://www.google.com/search?q=%s"),
        .init(id: "duckduckgo", name: "DuckDuckGo", template: "https://duckduckgo.com/?q=%s"),
        .init(id: "bing", name: "Bing", template: "https://www.bing.com/search?q=%s"),
        .init(id: "brave", name: "Brave Search", template: "https://search.brave.com/search?q=%s"),
        .init(id: "kagi", name: "Kagi", template: "https://kagi.com/search?q=%s"),
        .init(id: "ecosia", name: "Ecosia", template: "https://www.ecosia.org/search?q=%s"),
    ]

    static func engine(_ id: String) -> SearchEngine { all.first { $0.id == id } ?? all[0] }

    func url(for query: String) -> URL? {
        let allowed = CharacterSet.urlQueryAllowed.subtracting(CharacterSet(charactersIn: "&+=#%"))
        guard let encoded = query.addingPercentEncoding(withAllowedCharacters: allowed) else { return nil }
        return URL(string: template.replacingOccurrences(of: "%s", with: encoded))
    }
}

enum AppLinkBehavior: String, CaseIterable, Identifiable, Sendable {
    case crescent, apps
    var id: String { rawValue }
    var label: String { self == .crescent ? "Crescent" : "Other apps" }
}

/// How long a tab may sit unused before it is archived. 12 hours unless the person picks another.
enum ArchiveInterval: String, CaseIterable, Identifiable, Sendable {
    case halfDay, day, threeDays, week, month, never
    var id: String { rawValue }
    var label: String {
        switch self {
        case .halfDay: "After 12 hours"
        case .day: "After 1 day"
        case .threeDays: "After 3 days"
        case .week: "After 7 days"
        case .month: "After 30 days"
        case .never: "Never"
        }
    }
    var seconds: TimeInterval? {
        switch self {
        case .halfDay: 12 * 3_600
        case .day: 86_400
        case .threeDays: 3 * 86_400
        case .week: 7 * 86_400
        case .month: 30 * 86_400
        case .never: nil
        }
    }
}

/// How the tab switcher lays out the tabs.
enum TabSwitcherLayout: String, CaseIterable, Identifiable, Sendable {
    /// The default: the deck on a phone, the grid wherever the window is large (an iPad, the unfolded iPhone Duo), where a deck leaves most of the screen empty.
    case automatic
    /// A deck of large cards, newest on the right, swiped through sideways (as on Arc for iPhone).
    case carousel
    /// Two columns of smaller cards, scrolled up and down (as in Safari).
    case grid

    var id: String { rawValue }
    var label: String {
        switch self {
        case .automatic: "Automatic"
        case .carousel: "Carousel"
        case .grid: "Grid"
        }
    }
}

/// The settings on Arc's mobile settings page (issue #63). Which ones sync, and
/// to whom, is decided by the sync protocol (#65); this type only stores them.
@MainActor
@Observable
final class AppSettings {
    @ObservationIgnored private let defaults: UserDefaults

    var blockAds: Bool { didSet { defaults.set(blockAds, forKey: "blockAds") } }
    var blockTrackers: Bool { didSet { defaults.set(blockTrackers, forKey: "blockTrackers") } }
    var blockCookieBanners: Bool { didSet { defaults.set(blockCookieBanners, forKey: "blockCookieBanners") } }
    var collapseBottomBar: Bool { didSet { defaults.set(collapseBottomBar, forKey: "collapseBottomBar") } }
    var swipeToNavigate: Bool { didSet { defaults.set(swipeToNavigate, forKey: "swipeToNavigate") } }
    var searchEngineID: String { didSet { defaults.set(searchEngineID, forKey: "searchEngineID") } }
    var searchSuggestions: Bool { didSet { defaults.set(searchSuggestions, forKey: "searchSuggestions") } }
    var privateSearchSuggestions: Bool { didSet { defaults.set(privateSearchSuggestions, forKey: "privateSearchSuggestions") } }
    var languages: [String] { didSet { defaults.set(languages, forKey: "languages") } }
    var autoOpenKeyboard: Bool { didSet { defaults.set(autoOpenKeyboard, forKey: "autoOpenKeyboard") } }
    var archiveInterval: ArchiveInterval { didSet { defaults.set(archiveInterval.rawValue, forKey: "archiveInterval") } }
    var appLinks: AppLinkBehavior { didSet { defaults.set(appLinks.rawValue, forKey: "appLinks") } }
    var tabSwitcherLayout: TabSwitcherLayout { didSet { defaults.set(tabSwitcherLayout.rawValue, forKey: "tabSwitcherLayout") } }
    /// The sidebar beside the page (a wide window's) is put away, for the whole width to be the page. This device's choice: not synced.
    var sidebarHidden: Bool { didSet { defaults.set(sidebarHidden, forKey: "sidebarHidden") } }
    /// Snapshot to remembers the last "Save as": the whole page or just the article.
    var snapshotMode: SnapshotCapture.Mode { didSet { defaults.set(snapshotMode.rawValue, forKey: "snapshotMode") } }
    /// Locked Private Browsing: the private tabs are hidden behind Face ID (or the passcode) when not in use (`PrivateLock`). Off until the person turns it on, and
    /// never synced: it guards this phone.
    var lockPrivateBrowsing: Bool { didSet { defaults.set(lockPrivateBrowsing, forKey: "lockPrivateBrowsing") } }
    /// The offer to turn it on was shown (once, when the first private tab was made after the offer existed).
    var lockPrivateBrowsingOffered: Bool { didSet { defaults.set(lockPrivateBrowsingOffered, forKey: "lockPrivateBrowsingOffered") } }
    /// Profiles that were seen to be deleted (the desktop did it) and whose website data this phone has not erased yet (WebKit refuses while a page or an
    /// extension still uses the store): erased at the next launch. Only ids seen to go: never "whatever the model does not have", which would also be the
    /// Profiles of a model that was set aside or could not be read.
    var profilesToErase: Set<UUID> { didSet { defaults.set(profilesToErase.map(\.uuidString).sorted(), forKey: "profilesToErase") } }
    /// The last folders chosen in "Move to Folder", newest first (those that have gone are left out where they are shown).
    var moveRecentFolders: [UUID] { didSet { defaults.set(moveRecentFolders.map(\.uuidString), forKey: "moveRecentFolders") } }
    /// Alternate app icon name, `nil` for the primary icon.
    var appIconName: String? { didSet { defaults.set(appIconName, forKey: "appIconName") } }
    /// The name the person gave this phone in Settings (trimmed, at most `DeviceName.maxLength` characters); `nil` uses the default (`DeviceName`). Kept on this phone,
    /// and told to the Hub when the phone pairs: the sync protocol has a label record (SPEC 6.10, `devices`) that the phone does not write yet.
    private(set) var customDeviceName: String? { didSet { if let customDeviceName { defaults.set(customDeviceName, forKey: "deviceName") } else { defaults.removeObject(forKey: "deviceName") } } }
    /// Sets the name from what was typed: trimmed and cut, and nothing (or only spaces) puts the default back.
    func setDeviceName(_ text: String) { customDeviceName = DeviceName.clean(text) }
    /// The name to give the Hub: the person's, else the default for this phone.
    var deviceName: String { DeviceName.current(custom: customDeviceName) }
    /// The first-launch onboarding (welcome, computer or not, account) was finished or skipped.
    var onboardingDone: Bool { didSet { defaults.set(onboardingDone, forKey: "onboardingDone") } }
    /// `false` for an install that predates onboarding (it never recorded the flag either way).
    var hasOnboardingRecord: Bool { defaults.object(forKey: "onboardingDone") != nil }

    var searchEngine: SearchEngine { SearchEngine.engine(searchEngineID) }

    init(defaults: UserDefaults = AppGroup.defaults) {
        self.defaults = defaults
        func bool(_ key: String, _ fallback: Bool) -> Bool {
            defaults.object(forKey: key) as? Bool ?? fallback
        }
        blockAds = bool("blockAds", true)
        blockTrackers = bool("blockTrackers", true)
        blockCookieBanners = bool("blockCookieBanners", true)
        collapseBottomBar = bool("collapseBottomBar", true)
        swipeToNavigate = bool("swipeToNavigate", true)
        searchEngineID = defaults.string(forKey: "searchEngineID") ?? "google"
        searchSuggestions = bool("searchSuggestions", true)
        privateSearchSuggestions = bool("privateSearchSuggestions", false)
        languages = defaults.stringArray(forKey: "languages") ?? Locale.preferredLanguages
        autoOpenKeyboard = bool("autoOpenKeyboard", true)
        archiveInterval = ArchiveInterval(rawValue: defaults.string(forKey: "archiveInterval") ?? "") ?? .halfDay
        appLinks = AppLinkBehavior(rawValue: defaults.string(forKey: "appLinks") ?? "") ?? .crescent
        tabSwitcherLayout = TabSwitcherLayout(rawValue: defaults.string(forKey: "tabSwitcherLayout") ?? "") ?? .automatic
        sidebarHidden = bool("sidebarHidden", false)
        snapshotMode = SnapshotCapture.Mode(rawValue: defaults.string(forKey: "snapshotMode") ?? "") ?? .page
        appIconName = defaults.string(forKey: "appIconName")
        moveRecentFolders = (defaults.stringArray(forKey: "moveRecentFolders") ?? []).compactMap(UUID.init(uuidString:))
        // (a phone that ran the short-lived build that kept `profilesWaitingOnHub` has Profiles on it that went and whose data was to be erased: they join the list, and one that
        // is back in the model leaves it again at the first check, as any on the list does)
        let waiting = (defaults.stringArray(forKey: "profilesWaitingOnHub") ?? []).compactMap(UUID.init(uuidString:))
        let toErase = Set((defaults.stringArray(forKey: "profilesToErase") ?? []).compactMap(UUID.init(uuidString:))).union(waiting)
        profilesToErase = toErase
        if !waiting.isEmpty {
            defaults.set(toErase.map(\.uuidString).sorted(), forKey: "profilesToErase")
            defaults.removeObject(forKey: "profilesWaitingOnHub")
        }
        lockPrivateBrowsing = bool("lockPrivateBrowsing", false)
        lockPrivateBrowsingOffered = bool("lockPrivateBrowsingOffered", false)
        onboardingDone = bool("onboardingDone", false)
        customDeviceName = DeviceName.clean(defaults.string(forKey: "deviceName") ?? "")
    }
}
