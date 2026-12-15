import SwiftUI
import UIKit

/// The bottom bar, as on Arc for iPhone: the phone's tabs on the left (the Spaces are in the tab switcher), a new tab in the middle, and the page's
/// actions behind the chevron on the right. It shows no address: the chevron's sheet does. While a page scrolls it collapses to the page's
/// host (Collapse Bottom Bar); a tap brings it back.
final class BottomBarView: UIView {
    static let expandedHeight: CGFloat = 60
    static let collapsedHeight: CGFloat = 28

    var onTabs: (() -> Void)?
    var onNewTab: (() -> Void)?
    /// The + held (Arc's menu): Paste and Go opens what is on the clipboard in a new tab; the other entry is the other kind of new tab.
    var onPasteAndGo: (() -> Void)?
    var onNewPrivateTab: (() -> Void)?
    var onNewOrdinaryTab: (() -> Void)?
    var onPageMenu: (() -> Void)?
    var onExpand: (() -> Void)?
    /// The sidebar button's tap (a medium window, where the Spaces sidebar slides over the page).
    var onSidebar: (() -> Void)?

    /// The Space of the page on screen, as its icon: a tap opens that Space's page (`setSpace`).
    let spaceButton = UIButton(type: .system)
    var onSpace: (() -> Void)?
    /// The Space shown (nil for a private tab, which belongs to no Space, for the phone's own Space, and for a page in none). Along the bottom its button is the first control, before the
    /// tabs button (owner, 2026-12-01: as the sidebar button is in Safari and on the iPad); where the window has a sidebar button, that button wears the Space's icon instead.
    private(set) var markedSpace: Space?
    private var markedLook = ""
    /// The Space's own button along the bottom: not in a window with a sidebar button (that one wears the icon) or a wide window's column (which shows the Space).
    private var wantsStandaloneButton = true
    /// The bar is in the Space's colours.
    var isTinted: Bool { !spaceTint.isHidden }
    /// The Space's colours over the bar, and its icon beside the host while the bar is collapsed.
    private let spaceTint = UIView()
    private let spaceTintLayer = CAGradientLayer()
    private let collapsedMark = UIImageView()
    private lazy var tabsLeadingAfterSpace = tabsButton.leadingAnchor.constraint(equalTo: spaceButton.trailingAnchor, constant: 4)
    private lazy var spaceLeadingAtStart = spaceButton.leadingAnchor.constraint(equalTo: controls.leadingAnchor)

    let tabsButton = UIButton(type: .system)
    let newTabButton = UIButton(type: .system)
    let pageMenuButton = UIButton(type: .system)
    /// Shows and hides the Spaces sidebar (the drawer of a medium window, the column of a wide one): along the bottom it stands before the tabs button, in the side rail
    /// before the tabs button too, at the top (`setSidebarButton` says where there is one).
    let sidebarButton = UIButton(type: .system)
    private var sidebarInBar = false
    private var sidebarInRail = false
    /// What the rail's last layout was made for (`layoutRail`).
    private var railDirection = (towardsLeft: true, groupAtBottom: true)
    /// The tabs button at the bar's leading end, or after the sidebar button when there is one.
    private lazy var tabsLeadingAlone = tabsButton.leadingAnchor.constraint(equalTo: controls.leadingAnchor)
    private lazy var tabsLeadingAfterSidebar = tabsButton.leadingAnchor.constraint(equalTo: sidebarButton.trailingAnchor, constant: 4)
    private let hostLabel = UILabel()
    private let blur = UIVisualEffectView(effect: UIBlurEffect(style: .systemChromeMaterial))
    private let controls = UIView()
    private var heightConstraint: NSLayoutConstraint!
    /// Where the controls stand: along the bottom, or in the system's side column (a rail: the iPhone Duo's).
    enum Placement: Equatable {
        case bottom
        /// The bar's controls stand in a column, in the order they have along the bottom turned to run top to bottom (tabs, +, page menu), gathered at the end of
        /// the column away from the camera (`groupAtBottom`: the camera is at the top); the + keeps its capsule, its length now the height. `towardsLeft`: the
        /// column is on the right, so "open the page menu" points left, at the page.
        case rail(towardsLeft: Bool, groupAtBottom: Bool)
    }
    private(set) var placement: Placement = .bottom
    private var bottomConstraints: [NSLayoutConstraint] = []
    private var railConstraints: [NSLayoutConstraint] = []
    private(set) var isCollapsed = false
    /// A private tab is on screen: the bar is dark, whatever the system's appearance, and its + is the private tab's colour.
    private(set) var isPrivate = false
    /// The pictures the tabs button shows (see `setPreviews`), to draw it again only when they change.
    private var previews: [UIImage?] = []
    static let privateTint = UIColor(hex: 0x5B3FD9)
    static let privateGround = UIColor(hex: 0x1A1430)

