import Foundation

/// Asks for a sync every so often while the app is on screen. The desktop never calls the phone, so without this a pin made on the
/// desktop reached an open app only after the person left it and came back (or pressed Sync now). It runs only while `isActive` says
/// the app is in the foreground, and a sync that is still running or backing off absorbs the call (`SyncEngine.sync` coalesces).
@MainActor
final class ForegroundPoller {
    static let defaultInterval: Duration = .seconds(15)

    private let interval: Duration
    private let isActive: @MainActor () -> Bool
    private let action: @MainActor () async -> Void
    private var loop: Task<Void, Never>?

    init(interval: Duration = ForegroundPoller.defaultInterval, isActive: @escaping @MainActor () -> Bool,
         action: @escaping @MainActor () async -> Void) {
        self.interval = interval
        self.isActive = isActive
        self.action = action
    }

    var isRunning: Bool { loop != nil }

    /// Starts the loop (once).
    func start() {
        guard loop == nil else { return }
        let interval = interval, isActive = isActive, action = action
        loop = Task { @MainActor in
            while !Task.isCancelled {
                try? await Task.sleep(for: interval)
                if Task.isCancelled { break }
                if isActive() { await action() }
            }
        }
    }

    func stop() {
        loop?.cancel()
        loop = nil
    }

    deinit { loop?.cancel() }
}
