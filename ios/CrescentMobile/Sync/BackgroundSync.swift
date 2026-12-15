import BackgroundTasks
import Foundation

/// Asks iOS to wake the app now and then to flush the queue (#68). iOS decides
/// when, if ever; this is a best effort and never the only trigger. Foreground and
/// network changes are the reliable ones, and push is only a hint.
enum BackgroundSync {
    static let identifier = "com.crescentbrowser.ios.sync"

    /// Call once, before the app finishes launching. The handler runs on the main queue
    /// so it can touch main-actor state without a hop that could trap.
    @MainActor
    static func register(_ run: @escaping @MainActor () async -> Bool) {
        BGTaskScheduler.shared.register(forTaskWithIdentifier: identifier, using: .main) { task in
            guard let task = task as? BGAppRefreshTask else { return }
            // Ask for the next wake-up first, so an expiry or a crash does not end the chain.
            schedule()
            let work = Task { @MainActor in
                let ok = await run()
                task.setTaskCompleted(success: ok && !Task.isCancelled)
            }
            task.expirationHandler = { work.cancel() }
        }
    }

    static func schedule(after interval: TimeInterval = 15 * 60) {
        let request = BGAppRefreshTaskRequest(identifier: identifier)
        request.earliestBeginDate = Date(timeIntervalSinceNow: interval)
        try? BGTaskScheduler.shared.submit(request)
    }
}
