import UIKit
import WebKit

/// One live tab: a `WKWebView` plus the page state the UI shows for it.
/// The tab *model* is `TabStore.Node`; a session exists only while the page is
/// loaded, and the engine can drop it and rebuild it from saved interaction state.
@MainActor
final class TabSession: NSObject {
    enum Event {
        /// Title, URL, progress, loading or history availability changed.
        case state
        /// The page asked for another tab (`window.open`, `target=_blank`).
        /// The handler must return a web view built from `configuration`, or nil.
        case createChild(configuration: WKWebViewConfiguration, userInitiated: Bool, reply: (WKWebView?) -> Void)
        case closeRequested
        /// This page opened another tab; windows may want to show it.
        case didOpenChild(UUID)
        case present(UIViewController)
        case openExternal(URL)
        /// A link inside a Snapshot's copy (the copy itself never navigates), or one held and sent with Open in New Tab: the page opens in a new tab.
        case openLink(URL)
        case finishedNavigation
    }

    /// Why a page did not load, for the screen that stands in for it.
    struct LoadFailure: Equatable {
        var url: URL
        var message: String
        /// The network, not the page, is why: a retry once the network is back is worth making by itself.
        var isConnectivity: Bool
    }

    let nodeID: UUID
    let profileID: UUID
    /// A private tab's page: its website data is in memory only, and nothing of it is written (its state, its picture in the switcher).
    var isPrivate = false
    let webView: WKWebView
    /// This tab shows a Snapshot's saved copy in a viewer web view (`SnapshotViewer`), not a live page.
    let isSnapshot: Bool
    /// What a Snapshot tab shows now: its copy, the copy on its way from the computer, or why it cannot (the tab then shows `SnapshotProblem`'s explanation).
    private(set) var snapshotState: SnapshotState = .shown
    var snapshotProblem: SnapshotProblem? { if case .problem(let problem) = snapshotState { problem } else { nil } }
    /// Which copy this tab was made for (`SnapshotCapture.id`): another copy (the desktop took a new one) is another tab's worth of web view.
    var snapshotCaptureID: UUID?
    private var snapshotHTML: String?
    /// The type the server gave each main resource this tab has shown, by address (for the Snapshot pre-check). Asked by address, so going Back to a
    /// PDF still knows it is one, and a page that has not answered yet has no type (never the last page's).
    private var mimeTypes: [URL: String] = [:]
    var mimeType: String? { webView.url.flatMap { mimeTypes[Self.withoutFragment($0)] } }
    /// The page on screen is a file the web view shows by itself (a PDF, a picture…), not a web page: the browser offers to download it (`FilePage`).
    var filePage: FilePage? { isSnapshot || failure != nil ? nil : FilePage.make(mimeType: mimeType, url: webView.url) }

    /// Saves the file on screen to Downloads (the same way a link to a file is saved): the address is asked for again as a download.
    func downloadFile() {
        guard let url = webView.url, filePage != nil else { return }
        webView.startDownload(using: URLRequest(url: url)) { [weak self] download in
            MainActor.assumeIsolated { self?.onDownload?(download) }
        }
    }
    /// How many pages (documents) this tab has committed: it changes when the page is replaced or reloaded, not when a script only changes its address.
    private(set) var commitCount = 0

    /// A page's address with no `#…`: the same document whatever place in it the address names.
    nonisolated static func withoutFragment(_ url: URL) -> URL {
        guard url.fragment != nil, var parts = URLComponents(url: url, resolvingAgainstBaseURL: false) else { return url }
        parts.fragment = nil
        return parts.url ?? url
    }

    private(set) var title = ""
    private(set) var url: URL?
    private(set) var progress = 0.0
    private(set) var isLoading = false
    private(set) var canGoBack = false
    private(set) var canGoForward = false
    /// Set once the page has been asked to load anything.
    private(set) var hasContent = false
    /// The page's last load failed (no network, no such host, a refused connection…) and nothing has loaded since. WebKit keeps a
    /// page that never started blank and a reload of it does nothing, so the tab has to be loaded again from its address.
    private(set) var failure: LoadFailure?