    override init(frame: CGRect) {
        super.init(frame: frame)
        setUp()
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    private func setUp() {
        accessibilityIdentifier = "bottomBar"
        blur.translatesAutoresizingMaskIntoConstraints = false
        addSubview(blur)
        NSLayoutConstraint.activate([
            blur.topAnchor.constraint(equalTo: topAnchor), blur.bottomAnchor.constraint(equalTo: bottomAnchor),
            blur.leadingAnchor.constraint(equalTo: leadingAnchor), blur.trailingAnchor.constraint(equalTo: trailingAnchor),
        ])

        spaceTint.isUserInteractionEnabled = false
        spaceTint.isHidden = true
        spaceTint.translatesAutoresizingMaskIntoConstraints = false
        spaceTintLayer.startPoint = CGPoint(x: 0, y: 0.5)
        spaceTintLayer.endPoint = CGPoint(x: 1, y: 0.5)
        spaceTint.layer.addSublayer(spaceTintLayer)
        addSubview(spaceTint)
        NSLayoutConstraint.activate([
            spaceTint.topAnchor.constraint(equalTo: topAnchor), spaceTint.bottomAnchor.constraint(equalTo: bottomAnchor),
            spaceTint.leadingAnchor.constraint(equalTo: leadingAnchor), spaceTint.trailingAnchor.constraint(equalTo: trailingAnchor),
        ])

        var tabs = UIButton.Configuration.plain()
        tabs.image = Self.tabsIcon
        tabs.baseForegroundColor = .label
        tabsButton.configuration = tabs
        tabsButton.accessibilityLabel = "Tabs"
        tabsButton.accessibilityHint = "Shows your open tabs"
        tabsButton.accessibilityIdentifier = "tabsButton"
        tabsButton.addAction(UIAction { [weak self] _ in self?.onTabs?() }, for: .touchUpInside)

        var plus = UIButton.Configuration.filled()
        plus.image = UIImage(systemName: "plus", withConfiguration: UIImage.SymbolConfiguration(pointSize: 20, weight: .semibold))
        plus.baseBackgroundColor = Chrome.control
        plus.baseForegroundColor = .label
        plus.cornerStyle = .capsule
        newTabButton.configuration = plus
        newTabButton.accessibilityLabel = "New Tab"
        newTabButton.accessibilityIdentifier = "newTabButton"
        newTabButton.addAction(UIAction { [weak self] _ in self?.onNewTab?() }, for: .touchUpInside)
        // a tap opens the search sheet; a hold shows the menu (built each time it is held, for what is on the clipboard then)
        newTabButton.menu = UIMenu(children: [UIDeferredMenuElement.uncached { [weak self] completion in
            // (whether the clipboard holds something is asked without reading it, so there is no "Allow Paste" until Paste and Go is chosen)
            let board = UIPasteboard.general
            completion(self?.newTabMenu(clipboardHasSomething: board.hasURLs || board.hasStrings) ?? [])
        }])

        var chevron = UIButton.Configuration.filled()
        chevron.image = UIImage(systemName: "chevron.up", withConfiguration: UIImage.SymbolConfiguration(pointSize: 16, weight: .semibold))
        chevron.baseBackgroundColor = Chrome.control
        chevron.baseForegroundColor = .label
        chevron.cornerStyle = .capsule
        pageMenuButton.configuration = chevron
        pageMenuButton.accessibilityLabel = "Page"
        pageMenuButton.accessibilityIdentifier = "pageMenuButton"
        pageMenuButton.addAction(UIAction { [weak self] _ in self?.onPageMenu?() }, for: .touchUpInside)

        spaceButton.configuration = UIButton.Configuration.plain()
        spaceButton.accessibilityIdentifier = "spaceMarkButton"
        spaceButton.accessibilityHint = "Opens this Space"
        spaceButton.isHidden = true
        spaceButton.addAction(UIAction { [weak self] _ in self?.onSpace?() }, for: .touchUpInside)

        collapsedMark.translatesAutoresizingMaskIntoConstraints = false
        collapsedMark.alpha = 0
        collapsedMark.isAccessibilityElement = false
        addSubview(collapsedMark)
        NSLayoutConstraint.activate([
            collapsedMark.leadingAnchor.constraint(equalTo: safeAreaLayoutGuide.leadingAnchor, constant: 16),
            collapsedMark.topAnchor.constraint(equalTo: topAnchor, constant: 6),
            collapsedMark.widthAnchor.constraint(equalToConstant: 15), collapsedMark.heightAnchor.constraint(equalToConstant: 15),
        ])

        var sidebar = UIButton.Configuration.plain()
        sidebar.image = UIImage(systemName: "sidebar.leading", withConfiguration: UIImage.SymbolConfiguration(pointSize: 20, weight: .regular))
        sidebar.baseForegroundColor = .label
        sidebarButton.configuration = sidebar
        sidebarButton.accessibilityLabel = "Sidebar"
        sidebarButton.accessibilityHint = "Shows your Spaces and open tabs"
        sidebarButton.accessibilityIdentifier = "sidebarButton"
        sidebarButton.isHidden = true
        sidebarButton.addAction(UIAction { [weak self] _ in self?.onSidebar?() }, for: .touchUpInside)

        hostLabel.font = .systemFont(ofSize: 12, weight: .semibold)
        hostLabel.textColor = .secondaryLabel
        hostLabel.textAlignment = .center
        hostLabel.lineBreakMode = .byTruncatingMiddle
        hostLabel.alpha = 0
        hostLabel.isAccessibilityElement = false
        hostLabel.accessibilityIdentifier = "addressLabel"
        hostLabel.translatesAutoresizingMaskIntoConstraints = false
        addSubview(hostLabel)

        controls.translatesAutoresizingMaskIntoConstraints = false
        addSubview(controls)
        for button in [tabsButton, newTabButton, pageMenuButton, sidebarButton, spaceButton] {
            button.translatesAutoresizingMaskIntoConstraints = false
            controls.addSubview(button)
        }
        heightConstraint = controls.heightAnchor.constraint(equalToConstant: Self.expandedHeight - 16)
        // (the controls keep clear of the side safe areas: a phone on its side has the notch there)
        bottomConstraints = [
            controls.topAnchor.constraint(equalTo: topAnchor, constant: 8),
            controls.leadingAnchor.constraint(equalTo: safeAreaLayoutGuide.leadingAnchor, constant: 16),
            controls.trailingAnchor.constraint(equalTo: safeAreaLayoutGuide.trailingAnchor, constant: -16),
            controls.bottomAnchor.constraint(equalTo: safeAreaLayoutGuide.bottomAnchor, constant: -8),
            heightConstraint,

            tabsLeadingAlone,
            tabsButton.centerYAnchor.constraint(equalTo: controls.centerYAnchor),
            tabsButton.widthAnchor.constraint(equalToConstant: 48), tabsButton.heightAnchor.constraint(equalToConstant: 44),

            // (the sidebar button first, as in Safari, then the tabs button: the tabs button stands at the bar's end when there is no sidebar button)
            sidebarButton.leadingAnchor.constraint(equalTo: controls.leadingAnchor),
            sidebarButton.centerYAnchor.constraint(equalTo: controls.centerYAnchor),
            sidebarButton.widthAnchor.constraint(equalToConstant: 48), sidebarButton.heightAnchor.constraint(equalToConstant: 44),

            spaceButton.centerYAnchor.constraint(equalTo: controls.centerYAnchor),
            spaceButton.widthAnchor.constraint(equalToConstant: 36), spaceButton.heightAnchor.constraint(equalToConstant: 36),

            newTabButton.centerXAnchor.constraint(equalTo: controls.centerXAnchor),
            newTabButton.centerYAnchor.constraint(equalTo: controls.centerYAnchor),
            newTabButton.widthAnchor.constraint(equalToConstant: 92), newTabButton.heightAnchor.constraint(equalToConstant: 44),

            pageMenuButton.trailingAnchor.constraint(equalTo: controls.trailingAnchor),
            pageMenuButton.centerYAnchor.constraint(equalTo: controls.centerYAnchor),
            pageMenuButton.widthAnchor.constraint(equalToConstant: 44), pageMenuButton.heightAnchor.constraint(equalToConstant: 44),
        ]
        NSLayoutConstraint.activate(bottomConstraints + [
            hostLabel.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 40),
            hostLabel.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -40),
            hostLabel.topAnchor.constraint(equalTo: topAnchor, constant: 6),
        ])
        let tap = UITapGestureRecognizer(target: self, action: #selector(tappedWhileCollapsed))
        tap.cancelsTouchesInView = false
        addGestureRecognizer(tap)
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        spaceTintLayer.frame = spaceTint.bounds
    }

