import UIKit
import WebKit

/// A page, as WebKit's extension engine sees a tab. WebKit asks these questions
/// synchronously on the main thread, which is why the tab model lives in Swift.
///
/// An adapter belongs to **one Profile**. Every question and every action first checks that the
/// asking extension is in that Profile and that the page still is too, so an adapter handed out
/// before a page moved between Profiles cannot read or change it afterwards.
@available(iOS 18.4, *)
@MainActor
final class ExtensionTab: NSObject, WKWebExtensionTab {
    let nodeID: UUID
    let profileID: UUID
    private unowned let manager: ExtensionManager
    private var store: TabStore { manager.store }

    init(nodeID: UUID, profileID: UUID, manager: ExtensionManager) {
        self.nodeID = nodeID
        self.profileID = profileID
        self.manager = manager
    }

    /// The page, if it still belongs to this adapter's Profile and `context` is that Profile's.
    private func node(for context: WKWebExtensionContext) -> Node? {
        guard let node = store.node(nodeID), node.profileID == profileID,
              let controller = context.webExtensionController, manager.profileID(of: controller) == profileID else { return nil }
        return node
    }

    private func session(for context: WKWebExtensionContext) -> TabSession? {
        node(for: context) == nil ? nil : manager.engine.existingSession(for: nodeID)
    }

    private func hostWindow(for context: WKWebExtensionContext) -> BrowserViewController? {
        guard let node = node(for: context) else { return nil }
        let candidates = manager.windows(for: profileID)
        return candidates.first { $0.visibleNodeIDs.contains(nodeID) } ?? candidates.first { $0.state.spaceID == node.spaceID }
    }

    private struct NotYours: LocalizedError { var errorDescription: String? { "This tab is not available to the extension." } }

    func window(for context: WKWebExtensionContext) -> (any WKWebExtensionWindow)? {
        hostWindow(for: context).map { manager.window($0) }
    }

    func indexInWindow(for context: WKWebExtensionContext) -> Int {
        guard let window = hostWindow(for: context) else { return 0 }
        return store.orderedPages(in: window.state.spaceID).firstIndex { $0.id == nodeID } ?? 0
    }

    /// A Snapshot's viewer is not given to extensions: it has no extension controller, and a saved copy is nothing for a content script to run in.
    func webView(for context: WKWebExtensionContext) -> WKWebView? { session(for: context).flatMap { $0.isSnapshot ? nil : $0.webView } }
    func title(for context: WKWebExtensionContext) -> String? { node(for: context)?.displayTitle }
    func url(for context: WKWebExtensionContext) -> URL? { node(for: context).flatMap { session(for: context)?.url ?? $0.url } }
    func pendingURL(for context: WKWebExtensionContext) -> URL? {
        guard let session = session(for: context), session.isLoading else { return nil }
        return session.webView.url
    }
    func isLoadingComplete(for context: WKWebExtensionContext) -> Bool { !(session(for: context)?.isLoading ?? false) }
    func isPinned(for context: WKWebExtensionContext) -> Bool { node(for: context).map { $0.section != .today } ?? false }
    func isSelected(for context: WKWebExtensionContext) -> Bool { hostWindow(for: context)?.state.activeNodeID == nodeID }
    func isPlayingAudio(for context: WKWebExtensionContext) -> Bool { false }
    func isMuted(for context: WKWebExtensionContext) -> Bool { false }
    func size(for context: WKWebExtensionContext) -> CGSize { session(for: context)?.webView.bounds.size ?? .zero }
    func zoomFactor(for context: WKWebExtensionContext) -> Double { Double(session(for: context)?.webView.pageZoom ?? 1) }

    func setPinned(_ pinned: Bool, for context: WKWebExtensionContext, completionHandler: @escaping ((any Error)?) -> Void) {
        guard node(for: context) != nil else { completionHandler(NotYours()); return }
        if pinned { store.pin(nodeID, origin: .script) } else { store.unpin(nodeID, origin: .script) }
        completionHandler(nil)
    }

    func loadURL(_ url: URL, for context: WKWebExtensionContext, completionHandler: @escaping ((any Error)?) -> Void) {
        guard node(for: context) != nil else { completionHandler(NotYours()); return }
        manager.engine.session(for: nodeID)?.load(url)
        completionHandler(nil)
    }

    func reload(fromOrigin: Bool, for context: WKWebExtensionContext, completionHandler: @escaping ((any Error)?) -> Void) {
        guard let session = session(for: context) else { completionHandler(NotYours()); return }
        if fromOrigin { session.webView.reloadFromOrigin() } else { session.reload() }
        completionHandler(nil)
    }

    func goBack(for context: WKWebExtensionContext, completionHandler: @escaping ((any Error)?) -> Void) {
        guard let session = session(for: context) else { completionHandler(NotYours()); return }
        session.goBack()
        completionHandler(nil)
    }