    var onEvent: ((Event) -> Void)?
    var openLinksInCrescent: () -> Bool = { true }
    /// `false` when no window is showing this page. A hidden page cannot put up a dialog
    /// the person could answer, so its dialog is dismissed at once rather than left hanging.
    var canPresent: () -> Bool = { true }
    /// The `Accept-Language` value for requests this app starts itself (typed addresses).
    var acceptLanguage: () -> String? = { nil }
    /// A navigation became a download (a file the page cannot show, a `Content-Disposition: attachment`, a link with `download`).
    var onDownload: ((WKDownload) -> Void)?
    /// A page has been shown in this tab (a tab opened only for a file has none, and is closed once the file downloads).
    private(set) var hasCommitted = false
    /// Set by "Request Desktop Site"; applied to every navigation of this tab until turned off.
    var prefersDesktopSite = false
    /// Called with the address the tab is about to show (a top-level http(s) navigation that is going ahead), and again with the address it still shows when a navigation
    /// failed, became a download or committed: the per-site blocking switch decides which lists this tab has from it.
    var willNavigateMainFrame: ((URL?) -> Void)?

    private var successfulHTMLResponse: URL?
    private var iconNavigation: WKNavigation?
    private(set) var iconVisitGeneration = 0
    private var iconStorageVersionAtStart = 0
    var iconStorageVersion: () -> Int = { 0 }
    var onIconVisit: ((TabSession, URL, Int, Int) -> Void)?

    private var observations: [NSKeyValueObservation] = []

    convenience init(nodeID: UUID, profileID: UUID, configuration: WKWebViewConfiguration) {
        self.init(nodeID: nodeID, profileID: profileID,
                  webView: WKWebView(frame: .zero, configuration: configuration))
    }

    /// A tab that shows a Snapshot's copy in a viewer web view.
    convenience init(snapshotNodeID nodeID: UUID, profileID: UUID, configuration: WKWebViewConfiguration) {
        self.init(nodeID: nodeID, profileID: profileID, webView: WKWebView(frame: .zero, configuration: configuration), isSnapshot: true)
    }

    /// Wraps a web view that already exists (WebKit made it for `window.open`).
    init(nodeID: UUID, profileID: UUID, webView view: WKWebView, isSnapshot: Bool = false) {
        self.nodeID = nodeID
        self.profileID = profileID
        self.isSnapshot = isSnapshot
        view.allowsBackForwardNavigationGestures = !isSnapshot
        view.allowsLinkPreview = !isSnapshot          // a preview would load the live page, which a copy never does
        #if DEBUG
        view.isInspectable = true  // Safari Web Inspector in development builds (a released app's pages, private ones too, are not inspectable)
        #endif
        view.isOpaque = false
        view.backgroundColor = .clear
        view.scrollView.backgroundColor = .clear
        view.scrollView.contentInsetAdjustmentBehavior = .never
        self.webView = view
        super.init()
        view.navigationDelegate = self
        view.uiDelegate = self
        observe()
    }

    // MARK: Loading

    /// Shows the copy. It has no address of its own (`about:blank`), so `url` stays empty and the tab's page is the one it was taken from.
    func showSnapshot(_ html: String) {
        guard isSnapshot else { return }
        snapshotHTML = html
        snapshotState = .shown
        hasContent = true
        webView.loadHTMLString(html, baseURL: nil)
        onEvent?(.state)
    }

    /// The copy is coming from the computer (the tab says so, with how much has come). A load begins with nothing received; a report that comes later than the
    /// load it belongs to (it was stopped, or failed) never replaces what the tab says now.
    func loadingSnapshot(received: Int64, total: Int64) {
        guard isSnapshot, snapshotHTML == nil else { return }
        if received > 0, case .loading = snapshotState {} else if received > 0 { return }
        let next = SnapshotState.loading(received: received, total: total)
        guard next != snapshotState else { return }
        snapshotState = next
        hasContent = true
        onEvent?(.state)
    }

