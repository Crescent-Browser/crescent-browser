import Foundation
import Observation

/// The sites a person turned blocking off for (docs/content-blocking.md, "The per-site switch"): per Profile, keyed by the exact host (lowercased, without a leading `www.`,
/// the rule Page Zoom uses; the codebase has no public-suffix list, and an exact host never covers a sibling site on a shared domain such as github.io).
///
/// It turns all three of Block Ads, Block Trackers and Block Cookie Banners off for the page you are on. A site embedded in another page stays blocked: the switch is for the
/// page's own host. A change made in a private tab lasts only until that Profile's private tabs close (or the app quits) and is never written down; a private tab otherwise
/// follows the Profile's remembered list.
@MainActor @Observable
final class SiteBlocking {
    static let shared = SiteBlocking()

    @ObservationIgnored private let defaults: UserDefaults
    @ObservationIgnored private let storageKey = "siteBlockingOff"
    /// The remembered hosts, per Profile, each list sorted.
    private(set) var sites: [UUID: [String]]
    /// What was chosen in a private tab, per Profile and host (`true` is off). Memory only; it ends with the Profile's private tabs, and what is changed in a normal tab
    /// does not take it away (a choice made in a private tab is that tab's own).
    @ObservationIgnored private var privateChoice: [UUID: [String: Bool]] = [:]

    init(defaults: UserDefaults = AppGroup.defaults) {
        self.defaults = defaults
        let stored = defaults.dictionary(forKey: storageKey) as? [String: [String]] ?? [:]
        var sites: [UUID: [String]] = [:]
        for (id, hosts) in stored { if let uuid = UUID(uuidString: id) { sites[uuid] = Array(Set(hosts)).sorted() } }
        self.sites = sites
    }

    /// "www.example.com" and "example.com" are one site.
    static func key(_ host: String?) -> String? { SiteZoom.key(host) }

    /// Whether blocking is off for this host in this Profile, as the page being loaded sees it.
    func isOff(host: String?, profile: UUID, isPrivate: Bool) -> Bool {
        guard let host = Self.key(host) else { return false }
        if isPrivate, let chosen = privateChoice[profile]?[host] { return chosen }
        return sites[profile]?.contains(host) ?? false
    }

    func setOff(_ off: Bool, host: String?, profile: UUID, isPrivate: Bool) {
        guard let host = Self.key(host) else { return }
        if isPrivate {
            privateChoice[profile, default: [:]][host] = off
            return
        }
        var hosts = Set(sites[profile] ?? [])
        if off { hosts.insert(host) } else { hosts.remove(host) }
        sites[profile] = hosts.isEmpty ? nil : hosts.sorted()
        save()
    }

    /// Takes a site off the remembered list (the Settings screen). `host` is the key as it is stored: not made a key again (`www.www.example.com` is stored as
    /// `www.example.com`, and making that a key once more would take off `example.com`, another site, and leave the one chosen).
    func remove(host: String, profile: UUID) {
        var hosts = Set(sites[profile] ?? [])
        guard hosts.remove(host) != nil else { return }
        sites[profile] = hosts.isEmpty ? nil : hosts.sorted()
        save()
    }

    /// How many sites are remembered, in every Profile.
    var count: Int { sites.values.reduce(0) { $0 + $1.count } }

    /// Clear Browsing Data for these Profiles, and a Profile that is gone: their lists go.
    func removeAll(profiles: Set<UUID>) {
        let had = sites.keys.contains { profiles.contains($0) }
        for id in profiles { sites[id] = nil; privateChoice[id] = nil }
        if had { save() }
    }

    func prune(keeping profiles: Set<UUID>) {
        removeAll(profiles: Set(sites.keys).subtracting(profiles).union(Set(privateChoice.keys).subtracting(profiles)))
    }

    /// The Profiles' private tabs are all closed: what was changed in them is forgotten.
    func endPrivateBrowsing(keeping profilesWithPrivateTabs: Set<UUID>) {
        for id in Array(privateChoice.keys) where !profilesWithPrivateTabs.contains(id) { privateChoice[id] = nil }
    }

    private func save() {
        let stored = Dictionary(uniqueKeysWithValues: sites.map { ($0.key.uuidString, $0.value) })
        if stored.isEmpty { defaults.removeObject(forKey: storageKey) } else { defaults.set(stored, forKey: storageKey) }
    }
}
