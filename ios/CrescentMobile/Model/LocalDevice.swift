import UIKit

/// What the phone's own Space is called and drawn as: the device it is on (owner, 2026-11-26: not "Home" but "This Phone", with the phone's icon). The
/// iOS app only ever runs on an iPhone or an iPad; the Android app will say the same in its own words.
@MainActor
enum LocalDevice {
    nonisolated static let phoneName = "This Phone", phoneSymbol = "iphone"
    nonisolated static let padName = "This iPad", padSymbol = "ipad"

    /// Whether this is the phone's (or iPad's) own Space, made on the device and not one of the person's Spaces from their computer: it is drawn plainly, with no icon or colours on the bar
    /// (owner, 2026-12-01). By its name and icon, so one the person renamed counts as one of theirs.
    nonisolated static func isLocal(_ space: Space) -> Bool {
        (space.name == phoneName && space.symbol == phoneSymbol) || (space.name == padName && space.symbol == padSymbol)
    }

    static var isPad: Bool { UIDevice.current.userInterfaceIdiom == .pad }
    static var spaceName: String { isPad ? padName : phoneName }
    /// An SF Symbol.
    static var spaceSymbol: String { isPad ? padSymbol : phoneSymbol }
}
