import Foundation

/// Which tabs the keyboard may move to. A tab that stands for a split (its front pane) brings the whole split with it where the window has room, so it may not be taken
/// while any of its panes is on screen in another window: selecting it would claim that pane too, and the other window would be moved off its page.
enum KeyTabs {
    /// `panes(id)` are the pages this window would show for that tab; `elsewhere` are the pages other windows are showing.
    static func candidates(_ tabs: [Node], elsewhere: Set<UUID>, panes: (UUID) -> [UUID]) -> [Node] {
        tabs.filter { Set(panes($0.id)).isDisjoint(with: elsewhere) }
    }
}
