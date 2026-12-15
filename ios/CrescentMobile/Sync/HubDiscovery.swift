import CrescentCore
import Foundation
import Network

/// Finds the desktop's Hub on the same network with Bonjour (#68).
///
/// iOS shows the Local Network prompt the first time an app browses or connects
/// locally, and **silently denies it when the app is in the background**. So
/// discovery is started from the foreground pairing screen, where the prompt can
/// appear, and `access` reports when the answer was "no".
@MainActor
final class HubDiscovery {
    enum Access: Equatable, Sendable { case unknown, granted, denied }

    struct Hub: Hashable, Sendable {
        var name: String
        var endpoint: NWEndpoint
        /// The TXT record (SPEC 10.4): `v`, `min`, `max`, `vh` (the vault's hint) and `h` (the Hub's device id).
        var txt: [String: String] = [:]
    }

    /// Bonjour service the desktop advertises. Also listed in `NSBonjourServices`.
    static let serviceType = "_crescent-hub._tcp"
    /// `kDNSServiceErr_PolicyDenied`: what the system reports when Local Network access is refused.
    nonisolated static let policyDenied: Int32 = -65570

    private(set) var hubs: [Hub] = []
    private(set) var access: Access = .unknown
    var onChange: (() -> Void)?

    private var browser: NWBrowser?
    private let type: String

    init(type: String = HubDiscovery.serviceType) { self.type = type }

    func start() {
        stop()
        let browser = NWBrowser(for: .bonjourWithTXTRecord(type: type, domain: nil), using: .tcp)
        browser.stateUpdateHandler = { [weak self] state in
            MainActor.assumeIsolated { self?.handle(state) }
        }
        browser.browseResultsChangedHandler = { [weak self] results, _ in
            let found = results.compactMap { result -> Hub? in
                guard case let .service(name, _, _, _) = result.endpoint else { return nil }
                var txt: [String: String] = [:]
                if case .bonjour(let record) = result.metadata { txt = record.dictionary }
                return Hub(name: name, endpoint: result.endpoint, txt: txt)
            }
            MainActor.assumeIsolated { self?.set(Array(found)) }
        }
        self.browser = browser
        browser.start(queue: .main)
    }

    func stop() {
        browser?.cancel()
        browser = nil
    }

    private func handle(_ state: NWBrowser.State) {
        switch state {
        case .ready:
            access = .granted
        case .waiting(let error), .failed(let error):
            if case .dns(let code) = error, code == Self.policyDenied { access = .denied }
        default:
            break
        }
        onChange?()
    }

    private func set(_ found: [Hub]) {
        hubs = found.sorted { $0.name < $1.name }
        if !hubs.isEmpty { access = .granted }
        onChange?()
    }
}

/// What the phone's network can reach, as far as a person can act on it.
enum NetworkKind: Equatable, Sendable {
    /// No network at all.
    case offline
    /// A cellular connection and nothing else (a computer on a Wi-Fi is out of reach unless something like a tailnet carries the way).
    case cellularOnly
    /// Wi-Fi, Ethernet or a tunnel: the computer may be on it.
    case local

    init(path: NWPath) {
        guard path.status == .satisfied else { self = .offline; return }
        if path.usesInterfaceType(.wifi) || path.usesInterfaceType(.wiredEthernet) || path.usesInterfaceType(.other) || path.usesInterfaceType(.loopback) { self = .local }
        else if path.usesInterfaceType(.cellular) { self = .cellularOnly }
        else { self = .local }
    }
}

/// Reports when the phone's network path changes in a way that matters: a
/// different interface, or the network going away or coming back.
@MainActor
final class NetworkMonitor {
    private let monitor = NWPathMonitor()
    private var lastSignature: String?
    private(set) var isOnline = true
    /// What the network is now (for saying why a snapshot cannot be loaded from the computer).
    private(set) var kind: NetworkKind = .local
    /// Counts changes of the path, so work that started on one network can tell it finished on another.
    private(set) var epoch = 0
    var onChange: ((_ online: Bool) -> Void)?

    func start() {
        monitor.pathUpdateHandler = { [weak self] path in
            // Interface types alone cannot tell one Wi-Fi network from another; the gateways can.
            let signature = "\(path.status)-" + [NWInterface.InterfaceType.wifi, .cellular, .wiredEthernet, .other]
                .filter { path.usesInterfaceType($0) }.map { "\($0)" }.joined(separator: ",")
                + "-" + path.gateways.map { "\($0)" }.sorted().joined(separator: ",")
            let online = path.status == .satisfied
            let kind = NetworkKind(path: path)
            let described = "status=\(path.status) reason=\(path.unsatisfiedReason) uses=\(signature) available=\(path.availableInterfaces.map { "\($0.name)/\($0.type)" })"
            MainActor.assumeIsolated {
                guard let self else { return }
                self.kind = kind
                NetDiag.note("path: \(described) -> \(kind)")
                guard signature != self.lastSignature else { return }
                let first = self.lastSignature == nil
                self.lastSignature = signature
                self.isOnline = online
                if !first { self.epoch += 1; self.onChange?(online) }
            }
        }
        monitor.start(queue: .main)
    }