    /// Moves the controls between the bottom bar and the side rail. The bar's own position is the browser's to set; this only lays out what is inside it.
    func setPlacement(_ new: Placement) {
        guard new != placement else { return }
        placement = new
        NSLayoutConstraint.deactivate(railConstraints)
        railConstraints = []
        var chevron = pageMenuButton.configuration
        switch new {
        case .bottom:
            NSLayoutConstraint.activate(bottomConstraints)
            blur.isHidden = false
            tabsButton.backgroundColor = nil
            tabsButton.layer.cornerRadius = 0
            sidebarButton.backgroundColor = nil
            sidebarButton.layer.cornerRadius = 0
            chevron?.image = UIImage(systemName: "chevron.up", withConfiguration: UIImage.SymbolConfiguration(pointSize: 16, weight: .semibold))
            for button in [tabsButton, newTabButton, pageMenuButton] { button.accessibilityElementsHidden = false }
            controls.isUserInteractionEnabled = true
            controls.alpha = 1
            hostLabel.alpha = isCollapsed ? 1 : 0
        case .rail(let towardsLeft, let groupAtBottom):
            // (the bar's two alternative leading constraints first: left active while the rail's are installed, they cannot both hold)
            tabsLeadingAfterSidebar.isActive = false
            tabsLeadingAlone.isActive = false
            NSLayoutConstraint.deactivate(bottomConstraints)
            if isCollapsed { isCollapsed = false; heightConstraint.constant = Self.expandedHeight - 16 }      // (the rail never collapses: the bar is whole when it comes back)
            blur.isHidden = true                              // the column is the system's: the rail floats on the page's own ground
            tabsButton.backgroundColor = Chrome.control
            tabsButton.layer.cornerRadius = Self.railWidth / 2
            chevron?.image = UIImage(systemName: towardsLeft ? "chevron.left" : "chevron.right", withConfiguration: UIImage.SymbolConfiguration(pointSize: 16, weight: .semibold))
            controls.isUserInteractionEnabled = true
            controls.alpha = 1
            hostLabel.alpha = 0
            collapsedMark.alpha = 0
            sidebarButton.backgroundColor = Chrome.control
            sidebarButton.layer.cornerRadius = Self.railWidth / 2
            railDirection = (towardsLeft, groupAtBottom)
            layoutRail()
        }
        pageMenuButton.configuration = chevron
        updateSidebarButton()
        superview?.setNeedsLayout()
    }

