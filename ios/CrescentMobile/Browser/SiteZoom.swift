import Foundation

/// Page Zoom per site, as in Safari: a zoom chosen on one page of a site applies to its other pages and in every tab, and is kept across
/// launches. Only sites the person zoomed are kept, and Clear Browsing Data forgets them.
@MainActor
final class SiteZoom {
    static let shared = SiteZoom()
    private let defaults: UserDefaults
    private let key = "siteZoom"

    init(defaults: UserDefaults = .standard) { self.defaults = defaults }

    /// The zoom for a host (1 when the person never changed it).
    func zoom(for host: String?) -> Double {
        guard let host = Self.key(host) else { return 1 }
        return (defaults.dictionary(forKey: key)?[host] as? Double) ?? 1
    }

    func set(_ zoom: Double, for host: String?) {
        guard let host = Self.key(host) else { return }
        var all = defaults.dictionary(forKey: key) ?? [:]
        if abs(zoom - 1) < 0.001 { all[host] = nil } else { all[host] = zoom }
        defaults.set(all, forKey: key)
    }

    func removeAll() { defaults.removeObject(forKey: key) }

    /// "www.example.com" and "example.com" are one site.
    static func key(_ host: String?) -> String? {
        guard var host = host?.lowercased(), !host.isEmpty else { return nil }
        if host.hasPrefix("www.") { host.removeFirst(4) }
        return host
    }
}