    /// The copy cannot be shown: the tab says why instead (over the page area; and in the web view itself, so a pane of a split is never blank either).
    func failSnapshot(_ problem: SnapshotProblem, onCloud: Bool = false) {
        guard isSnapshot else { return }
        let changed = snapshotState != .problem(problem)
        snapshotState = .problem(problem)
        hasContent = true
        if changed { webView.loadHTMLString(SnapshotViewer.noticeHTML(for: problem, onCloud: onCloud), baseURL: nil) }       // text the app wrote, with nothing to load
        onEvent?(.state)
    }

    func load(_ url: URL) {
        guard !isSnapshot else { return }          // a copy never loads a page; the browser opens it in a new tab
        hasContent = true
        failure = nil
        var request = URLRequest(url: url)
        if let languages = acceptLanguage(), !languages.isEmpty { request.setValue(languages, forHTTPHeaderField: "Accept-Language") }
        webView.load(request)
    }

    /// Restores back/forward list and scroll from a saved blob, without a manual reload.
    @discardableResult
    func restore(interactionState: Data) -> Bool {
        webView.interactionState = interactionState
        hasContent = webView.url != nil || webView.backForwardList.currentItem != nil
        return hasContent
    }

    func captureInteractionState() -> Data? {
        guard hasContent, !isSnapshot else { return nil }
        // WebKit returns a private NSData subclass; `as? Data` does not bridge it.
        guard let raw = webView.interactionState as AnyObject? else { return nil }
        return (raw as? NSData).map { Data(referencing: $0) } ?? (raw as? Data)
    }

    /// Loads the page again. After a failed load this loads the address that failed (a web view that never showed a page cannot reload).
    func reload() {
        if isSnapshot { if let snapshotHTML { webView.loadHTMLString(snapshotHTML, baseURL: nil) }; return }
        if let failure { load(failure.url) } else { webView.reload() }
    }

    /// Loads a failed page again; true if there was one.
    @discardableResult
    func retryFailedLoad(connectivityOnly: Bool = false) -> Bool {
        guard let failure, !connectivityOnly || failure.isConnectivity else { return false }
        load(failure.url)
        onEvent?(.state)
        return true
    }
    func stop() { webView.stopLoading() }
    func goBack() { webView.goBack() }
    func goForward() { webView.goForward() }

    func teardown() {
        observations.forEach { $0.invalidate() }
        observations.removeAll()
        webView.stopLoading()
        webView.navigationDelegate = nil
        webView.uiDelegate = nil
        webView.removeFromSuperview()
    }

    // MARK: Observation

    private func observe() {
        let view = webView
        func hook<V>(_ keyPath: KeyPath<WKWebView, V>, _ update: @escaping @MainActor (TabSession, WKWebView) -> Void) {
            observations.append(view.observe(keyPath, options: [.new]) { [weak self] webView, _ in
                MainActor.assumeIsolated {
                    guard let self else { return }
                    update(self, webView)
                    self.onEvent?(.state)
                }
            })
        }
        // A copy has no title or address of its own (it is `about:blank`): the tab's are the page's it was taken from.
        if !isSnapshot {
            hook(\.title) { s, w in s.title = w.title ?? "" }
            hook(\.url) { s, w in s.url = w.url; if w.url != nil { s.hasContent = true } }
        }
        hook(\.estimatedProgress) { s, w in s.progress = w.estimatedProgress }
        hook(\.isLoading) { s, w in s.isLoading = w.isLoading }
        hook(\.canGoBack) { s, w in s.canGoBack = w.canGoBack }
        hook(\.canGoForward) { s, w in s.canGoForward = w.canGoForward }
    }
}

// MARK: - Navigation

extension TabSession: WKNavigationDelegate {
    private static let webSchemes: Set<String> = ["http", "https"]
    private static let inlineSchemes: Set<String> = ["about", "blob", "data"]

