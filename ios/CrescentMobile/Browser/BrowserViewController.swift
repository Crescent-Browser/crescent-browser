import TipKit
import UIKit
import SwiftUI
import WebKit

/// The browser shell for one window: page area, bottom bar, tab switching and
/// the sidebar. UIKit owns gestures, insets and the web views; SwiftUI draws the
/// sidebar, start page and settings.
final class BrowserViewController: UIViewController {
    let environment: AppEnvironment
    let state: WindowState

    private let background = UIView()
    private let paneContainer = PaneContainerView()
    private let bottomBar = BottomBarView()
    private let progressLine = ProgressLineView()
    /// "No open tabs", in place of the page, when no tab is open (there is no empty new-tab page).
    private var noTabs: UIHostingController<NoTabsView>?
    /// What stands in for a page that did not load, or for a Snapshot's copy that cannot be shown.
    private var failurePage: UIHostingController<AnyView>?
    /// The bar above a Snapshot's copy ("Snapshot · site · date", Open Live Page) and the strip it stands in, which is no taller than nothing when
    /// no Snapshot is on screen. The page area starts under the strip.
    private var snapshotBar: UIHostingController<SnapshotBarView>?
    /// The Download button over a file shown by itself (a PDF…), and whether it is showing (it goes while the file is read downwards).
    private var fileBar: UIHostingController<FileBarView>?
    private var fileBarShown = true
    private let snapshotStrip = UIView()
    /// The band the page runs up into where the system keeps its clock and sensors in one top corner (see `TopBand`): its height, 0 where there is none, and the blur over it.
    private var topBand: CGFloat = 0
    private let topBlur = TopBandBlur()
    private var topBlurHeight: NSLayoutConstraint!
    private var paneTopBelowStrip: NSLayoutConstraint!
    private var paneTopAtEdge: NSLayoutConstraint!
    /// The page sheet on screen and the page it describes: it closes if another page comes up under it (an extension's action, a link).
    private weak var pageSheet: UIViewController?
    private var pageSheetNodeID: UUID?
    private var persistentSidebar: UIHostingController<SidebarView>?
    /// The sidebar sliding over the page in a medium window (see `SidebarDrawer`).
    private var drawer: SidebarDrawer?
    /// Where a tab carried out of the sidebar can be dropped on the page to split the window (wide windows), and what is drawn over the page while it is.
    private lazy var pageSplitTarget: PageSplitTarget = makePageSplitTarget()
    private var splitHint: SplitDropHint?
    /// The area above the bottom bar (all the way down when the controls stand in the side rail): what failure pages, "No open tabs" and the toasts sit in.
    private let aboveBar = UILayoutGuide()
    private var aboveBarToBar: NSLayoutConstraint!
    private var aboveBarToView: NSLayoutConstraint!
    private var barLeading: NSLayoutConstraint!
    private var barBottomSet: [NSLayoutConstraint] = []
    private var paneLeading: NSLayoutConstraint!
    private var paneTrailing: NSLayoutConstraint!
    private var sidebarLeading: NSLayoutConstraint?
    private var railSet: [NSLayoutConstraint] = []
    private var barSwipes: [UISwipeGestureRecognizer] = []
    /// The Pin-to card, while it is up (it stands where the turn of the window would leave it, so it closes then).
    private weak var pinCard: UIViewController?
    private var railTop: NSLayoutConstraint?
    private var railBottom: NSLayoutConstraint?
    private var railWidth: NSLayoutConstraint?
    /// How the window is laid out now: decided from its size (see `AdaptiveLayout`), re-read on every resize and fold.
    private(set) var layout = AdaptiveLayout(tier: .phone, rail: .none, short: false)
    private var observerToken: UUID?
    private weak var scrollSession: TabSession?
    private var lastAnnouncedNode: UUID?
    /// The tab switcher is on screen (its Private side decides what a new tab is until it goes).
    var switcherIsUp = false          // (the tests set it: a close lands differently while the switcher is up)

    /// Pages actually mounted in this window (never evicted, and the only ones it may show
    /// dialogs for). On a narrow screen a split shows only its focused pane.
    private(set) var mountedNodeIDs: [UUID] = []
    var visibleNodeIDs: [UUID] { mountedNodeIDs }

    /// The pages this window should be showing for its current selection.
    private func desiredNodeIDs() -> [UUID] {
        guard let id = state.activeNodeID, store.node(id)?.isPage == true else { return [] }
        return pagesShown(for: id)
    }

    /// The pages this window shows when `id` is the selection: its whole split where there is room for it, the page alone otherwise.
    private func pagesShown(for id: UUID) -> [UUID] {
        if let parent = store.node(id)?.parentID, store.node(parent)?.kind == .split, splitFits(store.panes(of: parent).count) {
            return store.panes(of: parent).map(\.id)
        }
        return [id]
    }

    private var store: TabStore { environment.store }
    private var engine: WebEngine { environment.engine }
    private var settings: AppSettings { environment.settings }
    private var snapshots: TabSnapshots { environment.snapshots }