    /// The rail's buttons, in the order of the bottom bar turned a quarter: the buttons' widths and heights swap (the tabs 48x44 -> 44x48, the + 92x44 -> 44x92, the page
    /// menu 44x44), the left button is the top one, the right one the bottom one, and the + stands between them; the sidebar button, when there is one, is above them
    /// all. They stand together, 14 pt apart, at the end of the column away from the camera, clear of the corner (targets at the very ends of a side bar are the
    /// slow ones to hit).
    private func layoutRail() {
        guard case .rail = placement else { return }
        NSLayoutConstraint.deactivate(railConstraints)
        let w = Self.railWidth, gap: CGFloat = 14, margin: CGFloat = 24
        var all = [
            controls.topAnchor.constraint(equalTo: topAnchor, constant: 8), controls.bottomAnchor.constraint(equalTo: bottomAnchor, constant: -8),
            controls.leadingAnchor.constraint(equalTo: leadingAnchor), controls.trailingAnchor.constraint(equalTo: trailingAnchor),
            tabsButton.centerXAnchor.constraint(equalTo: controls.centerXAnchor), tabsButton.widthAnchor.constraint(equalToConstant: w), tabsButton.heightAnchor.constraint(equalToConstant: 48),
            newTabButton.centerXAnchor.constraint(equalTo: controls.centerXAnchor), newTabButton.widthAnchor.constraint(equalToConstant: w), newTabButton.heightAnchor.constraint(equalToConstant: 92),
            pageMenuButton.centerXAnchor.constraint(equalTo: controls.centerXAnchor), pageMenuButton.widthAnchor.constraint(equalToConstant: w), pageMenuButton.heightAnchor.constraint(equalToConstant: 44),
            newTabButton.topAnchor.constraint(equalTo: tabsButton.bottomAnchor, constant: gap),
            pageMenuButton.topAnchor.constraint(equalTo: newTabButton.bottomAnchor, constant: gap),
        ]
        let top: UIView = spaceShown ? spaceButton : (sidebarInRail ? sidebarButton : tabsButton)
        if spaceShown {
            all += [spaceButton.centerXAnchor.constraint(equalTo: controls.centerXAnchor), spaceButton.widthAnchor.constraint(equalToConstant: w), spaceButton.heightAnchor.constraint(equalToConstant: w),
                    tabsButton.topAnchor.constraint(equalTo: spaceButton.bottomAnchor, constant: gap)]
        } else if sidebarInRail {
            all += [sidebarButton.centerXAnchor.constraint(equalTo: controls.centerXAnchor), sidebarButton.widthAnchor.constraint(equalToConstant: w), sidebarButton.heightAnchor.constraint(equalToConstant: 48),
                    tabsButton.topAnchor.constraint(equalTo: sidebarButton.bottomAnchor, constant: gap)]
        }
        all.append(railDirection.groupAtBottom ? pageMenuButton.bottomAnchor.constraint(equalTo: controls.bottomAnchor, constant: -margin)
                                                : top.topAnchor.constraint(equalTo: controls.topAnchor, constant: margin))
        railConstraints = all
        NSLayoutConstraint.activate(all)
    }

