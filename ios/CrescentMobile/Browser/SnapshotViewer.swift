import UIKit
import WebKit

/// The viewer of a Snapshot (docs/page-snapshots-ios.md, section 3): a `WKWebView` that shows the saved copy and can reach nothing.
///
/// Three layers, any one of which is enough to keep a hostile file from phoning out:
/// - JavaScript is off for the page (`allowsContentJavaScript`);
/// - a content rule list blocks every `http(s)` load, so a copy that names a picture, a style sheet or a frame on the web gets nothing (the
///   copy's own pictures are `data:` addresses, which the rule leaves alone);
/// - the website data store is non-persistent, so nothing is read from or left in any Profile's cookies and storage.
///
/// The file also carries a Content-Security-Policy of its own; this is the phone's, not a reliance on the file's.
@MainActor
enum SnapshotViewer {
    /// Every address on the web. (Not "everything": the pictures are `data:`.)
    static let blockRules = #"[{"trigger":{"url-filter":"^https?://"},"action":{"type":"block"}}]"#
    static let ruleIdentifier = "com.crescentbrowser.ios.snapshot-viewer"

    private static var compiled: WKContentRuleList?
    private static var compiling: Task<WKContentRuleList?, Never>?

    /// The compiled blocking rule (once; WebKit also caches it by identifier). nil when it cannot be compiled: the viewer then shows nothing.
    static func ruleList() async -> WKContentRuleList? {
        if let compiled { return compiled }
        if let compiling { return await compiling.value }
        let task = Task { @MainActor () -> WKContentRuleList? in
            try? await WKContentRuleListStore.default().compileContentRuleList(forIdentifier: ruleIdentifier, encodedContentRuleList: blockRules)
        }
        compiling = task
        compiled = await task.value
        compiling = nil
        return compiled
    }

    /// A configuration for a viewer web view: no scripts, no persistent data, no media that plays by itself.
    static func makeConfiguration() -> WKWebViewConfiguration {
        let config = WKWebViewConfiguration()
        config.websiteDataStore = .nonPersistent()
        config.defaultWebpagePreferences.allowsContentJavaScript = false
        config.userContentController = WKUserContentController()
        config.mediaTypesRequiringUserActionForPlayback = .all
        config.allowsInlineMediaPlayback = false
        return config
    }

    /// A page of the app's own words for a copy that cannot be shown: no script, no address, no picture.
    static func noticeHTML(for problem: SnapshotProblem, onCloud: Bool = false) -> String {
        func escaped(_ text: String) -> String { text.replacingOccurrences(of: "&", with: "&amp;").replacingOccurrences(of: "<", with: "&lt;") }
        return """
        <!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
        <meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'">
        <style>body{margin:0;padding:48px 24px;font:17px/1.4 -apple-system,system-ui,sans-serif;text-align:center;background:#11141d;color:#cfd2dc}h1{font-size:20px;color:#f4f3ef}</style>
        </head><body><h1>\(escaped(problem.title(onCloud: onCloud)))</h1><p>\(escaped(problem.detail(onCloud: onCloud)))</p></body></html>
        """
    }

    /// What a navigation inside a viewer may do. The copy itself loads as `about:blank` (it has no address); a `#` link stays in the copy;
    /// a link to a page (`http`, `https`) or an address (`mailto`) is handed to the browser, which opens it in a new tab; nothing else goes.
    enum Navigation: Equatable {
        case stay
        case open(URL)
        case external(URL)
        case refuse
    }

    static func navigation(for url: URL?, linkActivated: Bool, isMainFrame: Bool) -> Navigation {
        guard let url else { return .refuse }
        let scheme = url.scheme?.lowercased() ?? ""
        if scheme == "about" {
            // the copy loading, or a link inside it to `#name`
            return url.absoluteString == "about:blank" || url.absoluteString.hasPrefix("about:blank#") ? .stay : .refuse
        }
        guard linkActivated else { return .refuse }          // a script or a redirect never takes the viewer anywhere
        switch scheme {
        case "http", "https": return .open(url)
        case "mailto": return .external(url)
        default: return .refuse
        }
    }
}

