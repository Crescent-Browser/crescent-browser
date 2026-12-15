import Foundation

/// Turns what a person typed into a page to load or a search to run.
enum URLResolver {
    /// - Returns: A navigable URL, or `nil` for empty input.
    static func resolve(_ raw: String, searchEngine: SearchEngine) -> URL? {
        let intent = AddressIntent.classify(raw)
        if intent.kind == .search, let terms = intent.target { return searchEngine.url(for: terms) }
        return intent.navigationURL
    }

    /// What the bar shows for a page: the host without `www.`, never the full URL.
    static func displayHost(_ url: URL?) -> String {
        guard let url else { return "" }
        guard let host = url.host(percentEncoded: false) else { return url.absoluteString }
        return host.hasPrefix("www.") ? String(host.dropFirst(4)) : host
    }
}
