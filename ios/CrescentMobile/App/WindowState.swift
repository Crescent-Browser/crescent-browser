import UIKit
import Observation

/// What one window is showing. Selection is per window and per device: the
/// desktop's focus never overwrites the phone's (MOB-TABS), and two iPad windows
/// can show different Spaces.
@MainActor
@Observable
final class WindowState {
    static let activityType = "com.crescentbrowser.ios.window"

    var spaceID: UUID
    var activeNodeID: UUID?
    var isPrivate = false {
        didSet { if oldValue, !isPrivate { onLeavePrivate?() } }
    }
    /// This window stopped showing private tabs (the lock engages if no other window shows any: `AppEnvironment.windowLeftPrivate`).
    @ObservationIgnored var onLeavePrivate: (() -> Void)?
    /// A window opened with nothing to restore shows "No open tabs" (no empty tab is made), not a page that
    /// was open in the background.
    var startsFresh = false

    init(spaceID: UUID, activeNodeID: UUID? = nil) {
        self.spaceID = spaceID
        self.activeNodeID = activeNodeID
    }

    func activity() -> NSUserActivity {
        let activity = NSUserActivity(activityType: Self.activityType)
        // (a private tab is never written down, not even as the page to come back to)
        activity.userInfo = ["space": spaceID.uuidString, "node": isPrivate ? "" : activeNodeID?.uuidString ?? ""]
        return activity
    }

    static func restored(from activity: NSUserActivity?, store: TabStore, startFresh: Bool = false) -> WindowState {
        let fallback = store.lastSpaceID.flatMap(store.space)?.id ?? store.spaces[0].id
        if startFresh {
            let fresh = WindowState(spaceID: fallback, activeNodeID: nil)
            fresh.startsFresh = true
            return fresh
        }
        guard let info = activity?.userInfo,
              let spaceString = info["space"] as? String, let spaceID = UUID(uuidString: spaceString),
              store.space(spaceID) != nil else { return WindowState(spaceID: fallback, activeNodeID: lastActive(store, fallback)) }
        // Only a page that is still in this Space (or a Favorite of its Profile) may be restored.
        let profile = store.space(spaceID)?.profileID
        let node = (info["node"] as? String).flatMap(UUID.init(uuidString:)).flatMap { id -> UUID? in
            guard let page = store.node(id), page.isPage, !store.isAsleep(page) else { return nil }     // a snoozed pin sleeps
            let inSpace = page.spaceID == spaceID
            let favorite = page.section == .favorite && page.profileID == profile
            return inSpace || favorite ? id : nil
        }
        return WindowState(spaceID: spaceID, activeNodeID: node ?? lastActive(store, spaceID))
    }

    /// The most recently used page of a Space, for a window with no saved choice.
    static func lastActive(_ store: TabStore, _ spaceID: UUID) -> UUID? {
        store.orderedPages(in: spaceID).max { $0.lastActiveAt < $1.lastActiveAt }?.id
    }
}