/// What a Snapshot tab shows right now: its copy, or what stands in its place (docs/page-snapshots-ios.md, section 4). Never a blank page.
enum SnapshotState: Equatable, Sendable {
    /// The copy is on screen.
    case shown
    /// The copy is coming from the computer: the bytes so far, and the size the snapshot's reference gives.
    case loading(received: Int64, total: Int64)
    case problem(SnapshotProblem)
}

/// What a person can do about a problem, besides Open Live Page (which is always offered).
enum SnapshotAction: Equatable, Sendable {
    case retry
    /// The Local Network switch in Settings.
    case openSettings
    /// A newer Crescent.
    case update
    /// The Sync screen.
    case pairAgain
    /// Give up on a load that is under way.
    case cancel

    /// As `label`, for a phone whose library is on Crescent Cloud.
    func label(onCloud: Bool) -> String { onCloud && self == .pairAgain ? "Open Sync" : label }

    var label: String {
        switch self {
        case .retry: "Try Again"
        case .openSettings: "Open Settings"
        case .update: "Update"
        case .pairAgain: "Pair Again"
        case .cancel: "Cancel"
        }
    }
}

/// Why a Snapshot tab cannot show its copy.
enum SnapshotProblem: Equatable, Sendable {
    // On this phone
    /// This phone has no such file (and the Hub has none for it either).
    case missing
    /// The file is not a Crescent snapshot, or could not be read (or opened, once fetched a second time).
    case damaged
    /// Written by a newer Crescent.
    case needsUpdate
    // Reaching the computer
    /// No network at all.
    case offline
    /// Only cellular: the computer is on a Wi-Fi.
    case cellularOnly
    /// The phone's Local Network switch for Crescent is off.
    case localNetworkRefused
    /// On a network, and the computer does not answer: asleep, Crescent closed, phone sync off, or another Wi-Fi. The phone cannot tell these apart.
    case hubNotFound
    /// The computer answered that it is busy: it tries again by itself.
    case hubBusy
    /// The computer started to answer and then stopped.
    case tooSlow
    /// The computer answered but did not take this phone's request (its clock is off).
    case notAccepted
    /// A snapshot just taken on another device, whose file has not reached the computer yet.
    case stillArriving
    /// The computer has no such file any more.
    case fileGone
    /// The person stopped the load.
    case stopped
    /// The computer removed this phone (or it was never paired with one): snapshots kept here open, the others do not.
    case revoked
    /// Sync waits for a newer Crescent.
    case syncNeedsUpdate
    /// Any other answer of the computer's.
    case failed

    var title: String {
        switch self {
        case .missing: "This snapshot is no longer on this iPhone"
        case .damaged: "This snapshot couldn’t be opened"
        case .needsUpdate: "Update Crescent to open this snapshot"
        case .offline: "You’re offline"
        case .cellularOnly: "Join the same Wi-Fi as your computer"
        case .localNetworkRefused: "Local Network access is off"
        case .hubNotFound: "Your computer isn’t reachable"
        case .hubBusy: "Your computer is busy"
        case .tooSlow: "Your computer is taking too long"
        case .notAccepted: "Your computer didn’t accept this request"
        case .stillArriving: "Still arriving at your computer…"
        case .fileGone: "This snapshot’s file is no longer on your computer"
        case .stopped: "Loading stopped"
        case .revoked: "This iPhone isn’t connected to your computer any more"
        case .syncNeedsUpdate: "Update Crescent to load new snapshots"
        case .failed: "This snapshot couldn’t be loaded"
        }
    }