    /// Where the window has a sidebar button: along the bottom (a medium window's drawer; a wide window's column while it is hidden, so that the way back is at the
    /// bottom left of the screen), and in the side rail (a wide window's column, hidden or shown).
    func setSidebarButton(inBar: Bool, inRail: Bool, columnShown: Bool? = nil) {
        sidebarButton.accessibilityLabel = columnShown == nil ? "Sidebar" : columnShown == true ? "Hide Sidebar" : "Show Sidebar"
        sidebarButton.accessibilityHint = columnShown == nil ? "Shows your Spaces and open tabs" : nil
        guard inBar != sidebarInBar || inRail != sidebarInRail else { return }
        sidebarInBar = inBar
        sidebarInRail = inRail
        layoutRail()
        updateSidebarButton()
        superview?.setNeedsLayout()
    }

    private func updateSidebarButton() {
        let shown = placement == .bottom ? sidebarInBar : sidebarInRail
        sidebarButton.isHidden = !shown
        sidebarButton.accessibilityElementsHidden = !shown
        updateLeading()
    }

    /// The Space's own button: a window with a sidebar button (a drawer, a wide window's hidden column) has the Space's icon on that button instead.
    private var spaceShown: Bool { markedSpace != nil && wantsStandaloneButton && !sidebarInBar && !sidebarInRail }

