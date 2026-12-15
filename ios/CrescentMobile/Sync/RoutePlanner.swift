import Foundation

/// The ways this phone can reach its desktop's Hub, best first (#68). Clients
/// trust pinned Hub and device keys, never the route, so a route is only a way
/// to deliver bytes.
enum RouteKind: Int, Comparable, Sendable, CaseIterable {
    /// Found by Bonjour on the same network.
    case sameNetwork = 0
    /// The user's own tailnet address. No Tailscale code: just another IP.
    case tailnet = 1
    /// Crescent Cloud. Pluggable now, ships after December 1.
    case cloud = 2

    static func < (lhs: RouteKind, rhs: RouteKind) -> Bool { lhs.rawValue < rhs.rawValue }
}

struct Route: Hashable, Sendable {
    var kind: RouteKind
    /// Host and port, or a URL, as the transport understands it.
    var endpoint: String
}

/// Picks the route to use, and keeps using it through short trouble. Without
/// hysteresis a phone moving between Wi-Fi and cellular flaps between routes and
/// drops work; here a route is left only after repeated failures, and a better
/// one is returned to only after repeated successes and a minimum stay.
struct RoutePolicy: Sendable, Equatable {
    var failuresBeforeLeaving = 3
    var successesBeforeReturning = 2
    var minimumDwell: TimeInterval = 10
}

struct RoutePlanner: Sendable {
    private struct Health { var failures = 0; var successes = 0 }

    private(set) var policy: RoutePolicy
    private(set) var current: Route?
    private(set) var routes: [Route] = []
    /// Bumped whenever routes are replaced or the network changes. A probe started before
    /// that belongs to a network we have left; its result must not count.
    private(set) var generation = 0
    private var health: [Route: Health] = [:]
    private var since = Date.distantPast

    init(policy: RoutePolicy = RoutePolicy()) { self.policy = policy }

    /// Replaces the set of known routes (Bonjour results, the tailnet address, Cloud).
    mutating func setRoutes(_ new: [Route], now: Date) {
        generation += 1
        routes = new.sorted { ($0.kind, $0.endpoint) < ($1.kind, $1.endpoint) }
        health = health.filter { routes.contains($0.key) }
        if let current, !routes.contains(current) { self.current = nil }
        _ = choose(now: now)
    }

    /// Records a probe or a delivery attempt. Opposite results reset the streak, so
    /// alternating failure and success never counts as either.
    /// - Parameter generation: the planner's `generation` when the probe started. Results from
    ///   an older generation are dropped. `nil` means "now".
    mutating func report(_ route: Route, success: Bool, now: Date, generation probeGeneration: Int? = nil) {
        guard routes.contains(route), (probeGeneration ?? generation) == generation else { return }
        var h = health[route] ?? Health()
        if success { h.successes += 1; h.failures = 0 } else { h.failures += 1; h.successes = 0 }
        health[route] = h
        _ = choose(now: now)
    }

    /// A network change (Wi-Fi to cellular, a new Wi-Fi) makes same-network routes
    /// stale: forget them until Bonjour finds the Hub again. Others keep their streaks.
    mutating func networkChanged(now: Date) {
        generation += 1
        routes.removeAll { $0.kind == .sameNetwork }
        health = health.filter { routes.contains($0.key) }
        if let current, current.kind == .sameNetwork { self.current = nil }
        _ = choose(now: now)
    }

    /// The route to use now.
    @discardableResult
    mutating func choose(now: Date) -> Route? {
        let health = self.health, limit = policy.failuresBeforeLeaving
        let isFailing: (Route) -> Bool = { (health[$0]?.failures ?? 0) >= limit }

        if let current, routes.contains(current) {
            if isFailing(current) {
                // Leave a failing route for the best one that is not itself failing.
                if let next = routes.first(where: { $0 != current && !isFailing($0) }) { switchTo(next, now: now) }
                return self.current
            }
            // Return to a better route only once it has proved itself and we have stayed a while.
            if now.timeIntervalSince(since) >= policy.minimumDwell,
               let better = routes.first(where: { $0.kind < current.kind && (health[$0]?.successes ?? 0) >= policy.successesBeforeReturning }) {
                switchTo(better, now: now)
            }
            return self.current
        }
        // Nothing current: the best route that is not failing.
        if let first = routes.first(where: { !isFailing($0) }) ?? routes.first { switchTo(first, now: now) }
        return current
    }

    private mutating func switchTo(_ route: Route, now: Date) {
        guard route != current else { return }
        current = route
        since = now
    }
}