    func webView(_ webView: WKWebView, decidePolicyFor navigationAction: WKNavigationAction,
                 preferences: WKWebpagePreferences) async -> (WKNavigationActionPolicy, WKWebpagePreferences) {
        if isSnapshot {
            preferences.allowsContentJavaScript = false
            return (snapshotPolicy(navigationAction), preferences)
        }
        preferences.preferredContentMode = prefersDesktopSite ? .desktop : .recommended
        let policy = await decidePolicy(navigationAction)
        // (a navigation into a new window, which has no target frame, is the new web view's own; one that does not go ahead leaves the tab where it was)
        if policy != .cancel, policy != .download, navigationAction.targetFrame?.isMainFrame == true, let url = navigationAction.request.url,
           ["http", "https"].contains(url.scheme?.lowercased() ?? "") { willNavigateMainFrame?(url) }
        return (policy, preferences)
    }

    /// A viewer goes nowhere: the copy loads, a `#` link scrolls it, and a link to a page opens that page in a new tab.
    private func snapshotPolicy(_ navigationAction: WKNavigationAction) -> WKNavigationActionPolicy {
        switch SnapshotViewer.navigation(for: navigationAction.request.url, linkActivated: navigationAction.navigationType == .linkActivated,
                                         isMainFrame: navigationAction.targetFrame?.isMainFrame ?? true) {
        case .stay: return .allow
        case .open(let url): onEvent?(.openLink(url)); return .cancel
        case .external(let url): onEvent?(.openExternal(url)); return .cancel
        case .refuse: return .cancel
        }
    }

    private func decidePolicy(_ navigationAction: WKNavigationAction) async -> WKNavigationActionPolicy {
        guard let url = navigationAction.request.url else { return .cancel }
        let scheme = url.scheme?.lowercased() ?? ""
        // `<a download>` (and a blob: or data: file a page hands over that way) is saved, not opened.
        if navigationAction.shouldPerformDownload, Self.webSchemes.contains(scheme) || Self.inlineSchemes.contains(scheme) { return .download }
        if Self.webSchemes.contains(scheme) {
            // "Open App Links in… Other apps" leaves universal links to iOS; the default
            // keeps them in Crescent by asking WebKit not to hand them to an app.
            if openLinksInCrescent(), navigationAction.navigationType == .linkActivated,
               navigationAction.targetFrame?.isMainFrame ?? true {
                return WKNavigationActionPolicy(rawValue: WKNavigationActionPolicy.allow.rawValue + 2) ?? .allow
            }
            return .allow
        }
        if Self.inlineSchemes.contains(scheme) { return .allow }
        // tel:, mailto:, itms-apps:, custom app schemes: hand to the system only
        // for a link the person tapped, never for a script redirect.
        if navigationAction.navigationType == .linkActivated {
            onEvent?(.openExternal(url))
        }
        return .cancel
    }

    func webView(_ webView: WKWebView, didStartProvisionalNavigation navigation: WKNavigation!) {
        iconVisitGeneration += 1
        iconStorageVersionAtStart = iconStorageVersion()
        successfulHTMLResponse = nil
        iconNavigation = nil
    }

    func webView(_ webView: WKWebView, decidePolicyFor navigationResponse: WKNavigationResponse) async -> WKNavigationResponsePolicy {
        if navigationResponse.isForMainFrame, let url = navigationResponse.response.url, let type = navigationResponse.response.mimeType {
            if mimeTypes.count > 40 { mimeTypes.removeAll() }
            mimeTypes[Self.withoutFragment(url)] = type
        }
        if isSnapshot { return .allow }
        if navigationResponse.isForMainFrame && Self.isDownload(navigationResponse.response, canShow: navigationResponse.canShowMIMEType) {
            willNavigateMainFrame?(webView.url)          // the page stays where it was: its lists, not those of the file's site
            return .download
        }
        if navigationResponse.isForMainFrame {
            successfulHTMLResponse = nil
            if !isPrivate, navigationResponse.canShowMIMEType,
               let response = navigationResponse.response as? HTTPURLResponse,
               (200..<300).contains(response.statusCode), ![204, 205].contains(response.statusCode),
               ["text/html", "application/xhtml+xml"].contains(response.mimeType ?? "") {
                successfulHTMLResponse = response.url.map(Self.withoutFragment)
            }
        }
        return .allow
    }