    func stop() { monitor.cancel() }
}

/// Whether the phone lets Crescent reach devices on its network (the Local Network switch in Settings). It cannot be read directly: the system says "no" when
/// something is browsed for, and only then.
enum LocalNetworkAccess: Equatable, Sendable {
    case granted, denied, unknown

    /// What the system says about Local Network access, asked two ways at once: a connection to an address of the computer on this network (the system
    /// says outright when it refuses one for this reason), and a browse for the Hub (a refused browse fails with the no-permission error). The first
    /// that knows answers: a connection that got through (even one the computer refused: nothing listens there) means the switch is on. Asking may show
    /// the system's own prompt, which is right where a person is waiting for a snapshot from their computer.
    @MainActor
    static func check(near addresses: [HubEndpoint] = [], timeout: Duration = .seconds(1.5)) async -> LocalNetworkAccess {
        let directAnswer = Answered()
        let direct = addresses.first.map { address in Task.detached { directAnswer.set(await connectionSays(address, timeout: 1.2)) } }
        defer { direct?.cancel() }
        let discovery = HubDiscovery()
        discovery.start()
        defer { discovery.stop() }
        let deadline = ContinuousClock.now + timeout
        var browseSaidYes: ContinuousClock.Instant?
        while ContinuousClock.now < deadline {
            if discovery.access == .denied { NetDiag.note("access: the browse was refused"); return .denied }
            if let said = directAnswer.value, said != .unknown {
                NetDiag.note("access: a connection to \(addresses[0].diagText) says \(said)")
                return said
            }
            // The browser can say it is ready before the system says it may not browse: give a refusal a moment to arrive before believing "yes".
            if discovery.access == .granted {
                browseSaidYes = browseSaidYes ?? .now
                if let since = browseSaidYes, ContinuousClock.now - since >= .milliseconds(400) { return .granted }
            }
            try? await Task.sleep(for: .milliseconds(50))
        }
        return discovery.access == .granted ? .granted : .unknown
    }

    /// What one connection to `address` says: `.denied` when the system refused it for the Local Network switch, `.granted` when it got through to the
    /// computer (connected, or refused by it), `.unknown` when it could not tell in time.
    nonisolated static func connectionSays(_ address: HubEndpoint, timeout: TimeInterval) async -> LocalNetworkAccess {
        guard let port = NWEndpoint.Port(rawValue: UInt16(clamping: address.port)) else { return .unknown }
        let connection = NWConnection(host: NWEndpoint.Host(address.host), port: port, using: .tcp)
        let answer = OneAnswer()
        let said = await withTaskCancellationHandler {
            await withCheckedContinuation { (continuation: CheckedContinuation<LocalNetworkAccess, Never>) in
                answer.set(continuation)
                connection.stateUpdateHandler = { state in
                    switch state {
                    case .ready: answer.finish(.granted)
                    case .waiting(let error), .failed(let error):
                        if connection.currentPath?.unsatisfiedReason == .localNetworkDenied { answer.finish(.denied) }
                        else if case .dns(let code) = error, code == HubDiscovery.policyDenied { answer.finish(.denied) }
                        else if case .posix(let code) = error, code == .ECONNREFUSED { answer.finish(.granted) }
                        else if case .failed = state { answer.finish(.unknown) }
                    case .cancelled: answer.finish(.unknown)
                    default: break
                    }
                }
                connection.start(queue: .global(qos: .userInitiated))
                DispatchQueue.global().asyncAfter(deadline: .now() + timeout) { answer.finish(.unknown) }
            }
        } onCancel: { answer.finish(.unknown) }
        connection.cancel()
        return said
    }

    /// What the connection said, read by the loop that waits for it.
    private final class Answered: @unchecked Sendable {
        private let lock = NSLock()
        private var stored: LocalNetworkAccess?
        var value: LocalNetworkAccess? { lock.lock(); defer { lock.unlock() }; return stored }
        func set(_ value: LocalNetworkAccess) { lock.lock(); stored = value; lock.unlock() }
    }

    /// Resumes its caller once, with the first answer.
    private final class OneAnswer: @unchecked Sendable {
        private let lock = NSLock()
        private var continuation: CheckedContinuation<LocalNetworkAccess, Never>?
        private var early: LocalNetworkAccess?
        func set(_ c: CheckedContinuation<LocalNetworkAccess, Never>) {
            lock.lock()
            if let early { lock.unlock(); c.resume(returning: early); return }
            continuation = c; lock.unlock()
        }
        func finish(_ value: LocalNetworkAccess) {
            lock.lock()
            if let c = continuation { continuation = nil; lock.unlock(); c.resume(returning: value); return }
            if early == nil, continuation == nil { early = value }
            lock.unlock()
        }
    }
}