    var detail: String {
        switch self {
        case .missing: "Its file was removed from this iPhone. The page itself is still there to open."
        case .damaged: "The saved copy is damaged. The page itself is still there to open."
        case .needsUpdate: "This snapshot was made by a newer Crescent."
        case .offline: "It loads by itself when you’re back online."
        case .cellularOnly: "This snapshot is on your computer. It loads by itself once your iPhone is on that Wi-Fi."
        case .localNetworkRefused: "Crescent needs Local Network access to reach your computer."
        case .hubNotFound: "Open Crescent on your computer, on the same Wi-Fi as this iPhone."
        case .hubBusy: "Trying again…"
        case .tooSlow: "Your computer stopped answering. Try again."
        case .notAccepted: "Check that this iPhone’s date and time are set automatically."
        case .stillArriving: "It was just taken on another device and opens here once it gets to your computer."
        case .fileGone: "The page itself is still there to open."
        case .stopped: "You stopped loading this snapshot."
        case .revoked: "Snapshots already on this iPhone still open. Pair again to load the others."
        case .syncNeedsUpdate: "Snapshots already on this iPhone still open."
        case .failed: "Your computer didn’t send it. The page itself is still there to open."
        }
    }

    /// As `title` and `detail`, for a phone whose library is on Crescent Cloud: the files come from there, not from a computer.
    func title(onCloud: Bool) -> String {
        guard onCloud else { return title }
        return switch self {
        case .hubNotFound: "Can’t reach Crescent Cloud"
        case .hubBusy: "Crescent Cloud is busy"
        case .tooSlow: "Crescent Cloud is taking too long"
        case .notAccepted: "Crescent Cloud didn’t accept this request"
        case .stillArriving: "Still arriving at Crescent Cloud…"
        case .fileGone: "This snapshot’s file is no longer on Crescent Cloud"
        case .revoked: "This iPhone isn’t syncing your library any more"
        default: title
        }
    }

    func detail(onCloud: Bool) -> String {
        guard onCloud else { return detail }
        return switch self {
        case .hubNotFound: "Check this iPhone’s internet connection."
        case .tooSlow: "The download stopped. Try again."
        case .stillArriving: "It was just taken on another device and opens here once it gets to Crescent Cloud."
        case .revoked: "Snapshots already on this iPhone still open. Check Sync to load the others."
        case .failed: "Crescent Cloud didn’t send it. The page itself is still there to open."
        default: detail
        }
    }

    var symbol: String {
        switch self {
        case .missing, .fileGone: "tray"
        case .damaged, .failed: "exclamationmark.triangle"
        case .needsUpdate, .syncNeedsUpdate: "arrow.down.app"
        case .offline: "wifi.slash"
        case .cellularOnly: "antenna.radiowaves.left.and.right"
        case .localNetworkRefused: "network.slash"
        case .hubNotFound, .hubBusy, .tooSlow, .notAccepted: "desktopcomputer"
        case .stillArriving: "arrow.triangle.2.circlepath"
        case .stopped: "pause.circle"
        case .revoked: "link.badge.plus"
        }
    }

    /// The one main action, when there is one.
    var action: SnapshotAction? {
        switch self {
        case .offline, .cellularOnly, .hubNotFound, .tooSlow, .notAccepted, .damaged, .stopped, .failed: .retry
        case .localNetworkRefused: .openSettings
        case .needsUpdate, .syncNeedsUpdate: .update
        case .revoked: .pairAgain
        case .hubBusy, .stillArriving, .missing, .fileGone: nil
        }
    }

    /// Whether the person may delete the snapshot from here (a copy that cannot come back).
    var offersDelete: Bool {
        switch self {
        case .missing, .damaged, .fileGone, .failed: true
        default: false
        }
    }

    /// Whether the tab tries again by itself, with no one tapping: the reason can go away on its own.
    var retriesItself: Bool {
        switch self {
        case .offline, .cellularOnly, .hubNotFound, .hubBusy, .stillArriving, .tooSlow, .notAccepted, .localNetworkRefused: true
        default: false
        }
    }
}