    /// A page's answer is a file to save when it says so (`Content-Disposition: attachment`) or when WebKit cannot show it. An error
    /// (4xx, 5xx) or an empty answer (204, 205) is never saved as a file.
    nonisolated static func isDownload(_ response: URLResponse, canShow: Bool) -> Bool {
        if let http = response as? HTTPURLResponse {
            guard (200..<300).contains(http.statusCode), ![204, 205].contains(http.statusCode) else { return false }
            if let disposition = http.value(forHTTPHeaderField: "Content-Disposition")?.trimmingCharacters(in: .whitespaces).lowercased(),
               disposition.hasPrefix("attachment") { return true }
        }
        return !canShow
    }

    func webView(_ webView: WKWebView, navigationAction: WKNavigationAction, didBecome download: WKDownload) {
        onDownload?(download)
    }

    func webView(_ webView: WKWebView, navigationResponse: WKNavigationResponse, didBecome download: WKDownload) {
        onDownload?(download)
    }

    func webView(_ webView: WKWebView, didCommit navigation: WKNavigation!) {
        willNavigateMainFrame?(webView.url)          // (a redirect may have ended on another site than the one decided for)
        hasCommitted = true
        commitCount += 1
        if successfulHTMLResponse == webView.url.map(Self.withoutFragment), successfulHTMLResponse != nil {
            iconNavigation = navigation
        }
        if failure != nil { failure = nil; onEvent?(.state) }
        // The site's own zoom (Page Zoom is per site, not per tab).
        let zoom = CGFloat(SiteZoom.shared.zoom(for: webView.url?.host))
        if abs(webView.pageZoom - zoom) > 0.001 { webView.pageZoom = zoom }
    }

    func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) {
        if failure != nil { failure = nil }
        onEvent?(.finishedNavigation)
        if !isPrivate, !isSnapshot, let navigation, iconNavigation === navigation,
           let page = webView.url, successfulHTMLResponse == Self.withoutFragment(page), canPresent() {
            onIconVisit?(self, page, iconVisitGeneration, iconStorageVersionAtStart)
        }
        iconNavigation = nil
    }

    func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!, withError error: Error) {
        willNavigateMainFrame?(webView.url)          // the page that was showing stays: its lists come back
        noteFailure(error)
    }

    func webView(_ webView: WKWebView, didFail navigation: WKNavigation!, withError error: Error) {
        noteFailure(error)
    }

    private func noteFailure(_ error: Error) {
        guard let failure = Self.failure(for: error, fallback: webView.url) else { return }
        self.failure = failure
        onEvent?(.state)
    }

    /// What a failed navigation means for the tab. A navigation that was cancelled (another one began, the person pressed stop) or
    /// that WebKit handed to something else (a download, a policy decision) is not a failure of the page.
    nonisolated static func failure(for error: Error, fallback: URL?) -> LoadFailure? {
        let error = error as NSError
        if error.domain == NSURLErrorDomain, error.code == NSURLErrorCancelled { return nil }
        if error.domain == "WebKitErrorDomain", [102, 100, 101].contains(error.code) { return nil }   // interrupted by a policy decision, a download, a plug-in
        guard let url = (error.userInfo[NSURLErrorFailingURLErrorKey] as? URL) ?? fallback else { return nil }
        let connectivity: Set<Int> = [NSURLErrorNotConnectedToInternet, NSURLErrorNetworkConnectionLost, NSURLErrorCannotFindHost,
                                      NSURLErrorCannotConnectToHost, NSURLErrorTimedOut, NSURLErrorDNSLookupFailed,
                                      NSURLErrorDataNotAllowed, NSURLErrorInternationalRoamingOff, NSURLErrorCallIsActive]
        let isConnectivity = error.domain == NSURLErrorDomain && connectivity.contains(error.code)
        return LoadFailure(url: url, message: error.localizedDescription, isConnectivity: isConnectivity)
    }
}