    func goForward(for context: WKWebExtensionContext, completionHandler: @escaping ((any Error)?) -> Void) {
        guard let session = session(for: context) else { completionHandler(NotYours()); return }
        session.goForward()
        completionHandler(nil)
    }

    func activate(for context: WKWebExtensionContext, completionHandler: @escaping ((any Error)?) -> Void) {
        guard let window = hostWindow(for: context) else { completionHandler(NotYours()); return }
        window.select(nodeID)
        completionHandler(nil)
    }

    func close(for context: WKWebExtensionContext, completionHandler: @escaping ((any Error)?) -> Void) {
        guard let window = hostWindow(for: context) else { completionHandler(NotYours()); return }
        window.closeTab(nodeID)
        completionHandler(nil)
    }

    func shouldGrantPermissionsOnUserGesture(for context: WKWebExtensionContext) -> Bool { true }
}

/// A browser window, as extensions see one. It shows one Space at a time, so its
/// tabs for an extension are that Space's pages, and only if the Space belongs to
/// the extension's Profile.
@available(iOS 18.4, *)
@MainActor
final class ExtensionWindow: NSObject, WKWebExtensionWindow {
    weak var controller: BrowserViewController?
    private unowned let manager: ExtensionManager

    init(controller: BrowserViewController, manager: ExtensionManager) {
        self.controller = controller
        self.manager = manager
    }

    private func profile(of context: WKWebExtensionContext) -> UUID? {
        context.webExtensionController.flatMap(manager.profileID(of:))
    }

    /// `true` only for an extension of the Profile this window is showing.
    private func serves(_ context: WKWebExtensionContext) -> Bool {
        guard let controller, let profile = profile(of: context) else { return false }
        return manager.store.space(controller.state.spaceID)?.profileID == profile
    }

    private func pages(for context: WKWebExtensionContext) -> [Node] {
        guard serves(context), let controller else { return [] }
        return manager.store.orderedPages(in: controller.state.spaceID)
    }

    func tabs(for context: WKWebExtensionContext) -> [any WKWebExtensionTab] {
        pages(for: context).map { manager.tab($0.id) }
    }

    func activeTab(for context: WKWebExtensionContext) -> (any WKWebExtensionTab)? {
        guard let active = controller?.state.activeNodeID, pages(for: context).contains(where: { $0.id == active }) else { return nil }
        return manager.tab(active)
    }

    func windowType(for context: WKWebExtensionContext) -> WKWebExtension.WindowType { .normal }
    func windowState(for context: WKWebExtensionContext) -> WKWebExtension.WindowState { .normal }
    // Private tabs are kept from the extensions altogether (none runs in one, none hears of one), so no window they see is private.
    func isPrivate(for context: WKWebExtensionContext) -> Bool { false }
    // Geometry and focus of another Profile's window are not the extension's business.
    func frame(for context: WKWebExtensionContext) -> CGRect { serves(context) ? controller?.view.window?.frame ?? .zero : .zero }
    func screenFrame(for context: WKWebExtensionContext) -> CGRect { serves(context) ? controller?.view.window?.screen.bounds ?? .zero : .zero }

    func focus(for context: WKWebExtensionContext, completionHandler: @escaping ((any Error)?) -> Void) {
        if serves(context), let scene = controller?.view.window?.windowScene {
            UIApplication.shared.requestSceneSessionActivation(scene.session, userActivity: nil, options: nil, errorHandler: nil)
        }
        completionHandler(nil)
    }
}

// MARK: - Controller delegate

@available(iOS 18.4, *)
extension ExtensionManager: WKWebExtensionControllerDelegate {
    /// Only windows showing the asking extension's own Profile.
    func webExtensionController(_ controller: WKWebExtensionController,
                                openWindowsFor extensionContext: WKWebExtensionContext) -> [any WKWebExtensionWindow] {
        guard let profile = profileID(of: controller) else { return [] }
        return windows(for: profile).map { window($0) }
    }

    func webExtensionController(_ controller: WKWebExtensionController,
                                focusedWindowFor extensionContext: WKWebExtensionContext) -> (any WKWebExtensionWindow)? {
        guard let profile = profileID(of: controller) else { return nil }
        return focusedWindow(for: profile).map { window($0) }
    }

    func webExtensionController(_ controller: WKWebExtensionController,
                                openNewTabUsing configuration: WKWebExtension.TabConfiguration,
                                for extensionContext: WKWebExtensionContext,
                                completionHandler: @escaping ((any WKWebExtensionTab)?, (any Error)?) -> Void) {
        guard let profile = profileID(of: controller), let window = focusedWindow(for: profile),
              let id = window.newTab(url: configuration.url, isPrivate: false) else {          // (never a private one: the extension would hold its handle)
            completionHandler(nil, ExtensionError.loadFailed("no window of this Profile to open the tab in"))
            return
        }
        completionHandler(tab(id), nil)
    }

