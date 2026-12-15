import CrescentCore
import Foundation
import Network

/// Finds the desktop's Hub on the local network by Bonjour (#68) and turns what it finds into an address to sync with.
///
/// Bonjour is only a way to find an address; it proves nothing. A service counts as a candidate when its TXT record names this vault (`vh` is the
/// vault's hint, SPEC 10.4) and the Hub this phone paired with (`h` is the Hub's device id). Both are broadcast in the clear, so anyone on the
/// network can copy them: a candidate is only an address to try, the first signed request to it is the same as to any remembered address (SPEC
/// 10.6: the route adds no trust), and only an answer signed by the pinned Hub key makes it a route that is remembered. At most `limit`
/// candidates are returned, and a service that is not for this vault is never connected to.
enum BonjourRoutes {
    /// Hubs of `vault` (and, when known, of that Hub device) seen within `timeout` seconds, resolved to local addresses.
    /// Empty when Local Network access is refused, when nothing matches, or when the answer cannot be resolved in time.
    static let limit = 4
    /// How long to keep browsing after the first match, for the others (a Hub on two interfaces, a second desktop of the same vault).
    static let grace: TimeInterval = 0.6

    @MainActor
    static func find(vault: String, hubDevice: String?, timeout: TimeInterval = 2.5, type: String = HubDiscovery.serviceType) async -> [HubEndpoint] {
        let discovery = HubDiscovery(type: type)
        defer { discovery.stop() }
        discovery.start()
        let hint = BonjourHint.hint(vault: vault)
        let deadline = Date().addingTimeInterval(timeout)
        var matching: [HubDiscovery.Hub] = []
        var firstMatch: Date?
        while Date() < deadline, !Task.isCancelled {
            matching = discovery.hubs.filter { matches($0.txt, hint: hint, hubDevice: hubDevice) }
            if discovery.access == .denied { break }
            if !matching.isEmpty {
                firstMatch = firstMatch ?? Date()
                if matching.count >= limit || Date().timeIntervalSince(firstMatch!) >= grace { break }
            }
            try? await Task.sleep(for: .milliseconds(100))
        }
        guard !Task.isCancelled else { return [] }
        var found: [HubEndpoint] = []
        for hub in matching.prefix(limit) {
            guard !Task.isCancelled else { return [] }
            // (an IPv6 link-local address loses its interface here, and is no address a URL can use)
            if let endpoint = await resolve(hub.endpoint, timeout: max(1, deadline.timeIntervalSinceNow + 1)), endpoint.isLocalAddress, !endpoint.host.lowercased().hasPrefix("fe80"), !found.contains(endpoint) { found.append(endpoint) }
        }
        return found
    }

    /// Whether a TXT record is a Hub of this vault that speaks version 2.
    static func matches(_ txt: [String: String], hint: String, hubDevice: String?) -> Bool {
        guard txt["vh"] == hint else { return false }
        if let hubDevice, txt["h"] != hubDevice { return false }
        let minimum = Int(txt["min"] ?? "") ?? 2, maximum = Int(txt["max"] ?? "") ?? 2
        return minimum <= 2 && 2 <= maximum
    }

    /// The address and port behind a Bonjour service, by opening a TCP connection and reading where it went. `nil` when it does not connect.
    static func resolve(_ endpoint: NWEndpoint, timeout: TimeInterval = 3) async -> HubEndpoint? {
        await withCheckedContinuation { (continuation: CheckedContinuation<HubEndpoint?, Never>) in
            let resolver = Resolver(continuation)
            let connection = NWConnection(to: endpoint, using: .tcp)
            resolver.connection = connection
            connection.stateUpdateHandler = { state in
                switch state {
                case .ready:
                    if case let .hostPort(host, port)? = connection.currentPath?.remoteEndpoint {
                        resolver.finish(HubEndpoint(host: Self.text(of: host), port: Int(port.rawValue)))
                    } else { resolver.finish(nil) }
                case .failed, .cancelled: resolver.finish(nil)
                case .waiting: break
                default: break
                }
            }
            connection.start(queue: .global(qos: .userInitiated))
            DispatchQueue.global().asyncAfter(deadline: .now() + timeout) { resolver.finish(nil) }
        }
    }

    /// An address as text, without an interface scope (`fe80::1%en0` is not an address a URL can carry).
    static func text(of host: NWEndpoint.Host) -> String {
        let raw: String
        switch host {
        case .ipv4(let address): raw = "\(address)"
        case .ipv6(let address): raw = "\(address)"
        case .name(let name, _): raw = name
        @unknown default: raw = ""
        }
        return raw.split(separator: "%").first.map(String.init) ?? raw
    }

    private final class Resolver: @unchecked Sendable {
        private let lock = NSLock()
        private var continuation: CheckedContinuation<HubEndpoint?, Never>?
        var connection: NWConnection?
        init(_ continuation: CheckedContinuation<HubEndpoint?, Never>) { self.continuation = continuation }
        func finish(_ result: HubEndpoint?) {
            lock.lock()
            let pending = continuation; continuation = nil
            let connection = self.connection; self.connection = nil
            lock.unlock()
            guard let pending else { return }
            connection?.cancel()
            pending.resume(returning: result)
        }
    }
}