    /// What stands at the bar's left end: the Space button first when there is one, then the tabs button (the tabs button has one leading edge, so one set of constraints at a time).
    private func updateLeading() {
        spaceButton.isHidden = !spaceShown
        spaceButton.accessibilityElementsHidden = !spaceShown
        let all = [tabsLeadingAfterSidebar, tabsLeadingAlone, tabsLeadingAfterSpace, spaceLeadingAtStart]
        guard placement == .bottom else {                      // (in the rail the bottom constraints are off altogether; the rail's own are made again)
            NSLayoutConstraint.deactivate(all)
            if case .rail = placement { layoutRail() }
            return
        }
        NSLayoutConstraint.deactivate(all)
        if sidebarInBar { tabsLeadingAfterSidebar.isActive = true }
        else if spaceShown { spaceLeadingAtStart.isActive = true; tabsLeadingAfterSpace.isActive = true }
        else { tabsLeadingAlone.isActive = true }
        setNeedsLayout()
        superview?.setNeedsLayout()
    }

    /// The sidebar button's picture: the Space's icon while a Space is marked (so that the way to the sidebar says which Space it shows), else the sidebar symbol.
    private func updateSidebarGlyph() {
        var configuration = sidebarButton.configuration
        if let space = markedSpace {
            configuration?.image = Self.badge(of: space, size: 28)
            sidebarButton.accessibilityValue = space.name
        } else {
            configuration?.image = UIImage(systemName: "sidebar.leading", withConfiguration: UIImage.SymbolConfiguration(pointSize: 20, weight: .regular))
            sidebarButton.accessibilityValue = nil
        }
        sidebarButton.configuration = configuration
    }

    /// The Space of the page on screen: its colours tint the bar, its icon is the button that opens its page, and a small copy of the icon stands beside the host while the bar is
    /// collapsed (so reading down a page never loses which Space it is in). `nil`: none (a private tab, a window with its own sidebar).
    func setSpace(_ space: Space?, standaloneButton: Bool = true) {
        let look = (space.map { "\($0.id)|\($0.symbol)|\($0.themeID)|\($0.name)" } ?? "") + (standaloneButton ? "|button" : "")
        guard look != markedLook else { return }
        markedLook = look
        markedSpace = space
        wantsStandaloneButton = standaloneButton
        defer { updateSidebarGlyph() }
        guard let space else {
            spaceTint.isHidden = true
            collapsedMark.image = nil
            collapsedMark.alpha = 0
            updateLeading()
            return
        }
        let theme = SpaceTheme.theme(space.themeID)
        spaceTintLayer.colors = [UIColor(hex: theme.a).withAlphaComponent(0.30).cgColor, UIColor(hex: theme.b).withAlphaComponent(0.30).cgColor]
        spaceTint.isHidden = isPrivate
        spaceButton.configuration?.image = Self.badge(of: space, size: 30)
        spaceButton.accessibilityLabel = "Space: \(space.name)"
        spaceButton.accessibilityValue = space.name
        collapsedMark.image = Self.badge(of: space, size: 15)
        collapsedMark.alpha = isCollapsed ? 1 : 0
        updateLeading()
    }

    /// A Space's icon on its colours, as a picture for a button (the same drawing as in the Spaces sheet).
    private static func badge(of space: Space, size: CGFloat) -> UIImage? {
        let renderer = ImageRenderer(content: SpaceBadge(space: space, size: size))
        renderer.scale = UIScreen.main.scale
        return renderer.uiImage?.withRenderingMode(.alwaysOriginal)
    }

    /// The rail's buttons are as wide as the bottom bar's are tall.
    static let railWidth: CGFloat = 44