    func webExtensionController(_ controller: WKWebExtensionController,
                                openNewWindowUsing configuration: WKWebExtension.WindowConfiguration,
                                for extensionContext: WKWebExtensionContext,
                                completionHandler: @escaping ((any WKWebExtensionWindow)?, (any Error)?) -> Void) {
        completionHandler(nil, ExtensionError.loadFailed("new windows are not supported on iPhone"))
    }

    func webExtensionController(_ controller: WKWebExtensionController,
                                openOptionsPageFor extensionContext: WKWebExtensionContext,
                                completionHandler: @escaping ((any Error)?) -> Void) {
        // Extension pages need the extension's own web view configuration, which an ordinary tab does
        // not have. Until that is built, say so instead of opening a tab that silently stays blank.
        completionHandler(ExtensionError.loadFailed("opening an extension's options page is not available yet"))
    }

    func webExtensionController(_ controller: WKWebExtensionController,
                                promptForPermissions permissions: Set<WKWebExtension.Permission>,
                                in tab: (any WKWebExtensionTab)?,
                                for extensionContext: WKWebExtensionContext,
                                completionHandler: @escaping (Set<WKWebExtension.Permission>, Date?) -> Void) {
        decide(controller, extensionContext, what: permissions.map(\.rawValue).sorted().joined(separator: ", ")) { [weak self] granted in
            if granted { self?.recordGrant(context: extensionContext, permissions: permissions.map(\.rawValue)) }
            completionHandler(granted ? permissions : [], nil)
        }
    }

    func webExtensionController(_ controller: WKWebExtensionController,
                                promptForPermissionToAccess urls: Set<URL>,
                                in tab: (any WKWebExtensionTab)?,
                                for extensionContext: WKWebExtensionContext,
                                completionHandler: @escaping (Set<URL>, Date?) -> Void) {
        decide(controller, extensionContext, what: urls.compactMap(\.host).sorted().joined(separator: ", ")) { [weak self] granted in
            if granted { self?.recordGrant(context: extensionContext, hosts: urls.compactMap { $0.host().map { "*://\($0)/*" } }) }
            completionHandler(granted ? urls : [], nil)
        }
    }

    func webExtensionController(_ controller: WKWebExtensionController,
                                promptForPermissionMatchPatterns matchPatterns: Set<WKWebExtension.MatchPattern>,
                                in tab: (any WKWebExtensionTab)?,
                                for extensionContext: WKWebExtensionContext,
                                completionHandler: @escaping (Set<WKWebExtension.MatchPattern>, Date?) -> Void) {
        decide(controller, extensionContext, what: matchPatterns.map(\.description).sorted().joined(separator: ", ")) { [weak self] granted in
            if granted { self?.recordGrant(context: extensionContext, hosts: matchPatterns.map(\.description)) }
            completionHandler(granted ? matchPatterns : [], nil)
        }
    }

    // The SDK's Swift name is `presentActionPopup:`; the Objective-C selector is
    // `presentPopupForAction:`. A method with any other label compiles (with a warning) but WebKit
    // never calls it, so extension popups would silently not open.
    func webExtensionController(_ controller: WKWebExtensionController,
                                presentActionPopup action: WKWebExtension.Action,
                                for extensionContext: WKWebExtensionContext,
                                completionHandler: @escaping ((any Error)?) -> Void) {
        guard let profile = profileID(of: controller), let popup = action.popupViewController,
              let window = focusedWindow(for: profile) else {
            completionHandler(nil)
            return
        }
        popup.modalPresentationStyle = .pageSheet
        window.presentOnTop(popup)
        completionHandler(nil)
    }

    /// Asks the person, unless a policy answers for them (tests, desktop-approved installs). The question
    /// appears over a window of the **extension's own Profile** and names that Profile; with no such window it is declined.
    private func decide(_ controller: WKWebExtensionController, _ context: WKWebExtensionContext, what: String,
                        answer: @escaping (Bool) -> Void) {
        switch permissionPolicy {
        case .grantAll: answer(true)
        case .denyAll: answer(false)
        case .ask:
            guard let profile = profileID(of: controller), let window = focusedWindow(for: profile) else { answer(false); return }
            let name = context.webExtension.displayName ?? "An extension"
            let profileName = store.profile(profile)?.name ?? ""
            let alert = UIAlertController(title: "\(name) wants access", message: "In your \(profileName) Profile:\n\(what)", preferredStyle: .alert)
            alert.addAction(UIAlertAction(title: "Don’t Allow", style: .cancel) { _ in answer(false) })
            alert.addAction(UIAlertAction(title: "Allow", style: .default) { _ in answer(true) })
            window.presentOnTop(alert)
        }
    }
}