// MARK: - UI

extension TabSession: WKUIDelegate {
    func webView(_ webView: WKWebView, createWebViewWith configuration: WKWebViewConfiguration,
                 for navigationAction: WKNavigationAction, windowFeatures: WKWindowFeatures) -> WKWebView? {
        if isSnapshot {
            // a link with target="_blank": the live page opens in a new tab; the viewer itself never makes a window
            if let url = navigationAction.request.url, case .open = SnapshotViewer.navigation(for: url, linkActivated: true, isMainFrame: false) {
                onEvent?(.openLink(url))
            }
            return nil
        }
        var result: WKWebView?
        onEvent?(.createChild(configuration: configuration,
                              userInitiated: navigationAction.navigationType == .linkActivated,
                              reply: { result = $0 }))
        return result
    }

    func webViewDidClose(_ webView: WKWebView) { onEvent?(.closeRequested) }

    /// A link held (or a picture that is one): the menu WebKit makes for it, with Open in New Tab after its first item (Open). Anything else held keeps
    /// the menu WebKit makes.
    func webView(_ webView: WKWebView, contextMenuConfigurationFor elementInfo: WKContextMenuElementInfo) async -> UIContextMenuConfiguration? {
        guard let url = elementInfo.linkURL, Self.webSchemes.contains(url.scheme?.lowercased() ?? "") else { return nil }
        let open = UIAction(title: "Open in New Tab", image: UIImage(systemName: "plus.square.on.square"), identifier: UIAction.Identifier("openInNewTab")) { [weak self] _ in
            self?.onEvent?(.openLink(url))
        }
        return UIContextMenuConfiguration(identifier: nil, previewProvider: nil) { suggested in
            var items = suggested
            items.insert(open, at: min(1, items.count))
            return UIMenu(children: items)
        }
    }

    func webView(_ webView: WKWebView, runJavaScriptAlertPanelWithMessage message: String,
                 initiatedByFrame frame: WKFrameInfo) async {
        guard canPresent() else { return }
        await withCheckedContinuation { (done: CheckedContinuation<Void, Never>) in
            let alert = UIAlertController(title: frame.request.url?.host(), message: message, preferredStyle: .alert)
            alert.addAction(UIAlertAction(title: "OK", style: .default) { _ in done.resume() })
            onEvent?(.present(alert))
        }
    }

    func webView(_ webView: WKWebView, runJavaScriptConfirmPanelWithMessage message: String,
                 initiatedByFrame frame: WKFrameInfo) async -> Bool {
        guard canPresent() else { return false }
        return await withCheckedContinuation { (done: CheckedContinuation<Bool, Never>) in
            let alert = UIAlertController(title: frame.request.url?.host(), message: message, preferredStyle: .alert)
            alert.addAction(UIAlertAction(title: "Cancel", style: .cancel) { _ in done.resume(returning: false) })
            alert.addAction(UIAlertAction(title: "OK", style: .default) { _ in done.resume(returning: true) })
            onEvent?(.present(alert))
        }
    }

    func webView(_ webView: WKWebView, runJavaScriptTextInputPanelWithPrompt prompt: String,
                 defaultText: String?, initiatedByFrame frame: WKFrameInfo) async -> String? {
        guard canPresent() else { return nil }
        return await withCheckedContinuation { (done: CheckedContinuation<String?, Never>) in
            let alert = UIAlertController(title: frame.request.url?.host(), message: prompt, preferredStyle: .alert)
            alert.addTextField { $0.text = defaultText }
            alert.addAction(UIAlertAction(title: "Cancel", style: .cancel) { _ in done.resume(returning: nil) })
            alert.addAction(UIAlertAction(title: "OK", style: .default) { _ in
                done.resume(returning: alert.textFields?.first?.text)
            })
            onEvent?(.present(alert))
        }
    }
}
