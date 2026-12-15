import Foundation

/// Whether a page can be saved as a Snapshot, from what the phone already knows without touching the page (docs/page-snapshots-ios.md, section 2,
/// step 1): its address, its type, whether it is still loading. The reasons are the desktop's, in its words. The extractor's own check on the
/// real page (a game, a feed, an app, a page that keeps changing) comes after, when the person has chosen a Space.
enum SnapshotPrecheck {
    enum Verdict: Equatable, Sendable {
        case allowed
        case refused(String)

        var reason: String? { if case .refused(let text) = self { return text } else { return nil } }
    }

    /// What the tab says about its page.
    struct Page: Equatable, Sendable {
        var url: URL?
        /// The main resource's type, as the server named it (nil before a page has answered).
        var mimeType: String?
        var isLoading = false
        /// The page's last load failed and nothing has loaded since.
        var didFail = false
        /// The tab already shows a Snapshot.
        var isSnapshot = false
    }

    static func verdict(for page: Page) -> Verdict {
        if page.isSnapshot { return .refused("This is already a snapshot.") }
        guard let url = page.url else { return .refused("Open a page first.") }
        switch url.scheme?.lowercased() ?? "" {
        case "http", "https": break
        case "file", "blob": return .refused("Local files can’t be saved yet.")
        default: return .refused("Browser pages can’t be saved.")
        }
        // what the page is, before whether it loaded: a video that would not play is still too big to save
        let type = (page.mimeType ?? "").split(separator: ";").first.map { $0.trimmingCharacters(in: .whitespaces).lowercased() } ?? ""
        if type.hasPrefix("video/") || type.hasPrefix("audio/") { return .refused("Video and audio files are too big to save.") }
        if ["application/rss+xml", "application/atom+xml", "application/rdf+xml", "application/feed+json"].contains(type) {
            return .refused("A feed, not a page.")
        }
        if ["application/octet-stream", "application/zip", "application/x-zip-compressed", "application/x-msdownload"].contains(type) {
            return .refused("This is a download, not a page.")
        }
        if page.didFail { return .refused("This page didn’t load, so there is nothing to save.") }
        if page.isLoading { return .refused("Wait for the page to finish loading.") }
        return .allowed
    }
}