    /// What holding the + offers: Paste and Go when the clipboard holds something (an address opens, words are searched for), and the other kind of new tab.
    private func newTabMenu(clipboardHasSomething: Bool) -> [UIMenuElement] {
        var items: [UIMenuElement] = []
        if clipboardHasSomething {
            items.append(UIAction(title: "Paste and Go", image: UIImage(systemName: "doc.on.clipboard"), identifier: UIAction.Identifier("pasteAndGo")) { [weak self] _ in self?.onPasteAndGo?() })
        }
        if isPrivate {
            items.append(UIAction(title: "New Tab", image: UIImage(systemName: "plus.square"), identifier: UIAction.Identifier("newOrdinaryTab")) { [weak self] _ in self?.onNewOrdinaryTab?() })
        } else {
            items.append(UIAction(title: "New Private Tab", image: UIImage(systemName: "eyeglasses"), identifier: UIAction.Identifier("newPrivateTab")) { [weak self] _ in self?.onNewPrivateTab?() })
        }
        return items
    }

    @objc private func tappedWhileCollapsed() {
        if isCollapsed { onExpand?() }
    }

    // MARK: State

    /// A private tab on screen, or not: a dark bar with a violet + (on a dark system the bar alone would not tell them apart).
    func setPrivate(_ on: Bool) {
        guard on != isPrivate else { return }
        isPrivate = on
        overrideUserInterfaceStyle = on ? .dark : .unspecified
        // (a dark material over a light page comes out grey: private is a solid colour of its own, the private switcher's)
        spaceTint.isHidden = on || markedSpace == nil
        blur.effect = on ? nil : UIBlurEffect(style: .systemChromeMaterial)
        blur.backgroundColor = on ? Self.privateGround : nil
        var plus = newTabButton.configuration
        plus?.baseBackgroundColor = on ? Self.privateTint : Chrome.control
        plus?.baseForegroundColor = on ? .white : .label
        newTabButton.configuration = plus
        newTabButton.accessibilityLabel = on ? "New Private Tab" : "New Tab"
        tabsButton.accessibilityHint = on ? "Shows your private tabs" : "Shows your open tabs"
    }

    /// The tabs used last behind the one on screen (most recent first, at most two), as tiny cards in the tabs button, as on Arc; `nil` for one that has
    /// no picture yet (a plain card). None: the plain icon.
    func setPreviews(_ images: [UIImage?]) {
        let shown = Array(images.prefix(2))
        guard shown.count != previews.count || zip(shown, previews).contains(where: { $0 !== $1 }) else { return }
        previews = shown
        var tabs = tabsButton.configuration
        tabs?.image = shown.isEmpty ? Self.tabsIcon : Self.previewIcon(front: shown[0], back: shown.count > 1 ? shown[1] : nil, hasBack: shown.count > 1)
        tabsButton.configuration = tabs
    }

    /// What the bar says about the page: nothing on screen while expanded (the chevron's sheet shows the address), the host while collapsed.
    func update(url: URL?, tabCount: Int, hasPage: Bool = true) {
        pageMenuButton.isEnabled = hasPage                  // no tab open: nothing for the page sheet to act on
        let host = URLResolver.displayHost(url)
        hostLabel.text = host
        pageMenuButton.accessibilityValue = host.isEmpty ? nil : host
        tabsButton.accessibilityValue = tabCount == 1 ? "1 tab" : "\(tabCount) tabs"
    }

    /// Animates between the full bar and the collapsed host line.
    func setCollapsed(_ collapsed: Bool, animated: Bool = true) {
        guard placement == .bottom, collapsed != isCollapsed else { return }       // (the rail never collapses)
        isCollapsed = collapsed
        heightConstraint.constant = (collapsed ? Self.collapsedHeight : Self.expandedHeight) - 16
        controls.isUserInteractionEnabled = !collapsed
        hostLabel.isAccessibilityElement = collapsed
        let changes = {
            self.controls.alpha = collapsed ? 0 : 1
            self.hostLabel.alpha = collapsed ? 1 : 0
            self.collapsedMark.alpha = collapsed && self.markedSpace != nil ? 1 : 0
            self.superview?.layoutIfNeeded()
        }
        if animated {
            UIView.animate(withDuration: 0.25, delay: 0, options: [.curveEaseInOut, .allowUserInteraction], animations: changes)
        } else { changes() }
    }

