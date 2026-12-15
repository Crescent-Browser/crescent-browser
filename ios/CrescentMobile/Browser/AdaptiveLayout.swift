import CoreGraphics

/// How the browser lays itself out in a window, decided from the window's own size and nothing else: never the device, its orientation or its size class.
/// A folding phone, an iPad window and a phone turned on its side are all just rectangles that can change while the app is open.
///
/// - `phone`: the bottom bar and sheets (a window under 560 pt wide, or under 500 pt tall: every phone in landscape).
/// - `medium`: the same chrome in a window with room to spare (560 to 799 pt: an iPad mini upright, the unfolded Duo upright); the tab switcher is a grid,
///   and the Spaces sidebar is a drawer that slides over the page (a sidebar beside the page would leave it too narrow).
/// - `wide`: the Spaces sidebar stands beside the page (800 pt and wider).
///
/// On a device whose system keeps its toolbars in a side column (the folding iPhone Duo, which says so through `UITraitCollection.verticalBarEdge`),
/// the controls stand in that column as a rail instead of in a bottom bar, whatever the tier.
struct AdaptiveLayout: Equatable {
    enum Tier: Equatable { case phone, medium, wide }
    enum BarEdge: Equatable { case none, leading, trailing }

    var tier: Tier
    /// Where the system's side column is, if there is one.
    var rail: BarEdge
    /// Too short for a bottom sheet to leave room for a page (a phone on its side).
    var short: Bool

    static let mediumMinWidth: CGFloat = 560
    static let wideMinWidth: CGFloat = 800
    static let shortHeight: CGFloat = 500
    static let sidebarWidth: CGFloat = 320
    /// The system's side column on the iPhone Duo: the page does not have it.
    static let railWidth: CGFloat = 84
    /// The least a pane of a split is let get; a window that cannot give every pane this much shows the focused pane alone.
    static let minimumPane: CGFloat = 300

    /// The width the sidebar takes (none unless wide).
    var sidebarWidth: CGFloat { tier == .wide ? Self.sidebarWidth : 0 }
    /// The window is big enough for the tab switcher to be a grid by default.
    var isLarge: Bool { tier != .phone }
    var hasRail: Bool { rail != .none }
    /// The Spaces sidebar slides over the page on demand (a medium window: too narrow to keep it beside the page, wide enough that a sheet is a poor use of it).
    /// Not where the controls stand in the system's side column: the drawer's button is in the bottom bar, and that window keeps the Spaces sheet.
    var hasDrawer: Bool { tier == .medium && !hasRail }

    /// `size` is the window; the side column, where there is one, is not the page's, so the tier is decided from what is left of the width.
    static func make(size: CGSize, barEdge: BarEdge = .none) -> AdaptiveLayout {
        let short = size.height < shortHeight
        let width = size.width - (barEdge == .none ? 0 : railWidth)
        let tier: Tier
        if short || width < mediumMinWidth { tier = .phone }
        else if width < wideMinWidth { tier = .medium }
        else { tier = .wide }
        return AdaptiveLayout(tier: tier, rail: barEdge, short: short)
    }

    /// Whether `paneCount` panes of a split can stand side by side in a page area this wide.
    static func splitFits(paneCount: Int, pageWidth: CGFloat) -> Bool {
        paneCount <= 1 || pageWidth >= minimumPane * CGFloat(paneCount)
    }
}