    init(environment: AppEnvironment, state: WindowState) {
        self.environment = environment
        self.state = state
        super.init(nibName: nil, bundle: nil)
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    // MARK: Lifecycle

    override func viewDidLoad() {
        super.viewDidLoad()
        view.accessibilityIdentifier = "browserRoot"
        background.backgroundColor = TabSnapshots.pageGround
        background.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(background)
        paneContainer.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(paneContainer)
        topBlur.translatesAutoresizingMaskIntoConstraints = false
        topBlur.isHidden = true
        view.addSubview(topBlur)
        topBlurHeight = topBlur.heightAnchor.constraint(equalToConstant: 0)
        NSLayoutConstraint.activate([topBlur.topAnchor.constraint(equalTo: view.topAnchor), topBlur.leadingAnchor.constraint(equalTo: view.leadingAnchor),
                                     topBlur.trailingAnchor.constraint(equalTo: view.trailingAnchor), topBlurHeight])
        snapshotStrip.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(snapshotStrip)
        bottomBar.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(bottomBar)
        progressLine.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(progressLine)

        view.addLayoutGuide(aboveBar)
        barLeading = bottomBar.leadingAnchor.constraint(equalTo: view.leadingAnchor)
        barBottomSet = [barLeading, bottomBar.trailingAnchor.constraint(equalTo: view.trailingAnchor), bottomBar.bottomAnchor.constraint(equalTo: view.bottomAnchor)]
        aboveBarToBar = aboveBar.bottomAnchor.constraint(equalTo: bottomBar.topAnchor)
        aboveBarToView = aboveBar.bottomAnchor.constraint(equalTo: view.safeAreaLayoutGuide.bottomAnchor)
        NSLayoutConstraint.activate([
            background.topAnchor.constraint(equalTo: view.topAnchor), background.bottomAnchor.constraint(equalTo: view.bottomAnchor),
            background.leadingAnchor.constraint(equalTo: view.leadingAnchor), background.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            aboveBar.topAnchor.constraint(equalTo: view.topAnchor), aboveBar.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            aboveBar.trailingAnchor.constraint(equalTo: view.trailingAnchor), aboveBarToBar,
            progressLine.leadingAnchor.constraint(equalTo: paneContainer.leadingAnchor), progressLine.trailingAnchor.constraint(equalTo: paneContainer.trailingAnchor),
            progressLine.bottomAnchor.constraint(equalTo: aboveBar.bottomAnchor), progressLine.heightAnchor.constraint(equalToConstant: 2),
        ] + barBottomSet)
        // The strip for the Snapshot bar: as wide as the page area, at its top, as tall as the bar in it (nothing when there is none).
        let stripHeight = snapshotStrip.heightAnchor.constraint(equalToConstant: 0)
        stripHeight.priority = .defaultLow
        NSLayoutConstraint.activate([
            snapshotStrip.topAnchor.constraint(equalTo: view.safeAreaLayoutGuide.topAnchor),
            snapshotStrip.leadingAnchor.constraint(equalTo: paneContainer.leadingAnchor),
            snapshotStrip.trailingAnchor.constraint(equalTo: paneContainer.trailingAnchor),
            stripHeight,
        ])
        setUpPaneConstraints()
        configureBar()

        // Swipe the bar sideways to move between tabs (not on the side rail: a swipe on a strip 84 pt wide is a slip, and the buttons are there).
        for direction in [UISwipeGestureRecognizer.Direction.left, .right] {
            let swipe = UISwipeGestureRecognizer(target: self, action: #selector(swipedBar(_:)))
            swipe.direction = direction
            bottomBar.addGestureRecognizer(swipe)
            barSwipes.append(swipe)
        }
        let swipeUp = UISwipeGestureRecognizer(target: self, action: #selector(swipedUpOnBar))
        swipeUp.direction = .up
        bottomBar.addGestureRecognizer(swipeUp)
        barSwipes.append(swipeUp)

        #if DEBUG
        layoutBadge = LayoutBadge.install(in: view)
        #endif
        observerToken = engine.observe { [weak self] session, event in self?.handle(session, event) }
        registerForTraitChanges([UITraitHorizontalSizeClass.self]) { (controller: BrowserViewController, _) in
            controller.updateLayout()
        }
        if #available(iOS 27.1, *) {          // the folding phone's side column can come and go with the fold
            registerForTraitChanges(UITraitCollection.systemTraitsAffectingVerticalBarEdge) { (controller: BrowserViewController, _) in
                controller.updateLayout()
            }
        }
        environment.register(self)
        state.onLeavePrivate = { [weak self] in
            guard let self else { return }
            self.environment.windowLeftPrivate(self)          // Locked Private Browsing: leaving private browsing locks it
        }
        if #available(iOS 18.4, *) { environment.extensions?.windowOpened(self) }
        // A fresh install, a new window or a Space with nothing open shows "No open tabs": no empty tab is made.
        if state.startsFresh {
            state.activeNodeID = nil
        } else if state.activeNodeID.flatMap({ store.node($0) })?.isPage != true {
            state.activeNodeID = freePage(in: state.spaceID)
        }
        updateLayout()            // (after the page is chosen: a tier change shows the page again)
        showActive(animated: false)
        startObservingModel()
    }

    deinit {
        MainActor.assumeIsolated {
            if let token = observerToken { engine.removeObserver(token) }
            if #available(iOS 18.4, *) { environment.extensions?.windowClosed(self) }
            environment.unregister(self)
        }
    }

    override var preferredStatusBarStyle: UIStatusBarStyle { .default }

    /// Keeps Pin to a popover on a phone.
    private let keepPopover = KeepPopover()

    override func viewSafeAreaInsetsDidChange() {
        super.viewSafeAreaInsetsDidChange()
        updateViewportInsets()
    }

    #if DEBUG
    private var layoutBadge: LayoutBadge?

    /// The readout says how many windows the app has, and which tab each shows (a test of the New Window shortcut reads it: the window in front hides the others).
    func windowCountChanged(_ positions: [String]) {
        guard let layoutBadge else { return }
        layoutBadge.windowText = "windows \(positions.count) (several allowed: \(UIApplication.shared.supportsMultipleScenes ? "yes" : "no")) shown [\(positions.joined(separator: ", "))]"
        layoutBadge.update(in: view)
    }

    /// "2/5": the tab this window shows among the tabs of its side, 0 when it shows none.
    var tabPositionReadout: String {
        let isPrivate = state.activeNodeID.map { store.isPrivate($0) } ?? false
        let tabs = isPrivate ? store.privateTabs : store.phoneTabs()
        return "\(tabs.firstIndex { $0.id == state.activeNodeID }.map { $0 + 1 } ?? 0)/\(tabs.count)"
    }
    #endif

    override func viewDidLayoutSubviews() {
        super.viewDidLayoutSubviews()
        updateLayout()
        #if DEBUG
        layoutBadge?.layoutText = "tier \(layout.tier) rail \(layout.rail) short \(layout.short)"
        layoutBadge?.update(in: view)
        #endif
    }

    override func viewWillTransition(to size: CGSize, with coordinator: UIViewControllerTransitionCoordinator) {
        super.viewWillTransition(to: size, with: coordinator)
        // The Pin-to card was placed once, in the old window's coordinates (centred across it): turned or folded, it would stand off-centre, or partly off
        // the screen. It closes; the page sheet under it stays.
        // (only the card: a page's own alert or an extension's prompt may stand over the page sheet too, and a dismissal would leave the page waiting for its answer)
        if let card = pinCard, card.presentingViewController != nil, !card.isBeingDismissed, !PresentedDialogs.hold(card.presentedViewController) {
            card.dismiss(animated: false)
            highlightPageTile(nil)
        }
        coordinator.animate(alongsideTransition: { [weak self] _ in self?.updateLayout() })
    }

    // MARK: Layout

    /// The sidebar stands beside the page.
    private var isWide: Bool { layout.tier == .wide }

    private func setUpPaneConstraints() {
        paneLeading = paneContainer.leadingAnchor.constraint(equalTo: view.leadingAnchor)
        paneTrailing = paneContainer.trailingAnchor.constraint(equalTo: view.trailingAnchor)
        // (the page begins under the Snapshot bar; where there is a top band it begins at the screen's edge and its content starts below the band by an inset, see `applyBarInset`)
        paneTopBelowStrip = paneContainer.topAnchor.constraint(equalTo: snapshotStrip.bottomAnchor)
        paneTopAtEdge = paneContainer.topAnchor.constraint(equalTo: view.topAnchor)
        NSLayoutConstraint.activate([
            paneTopBelowStrip,
            paneContainer.bottomAnchor.constraint(equalTo: view.bottomAnchor),
            paneLeading, paneTrailing,
        ])
    }

    private func currentBarEdge() -> AdaptiveLayout.BarEdge { SideColumn.barEdge(of: traitCollection) }

    /// Reads the window's shape again; when it changed, rebuilds what depends on it. Called on every layout pass, so a resize, a rotation or a fold
    /// is followed whatever caused it.
    private func updateLayout() {
        guard view.bounds.width > 0 else { return }
        let next = AdaptiveLayout.make(size: view.bounds.size, barEdge: currentBarEdge())
        guard next != layout else { updateRailGeometry(); reconcileSplit(); return }
        let tierChanged = next.tier != layout.tier
        layout = next
        if !layout.hasDrawer { closeDrawer(animated: false) }
        installSidebarIfWide()
        applyChrome()
        if tierChanged {
            // "No open tabs" was built for the old shape (its Spaces button only exists where there is no sidebar)
            if noTabs != nil { showNoTabs(false); showNoTabs(true) }
            showActive(animated: false)
        } else {
            reconcileSplit()
        }
    }

    /// A split stands side by side, or as its focused pane alone, as the page area allows: a window can change width without changing shape (an iPad turned
    /// upright is still wide, with a page area too narrow for two panes).
    private func reconcileSplit() {
        guard !sidebarSliding, !mountedNodeIDs.isEmpty, Set(desiredNodeIDs()) != Set(mountedNodeIDs) else { return }
        showActive(animated: false)
    }

    /// Puts the controls where the layout says: along the bottom, or in the system's side column. (The bar's own constraints change first, then the
    /// browser's: the two sets are never both on, or the layout engine would have two heights to satisfy.)
    private func applyChrome() {
        NSLayoutConstraint.deactivate(railSet)
        railSet = []
        updateSidebarChrome()
        for swipe in barSwipes { swipe.isEnabled = !layout.hasRail }
        if layout.hasRail {
            bottomBar.setPlacement(.rail(towardsLeft: layout.rail == .trailing, groupAtBottom: true))      // (placed properly just below)
            NSLayoutConstraint.deactivate(barBottomSet)
            aboveBarToBar.isActive = false
            aboveBarToView.isActive = true
            let top = bottomBar.topAnchor.constraint(equalTo: view.topAnchor)
            let bottom = bottomBar.bottomAnchor.constraint(equalTo: view.bottomAnchor)
            let width = bottomBar.widthAnchor.constraint(equalToConstant: AdaptiveLayout.railWidth)
            let edge = layout.rail == .leading ? bottomBar.leadingAnchor.constraint(equalTo: view.leadingAnchor) : bottomBar.trailingAnchor.constraint(equalTo: view.trailingAnchor)
            railTop = top; railBottom = bottom; railWidth = width
            railSet = [top, bottom, width, edge]
            NSLayoutConstraint.activate(railSet)
        } else {
            railTop = nil; railBottom = nil; railWidth = nil
            bottomBar.setPlacement(.bottom)
            aboveBarToView.isActive = false
            aboveBarToBar.isActive = true
            NSLayoutConstraint.activate(barBottomSet)
        }
        barLeading.constant = layout.sidebarWidth
        updateRailGeometry()
    }

    /// Where the rail stands: the system's column on its edge, between the camera's reserved area (the clock and the Dynamic Island, at one end of the
    /// column) and the other end. The page takes the rest of the width. `layout.rail` is leading or trailing (the constraints are too, so a right-to-left
    /// layout mirrors them); `SideColumn` finds the column's physical side, width and free span.
    private func updateRailGeometry() {
        applyTopBand(layout.hasRail || layout.tier == .phone ? 0 : TopBand.measure(in: view))
        let railLeading = layout.rail == .leading
        var width: CGFloat = 0
        let measured = layout.hasRail ? SideColumn.measure(in: view, edge: layout.rail) : nil
        SideColumn.lastKnown = measured
        if layout.hasRail, let column = measured {
            width = column.width
            railTop?.constant = column.top
            railBottom?.constant = column.bottom - view.bounds.height
            railWidth?.constant = column.width
            bottomBar.setPlacement(.rail(towardsLeft: !column.onLeft, groupAtBottom: column.cameraAtTop))
        } else if !layout.hasRail {
            bottomBar.setPlacement(.bottom)
        }
        let leadingColumn = layout.hasRail && railLeading ? width : 0
        // (a column that is put away slides out past the edge, and the page and the bar take its place)
        sidebarLeading?.constant = leadingColumn - (sidebarShown ? 0 : layout.sidebarWidth)
        paneLeading.constant = leadingColumn + shownSidebarWidth
        paneTrailing.constant = layout.hasRail && !railLeading ? -width : 0
        barLeading.constant = shownSidebarWidth
        updateViewportInsets()
    }

    /// This window has put its column away. (Each window has its own: a second window starts as the last choice was, and changing one does not move the other. The
    /// choice is kept for the next start.)
    private lazy var sidebarAway = settings.sidebarHidden
    /// The column's slide is under way: a split that no longer (or now does) fit waits for its end, so that the panes do not grow out of nothing inside it.
    private var sidebarSliding = false
    /// The column beside the page is showing (a wide window, and not put away).
    private var sidebarShown: Bool { isWide && !sidebarAway }
    /// How much of the width the column takes.
    private var shownSidebarWidth: CGFloat { sidebarShown ? layout.sidebarWidth : 0 }

    /// Where the sidebar button stands: a medium window's (the drawer) along the bottom; a wide window's along the bottom while the column is put away (the way back is
    /// at the bottom left of the screen, where the column's own button was), and in the side rail whether the column is shown or not.
    private func updateSidebarChrome() {
        bottomBar.setSidebarButton(inBar: layout.hasDrawer || (isWide && !sidebarShown), inRail: isWide && layout.hasRail,
                                   columnShown: isWide ? sidebarShown : nil)
    }

    /// Puts the column away, or brings it back (the sidebar button, ⌘⇧L, the column's own button).
    func toggleSidebar() {
        guard isWide else { toggleDrawer(); return }
        sidebarAway.toggle()
        settings.sidebarHidden = sidebarAway
        persistentSidebar?.view.isHidden = false                       // (shown while it slides)
        sidebarSliding = true
        updateSidebarChrome()
        updateRailGeometry()
        let finish = { [weak self] in
            guard let self else { return }
            self.sidebarSliding = false
            self.persistentSidebar?.view.isHidden = !self.sidebarShown
            self.persistentSidebar?.view.accessibilityElementsHidden = !self.sidebarShown
            self.reconcileSplit()
        }
        if view.window != nil, !UIAccessibility.isReduceMotionEnabled {
            UIView.animate(withDuration: 0.28, delay: 0, options: [.curveEaseInOut, .allowUserInteraction]) { self.view.layoutIfNeeded() } completion: { _ in finish() }
        } else {
            view.layoutIfNeeded()
            finish()
        }
        UIAccessibility.post(notification: .layoutChanged, argument: nil)
    }

    /// A split shows side by side only where every pane keeps a useful width; narrower, the focused pane stands alone.
    private func splitFits(_ paneCount: Int) -> Bool {
        isWide && AdaptiveLayout.splitFits(paneCount: paneCount, pageWidth: view.bounds.width - paneLeading.constant + paneTrailing.constant)
    }

    /// iPad and large windows keep the sidebar open beside the page.
    private func installSidebarIfWide() {
        if isWide, persistentSidebar == nil {
            let host = UIHostingController(rootView: SidebarView(environment: environment, state: state,
                                                                  onSelect: { [weak self] in self?.select($0) },
                                                                  onNewTab: { [weak self] in self?.startNewTab() },
                                                                  onOpenSettings: { [weak self] in self?.presentSettings() },
                                                                  onSpaceChanged: { [weak self] in self?.spaceChanged() },
                                                                  dismiss: nil,
                                                                  onOpenLive: { [weak self] id in self?.openLivePage(of: id) },
                                                                  pageSplit: pageSplitTarget,
                                                                  onHide: { [weak self] in self?.toggleSidebar() },
                                                                  edgeToEdge: true,
                                                                  onChooseSnooze: { [weak self] in self?.chooseSidebarSnooze($0) }))
            addChild(host)
            host.view.translatesAutoresizingMaskIntoConstraints = false
            view.insertSubview(host.view, aboveSubview: background)
            let leading = host.view.leadingAnchor.constraint(equalTo: view.leadingAnchor)
            sidebarLeading = leading
            NSLayoutConstraint.activate([
                host.view.topAnchor.constraint(equalTo: view.topAnchor), host.view.bottomAnchor.constraint(equalTo: view.bottomAnchor),
                leading, host.view.widthAnchor.constraint(equalToConstant: AdaptiveLayout.sidebarWidth),
            ])
            host.didMove(toParent: self)
            persistentSidebar = host
            host.view.isHidden = !sidebarShown
            host.view.accessibilityElementsHidden = !sidebarShown
        } else if !isWide, let host = persistentSidebar {
            host.willMove(toParent: nil)
            host.view.removeFromSuperview()
            host.removeFromParent()
            persistentSidebar = nil
            sidebarLeading = nil
        }
    }

    // MARK: Dropping a tab on the page

    private func makePageSplitTarget() -> PageSplitTarget {
        let target = PageSplitTarget()
        target.frame = { [weak self] in
            guard let self, self.isWide, self.view.window != nil else { return .zero }
            return self.paneContainer.convert(self.paneContainer.bounds, to: nil)
        }
        target.current = { [weak self] in self?.state.activeNodeID }
        // (a split shows its panes side by side where each keeps a useful width; narrower, the focused pane alone: a drop that would not show a split is not offered)
        target.fits = { [weak self] count in self?.splitFits(count) ?? false }
        target.show = { [weak self] side, title, point in self?.showSplitHint(side: side, title: title, at: point) }
        return target
    }

    /// The carried tab over the page, and the half of the page it would take.
    private func showSplitHint(side: PageSide?, title: String?, at point: CGPoint) {
        guard let title else { splitHint?.removeFromSuperview(); splitHint = nil; return }
        let hint: SplitDropHint
        if let existing = splitHint { hint = existing } else {
            hint = SplitDropHint()
            view.addSubview(hint)
            splitHint = hint
        }
        hint.frame = view.bounds
        let page = paneContainer.convert(paneContainer.bounds, to: view)
        hint.update(title: title, side: side, page: page, finger: view.convert(point, from: nil))
    }

    // MARK: The sidebar drawer

    /// The sidebar is on screen as a drawer.
    var drawerIsOpen: Bool { drawer?.isOpen == true }

    /// Opens the drawer, or closes it (the sidebar button, ⌘⇧L).
    func toggleDrawer() {
        if drawerIsOpen { closeDrawer() } else { openDrawer() }
    }

    /// Slides the Spaces sidebar over the page. Only in a window that has it as a drawer; a sheet or the tab switcher on top is asked first to go (the
    /// sidebar button is under them and the shortcut should not stack a drawer behind a sheet).
    func openDrawer() {
        guard layout.hasDrawer, !drawerIsOpen, presentedViewController == nil else { return }
        let drawer = SidebarDrawer(parent: self)
        drawer.onClosed = { [weak self] closed in if self?.drawer === closed { self?.drawer = nil } }
        self.drawer = drawer
        drawer.open { [weak drawer] close in
            SidebarView(environment: environment, state: state,
                        onSelect: { [weak self] in self?.select($0); drawer?.close() },
                        onNewTab: { [weak self] in drawer?.close(); self?.startNewTab() },
                        onOpenSettings: { [weak self] in drawer?.close(); self?.presentSettings() },
                        onSpaceChanged: { [weak self] in self?.spaceChanged() },
                        dismiss: close,
                        onOpenLive: { [weak self] id in drawer?.close(); self?.openLivePage(of: id) },
                        onChooseSnooze: { [weak self] in self?.chooseSidebarSnooze($0) })
        }
    }

    func closeDrawer(animated: Bool = true) {
        drawer?.close(animated: animated)
    }

    /// The page runs up to the top edge of the screen (or stops at the Snapshot bar's foot again), and what it shows begins below the band by an inset.
    private func applyTopBand(_ band: CGFloat) {
        guard band != topBand else { return }
        topBand = band
        if band > 0 { paneTopBelowStrip.isActive = false; paneTopAtEdge.isActive = true } else { paneTopAtEdge.isActive = false; paneTopBelowStrip.isActive = true }
        topBlurHeight.constant = band
        topBlur.isHidden = band == 0
        view.setNeedsLayout()
    }

    /// How far down from the top of the page's own area its content begins: the band (and the Snapshot bar under it, if there is one) while the page runs up to the edge.
    private var pageTopInset: CGFloat { topBand > 0 ? max(topBand, snapshotStrip.frame.maxY) : 0 }

    private func updateViewportInsets() {
        let bottomInset = view.safeAreaInsets.bottom
        // (no bar along the bottom when the controls stand in the side rail)
        let low = layout.hasRail ? 0 : BottomBarView.collapsedHeight, high = layout.hasRail ? 0 : BottomBarView.expandedHeight
        // every page on screen, not only the focused one: the panes of a split share the page area, and CSS viewport units must mean the same in each
        for id in visibleNodeIDs {
            engine.existingSession(for: id)?.webView.setMinimumViewportInset(UIEdgeInsets(top: pageTopInset, left: 0, bottom: low + bottomInset, right: 0),
                                                                             maximumViewportInset: UIEdgeInsets(top: pageTopInset, left: 0, bottom: high + bottomInset, right: 0))
        }
        applyBarInset()
    }

    /// Keeps the page scrollable clear of the bar as it grows and shrinks.
    private func applyBarInset() {
        let inset = bottomBar.contentHeight + view.safeAreaInsets.bottom
        for id in visibleNodeIDs {
            guard let scroll = engine.existingSession(for: id)?.webView.scrollView else { continue }
            scroll.contentInset.bottom = inset
            scroll.verticalScrollIndicatorInsets.bottom = inset
            // (the page's content begins below the band and scrolls up under it; where the inset changes, what is on screen stays where it is)
            let top = pageTopInset, moved = top - scroll.contentInset.top
            if moved != 0 {
                scroll.contentInset.top = top
                scroll.verticalScrollIndicatorInsets.top = top
                scroll.contentOffset.y -= moved
            }
        }
    }

    // MARK: Showing pages

    private var activeSession: TabSession? {
        state.activeNodeID.flatMap { engine.existingSession(for: $0) }
    }

    /// The most recently used page of a Space that no window is showing.
    private func freePage(in spaceID: UUID) -> UUID? {
        let taken = environment.shownNodeIDs.subtracting(visibleNodeIDs)
        return store.orderedPages(in: spaceID).filter { !taken.contains($0.id) }.max { $0.lastActiveAt < $1.lastActiveAt }?.id
    }

    /// Another window is taking pages this one shows. Move to a page nobody has (or a new
    /// tab), and do not claim anything back: the taker is mid-switch, and claiming would
    /// bounce the pages between windows.
    func yield(_ claimed: Set<UUID>) {
        guard !Set(mountedNodeIDs).isDisjoint(with: claimed) else { return }
        let unavailable = environment.shownNodeIDs.union(claimed)
        state.activeNodeID = store.orderedPages(in: state.spaceID).first { !unavailable.contains($0.id) }?.id
        showActive(animated: false, claiming: false)
    }

    /// Brings the active node on screen, building its session if needed.
    func showActive(animated: Bool, claiming: Bool = true) {
        guard let id = state.activeNodeID, let node = store.node(id), node.isPage else {
            state.activeNodeID = nil
            if !switcherIsUp { state.isPrivate = false }
            lastAnnouncedNode = nil                      // the next page shown is announced to extensions again
            // a page sheet open for a page that is gone (closed by the page itself, another window or an extension) closes too
            if let sheet = pageSheet, sheet.presentingViewController != nil, !sheet.isBeingDismissed { sheet.dismiss(animated: true) }
            mountedNodeIDs = []
            paneContainer.show(webViews: [], ratios: [], focusIndex: 0, onFocus: { _ in })
            attachScrollTracking(to: nil)
            showNoTabs(true)
            updateFailurePage()
            refreshBar()
            return
        }
        store.touch(id)
        store.lastSpaceID = state.spaceID
        // (a private tab is never announced to the extensions: they do not run in it, and must not learn it is there)
        if !store.isPrivate(id) {
            if #available(iOS 18.4, *), lastAnnouncedNode != id {
                environment.extensions?.tabActivated(id, previous: lastAnnouncedNode, in: self)
            }
            lastAnnouncedNode = id
        }
        // 4: the window is in private browsing exactly when the page on screen is private (however it got there: another Space chosen, another window
        // taking the page, a page that went); not while the switcher is up, whose Private side the person may have chosen
        if !switcherIsUp { state.isPrivate = store.isPrivate(id) }
        // A page is shown in one window at a time: ask any window that has these to move on.
        let wanted = desiredNodeIDs()
        if claiming {
            let claimed = Set(wanted)
            for other in environment.windowsShowing(claimed, other: self) { other.yield(claimed) }
        }
        var sessions: [TabSession] = []
        var ratios: [Double] = []
        var focus = 0
        if let parent = node.parentID, let split = store.node(parent), split.kind == .split, splitFits(store.panes(of: split.id).count) {
            let panes = store.panes(of: split.id)
            sessions = panes.compactMap { engine.session(for: $0.id) }
            ratios = split.splitRatios.count == sessions.count ? split.splitRatios : Array(repeating: 1.0 / Double(max(sessions.count, 1)), count: sessions.count)
            focus = panes.firstIndex { $0.id == id } ?? 0
        } else if let session = engine.session(for: id) {
            sessions = [session]
            ratios = [1]
        }
        for session in sessions { session.webView.scrollView.contentInsetAdjustmentBehavior = .never }
        mountedNodeIDs = sessions.map(\.nodeID)
        paneContainer.show(webViews: sessions.map(\.webView), ratios: ratios, focusIndex: focus,
                           onFocus: { [weak self] index in self?.focusPane(index) })
        attachScrollTracking(to: engine.existingSession(for: id))
        showNoTabs(false)
        updateFailurePage()
        if let sheet = pageSheet, sheet.presentingViewController != nil, !sheet.isBeingDismissed, pageSheetNodeID != state.activeNodeID {
            sheet.dismiss(animated: true)
        }
        updateViewportInsets()
        refreshBar()
    }

    /// The Snapshot bar above a Snapshot's copy while one is on screen.
    private func updateSnapshotBar() {
        guard let id = state.activeNodeID, let node = store.node(id), node.isPage, let capture = node.capture else {
            guard let host = snapshotBar else { return }
            host.willMove(toParent: nil)
            host.view.removeFromSuperview()
            host.removeFromParent()
            snapshotBar = nil
            return
        }
        // A snapshot only this phone has says so: where it waits to be copied, why it cannot be (the computer's room is full), or that nothing keeps it elsewhere.
        var note: String?
        if !capture.isOnHub {
            let onCloud = environment.sync.isHosted
            switch environment.snapshotUploader?.waitingStatus(of: node) {
            case .storageFull?: note = onCloud ? "Your Crescent Cloud storage is full. This snapshot stays on this iPhone."
                : "Your computer’s snapshot storage is full. This snapshot stays on this iPhone."
            case .failed?: note = "This snapshot couldn’t be copied to \(onCloud ? "Crescent Cloud" : "your computer")."
            case .waiting?: note = "Waiting to copy to \(onCloud ? "Crescent Cloud" : "your computer")"
            case nil: note = environment.sync.state == .unpaired ? "Saved on this iPhone." : nil
            }
        }
        let bar = SnapshotBarView(site: capture.site, date: capture.capturedAt, note: note, onOpenLive: { [weak self] in self?.openLivePage(of: id) })
        if let snapshotBar {
            snapshotBar.rootView = bar
            return
        }
        let host = UIHostingController(rootView: bar)
        host.sizingOptions = .intrinsicContentSize
        host.view.backgroundColor = .clear
        addChild(host)
        host.view.translatesAutoresizingMaskIntoConstraints = false
        snapshotStrip.addSubview(host.view)
        NSLayoutConstraint.activate([
            host.view.topAnchor.constraint(equalTo: snapshotStrip.topAnchor), host.view.bottomAnchor.constraint(equalTo: snapshotStrip.bottomAnchor),
            host.view.leadingAnchor.constraint(equalTo: snapshotStrip.leadingAnchor), host.view.trailingAnchor.constraint(equalTo: snapshotStrip.trailingAnchor),
        ])
        host.didMove(toParent: self)
        snapshotBar = host
    }

    /// The Download button over a file the web view shows by itself, while one is on screen (one pane). It floats at the top right and goes away while the file is read downwards.
    private func updateFileBar() {
        var file: FilePage?
        if let id = state.activeNodeID, mountedNodeIDs == [id], snapshotBar == nil, let session = engine.existingSession(for: id) { file = session.filePage }
        guard let file else {
            fileBarShown = true
            guard let host = fileBar else { return }
            host.willMove(toParent: nil)
            host.view.removeFromSuperview()
            host.removeFromParent()
            fileBar = nil
            return
        }
        let bar = FileBarView(file: file, isShown: fileBarShown, onDownload: { [weak self] in self?.downloadFileOnScreen() })
        if let fileBar {
            fileBar.rootView = bar
            return
        }
        let host = UIHostingController(rootView: bar)
        host.sizingOptions = .intrinsicContentSize
        host.view.backgroundColor = .clear
        addChild(host)
        host.view.translatesAutoresizingMaskIntoConstraints = false
        view.insertSubview(host.view, belowSubview: bottomBar)
        NSLayoutConstraint.activate([
            host.view.topAnchor.constraint(equalTo: view.safeAreaLayoutGuide.topAnchor, constant: 8),
            host.view.trailingAnchor.constraint(equalTo: paneContainer.trailingAnchor, constant: -12),
        ])
        host.didMove(toParent: self)
        fileBar = host
    }

    /// Saves the file on screen (the bar's Download, and the page sheet's).
    func downloadFileOnScreen() {
        activeSession?.downloadFile()
    }

    /// The words under a Snapshot's bar may have changed (its file went up, or could not).
    func snapshotStatusChanged() { updateSnapshotBar() }

    /// Opens the page a Snapshot was taken from, in a new tab (the Snapshot stays as it is).
    func openLivePage(of nodeID: UUID) {
        guard let node = store.node(nodeID), let url = node.savedURL ?? node.url, ["http", "https"].contains(url.scheme?.lowercased() ?? "") else { return }
        newTab(url: url)
    }

    /// A page that did not load is replaced by an explanation and a Try Again button (not for panes in a split: they share the screen). A
    /// Snapshot whose copy cannot be shown is replaced by what happened and what to do. Neither is ever a blank page.
    private func updateFailurePage() {
        updateSnapshotBar()
        updateFileBar()
        var content: AnyView?
        if let id = state.activeNodeID, mountedNodeIDs == [id], let session = engine.existingSession(for: id) {
            if session.isSnapshot, session.snapshotState != .shown {
                content = AnyView(SnapshotNoticeView(state: session.snapshotState, lastReached: engine.snapshotWorld.lastReached,
                                                     onCloud: engine.snapshotWorld.onCrescentCloud,
                                                     onAction: { [weak self] action in self?.perform(action, forSnapshot: id) },
                                                     onOpenLive: { [weak self] in self?.openLivePage(of: id) },
                                                     onDelete: { [weak self] in self?.deleteSnapshotTab(id) }))
            } else if let failure = session.failure {
                content = AnyView(LoadFailureView(failure: failure, retry: { [weak self, weak session] in
                    session?.retryFailedLoad()
                    self?.updateFailurePage()
                }))
            }
        }
        guard let content else {
            failurePage?.willMove(toParent: nil)
            failurePage?.view.removeFromSuperview()
            failurePage?.removeFromParent()
            failurePage = nil
            return
        }
        if let failurePage {
            failurePage.rootView = content
            return
        }
        let host = UIHostingController(rootView: content)
        host.view.backgroundColor = .clear
        addChild(host)
        host.view.translatesAutoresizingMaskIntoConstraints = false
        view.insertSubview(host.view, belowSubview: bottomBar)
        NSLayoutConstraint.activate([
            host.view.topAnchor.constraint(equalTo: paneContainer.topAnchor), host.view.bottomAnchor.constraint(equalTo: aboveBar.bottomAnchor),
            host.view.leadingAnchor.constraint(equalTo: paneContainer.leadingAnchor), host.view.trailingAnchor.constraint(equalTo: paneContainer.trailingAnchor),
        ])
        host.didMove(toParent: self)
        failurePage = host
    }

    /// What a button in a Snapshot tab's notice does.
    private func perform(_ action: SnapshotAction, forSnapshot id: UUID) {
        switch action {
        case .retry: engine.retrySnapshot(id)
        case .cancel: engine.cancelSnapshotLoad(id)
        case .openSettings: if let url = URL(string: UIApplication.openSettingsURLString) { UIApplication.shared.open(url) }
        case .update: UIApplication.shared.open(SettingsView.website)
        case .pairAgain: presentSettings()
        }
    }

    /// Deletes a Snapshot tab and its copy ("Delete Snapshot" where the copy cannot be shown).
    private func deleteSnapshotTab(_ id: UUID) {
        guard store.node(id)?.capture != nil else { return }
        closeTab(id, deleting: true)
    }

    /// The network is back: pages this window shows that failed because of it are loaded again.
    func networkRestored() {
        var retried = false
        for id in visibleNodeIDs { retried = engine.existingSession(for: id)?.retryFailedLoad(connectivityOnly: true) == true || retried }
        if retried { updateFailurePage() }
    }

    private func showNoTabs(_ shown: Bool) {
        guard shown else {
            noTabs?.willMove(toParent: nil)
            noTabs?.view.removeFromSuperview()
            noTabs?.removeFromParent()
            noTabs = nil
            return
        }
        guard noTabs == nil else { return }
        // on an iPad the Spaces are already in the column beside it: no Spaces button there
        let host = UIHostingController(rootView: NoTabsView(onNewTab: { [weak self] in self?.startNewTab() },
                                                            onSpaces: isWide ? nil : { [weak self] in self?.presentSpaces(nil) }))
        host.view.backgroundColor = .clear
        addChild(host)
        host.view.translatesAutoresizingMaskIntoConstraints = false
        view.insertSubview(host.view, belowSubview: bottomBar)
        NSLayoutConstraint.activate([
            host.view.topAnchor.constraint(equalTo: view.topAnchor), host.view.bottomAnchor.constraint(equalTo: aboveBar.bottomAnchor),
            host.view.leadingAnchor.constraint(equalTo: paneContainer.leadingAnchor), host.view.trailingAnchor.constraint(equalTo: paneContainer.trailingAnchor),
        ])
        host.didMove(toParent: self)
        noTabs = host
    }

    private func focusPane(_ index: Int) {
        guard let id = state.activeNodeID, let parent = store.node(id)?.parentID else { return }
        let panes = store.panes(of: parent)
        guard panes.indices.contains(index) else { return }
        state.activeNodeID = panes[index].id
        store.focus(panes[index].id)
        attachScrollTracking(to: engine.existingSession(for: panes[index].id))
        refreshBar()
    }

    private func refreshBar() {
        let session = activeSession
        let node = state.activeNodeID.flatMap(store.node)
        let theme = SpaceTheme.theme(store.space(state.spaceID)?.themeID ?? "aurora")
        let isPrivate = node.map { store.isPrivate($0.id) } ?? false
        let tabs = isPrivate ? store.privateTabs : store.phoneTabs()
        bottomBar.update(url: session?.url ?? node?.url, tabCount: tabs.count, hasPage: node != nil)
        #if DEBUG
        layoutBadge?.tabText = "tab \(tabs.firstIndex { $0.id == state.activeNodeID }.map { $0 + 1 } ?? 0)/\(tabs.count)"
        if let layoutBadge { layoutBadge.update(in: view) }
        #endif
        bottomBar.setPrivate(isPrivate)
        // The Space of the page on screen colours the bar and is its button (the sidebar button's icon in a window with a sidebar). Not for a private tab, nor for the phone's own Space.
        bottomBar.setSpace(store.markedSpace(for: node, isPrivate: isPrivate), standaloneButton: !isWide)
        bottomBar.setPreviews(Self.tabsBehind(state.activeNodeID, among: tabs).map { snapshots.image(for: $0.id) })
        progressLine.set(progress: session?.isLoading == true ? session?.progress ?? 0 : 1, theme: theme)
    }

    private func configureBar() {
        bottomBar.onTabs = { [weak self] in self?.presentTabSwitcher() }
        bottomBar.onSpace = { [weak self] in self?.openSpaceOfPage() }
        bottomBar.onNewTab = { [weak self] in self?.startNewTab() }
        bottomBar.onPasteAndGo = { [weak self] in self?.pasteAndGo() }
        bottomBar.onNewPrivateTab = { [weak self] in self?.startNewPrivateTab() }
        bottomBar.onNewOrdinaryTab = { [weak self] in self?.presentSearch(.newTab) }
        bottomBar.onPageMenu = { [weak self] in self?.presentPageActions() }
        bottomBar.onSidebar = { [weak self] in self?.toggleSidebar() }
        bottomBar.onExpand = { [weak self] in self?.expandBar() }
        // A tap shows the phone's tabs; the Spaces are a hold on the switcher's desktop button (where the Spaces tip teaches it).
    }

    // MARK: Model and session events

    private func startObservingModel() {
        // Re-evaluate whenever the model changes (revision is observable).
        withObservationTracking {
            _ = store.revision
        } onChange: { [weak self] in
            Task { @MainActor in
                guard let self else { return }
                self.modelChanged()
                self.startObservingModel()
            }
        }
    }

    private func modelChanged() {
        // 1. The Space this window shows may be gone (deleted here or in another window).
        if store.space(state.spaceID) == nil {
            state.spaceID = store.lastSpaceID.flatMap(store.space)?.id ?? store.spaces[0].id
            state.activeNodeID = freePage(in: state.spaceID)
            showActive(animated: false)
            return
        }
        // 2. The active page may have been closed by another window or by sync: land on another.
        if let id = state.activeNodeID, store.node(id)?.isPage != true {
            state.activeNodeID = neighbour(after: id) ?? freePage(in: state.spaceID)
            if let node = state.activeNodeID.flatMap(store.node) { adoptSpace(of: node) }
            showActive(animated: false)
            return
        }
        // 2b. The active pin was snoozed (Remind me in the sidebar, or on another device): it sleeps, and the window moves on as Pin to does.
        if let id = state.activeNodeID, let node = store.node(id), store.isAsleep(node) {
            engine.discard(id, keepState: true)
            state.activeNodeID = store.phoneTabs().last?.id ?? freePage(in: state.spaceID)
            if let landed = state.activeNodeID.flatMap(store.node) { adoptSpace(of: landed) }
            showActive(animated: false)
            return
        }
        // A page that is still here but in another Space (the phone's tabs are one list across Spaces; the desktop may have moved a pin;
        // a page left the Favorites): the window follows it rather than leaving it.
        if let node = state.activeNodeID.flatMap(store.node), !isInWindowsSpace(node) {
            adoptSpace(of: node)          // and on to 3: in another Profile the page is rebuilt with that Profile's site data
        }
        // 3. Panes joined or split apart, or a page was rebuilt (moved to another Profile).
        let sessionMissing = state.activeNodeID.map { engine.existingSession(for: $0) == nil } ?? false
        if desiredNodeIDs() != mountedNodeIDs || sessionMissing {
            showActive(animated: false)
        } else {
            refreshBar()
            updateSnapshotBar()         // (a snapshot's file went up: "Waiting to copy" goes)
        }
    }

    private func handle(_ session: TabSession, _ event: TabSession.Event) {
        switch event {
        case .state:
            if session.nodeID == state.activeNodeID {
                refreshBar()
                updateFailurePage()
            }
        case .present(let controller):
            if visibleNodeIDs.contains(session.nodeID) { presentOnTop(controller) }
        case .openExternal(let url):
            // Every window hears every event; only the one showing the page opens the link.
            if visibleNodeIDs.contains(session.nodeID) { UIApplication.shared.open(url) }
        case .openLink(let url):
            // a link in a Snapshot's copy, or Open in New Tab from a link held: the page opens in a new tab (a private one from a private tab)
            if visibleNodeIDs.contains(session.nodeID) {
                let isPrivate = store.isPrivate(session.nodeID)
                newTab(url: url, isPrivate: isPrivate, profileID: isPrivate ? store.node(session.nodeID)?.profileID : nil)          // (a private tab is in a Profile, not a Space)
            }
        case .closeRequested:
            closeTab(session.nodeID)
        case .didOpenChild(let child):
            if session.nodeID == state.activeNodeID { select(child) }
        case .finishedNavigation:
            if session.nodeID == state.activeNodeID { refreshBar(); updateFailurePage() }
        case .createChild:
            break  // handled by the engine
        }
    }

    private weak var privateAddressHost: UIViewController?

    var hasPrivateAddressDraft: Bool {
        guard let host = privateAddressHost else { return false }
        return host.viewIfLoaded?.isHidden != true
    }

    func discardPrivateAddressDraft() {
        guard let host = privateAddressHost else { return }
        host.view.endEditing(true)
        host.view.isHidden = true
        if host.presentingViewController != nil { host.dismiss(animated: false) }
    }

    /// Presents over whatever is on top. A sheet that is still closing (the person tapped again during its animation) is waited for: UIKit
    /// drops a presentation made during a dismissal.
    func presentOnTop(_ controller: UIViewController) {
        if privateAddressHost === controller, !hasPrivateAddressDraft { return }
        var top: UIViewController = self
        while let presented = top.presentedViewController {
            if presented.isBeingDismissed {
                if let coordinator = presented.transitionCoordinator {
                    coordinator.animate(alongsideTransition: nil) { [weak self] _ in self?.presentOnTop(controller) }
                } else {
                    DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { [weak self] in self?.presentOnTop(controller) }
                }
                return
            }
            top = presented
        }
        top.present(controller, animated: true)
    }

    private var topPresenter: UIViewController {
        var top: UIViewController = self
        while let presented = top.presentedViewController, !presented.isBeingDismissed { top = presented }
        return top
    }

    // MARK: Actions

    func select(_ nodeID: UUID) {
        guard let node = store.node(nodeID), node.isPage else { return }
        adoptSpace(of: node)
        if node.snoozeUntil != nil { store.setSnooze(nodeID, until: nil) }     // opening a snoozed or due pin wakes it (as on the desktop)
        if let leaving = state.activeNodeID, leaving != nodeID, store.node(leaving)?.isPage == true,
           let session = engine.existingSession(for: leaving) {
            snapshots.capture(session) { [weak self] in self?.refreshBar() }     // its card in the switcher, and in the tabs button (a tab's, or an open pin's)
        }
        state.activeNodeID = nodeID
        state.isPrivate = store.isPrivate(nodeID)
        // (a pane chosen from a list, not tapped in the page: the split's focus follows, as a tap on the pane would make it. The switcher's one card for the split, and the
        // tab shortcuts, are for the focused pane: left on the other, a card would close the page that is not on screen.)
        if let parent = node.parentID, let split = store.node(parent), split.kind == .split, split.focusedChild != nodeID { store.focus(nodeID) }
        // Everything over the page goes: the switcher, and a search or Spaces sheet over it. (`dismiss` on the switcher itself would close
        // only the sheet it presented.)
        if presentedViewController != nil { dismiss(animated: true) }
        engine.existingSession(for: nodeID)?.retryFailedLoad()     // choosing a tab that did not load asks for it again
        showActive(animated: true)
    }

    @discardableResult
    func newTab(url: URL? = nil, isPrivate: Bool? = nil, profileID: UUID? = nil, spaceID: UUID? = nil) -> UUID? {
        // (in private browsing a new tab is private too, in the Profile of the window's Space, or of the page it was opened from)
        let makePrivate = isPrivate ?? state.isPrivate
        let made = makePrivate ? (profileID ?? store.space(state.spaceID)?.profileID).flatMap { store.addPrivateTab(url: url, profileID: $0) } : store.addTab(url: url, in: spaceID ?? state.spaceID)
        guard let node = made else { return nil }
        if let space = node.spaceID { state.spaceID = space }
        // the tab left behind gets its picture, for its card and for the tabs button (as when another tab is chosen)
        if let leaving = state.activeNodeID, store.node(leaving)?.isPage == true, let session = engine.existingSession(for: leaving) {
            snapshots.capture(session) { [weak self] in self?.refreshBar() }
        }
        state.activeNodeID = node.id
        state.isPrivate = makePrivate
        showActive(animated: true)
        let openSearch = { [weak self] in
            if url == nil, self?.settings.autoOpenKeyboard == true { self?.presentSearch(.edit) }
        }
        // The first private tab made (while the lock has not been offered): the offer, once, over it. (A tab made empty would open its search after the answer.)
        if makePrivate { offerPrivateLock(then: openSearch) } else { openSearch() }
        return node.id
    }

    /// The page on screen gets its picture for its card (the app is leaving the screen: a page that was never left would have none when the app opens again).
    func captureVisibleTab() {
        guard let session = activeSession, store.node(session.nodeID)?.isPage == true else { return }
        snapshots.capture(session)
    }

    /// The bar's +: the search sheet, and a tab only once there is somewhere to go (as on Arc, nothing is opened for a search the person
    /// abandons).
    func startNewTab() { presentSearch(state.isPrivate ? .newPrivateTab : .newTab) }

    /// A new private tab (⇧⌘N, and + in the switcher's Private side). With Locked Private Browsing closed the person unlocks first. (The lock is offered when the tab
    /// is made, in `newTab`: not for a search sheet that is abandoned, and not for a look at the empty Private side.)
    func startNewPrivateTab() {
        whenPrivateIsOpen { [weak self] in self?.presentSearch(.newPrivateTab) }
    }

    /// Runs `action` once the private tabs may be used: at once, or when the person has unlocked them (backing out of Face ID does nothing).
    private func whenPrivateIsOpen(_ action: @escaping () -> Void) {
        let lock = environment.privateLock
        guard lock.isLocked else { action(); return }
        Task { if await lock.unlock() { action() } }
    }

    /// The first private tab made on a phone that can ask for Face ID or the passcode: the offer to lock private browsing (`PrivateLock.shouldOffer`), shown once, over
    /// whatever is on screen. `next` runs when it is answered (at once if there is nothing to offer).
    func offerPrivateLock(then next: @escaping () -> Void = {}) {
        let lock = environment.privateLock
        guard lock.shouldOffer else { next(); return }
        // Not on screen yet (a link opened the app on a private window): a sheet presented now would be dropped, and the one chance used up. The next private tab asks.
        guard viewIfLoaded?.window != nil else { next(); return }
        lock.offerShown()
        let box = PresentedBox()
        let host = UIHostingController(rootView: PrivateLockOfferView(lock: lock) { box.controller?.dismiss(animated: true) { next() } })
        box.controller = host
        host.modalPresentationStyle = .pageSheet
        host.isModalInPresentation = true          // answered, not swiped away: "Not Now" is the way out
        host.overrideUserInterfaceStyle = .dark
        host.view.backgroundColor = UIColor(Prism.void2)
        if let sheetController = host.sheetPresentationController {
            sheetController.detents = [.custom(identifier: .init("privateLockOffer")) { _ in 420 }, .large()]
            sheetController.preferredCornerRadius = 34
            sheetController.prefersGrabberVisible = false
        }
        presentOnTop(host)
    }

    /// "Leave Private Browsing" on the lock screen: back to the phone tab used last (or "No open tabs"), everything that was over the page closed.
    func leavePrivateBrowsing() {
        closeDrawer(animated: false)
        presentedViewController?.dismiss(animated: false)
        switcherIsUp = false
        state.activeNodeID = Self.tabToReturnTo(afterClosing: state.activeNodeID ?? UUID(), in: store, excluding: shownElsewhere)
        if let landed = state.activeNodeID.flatMap(store.node) { adoptSpace(of: landed) }
        state.isPrivate = false
        showActive(animated: true)
    }

    /// The bar's + held, Paste and Go: what is on the clipboard opens in a new tab (as the search sheet would take it: an address, or a search for the
    /// words), a private one in private browsing. With nothing usable on it the search sheet opens instead.
    func pasteAndGo() {
        let board = UIPasteboard.general
        let text = (board.hasURLs ? board.url?.absoluteString : board.string)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""          // (one read: iOS asks once)
        let intent = AddressIntent.classify(text)
        guard let url = URLResolver.resolve(text, searchEngine: settings.searchEngine) else { startNewTab(); return }
        if intent.kind == .search, let terms = intent.target, !state.isPrivate, let space = store.space(state.spaceID) {
            environment.recordSearch(terms, context: .init(profileID: space.profileID, dataSetID: environment.addressDataSet,
                isPrivate: false, engine: settings.searchEngine, mode: .newTab(space.id)))
        }
        openInNewTab(url, isPrivate: state.isPrivate)
    }

    /// Opens an address in a new tab, or in the tab on screen if that one is an empty new tab.
    func openInNewTab(_ url: URL, isPrivate: Bool = false, profileID: UUID? = nil, spaceID: UUID? = nil) {
        let destination = spaceID ?? state.spaceID
        let expectedProfile = profileID ?? store.space(destination)?.profileID
        if let id = state.activeNodeID, let node = store.node(id), node.section == .today, node.url == nil, store.isPrivate(id) == isPrivate,
           node.profileID == expectedProfile, isPrivate || node.spaceID == destination,
           !(engine.existingSession(for: id)?.hasContent ?? false) {
            navigate(to: url)
        } else {
            newTab(url: url, isPrivate: isPrivate, profileID: expectedProfile, spaceID: destination)
        }
    }

    func navigate(to url: URL) {
        // a Snapshot tab shows its copy, never another page: the address opens in a new tab
        guard let id = state.activeNodeID, store.node(id)?.isPage == true, store.node(id)?.capture == nil else { newTab(url: url); return }
        guard let session = engine.session(for: id) else { return }
        store.recordNavigation(id, url: url, title: nil)          // (first: a first load that is still waiting for the blocking rules reads the address from the tab)
        engine.load(url, in: session)
        showActive(animated: false)
    }

    func openExternalURL(_ url: URL) {
        guard let scheme = url.scheme?.lowercased(), ["http", "https"].contains(scheme) else { return }
        // (in private browsing a link from another app opens a private tab, but not one hidden behind the lock: with it closed, an ordinary tab, as on the lock screen's way out)
        newTab(url: url, isPrivate: environment.privateLock.isLocked ? false : nil)
    }

    /// The Private side of the switcher was left while Locked Private Browsing is on: the page under the switcher is no longer the private one (it would show through when the
    /// switcher fades away, and be asked for again at once): the phone tab used last, or "No open tabs".
    func leftPrivateSideOfSwitcher() {
        guard environment.privateLock.isOn, let id = state.activeNodeID, store.isPrivate(id) else { return }
        state.activeNodeID = Self.tabToReturnTo(afterClosing: id, in: store, excluding: shownElsewhere)
        if let landed = state.activeNodeID.flatMap(store.node) { adoptSpace(of: landed) }
        showActive(animated: false)
    }

    /// Closes a tab. `deleting` removes it outright (a Snapshot's tab, with its copy) instead of archiving or unloading it. `announce`: say what became of a
    /// pin or Favorite (it stays where it is), when the person closed it from the page, where nothing else shows it.
    func closeTab(_ id: UUID, deleting: Bool = false, announce: Bool = false) {
        guard let node = store.node(id) else { return }
        let wasPrivate = store.isPrivate(id)
        // With the switcher up and several Spaces it shows one Space's tabs (the window's Space, which it keeps the same as the one it shows): closing a card lands on another
        // tab of that Space, or on none. It did not stay: the next of the phone's tabs, in whatever Space, became the page on screen and the switcher followed it there.
        let keepSpace: UUID? = switcherIsUp && store.spaces.count > 1 ? state.spaceID : nil
        let next = neighbour(after: id, inSpace: keepSpace)
        if deleting {
            engine.discard(id, keepState: false)
            store.remove(id)
            snapshots.remove(id)
        } else if node.section == .today {
            engine.discard(id, keepState: false)
            store.close(id)
            snapshots.remove(id)
        } else {
            // Closing a pin or favorite only unloads it; it stays saved, at the page it was pinned at. Its picture goes: it was of the page it was left at.
            engine.discard(id, keepState: false)
            store.resetToSavedURL(id)
            snapshots.remove(id)
        }
        if state.activeNodeID == id {
            if wasPrivate {
                // The next private tab; the last one closed ends private browsing, back to the phone tab used last.
                state.activeNodeID = next.flatMap { $0 != id && store.isPrivate($0) ? $0 : nil }
                    ?? Self.tabToReturnTo(afterClosing: id, in: store, excluding: shownElsewhere)
            } else if node.section == .today {
                state.activeNodeID = next.flatMap { $0 != id && store.node($0)?.isPage == true ? $0 : nil }
                    ?? store.phoneTabs().last { $0.id != id && (keepSpace == nil || $0.spaceID == keepSpace) }?.id
            } else {
                // A pin or a Favorite (a pinned Snapshot deleted too) goes back to where the person was: the phone tab used last, else "No open tabs". Never the
                // next pin of its Space: on a phone no sidebar shows the move, so another of the computer's pages took its place and Close looked as if it did
                // nothing. A tab another window shows is not taken from it; on an iPad, whose column shows this Space, only a tab of this Space.
                state.activeNodeID = Self.tabToReturnTo(afterClosing: id, in: store, excluding: shownElsewhere, inSpace: isWide ? state.spaceID : keepSpace)
            }
            if let landed = state.activeNodeID.flatMap(store.node) { adoptSpace(of: landed) }
            state.isPrivate = state.activeNodeID.map(store.isPrivate) ?? false
            showActive(animated: true)          // no tab left: "No open tabs"
        }
        if announce, !deleting, node.section != .today {
            if node.section == .favorite { showToast("Closed · still in Favorites", symbol: "star") }
            else { showToast("Closed · still pinned in \(store.space(node.spaceID ?? state.spaceID)?.name ?? "its Space")", symbol: "pin") }
        }
    }

    private func performOrganization(_ source: CardSource, action: PageOrganization, keepSwitcherCard: Bool = true) -> CardPlacementResult {
        let sourceSpace = state.spaceID
        let result = store.organize(source, action: action, keepSwitcherCard: keepSwitcherCard, shownElsewhere: shownElsewhere)
        guard result == .applied, let node = store.node(source.id) else {
            if case .refused(let reason) = result { showToast(reason.rawValue, over: topPresenter) }
            return result
        }
        let asleep = store.isAsleep(node)
        if asleep { engine.discard(source.id, keepState: true) }
        if state.activeNodeID == source.id && (node.spaceID != sourceSpace || asleep) {
            state.activeNodeID = Self.tabToReturnTo(afterClosing: source.id, in: store, excluding: shownElsewhere, inSpace: sourceSpace)
            showActive(animated: false)
        }
        let name = node.spaceID.flatMap(store.space)?.name ?? ""
        let message: String = switch action {
        case .pin(let choice) where choice.until == nil: "Pinned in \(name)"
        case .remind(nil): "Awake in \(name)"
        case .pin, .snooze, .remind: "Snoozed in \(name)"
        case .move, .unpin: "Moved to \(name)"
        }
        showToast(message, over: topPresenter)
        return result
    }

    /// The two tabs used last before the one on screen (of the same kind: private or not), most recent first: the tabs button shows them, small, behind it.
    static func tabsBehind(_ id: UUID?, among tabs: [Node]) -> [Node] {
        Array(tabs.filter { $0.id != id }.sorted { $0.lastActiveAt > $1.lastActiveAt }.prefix(2))
    }

    /// The phone tab used last, other than `id` and those in `taken` (shown by another window): where closing a pin goes back to. `inSpace`: only that Space's.
    static func tabToReturnTo(afterClosing id: UUID, in store: TabStore, excluding taken: Set<UUID> = [], inSpace spaceID: UUID? = nil) -> UUID? {
        store.phoneTabs().filter { $0.id != id && !taken.contains($0.id) && (spaceID == nil || $0.spaceID == spaceID) }
            .max { $0.lastActiveAt < $1.lastActiveAt }?.id
    }

    /// The pages another window has on screen.
    private var shownElsewhere: Set<UUID> { environment.pagesShownOutside(state) }

    /// The pins and Favorites open on this phone (a live page, or the one on screen), the one used last first: the switcher lists them above the phone's tabs,
    /// so whatever is on screen can always be found there, and closed. A split is listed once, by its front pane; a page another window shows is that window's.
    func openPins() -> [Node] {
        let elsewhere = shownElsewhere
        return store.nodes.filter { node in
            guard node.isPage, node.section != .today, !elsewhere.contains(node.id),
                  node.keepsPlacedCard == true || (!store.isAsleep(node) &&
                      (engine.existingSession(for: node.id) != nil || node.id == state.activeNodeID)) else { return false }
            if let split = node.parentID.flatMap(store.node), split.kind == .split {
                let panes = store.panes(of: split.id)
                return (panes.first { $0.id == split.focusedChild } ?? panes.first)?.id == node.id
            }
            return true
        }
        .sorted { $0.lastActiveAt > $1.lastActiveAt }
    }

    /// The × of an open pin in the switcher. A pin in a split closes with its split (every pane unloads; the one on screen last, so the window draws what it
    /// lands on once, not the split without a pane).
    func closeOpenPin(_ id: UUID) {
        guard let node = store.node(id) else { return }
        var ids = [id]
        if let split = node.parentID.flatMap(store.node), split.kind == .split { ids = store.panes(of: split.id).map(\.id) }
        let onScreen = ids.filter { $0 == state.activeNodeID }
        for pane in ids.filter({ $0 != state.activeNodeID }) + onScreen { closeTab(pane) }
    }

    /// "Close All" over the open pins in the switcher (owner, 2026-11-27): each closes as its × would (it stays pinned, at the page it was pinned at), the one that
    /// holds the page on screen last, so the window lands once, on the phone tab used last or on "No open tabs".
    func closeAllOpenPins() {
        let pins = openPins()
        func holdsThePageOnScreen(_ pin: Node) -> Bool {
            guard let active = state.activeNodeID else { return false }
            if pin.id == active { return true }
            if let split = pin.parentID.flatMap(store.node), split.kind == .split { return store.panes(of: split.id).contains { $0.id == active } }
            return false
        }
        for pin in pins.filter({ !holdsThePageOnScreen($0) }) + pins.filter(holdsThePageOnScreen) { closeOpenPin(pin.id) }
    }

    /// The page to land on when `id` goes away: the one after it, else before it.
    private func neighbour(after id: UUID, inSpace spaceID: UUID? = nil) -> UUID? {
        // The phone's tabs are one list across Spaces (or one Space's, when `spaceID` is given); a pin's neighbours are in its Space; a private tab's, the private tabs.
        let pages = store.isPrivate(id) ? store.privateTabs
            : store.node(id)?.section == .today ? store.phoneTabs().filter { spaceID == nil || $0.spaceID == spaceID } : store.orderedPages(in: state.spaceID)
        guard let index = pages.firstIndex(where: { $0.id == id }) else { return pages.first?.id }
        if index + 1 < pages.count { return pages[index + 1].id }
        if index > 0 { return pages[index - 1].id }
        return nil
    }

    /// Whether a page belongs to the window's Space (a Favorite: to its Profile).
    private func isInWindowsSpace(_ node: Node) -> Bool {
        if let space = node.spaceID { return space == state.spaceID }
        return store.space(state.spaceID)?.profileID == node.profileID
    }

    /// Makes the window's Space the page's, so the bar, a new tab's Profile and the iPad column follow the page on screen. A Favorite belongs
    /// to its Profile: the window moves to that Profile's first Space only when it is in another Profile.
    private func adoptSpace(of node: Node) {
        guard !isInWindowsSpace(node) else { return }
        if let space = node.spaceID {
            state.spaceID = space
        } else if let first = store.spaces(in: node.profileID).first {
            state.spaceID = first.id
        }
    }

    func spaceChanged() {
        state.activeNodeID = WindowState.lastActive(store, state.spaceID)
        store.lastSpaceID = state.spaceID
        showActive(animated: true)          // nothing open in that Space: "No open tabs"
    }

    /// Swiping the bar sideways moves through the phone's tabs (from a pin, to the nearest end of them).
    @objc private func swipedBar(_ gesture: UISwipeGestureRecognizer) {
        let tabs = state.activeNodeID.map(store.isPrivate) == true ? store.privateTabs : store.phoneTabs()
        guard !tabs.isEmpty else { return }
        let step = gesture.direction == .left ? 1 : -1
        let target: Int
        if let current = state.activeNodeID, let index = tabs.firstIndex(where: { $0.id == current }) {
            target = index + step
        } else {
            target = step > 0 ? 0 : tabs.count - 1
        }
        guard tabs.indices.contains(target) else { return }
        slide(towards: step) { self.select(tabs[target].id) }
    }

    @objc private func swipedUpOnBar() { presentTabSwitcher() }

    /// Slides the page area out and the next one in.
    private func slide(towards step: Int, switching: () -> Void) {
        let snapshot = paneContainer.snapshotView(afterScreenUpdates: false)
        switching()
        guard let snapshot else { return }
        snapshot.frame = paneContainer.frame
        view.insertSubview(snapshot, belowSubview: bottomBar)
        let width = paneContainer.bounds.width
        paneContainer.transform = CGAffineTransform(translationX: CGFloat(step) * width * 0.3, y: 0)
        paneContainer.alpha = 0.4
        UIView.animate(withDuration: 0.22, delay: 0, options: .curveEaseOut) {
            snapshot.transform = CGAffineTransform(translationX: -CGFloat(step) * width * 0.3, y: 0)
            snapshot.alpha = 0
            self.paneContainer.transform = .identity
            self.paneContainer.alpha = 1
        } completion: { _ in snapshot.removeFromSuperview() }
    }

    // MARK: Collapse on scroll

    func expandBar() {
        bottomBar.setCollapsed(false)
        applyBarInset()
    }

    private func attachScrollTracking(to session: TabSession?) {
        if scrollSession !== session {
            scrollSession?.webView.scrollView.panGestureRecognizer.removeTarget(self, action: #selector(pagePanned(_:)))
            scrollSession = session
            session?.webView.scrollView.panGestureRecognizer.addTarget(self, action: #selector(pagePanned(_:)))
        }
    }

    @objc private func pagePanned(_ gesture: UIPanGestureRecognizer) {
        guard gesture.state == .changed, let scroll = scrollSession?.webView.scrollView else { return }
        let translation = gesture.translation(in: scroll).y
        let atTop = scroll.contentOffset.y <= -scroll.adjustedContentInset.top + 1
        // a file's Download button: away while it is read downwards, back on the way up and at the top
        if fileBar != nil {
            if translation < -20, !atTop, fileBarShown { fileBarShown = false; updateFileBar() }
            else if translation > 20 || atTop, !fileBarShown { fileBarShown = true; updateFileBar() }
        }
        guard settings.collapseBottomBar, !layout.hasRail else { return }
        if translation < -20, !bottomBar.isCollapsed, !atTop {
            bottomBar.setCollapsed(true)
            applyBarInset()
        } else if translation > 20 || atTop, bottomBar.isCollapsed {
            bottomBar.setCollapsed(false)
            applyBarInset()
        }
    }

    // MARK: Presentation

    /// `newTabIn`: a new tab in a given Space (and so its Profile), from the Spaces sheet.
    enum SearchMode: Equatable { case newTab, newPrivateTab, newTabIn(UUID), edit }

    /// The search sheet: from the bar's + for a new tab, or from the page sheet's address for the page on screen.
    func presentSearch(_ mode: SearchMode, forceFocus: Bool = false) {
        if mode == .edit, state.activeNodeID.flatMap(store.node) == nil {
            presentSearch(state.isPrivate ? .newPrivateTab : .newTab, forceFocus: true)
            return
        }
        let box = PresentedBox()
        let anchorSpace = state.spaceID
        let destination: Space?
        let entryMode: EntryContext.Mode
        let profileID: UUID
        let isPrivate: Bool
        var initialText = ""
        switch mode {
        case .newTab, .newTabIn:
            let spaceID: UUID
            if case .newTabIn(let id) = mode { spaceID = id } else { spaceID = anchorSpace }
            guard let space = store.space(spaceID) else { return }
            destination = space
            entryMode = .newTab(spaceID)
            profileID = space.profileID
            isPrivate = false
        case .newPrivateTab:
            guard !environment.privateLock.isLocked, let space = store.space(anchorSpace) else { return }
            destination = nil
            entryMode = .newPrivate
            profileID = state.activeNodeID.flatMap(store.node).flatMap {
                store.isPrivate($0.id) ? $0.profileID : nil
            } ?? space.profileID
            isPrivate = true
        case .edit:
            guard let id = state.activeNodeID, let node = store.node(id) else { return }
            destination = nil
            entryMode = .edit(id)
            profileID = node.profileID
            isPrivate = store.isPrivate(id)
            if let current = activeSession?.url ?? node.url {
                if var components = URLComponents(url: current, resolvingAgainstBaseURL: false), components.user != nil {
                    components.user = nil
                    components.password = nil
                    initialText = components.string ?? ""
                } else {
                    initialText = current.absoluteString
                }
            }
        }
        let valid: () -> Bool = { [weak self] in
            guard let self, self.store.profile(profileID) != nil,
                  !isPrivate || !self.environment.privateLock.isLocked else { return false }
            switch entryMode {
            case .newTab(let id):
                return self.store.space(id)?.profileID == profileID && (mode != .newTab || self.state.spaceID == id)
            case .newPrivate:
                return self.state.spaceID == anchorSpace
            case .edit(let id):
                return self.state.activeNodeID == id && self.store.node(id)?.profileID == profileID &&
                    self.store.isPrivate(id) == isPrivate
            }
        }
        let sheet = AddressEntryView(environment: environment, state: state, profileID: profileID, isPrivate: isPrivate,
                                     mode: entryMode, initialText: initialText, destination: destination,
                                     focusOnAppear: forceFocus || mode == .edit || settings.autoOpenKeyboard, isValid: valid,
                                     onSubmit: { [weak self] url, terms, context in
            guard let self, valid() else { return }
            if let terms { self.environment.recordSearch(terms, context: context) }
            self.dismiss(animated: true)
            switch mode {
            case .newTab: self.openInNewTab(url, profileID: profileID, spaceID: anchorSpace)
            case .newPrivateTab: self.openInNewTab(url, isPrivate: true, profileID: profileID)
            case .newTabIn(let space):
                if let node = self.store.addTab(url: url, in: space) { self.select(node.id) }
            case .edit: self.navigate(to: url)
            }
        }, onSelectTab: { [weak self] id in self?.select(id) },
                                     onCancel: { box.controller?.dismiss(animated: true) })
        let host = UIHostingController(rootView: sheet)
        box.controller = host
        if isPrivate { privateAddressHost = host }
        host.modalPresentationStyle = .pageSheet
        host.overrideUserInterfaceStyle = .dark
        host.view.backgroundColor = UIColor(Prism.void3)
        if let sheetController = host.sheetPresentationController {
            sheetController.detents = [.custom(identifier: .init("search")) { context in
                if context.containerTraitCollection.preferredContentSizeCategory.isAccessibilityCategory {
                    return context.maximumDetentValue
                }
                return min(360, context.maximumDetentValue)
            }]
            sheetController.preferredCornerRadius = 34
            sheetController.prefersGrabberVisible = false
            sheetController.prefersScrollingExpandsWhenScrolledToEdge = false
            Self.attachToBottomInLandscape(sheetController, host)
        }
        presentOnTop(host)
    }

    /// The tab switcher: the phone's tabs as cards, over the page.
    func presentTabSwitcher() {
        if let presented = presentedViewController {
            // A sheet still closing is waited for; one that is open stays (the switcher opens from the page, not over a sheet).
            if presented.isBeingDismissed {
                if let coordinator = presented.transitionCoordinator {
                    coordinator.animate(alongsideTransition: nil) { [weak self] _ in self?.presentTabSwitcher() }
                } else {
                    DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { [weak self] in self?.presentTabSwitcher() }
                }
            }
            return
        }
        let open = { [weak self] in
            // (not over the sidebar drawer either: the picture is taken first, and the drawer may have been opened while it was)
            guard let self, self.presentedViewController == nil, !self.drawerIsOpen else { return }
            self.switcherIsUp = true
            let switcher = TabSwitcherView(environment: self.environment, state: self.state, snapshots: self.snapshots,
                                           openPins: { [weak self] in self?.openPins() ?? [] },
                                           onClosePin: { [weak self] id in self?.closeOpenPin(id) },
                                           onCloseAllPins: { [weak self] in self?.closeAllOpenPins() },
                                           onClosed: { [weak self] in self?.switcherClosed() },
                                           onLeavePrivateSide: { [weak self] in self?.leftPrivateSideOfSwitcher() },
                                           onSelect: { [weak self] id in self?.select(id) },
                                           onClose: { [weak self] id in
                guard let self else { return }
                self.closeTab(id)          // the last one gone, the switcher stays and says "No open tabs"
            },
                                           onNewTab: { [weak self] in self?.startNewTab() },
                                           onSpaces: { [weak self] in
                // On an iPad the column beside the page already shows the Spaces: back to it (and brought back, if it was put away).
                guard let self else { return }
                if self.isWide {
                    self.dismiss(animated: true) { [weak self] in if let self, self.isWide, self.sidebarAway { self.toggleSidebar() } }
                } else {
                    let nudge = SpacesHoldNudge()
                    nudge.noteLongWay()
                    SpacesHoldTip.isDue = nudge.isDue
                    self.presentSpaces(nil)
                }
            },
                                           onSpace: { [weak self] id in
                // on an iPad the column beside the page shows the Space: the switcher makes way, as its tap does
                guard let self else { return }
                if self.isWide { self.dismiss(animated: true) }
                self.presentSpaces(id)
            },
                                           onSettings: { [weak self] in self?.presentSettings() },
                                           onDismiss: { [weak self] in self?.dismiss(animated: true) },
                                           onOpenLive: { [weak self] id in self?.dismiss(animated: true) { self?.openLivePage(of: id) } },
                                           chooseDestination: { [weak self] source, mode, apply in
                guard let self, let host = self.presentedViewController else { return }
                self.chooseCardDestination(source, mode: mode, on: host, apply: apply)
            }, performOrganization: { [weak self] source, action in
                self?.performOrganization(source, action: action) ?? .refused(.changed)
            })
            let host = UIHostingController(rootView: switcher)
            host.modalPresentationStyle = .overFullScreen
            host.modalTransitionStyle = .crossDissolve
            host.overrideUserInterfaceStyle = .dark
            host.view.backgroundColor = .clear
            self.present(host, animated: true)
        }
        // A fresh picture of the page on screen first, so its card is current.
        if let session = activeSession, store.node(session.nodeID)?.isPage == true { snapshots.capture(session) { open() } } else { open() }
    }

    /// The switcher went: the window is in private browsing if, and only if, the tab on screen is private (the switcher's Private side, chosen and left
    /// with no tab picked, does not stay on).
    private func switcherClosed() {
        switcherIsUp = false
        state.isPrivate = state.activeNodeID.map(store.isPrivate) ?? false
        refreshBar()
    }

    /// The Spaces sheet: the desktop's Spaces one at a time (pins, folders, Favorites). On an iPad the column beside the page is the same, so
    /// picking a Space there switches the column instead.
    func presentSpaces(_ spaceID: UUID?) {
        if isWide {
            if let spaceID, spaceID != state.spaceID { state.spaceID = spaceID; spaceChanged() }
            return
        }
        let box = PresentedBox()
        let sidebar = SidebarView(environment: environment, state: state, layout: .spacesSheet, initialSpaceID: spaceID ?? state.spaceID,
                                  onSelect: { [weak self] in self?.select($0) },
                                  onNewTab: { [weak self] in self?.startNewTab() },
                                  onOpenSettings: { [weak self] in self?.presentSettings() },
                                  onSpaceChanged: { [weak self] in self?.spaceChanged() },
                                  dismiss: { box.controller?.dismiss(animated: true) },
                                  onNewTabInSpace: { [weak self] space in self?.presentSearch(.newTabIn(space)) },
                                  onOpenLive: { [weak self] id in box.controller?.dismiss(animated: true); self?.openLivePage(of: id) },
                                  onChooseSnooze: { [weak self, weak box] source in
                                      guard let self, let host = box?.controller else { return }
                                      self.chooseSidebarSnooze(source, on: host)
                                  })
        let host = UIHostingController(rootView: sidebar)
        box.controller = host
        host.modalPresentationStyle = .pageSheet
        host.overrideUserInterfaceStyle = .dark
        host.view.backgroundColor = UIColor(Prism.void1)
        if let sheetController = host.sheetPresentationController {
            sheetController.detents = [.large()]
            sheetController.preferredCornerRadius = 34
            sheetController.prefersGrabberVisible = true
        }
        presentOnTop(host)
    }

    /// The bar's Space button: the Spaces sheet, open on the Space the page on screen is in.
    func openSpaceOfPage() {
        let home = state.activeNodeID.flatMap(store.node)?.spaceID ?? state.spaceID
        presentSpaces(home)
    }

    /// Kept for the iPad column's callers and older call sites: the Spaces sheet on the window's Space.
    func presentSidebar() { presentSpaces(nil) }

    override func viewDidAppear(_ animated: Bool) {
        super.viewDidAppear(animated)
        #if DEBUG
        if let name = UITestHooks.forcedOrientation, let scene = view.window?.windowScene {
            let mask: UIInterfaceOrientationMask = switch name {
            case "landscapeLeft": .landscapeLeft
            case "landscapeRight": .landscapeRight
            case "landscape": .landscape
            default: .portrait
            }
            // (a refusal is said on the readout, so that a test can tell a device that cannot turn from a window that did not)
            scene.requestGeometryUpdate(.iOS(interfaceOrientations: mask)) { [weak self] error in
                Task { @MainActor in
                    guard let self, let badge = self.layoutBadge else { return }
                    badge.geometryText = "geometry denied: \(error.localizedDescription)"
                    badge.update(in: self.view)
                }
            }
        }
        #endif
        presentOnboardingIfNeeded()
        showPlanBlockIfNeeded()
    }

    /// The screen for a Crescent Cloud plan that stopped sync, once in a run of the app for each thing it says. It can be put away (browsing needs no sync),
    /// and it goes by itself when there is no longer anything to say.
    func showPlanBlockIfNeeded() {
        let notice = environment.planNotice.flatMap { $0.blocking ? $0 : nil }
        if let shown = presentedViewController as? PlanBlockController {
            if notice?.id != shown.notice.id { shown.dismiss(animated: true) { [weak self] in self?.showPlanBlockIfNeeded() } }
            return
        }
        guard let notice, view.window != nil, presentedViewController == nil, !environment.onboardingShowing,
              !environment.shownPlanBlocks.contains(notice.id) else { return }
        environment.shownPlanBlocks.insert(notice.id)
        let host = PlanBlockController(notice: notice) { [weak self] in self?.dismiss(animated: true) }
        host.modalPresentationStyle = traitCollection.userInterfaceIdiom == .pad ? .formSheet : .fullScreen
        host.isModalInPresentation = true
        present(host, animated: true)
    }

    /// The first launch shows onboarding once, in one window, over the browser (so finishing it lands on a ready start page).
    private func presentOnboardingIfNeeded() {
        guard !environment.settings.onboardingDone, !environment.onboardingShowing, view.window != nil, presentedViewController == nil else { return }
        environment.onboardingShowing = true
        let host = UIHostingController(rootView: OnboardingView(environment: environment, onFinish: { [weak self] in
            guard let self else { return }
            self.environment.settings.onboardingDone = true
            self.environment.onboardingShowing = false
            self.dismiss(animated: true)
        }))
        host.modalPresentationStyle = traitCollection.userInterfaceIdiom == .pad ? .formSheet : .fullScreen
        host.isModalInPresentation = true
        present(host, animated: false)
    }

    func presentSettings() {
        let host = UIHostingController(rootView: SettingsView(environment: environment, onDone: { [weak self] in
            self?.topPresenter.dismiss(animated: true)
        }, onOpenTab: { [weak self] id in
            // an archived tab brought back from Settings › Archive: Settings closes and the window shows it
            self?.dismiss(animated: true) { self?.select(id) }
        }))
        host.overrideUserInterfaceStyle = .dark              // Settings is dark, as Arc's, whatever the system appearance
        host.modalPresentationStyle = .formSheet
        presentOnTop(host)
    }

    /// A phone on its side makes a sheet full screen: the page disappears and only a drag closes it. Attached to the bottom edge at a
    /// reading width instead, the page shows around it and a tap outside closes it, as in portrait.
    static func attachToBottomInLandscape(_ sheet: UISheetPresentationController, _ controller: UIViewController) {
        sheet.prefersEdgeAttachedInCompactHeight = true
        sheet.widthFollowsPreferredContentSizeWhenEdgeAttached = true
        controller.preferredContentSize = CGSize(width: 540, height: 0)
    }

    /// Why a private tab cannot be pinned, made a Favorite or saved as a Snapshot: each would keep the page, on this phone and on the computer.
    static let privateRefusal = "Private tabs aren't saved."

    private func isPrivatePage(_ node: Node?) -> Bool { node.map { store.isPrivate($0.id) } ?? false }

    /// Whether blocking is off for the page's site, or nil when the page sheet should not offer the switch: no web address, a Snapshot, or all three global switches off.
    private func siteBlockingState(_ session: TabSession?) -> Bool? {
        guard let session, !session.isSnapshot, let url = session.webView.url, let scheme = url.scheme?.lowercased(), scheme == "http" || scheme == "https", url.host != nil,
              settings.blockAds || settings.blockTrackers || settings.blockCookieBanners else { return nil }
        return environment.engine.isBlockingOff(for: session)
    }

    /// What the bar's chevron opens: the page's address and actions.
    func presentPageActions() {
        let node = state.activeNodeID.flatMap(store.node)
        let session = activeSession
        let page = PageActionsView.Page(title: (session?.title).flatMap { $0.isEmpty ? nil : $0 } ?? node?.displayTitle ?? "",
                                        url: session?.url ?? node?.url,
                                        canGoBack: session?.canGoBack ?? false, canGoForward: session?.canGoForward ?? false,
                                        isLoading: session?.isLoading ?? false,
                                        isPinned: node?.section == .pinned, isFavorite: node?.section == .favorite,
                                        pinRefusal: PinAddress.permitsSaving(session?.url, node?.url, node?.savedURL)
                                            ? nil : CardRefusal.credentialAddress.rawValue,
                                        prefersDesktopSite: session?.prefersDesktopSite ?? false,
                                        zoom: Double(session?.webView.pageZoom ?? 1),
                                        siteBlockingOff: siteBlockingState(session),
                                        snapshotRefusal: isPrivatePage(node) ? Self.privateRefusal : snapshotPrecheck(session: session, node: node).reason,
                                        isPrivate: isPrivatePage(node), file: session?.filePage)
        var extensionsMenu: UIMenu?
        if #available(iOS 18.4, *), let id = state.activeNodeID, !store.isPrivate(id), let manager = environment.extensions {
            let items = manager.menuItems(for: id)
            if !items.isEmpty { extensionsMenu = UIMenu(title: "Extensions", children: items) }
        }
        pageActionsPage = page
        pageActionsExtensions = extensionsMenu
        let host = UIHostingController(rootView: makePageActionsView())
        pageSheet = host
        pageSheetHost = host
        pageSheetNodeID = state.activeNodeID
        host.modalPresentationStyle = .pageSheet
        host.overrideUserInterfaceStyle = .dark
        host.view.backgroundColor = UIColor(Prism.void2)
        if let sheetController = host.sheetPresentationController {
            // Tall enough for the address row, the four tiles and Display Options, as on Arc; drag up for the rest.
            // (the tall one stops under the system's clock and signal where the side column has them at the top: the sheet covers the column)
            sheetController.detents = [.custom(identifier: .init("page")) { context in context.maximumDetentValue * 0.7 },
                                       .custom(identifier: .init("pageLarge")) { [weak self] context in
                guard let self, self.layout.hasRail, let column = SideColumn.measure(in: self.view, edge: self.layout.rail), column.cameraAtTop else { return context.maximumDetentValue }
                // (the sheet's own top is already below the top safe area)
                return context.maximumDetentValue - max(0, column.top - self.view.safeAreaInsets.top)
            }]
            sheetController.prefersGrabberVisible = true
            sheetController.preferredCornerRadius = 30
            Self.attachToBottomInLandscape(sheetController, host)
        }
        presentOnTop(host)
        // The extractor's quick look at the page (a game, an app or a feed cannot be saved): where it says no, the tile is dimmed with its reason.
        if let session, node?.capture == nil, page.snapshotRefusal == nil {
            Task { @MainActor [weak self, weak host] in
                guard let check = await SnapshotTaker.precheck(in: session), !check.ok else { return }
                guard let self, let host, self.pageSheet === host else { return }
                self.pageActionsPage.snapshotRefusal = SnapshotMessages.message(forExtractorCode: check.code)
                self.highlightPageTile(self.ringedTile)          // the sheet is drawn again; a popup already open keeps its ring
            }
        }
    }

    /// Pages a Snapshot is being taken of right now.
    private var snapshotsInFlight: Set<UUID> = []
    /// The tile ringed while its popup is up.
    private var ringedTile: PageActionsView.Tile?

    /// The page sheet's content for the page and extensions it was opened with (rebuilt to ring a tile while its popup is open).
    private var pageActionsPage = PageActionsView.Page(title: "")
    private var pageActionsExtensions: UIMenu?
    private weak var pageSheetHost: UIHostingController<PageActionsView>?

    private func makePageActionsView(highlighting tile: PageActionsView.Tile? = nil) -> PageActionsView {
        var page = pageActionsPage
        page.highlighted = tile
        return PageActionsView(page: page, extensionsMenu: pageActionsExtensions) { [weak self] action in self?.perform(action) }
    }

    /// Rings a tile of the page sheet while its popup is open, and takes the ring off when the popup closes.
    private func highlightPageTile(_ tile: PageActionsView.Tile?) {
        ringedTile = tile
        pageSheetHost?.rootView = makePageActionsView(highlighting: tile)
    }

    /// Whether the page on screen can be saved as a Snapshot, from what the tab knows of it (the extractor's own check comes later).
    private func snapshotPrecheck(session: TabSession?, node: Node?) -> SnapshotPrecheck.Verdict {
        if let node, snapshotsInFlight.contains(node.id) { return .refused("A snapshot of this page is already being saved.") }
        return SnapshotPrecheck.verdict(for: SnapshotPrecheck.Page(url: session?.url ?? node?.url, mimeType: session?.mimeType,
                                                            isLoading: session?.isLoading ?? false, didFail: session?.failure != nil,
                                                            isSnapshot: node?.capture != nil))
    }

    private func perform(_ action: PageActionsView.Action) {
        let id = state.activeNodeID
        if let id, store.isPrivate(id) {
            switch action {
            case .pin, .choosePin, .favorite, .snapshot: return          // (a private page is never kept: the sheet does not offer these)
            default: break
            }
        }
        let node = id.flatMap(store.node)
        let url = activeSession?.url ?? node?.url
        // Most actions close the sheet first; some open something else once it is gone.
        let close: (_ then: (() -> Void)?) -> Void = { [weak self] then in self?.dismiss(animated: true, completion: then) }
        switch action {
        case .editAddress: close { [weak self] in self?.presentSearch(.edit) }
        case .back: activeSession?.goBack(); close(nil)
        case .forward: activeSession?.goForward(); close(nil)
        case .reloadOrStop:
            if let session = activeSession { session.isLoading ? session.stop() : session.reload() }
            close(nil)
        case .download:
            close { [weak self] in self?.downloadFileOnScreen() }
        case .share:
            close { [weak self] in
                guard let self, let url else { return }
                let sheet = UIActivityViewController(activityItems: [url], applicationActivities: nil)
                sheet.popoverPresentationController?.sourceView = self.bottomBar.pageMenuButton
                self.presentOnTop(sheet)
            }
        case .pin:
            // A pinned page unpins at once.
            if let id, node?.section == .pinned { store.togglePin(id) }
            close(nil)
        case .choosePin(let tile):
            presentPinPopover(over: tile)
        case .snapshot(let tile):
            presentSnapshotPopover(over: tile)

        case .favorite:
            if let id, let node { store.setFavorite(id, node.section != .favorite) }
            close(nil)
        case .find:
            close { [weak self] in
                self?.activeSession?.webView.isFindInteractionEnabled = true
                self?.activeSession?.webView.findInteraction?.presentFindNavigator(showingReplace: false)
            }
        case .desktopSite:
            if let session = activeSession { session.prefersDesktopSite.toggle(); session.reload() }
            close(nil)
        case .siteBlocking(let shownHost, let wasOff):
            guard let session = activeSession, let url = session.webView.url, let host = url.host else { close(nil); return }
            // (what the row said when it was tapped: a page that moved on while the sheet was open, to another site or to another state of the same one, is not what the
            // person chose to change)
            guard SiteBlocking.key(host) == SiteBlocking.key(shownHost), environment.engine.isBlockingOff(for: session) == wasOff else { close(nil); return }
            let shown = SiteBlocking.key(host) ?? host
            let off = !wasOff
            environment.engine.setBlocking(off: off, for: session)
            session.reload()
            close { [weak self] in self?.showToast(off ? "Blocking off for \(shown)" : "Blocking on for \(shown)", symbol: off ? "shield.slash" : "shield") }
        case .copyLink:
            guard let url else { close(nil); return }
            UIPasteboard.general.url = url
            close { [weak self] in self?.showToast("Link copied", symbol: "link") }
        case .reader:
            close { [weak self] in self?.presentReader() }
        case .zoom(let zoom):
            activeSession?.webView.pageZoom = CGFloat(zoom)        // the sheet stays open and shows it
            if activeSession?.isPrivate != true { SiteZoom.shared.set(zoom, for: activeSession?.webView.url?.host) }      // (a private site is not written down)
        case .closeTab:
            close(nil)
            if let id { closeTab(id, announce: true) }
        case .settings: close { [weak self] in self?.presentSettings() }
        }
    }

    // MARK: Pin to… and Remind me

    /// Pin to, as Arc's: a card over the page sheet, above its Pin tile (`tile`, in the window): the Spaces as a list, tap one to pin there,
    /// Remind me below it; a tap outside cancels and leaves the page sheet as it was.
    func presentPinPopover(over tile: CGRect) {
        guard let id = state.activeNodeID, let node = store.node(id), node.isPage, node.section != .pinned,
              PinAddress.permitsSaving(activeSession?.url, node.url, node.savedURL) else { return }
        presentPinChoices(current: node.spaceID ?? state.spaceID, over: tile) { [weak self] choice in
            self?.dismiss(animated: true) { self?.pin(id, as: choice) }
        }
    }

    private func chooseSidebarSnooze(_ source: CardSource, on host: UIViewController? = nil) {
        let presenter = host ?? self
        guard topPresenter === presenter, !presenter.isBeingDismissed, presenter.viewIfLoaded?.window != nil else { return }
        chooseCardDestination(source, mode: .snooze, on: presenter) { [weak self] action in
            _ = self?.performOrganization(source, action: action, keepSwitcherCard: false)
        }
    }

    private func chooseCardDestination(_ source: CardSource, mode: PinPopoverView.Mode, on host: UIViewController,
                                       apply: @escaping (PageOrganization) -> Void) {
        presentPinChoices(current: source.spaceID, mode: mode, over: .zero, on: host) { [weak host] choice in
            let action: PageOrganization = mode == .snooze && source.section == .pinned ? .snooze(choice) : .pin(choice)
            host?.dismiss(animated: true) { apply(action) }
        }
    }

    private func presentPinChoices(current: UUID?, mode: PinPopoverView.Mode = .pin, over tile: CGRect, on host: UIViewController? = nil,
                                   apply: @escaping (PinChoice) -> Void) {
        let targets = PinPopoverView.targets(in: store, current: current)
        presentCard(over: tile, ringing: host == nil ? .pin : nil, on: host, width: PinPopoverView.width,
                    background: PinPopoverView.background) { room in
            PinPopoverView(spaces: targets, mode: mode, maxHeight: room, onPin: apply)
        }
    }

    /// Snapshot to: the same card, with the Spaces and Save as (Full Page or Reader). Reader is offered only when the page has an article.
    func presentSnapshotPopover(over tile: CGRect) {
        guard let id = state.activeNodeID, let node = store.node(id), node.isPage, node.capture == nil, let session = engine.existingSession(for: id),
              snapshotPrecheck(session: session, node: node) == .allowed else { return }
        let targets = PinPopoverView.targets(in: store, current: node.spaceID ?? state.spaceID)
        Task { @MainActor [weak self] in
            // the extractor's check on the real page: whether it has an article for Reader
            let reader = await SnapshotTaker.readerAvailable(in: session)
            guard let self, self.pageSheet?.presentedViewController == nil, self.state.activeNodeID == id else { return }
            self.presentCard(over: tile, ringing: .snapshot, width: SnapshotPopoverView.width, background: SnapshotPopoverView.background) { room in
                SnapshotPopoverView(spaces: targets, maxHeight: room, readerAvailable: reader, remembered: self.settings.snapshotMode,
                                    onMode: { [weak self] in self?.settings.snapshotMode = $0 }) { [weak self] choice in
                    // the card and the page sheet close, then the page is read and saved there
                    self?.dismiss(animated: true) { self?.takeSnapshot(of: id, as: choice) }
                }
            }
        }
    }

    /// Reads the page on screen and keeps its copy as a Snapshot tab in the Space chosen (the live tab is left as it was), then says so.
    func takeSnapshot(of id: UUID, as choice: SnapshotChoice) {
        guard store.node(id) != nil, let session = engine.existingSession(for: id) else { return }
        // one at a time for a page: two would fight over its scroll position and its fixed elements
        guard !snapshotsInFlight.contains(id) else { showToast("A snapshot of this page is already being saved.", symbol: "camera.viewfinder"); return }
        snapshotsInFlight.insert(id)
        let spaceName = store.space(choice.spaceID)?.name ?? "its Space"
        let done = showBusy("Saving snapshot…")
        Task { @MainActor [weak self] in
            guard let self else { return }
            defer { done(); self.snapshotsInFlight.remove(id) }
            do {
                let taken = try await SnapshotTaker.take(from: session, mode: choice.mode, files: self.engine.snapshotFiles)
                guard self.store.addSnapshot(of: self.store.node(id), url: taken.url, title: taken.title, capture: taken.capture, in: choice.spaceID) != nil else {
                    self.engine.snapshotFiles.remove(taken.capture.id)
                    self.showToast("This snapshot couldn’t be saved.", symbol: "camera.viewfinder")
                    return
                }
                Task { await self.environment.snapshotUploader?.nudge(.fresh) }          // (when publishing is on: seal it, and send it if the computer is there)
                let extra = SnapshotMessages.phrase(for: taken.written.notes, leftOut: taken.written.leftOut)
                self.showToast("Snapshot saved to \(spaceName)" + (extra.map { ". \($0)." } ?? ""), symbol: "camera.viewfinder")
            } catch let refusal as SnapshotRefusal {
                self.showToast(refusal.message, symbol: "camera.viewfinder")
            } catch {
                self.showToast("This page couldn’t be saved.", symbol: "camera.viewfinder")
            }
        }
    }

    /// A note above the bar with a spinner, kept until the returned closure is called (a snapshot can take a few seconds).
    private func showBusy(_ text: String) -> () -> Void {
        toast?.removeFromSuperview()
        let spinner = UIActivityIndicatorView(style: .medium)
        spinner.color = UIColor(Prism.ink1)
        spinner.startAnimating()
        let label = UILabel()
        label.text = text
        label.font = UIFontMetrics(forTextStyle: .subheadline).scaledFont(for: .systemFont(ofSize: 15, weight: .semibold))
        label.textColor = UIColor(Prism.ink0)
        let stack = UIStackView(arrangedSubviews: [spinner, label])
        stack.axis = .horizontal
        stack.spacing = 10
        stack.alignment = .center
        stack.translatesAutoresizingMaskIntoConstraints = false
        let pill = UIView()
        pill.backgroundColor = UIColor(Prism.void4).withAlphaComponent(0.96)
        pill.layer.cornerRadius = 22
        pill.layer.cornerCurve = .continuous
        pill.isAccessibilityElement = true
        pill.isUserInteractionEnabled = false
        pill.accessibilityLabel = text
        pill.accessibilityIdentifier = "snapshotBusy"
        pill.translatesAutoresizingMaskIntoConstraints = false
        pill.addSubview(stack)
        view.addSubview(pill)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: pill.leadingAnchor, constant: 18), stack.trailingAnchor.constraint(equalTo: pill.trailingAnchor, constant: -18),
            stack.topAnchor.constraint(equalTo: pill.topAnchor, constant: 12), stack.bottomAnchor.constraint(equalTo: pill.bottomAnchor, constant: -12),
            pill.centerXAnchor.constraint(equalTo: paneContainer.centerXAnchor), pill.bottomAnchor.constraint(equalTo: aboveBar.bottomAnchor, constant: -12),
        ])
        toast = pill
        UIAccessibility.post(notification: .announcement, argument: text)
        return { [weak pill] in pill?.removeFromSuperview() }
    }

    /// A card centred across the screen with no arrow, its foot just above the page sheet's tiles; when its list needs more room than there is
    /// above them, it reaches down over the sheet (the tiles are not needed while a place is chosen), never under the status bar or the home
    /// indicator. The tile it came from is ringed while it is up.
    private func presentCard<Content: View>(over tile: CGRect, ringing ring: PageActionsView.Tile?, on host: UIViewController? = nil, width: CGFloat, background: Color,
                                            @ViewBuilder content: (_ room: CGFloat) -> Content) {
        guard let sheet = host ?? pageSheet, let window = view.window else { return }
        let top = window.safeAreaInsets.top + 8
        let bottom = window.bounds.height - window.safeAreaInsets.bottom - 12
        let tileFoot = host != nil ? bottom - 60 : (tile == .zero ? window.bounds.midY : tile.minY - 12)
        let room = bottom - top
        let popup = UIHostingController(rootView: content(room))
        popup.sizingOptions = .preferredContentSize
        popup.modalPresentationStyle = .popover
        popup.overrideUserInterfaceStyle = .dark                 // as the page sheet it opens over
        let height = popup.sizeThatFits(in: CGSize(width: width, height: max(room, 200))).height
        if let popover = popup.popoverPresentationController {
            // With no arrow a popover is centred on its source point: the middle of the screen across, half its height above the foot.
            // Its foot stays above the tiles while it fits there, and moves down (never past the home indicator) when it is taller.
            let foot = min(bottom, max(tileFoot, top + height))
            let centre = sheet.view.convert(CGPoint(x: window.bounds.midX, y: foot - height / 2), from: window)
            popover.sourceView = sheet.view
            popover.sourceRect = CGRect(origin: centre, size: .zero)
            popover.permittedArrowDirections = []
            popover.backgroundColor = UIColor(background)
            popover.delegate = keepPopover
        }
        keepPopover.onDismiss = { [weak self] in self?.highlightPageTile(nil) }
        highlightPageTile(ring)
        pinCard = popup
        sheet.present(popup, animated: true)
    }

    /// Pins the page on screen where the person chose: a new pin of it in that Space or folder (snoozed, with a Remind me time, until it
    /// comes back marked Due). The tab itself stays open. Returns the new pin.
    @discardableResult
    func pin(_ id: UUID, as choice: PinChoice) -> UUID? {
        // As on Arc: pinning a tab makes a pin of its page in the Space (or folder) and the tab stays open among the phone's tabs. A pin
        // and a tab are separate things in separate places, so the tab switcher never loses the page on screen.
        guard let tab = store.node(id), tab.isPage else { return nil }
        let session = engine.existingSession(for: id)
        guard let url = session?.url ?? tab.url ?? tab.savedURL,
              PinAddress.permitsSaving(url, tab.url, tab.savedURL) else { return nil }
        // "Studio", or the folder's path for a folder: "Studio › Reading list › Birds"
        let folders = choice.folderID.flatMap(store.node).map { folder in
            (store.ancestors(of: folder.id).filter { $0.kind == .folder }.reversed() + [folder]).map { $0.title.isEmpty ? "Untitled Folder" : $0.title }
        } ?? []
        let spaceName = ([store.space(choice.spaceID)?.name ?? "its Space"] + folders).joined(separator: " › ")
        // The same page pinned to the same place again is the pin already there (snoozed, if a time was chosen), not a second one.
        let existing = store.nodes.first { $0.section == .pinned && $0.isPage && $0.spaceID == choice.spaceID && $0.parentID == choice.folderID
            && $0.savedURL == url }
        let pinned: Node
        if let existing {
            pinned = existing
            if choice.until == nil {
                showToast("Already pinned in \(spaceName)", symbol: "pin.fill")
                return existing.id
            }
        } else {
            guard let made = store.addPin(url: url, title: session?.title.isEmpty == false ? session!.title : tab.displayTitle,
                                          in: choice.spaceID, parentID: choice.folderID) else { return nil }
            pinned = made
        }
        guard let until = choice.until else {
            showToast("Pinned to \(spaceName)", symbol: "pin.fill")
            return pinned.id
        }
        store.setSnooze(pinned.id, until: until)            // the pin sleeps in its Space; the tab stays as it is
        showToast("Snoozed until \(Snooze.wakeText(until)) · in \(spaceName)", symbol: "alarm")
        return pinned.id
    }

    // MARK: Reader and toasts

    /// Reader Mode for the page on screen, or a word that this page has no article to read that way.
    func presentReader() {
        guard let session = activeSession else { return }
        let page = (node: session.nodeID, url: session.webView.url)
        Task { @MainActor [weak self] in
            guard let self else { return }
            let article = await ReaderArticle.extract(from: session.webView)
            // The person may have moved on while the page was read: another tab, another page, the switcher or a sheet. Then nothing shows.
            guard self.state.activeNodeID == page.node, session.webView.url == page.url, self.presentedViewController == nil else { return }
            guard let article else {
                self.showToast("Reader isn’t available for this page", symbol: "doc.plaintext")
                return
            }
            let box = PresentedBox()
            let host = UIHostingController(rootView: ReaderView(article: article, onDone: { box.controller?.dismiss(animated: true) }))
            box.controller = host
            host.modalPresentationStyle = .pageSheet
            if let sheetController = host.sheetPresentationController {
                sheetController.detents = [.large()]
                sheetController.preferredCornerRadius = 30
            }
            self.presentOnTop(host)
        }
    }

    private weak var toast: UIView?

    /// Says that a download began, finished or failed (the environment picks the window). A finished one can be tapped: the Files app opens at the Downloads folder.
    func noteDownload(_ item: DownloadCenter.Item, _ event: DownloadCenter.Event) {
        switch event {
        case .started: showToast("Downloading “\(item.filename)”", symbol: "arrow.down.circle")
        case .finished: showToast("Downloaded “\(item.filename)” · Show in Files", symbol: "folder", hint: "Opens the Files app", onTap: { [weak self] in self?.showDownloadsInFiles() })
        case .failed: if item.problem != DownloadCenter.cancelled { showToast("“\(item.filename)” did not download", symbol: "exclamationmark.triangle") }
        }
    }

    /// How a link is opened (the Files app's): a test swaps it.
    var opensLink: (URL, @escaping (Bool) -> Void) -> Void = { url, done in UIApplication.shared.open(url, options: [:], completionHandler: done) }

    /// The Files app at the Downloads folder (its own first screen where that link does not open).
    func showDownloadsInFiles() {
        let folder = engine.downloads.directory
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        guard let url = FilesApp.url(showing: folder) else { return }
        opensLink(url) { [weak self] opened in
            if !opened { self?.opensLink(FilesApp.home) { _ in } }
        }
    }

    private var toastAction: (() -> Void)?

    /// A tap on a toast that has something to do (see `showToast(onTap:)`).
    @objc func toastTapped() {
        let action = toastAction
        toastAction = nil
        toast?.removeFromSuperview()
        action?()
    }

    /// A short note above the bar ("Link copied"), gone after a moment. VoiceOver reads it.
    /// With `onTap` the toast can be tapped (and stays longer, for there to be time to): the action is run and the toast goes.
    func showToast(_ text: String, symbol: String? = nil, hint: String? = nil, over host: UIViewController? = nil,
                   onTap: (() -> Void)? = nil) {
        toast?.removeFromSuperview()
        toastAction = onTap
        let label = UILabel()
        label.text = text
        label.font = UIFontMetrics(forTextStyle: .subheadline).scaledFont(for: .systemFont(ofSize: 15, weight: .semibold))
        label.adjustsFontForContentSizeCategory = true
        label.textColor = UIColor(Prism.ink0)
        label.numberOfLines = 2
        label.textAlignment = .center
        let stack = UIStackView(arrangedSubviews: [label])
        if let symbol {
            let icon = UIImageView(image: UIImage(systemName: symbol, withConfiguration: UIImage.SymbolConfiguration(pointSize: 14, weight: .semibold)))
            icon.tintColor = UIColor(Prism.ink1)
            icon.setContentHuggingPriority(.required, for: .horizontal)
            stack.insertArrangedSubview(icon, at: 0)
        }
        stack.axis = .horizontal
        stack.spacing = 8
        stack.alignment = .center
        stack.translatesAutoresizingMaskIntoConstraints = false
        let pill = UIView()
        pill.backgroundColor = UIColor(Prism.void4).withAlphaComponent(0.96)
        pill.layer.cornerRadius = 22
        pill.layer.cornerCurve = .continuous
        pill.layer.shadowColor = UIColor.black.cgColor
        pill.layer.shadowOpacity = 0.25
        pill.layer.shadowRadius = 12
        pill.layer.shadowOffset = CGSize(width: 0, height: 4)
        pill.isAccessibilityElement = true
        pill.isUserInteractionEnabled = onTap != nil           // (one with nothing to do lets the page under it keep its taps)
        if onTap != nil {
            pill.addGestureRecognizer(UITapGestureRecognizer(target: self, action: #selector(toastTapped)))
            pill.accessibilityTraits = .button
            pill.accessibilityHint = hint
        }
        pill.accessibilityLabel = text
        pill.accessibilityIdentifier = "toast"
        pill.translatesAutoresizingMaskIntoConstraints = false
        pill.addSubview(stack)
        let overlay = host === self ? nil : host?.viewIfLoaded
        let widthGuide = overlay ?? paneContainer
        (overlay ?? view).addSubview(pill)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: pill.leadingAnchor, constant: 18),
            stack.trailingAnchor.constraint(equalTo: pill.trailingAnchor, constant: -18),
            stack.topAnchor.constraint(equalTo: pill.topAnchor, constant: 12),
            stack.bottomAnchor.constraint(equalTo: pill.bottomAnchor, constant: -12),
            pill.centerXAnchor.constraint(equalTo: widthGuide.centerXAnchor),
            pill.bottomAnchor.constraint(equalTo: overlay?.safeAreaLayoutGuide.bottomAnchor ?? aboveBar.bottomAnchor,
                                         constant: overlay == nil ? -12 : -68),
            pill.widthAnchor.constraint(lessThanOrEqualTo: widthGuide.widthAnchor, constant: -48),
        ])
        toast = pill
        pill.alpha = 0
        pill.transform = CGAffineTransform(translationX: 0, y: 8)
        UIView.animate(withDuration: 0.22) { pill.alpha = 1; pill.transform = .identity }
        UIAccessibility.post(notification: .announcement, argument: text)
        DispatchQueue.main.asyncAfter(deadline: .now() + (onTap != nil ? max(UITestHooks.toastSeconds, 6) : UITestHooks.toastSeconds)) { [weak pill] in
            UIView.animate(withDuration: 0.25, animations: { pill?.alpha = 0 }) { _ in pill?.removeFromSuperview() }
        }
    }

    // MARK: Hardware keyboard

    override var keyCommands: [UIKeyCommand]? {
        // (Locked Private Browsing: a keyboard does not drive a page that is hidden: ⌘W would close it, ⌘L open its address)
        guard !(environment.privateLock.isLocked && state.isPrivate) else { return [] }
        return [
            UIKeyCommand(title: "New Tab", action: #selector(keyNewTab), input: "t", modifierFlags: .command),
            UIKeyCommand(title: "New Private Tab", action: #selector(keyNewPrivateTab), input: "n", modifierFlags: [.command, .shift]),
            UIKeyCommand(title: "Close Tab", action: #selector(keyCloseTab), input: "w", modifierFlags: .command),
            UIKeyCommand(title: "Open Location", action: #selector(keyAddress), input: "l", modifierFlags: .command),
            UIKeyCommand(title: "Pin or Unpin", action: #selector(keyPin), input: "d", modifierFlags: .command),
            UIKeyCommand(title: "Reload", action: #selector(keyReload), input: "r", modifierFlags: .command),
            UIKeyCommand(title: "Show All Tabs", action: #selector(keyAllTabs), input: "\\", modifierFlags: [.command, .shift]),
            Self.priority(UIKeyCommand(title: "Show Next Tab", action: #selector(keyNextTab), input: "\t", modifierFlags: .control)),
            Self.priority(UIKeyCommand(title: "Show Previous Tab", action: #selector(keyPreviousTab), input: "\t", modifierFlags: [.control, .shift])),
            Self.alias(UIKeyCommand(title: "Show Next Tab", action: #selector(keyNextTab), input: "]", modifierFlags: [.command, .shift])),
            Self.alias(UIKeyCommand(title: "Show Previous Tab", action: #selector(keyPreviousTab), input: "[", modifierFlags: [.command, .shift])),
            UIKeyCommand(title: "Back", action: #selector(keyBack), input: "[", modifierFlags: .command),
            UIKeyCommand(title: "Forward", action: #selector(keyForward), input: "]", modifierFlags: .command),
            UIKeyCommand(title: "Find in Page", action: #selector(keyFind), input: "f", modifierFlags: .command),
        ] + (layout.hasDrawer || isWide ? [UIKeyCommand(title: (isWide ? sidebarShown : drawerIsOpen) ? "Hide Sidebar" : "Show Sidebar", action: #selector(keySidebar), input: "l", modifierFlags: [.command, .shift])] : [])
            + (UIApplication.shared.supportsMultipleScenes ? [UIKeyCommand(title: "New Window", action: #selector(keyNewWindow), input: "n", modifierFlags: [.command, .alternate])] : []) + (1...9).map { number in
            UIKeyCommand(title: number == 9 ? "Show Last Tab" : "Show Tab \(number)", action: #selector(keyTabNumber(_:)), input: "\(number)", modifierFlags: .command)
        }
    }
    // (A shortcut reaches this controller through the responder chain of a sheet presented from it: with a sheet, the switcher or a card up, it must not act
    // on the page behind it, or stack a second sheet over the first.)
    private var keysAreFree: Bool { presentedViewController == nil && !drawerIsOpen }

    /// A shortcut this window may not act on now is switched off, not answered with nothing: a command that does nothing still takes the key (⌃Tab asks to win over the
    /// system's own use of it), and the control that has the focus under the sheet never gets it. Asked by UIKit for every key command before it is run, and by the menu.
    override func canPerformAction(_ action: Selector, withSender sender: Any?) -> Bool {
        guard let free = keyAvailability(of: action) else { return super.canPerformAction(action, withSender: sender) }
        return free && super.canPerformAction(action, withSender: sender)
    }

    /// Whether the window may act on the shortcut now; `nil` for an action that is not one of its shortcuts.
    func keyAvailability(of action: Selector) -> Bool? {
        switch action {
        case #selector(keyNewTab), #selector(keyNewPrivateTab): return newTabKeysAreFree
        case #selector(keyCloseTab), #selector(keyAddress), #selector(keyPin), #selector(keyReload), #selector(keyBack), #selector(keyForward), #selector(keyFind),
             #selector(keyAllTabs), #selector(keyNextTab), #selector(keyPreviousTab), #selector(keyTabNumber(_:)), #selector(keyNewWindow):
            return keysAreFree
        default: return nil
        }
    }
    /// A new tab can also be asked for from the tab switcher (as in Safari's tab overview); with a sheet over it, no.
    private var newTabKeysAreFree: Bool { !drawerIsOpen && (presentedViewController == nil || (switcherIsUp && presentedViewController?.presentedViewController == nil)) }
    /// A key the system also uses (Tab moves the focus on an iPad with a keyboard): ours wins.
    private static func priority(_ command: UIKeyCommand) -> UIKeyCommand { command.wantsPriorityOverSystemBehavior = true; return command }
    /// The same key as another, kept out of the list of shortcuts the system shows (it still works).
    private static func alias(_ command: UIKeyCommand) -> UIKeyCommand { command.attributes = .hidden; return command }
    @objc private func keyNewTab() { if newTabKeysAreFree { startNewTab() } }
    @objc private func keyCloseTab() { if keysAreFree, let id = state.activeNodeID { closeTab(id, announce: true) } }
    @objc private func keyAddress() { if keysAreFree { presentSearch(.edit) } }
    @objc private func keyPin() { if keysAreFree, let id = state.activeNodeID, !store.isPrivate(id) { store.togglePin(id) } }
    @objc private func keyNewPrivateTab() { if newTabKeysAreFree { startNewPrivateTab() } }
    @objc private func keyReload() { if keysAreFree { activeSession?.reload() } }
    @objc private func keyBack() { if keysAreFree { activeSession?.goBack() } }
    @objc private func keyForward() { if keysAreFree { activeSession?.goForward() } }
    @objc private func keyFind() {
        guard keysAreFree, let web = activeSession?.webView else { return }
        web.isFindInteractionEnabled = true
        web.findInteraction?.presentFindNavigator(showingReplace: false)
    }
    @objc private func keyAllTabs() { if keysAreFree { presentTabSwitcher() } }
    /// ⌘⇧L (Safari's): the sidebar drawer in and out (Esc closes it too: the drawer reads that itself). Where the sidebar is beside the page, or a phone's sheet, there is nothing to move.
    @objc private func keySidebar() {
        guard layout.hasDrawer || isWide, presentedViewController == nil else { return }
        toggleSidebar()
    }
    /// A second window of the app (the scene manifest allows several): it opens on its own Space and page, and pages are never in two windows at once.
    @objc private func keyNewWindow() {
        guard keysAreFree, UIApplication.shared.supportsMultipleScenes else { return }
        UIApplication.shared.activateSceneSession(for: UISceneSessionActivationRequest(role: .windowApplication))
    }

    /// The tabs a key moves between: the private ones on the private side, the phone's otherwise; never a page another window is showing (a key would
    /// take it from that window, which then has to move on).
    private func tabsForKeys() -> [Node] {
        let privateSide = state.isPrivate || state.activeNodeID.map(store.isPrivate) == true
        let elsewhere = environment.shownNodeIDs.subtracting(visibleNodeIDs)
        return KeyTabs.candidates(privateSide ? store.privateTabs : store.phoneTabs(), elsewhere: elsewhere, panes: { [self] in pagesShown(for: $0) })
    }

    private func goToTab(offset step: Int) {
        guard keysAreFree else { return }
        let tabs = tabsForKeys()
        guard !tabs.isEmpty else { return }
        let target: Int
        if let current = state.activeNodeID, let index = tabs.firstIndex(where: { $0.id == current }) {
            guard tabs.count > 1 else { return }
            target = (index + step + tabs.count) % tabs.count            // round the end, as a browser's ⌃Tab does
        } else {
            target = step > 0 ? 0 : tabs.count - 1                       // (on a pin, or on nothing: the nearest end, as the bar's swipe does)
        }
        slide(towards: step) { self.select(tabs[target].id) }
    }
    @objc private func keyNextTab() { goToTab(offset: 1) }
    @objc private func keyPreviousTab() { goToTab(offset: -1) }

    /// ⌘1 to ⌘8 go to that tab, ⌘9 to the last, as in Safari.
    @objc private func keyTabNumber(_ command: UIKeyCommand) {
        guard keysAreFree, let input = command.input, let number = Int(input) else { return }
        let tabs = tabsForKeys()
        guard !tabs.isEmpty else { return }
        let index = number == 9 ? tabs.count - 1 : number - 1
        guard tabs.indices.contains(index), tabs[index].id != state.activeNodeID else { return }
        select(tabs[index].id)
    }
}

/// Lets a sheet's own buttons dismiss that sheet (the SwiftUI view is made before its hosting controller).
@MainActor
private final class PresentedBox {
    weak var controller: UIViewController?
}

/// Keeps a popover a popover on a phone (iOS would show it as a sheet there).
@MainActor
private final class KeepPopover: NSObject, UIPopoverPresentationControllerDelegate {
    /// The person tapped outside and the popover closed.
    var onDismiss: (() -> Void)?
    func adaptivePresentationStyle(for controller: UIPresentationController, traitCollection: UITraitCollection) -> UIModalPresentationStyle { .none }
    func popoverPresentationControllerDidDismissPopover(_ popoverPresentationController: UIPopoverPresentationController) { onDismiss?() }
}


/// Over the page while a tab is carried out of the sidebar: the tab's name under the finger, and the half of the page it would take (and what it would be).
@MainActor
private final class SplitDropHint: UIView {
    private let half = UIView()
    private let words = UILabel()
    private let carried = UILabel()

    override init(frame: CGRect) {
        super.init(frame: frame)
        isUserInteractionEnabled = false
        accessibilityIdentifier = "splitDropHint"
        half.layer.cornerRadius = 16
        half.layer.cornerCurve = .continuous
        half.layer.borderWidth = 2
        half.layer.borderColor = UIColor.tintColor.cgColor
        half.backgroundColor = UIColor.tintColor.withAlphaComponent(0.16)
        half.accessibilityIdentifier = "splitDropHalf"
        words.font = .systemFont(ofSize: 17, weight: .semibold)
        words.textColor = .tintColor
        words.textAlignment = .center
        half.addSubview(words)
        addSubview(half)
        carried.font = .systemFont(ofSize: 15, weight: .medium)
        carried.textColor = .label
        carried.backgroundColor = UIColor.secondarySystemBackground.withAlphaComponent(0.96)
        carried.layer.cornerRadius = 17
        carried.layer.masksToBounds = true
        carried.textAlignment = .center
        carried.accessibilityIdentifier = "carriedTab"
        addSubview(carried)
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    func update(title: String, side: PageSide?, page: CGRect, finger: CGPoint) {
        carried.text = "  \(title)  "
        carried.sizeToFit()
        carried.frame.size = CGSize(width: min(carried.bounds.width + 12, 260), height: 34)
        carried.center = finger                  // (the carried tab's own place: the sidebar's `SidebarDragState.location`, held above a finger already)
        half.isHidden = side == nil
        guard let side else { return }
        let width = page.width / 2
        half.frame = CGRect(x: side == .left ? page.minX : page.minX + width, y: page.minY, width: width, height: page.height).insetBy(dx: 8, dy: 8)
        words.text = side == .left ? "Split Left" : "Split Right"
        words.frame = half.bounds
        half.accessibilityLabel = words.text
    }
}