    var contentHeight: CGFloat { placement != .bottom ? 0 : (isCollapsed ? Self.collapsedHeight : Self.expandedHeight) }

    /// Two cards, the front one tilted over the back one (Arc's tab icon). A template image, so it takes the button's tint.
    static let tabsIcon: UIImage = {
        let size = CGSize(width: 32, height: 30)
        let image = UIGraphicsImageRenderer(size: size).image { context in
            let c = context.cgContext
            func card(centre: CGPoint, angle: CGFloat) -> UIBezierPath {
                let path = UIBezierPath(roundedRect: CGRect(x: -10, y: -10, width: 20, height: 20), cornerRadius: 5.5)
                path.apply(CGAffineTransform(rotationAngle: angle))
                path.apply(CGAffineTransform(translationX: centre.x, y: centre.y))
                return path
            }
            let back = card(centre: CGPoint(x: 12.5, y: 15.5), angle: -0.26)
            let front = card(centre: CGPoint(x: 19, y: 15), angle: 0.1)
            UIColor.black.withAlphaComponent(0.5).setFill()
            back.fill()
            c.setBlendMode(.clear)                  // a gap between the cards
            front.lineWidth = 3
            front.stroke()
            c.setBlendMode(.normal)
            UIColor.black.setFill()
            front.fill()
        }
        return image.withRenderingMode(.alwaysTemplate)
    }()

    /// The tabs icon with the pages behind: the same two cards (a little taller, as pages are), each showing the top of its page. A card with no picture is
    /// plain grey; with only one tab behind, the back card is plain.
    static func previewIcon(front: UIImage?, back: UIImage?, hasBack: Bool) -> UIImage {
        let size = CGSize(width: 34, height: 32)
        let cardRect = CGRect(x: -9.5, y: -12, width: 19, height: 24)
        let edge = UIColor(white: 0.5, alpha: 0.7)
        let image = UIGraphicsImageRenderer(size: size).image { context in
            let c = context.cgContext
            func card(_ centre: CGPoint, _ angle: CGFloat) -> UIBezierPath {
                let path = UIBezierPath(roundedRect: cardRect, cornerRadius: 4.5)
                path.apply(CGAffineTransform(rotationAngle: angle))
                path.apply(CGAffineTransform(translationX: centre.x, y: centre.y))
                return path
            }
            func draw(_ picture: UIImage?, _ centre: CGPoint, _ angle: CGFloat) {
                let path = card(centre, angle)
                c.saveGState()
                path.addClip()
                UIColor(white: 0.62, alpha: 1).setFill()
                path.fill()
                if let picture {
                    // the top of the page, the card's width across, turned with the card
                    c.translateBy(x: centre.x, y: centre.y)
                    c.rotate(by: angle)
                    let height = cardRect.width * picture.size.height / max(picture.size.width, 1)
                    picture.draw(in: CGRect(x: cardRect.minX, y: cardRect.minY, width: cardRect.width, height: max(height, cardRect.height)))
                }
                c.restoreGState()
                edge.setStroke()
                path.lineWidth = 1
                path.stroke()
            }
            let backCentre = CGPoint(x: 12.5, y: 16.5), frontCentre = CGPoint(x: 20.5, y: 16)
            draw(hasBack ? back : nil, backCentre, -0.26)
            let gap = card(frontCentre, 0.1)                     // a gap between the cards
            c.setBlendMode(.clear)
            gap.lineWidth = 3
            gap.stroke()
            c.setBlendMode(.normal)
            draw(front, frontCentre, 0.1)
        }
        return image.withRenderingMode(.alwaysOriginal)
    }
}

/// Colours of the browser's own controls.
enum Chrome {
    /// A control's fill on the bar: a light veil of the text colour, so it works on light and dark pages.
    static let control = UIColor { $0.userInterfaceStyle == .dark ? UIColor.white.withAlphaComponent(0.12) : UIColor.black.withAlphaComponent(0.06) }
}

extension UIColor {
    convenience init(hex: UInt32) {
        self.init(red: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255,
                  blue: CGFloat(hex & 0xFF) / 255, alpha: 1)
    }
}
