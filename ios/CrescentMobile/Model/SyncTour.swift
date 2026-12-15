import CoreGraphics
import Foundation

/// The welcome's last card: the three ways this phone and the computer stay in step, shown one at a time, each as its own diagram. The words are the app's
/// own (`OnboardingView`); this is what does not need a screen: which ways there are, who is in each diagram and where, and how long each stays.
enum SyncRoute: Int, CaseIterable, Identifiable, Sendable {
    /// Free, set up by the person: the computer's Hub and the devices on one Wi‑Fi.
    case wifi
    /// Free, set up by the person: their own private network (Tailscale is the example) joins the devices from anywhere.
    case vpn
    /// Paid, hosted by us: the Hub is in Crescent Cloud, so nothing of theirs has to stay on and there is no VPN to set up.
    case cloud

    var id: Int { rawValue }

    /// The next one, from the left to the right and round again.
    var next: SyncRoute { SyncRoute(rawValue: (rawValue + 1) % Self.allCases.count) ?? .wifi }

    /// The name tests and screen-reader values use.
    var key: String {
        switch self {
        case .wifi: "wifi"
        case .vpn: "vpn"
        case .cloud: "cloud"
        }
    }

    /// On the toggle.
    var tabTitle: String {
        switch self {
        case .wifi: "Same Wi‑Fi"
        case .vpn: "Your VPN"
        case .cloud: "Cloud"
        }
    }

    /// Under the diagram: what it is, and who sets it up.
    var tag: String {
        switch self {
        case .wifi: "Free · you set it up"
        case .vpn: "Free · you set it up"
        case .cloud: "Paid · we host it · coming soon"
        }
    }

    /// What the diagram says, in words.
    var text: String {
        switch self {
        case .wifi:
            "Your computer keeps the Hub. Your phone, tablet and laptop stay in step with it, encrypted, whenever they are on the same Wi‑Fi."
        case .vpn:
            "Add a private network of your own, such as Tailscale, and your devices stay in step from anywhere. Crescent does not need to see it."
        case .cloud:
            "We host the Hub. Nothing of yours has to stay switched on, there is no VPN to set up, and what is kept there is encrypted: only your devices can read it."
        }
    }

    /// What a screen reader says for the diagram.
    var spoken: String {
        switch self {
        case .wifi: "Your laptop, phone and tablet are each connected, with a lock, to the Hub on your desktop computer, over the same Wi‑Fi."
        case .vpn: "Your laptop, phone and tablet are each connected, with a lock, to the Hub on your desktop computer, through your own private network such as Tailscale."
        case .cloud: "Your desktop computer, laptop, phone and tablet are each connected, with a lock, to the Hub that Crescent Cloud hosts. Paid, and coming soon."
        }
    }

    /// The medium named under the diagram.
    var medium: String {
        switch self {
        case .wifi: "Same Wi‑Fi"
        case .vpn: "Your own network (Tailscale)"
        case .cloud: "Crescent Cloud"
        }
    }

    var mediumSymbol: String {
        switch self {
        case .wifi: "wifi"
        case .vpn: "lock.shield"
        case .cloud: "icloud"
        }
    }

    /// Whether the lines are drawn as a tunnel (dashed), the way a private network carries them.
    var isTunnel: Bool { self == .vpn }
}

/// A device in a diagram.
enum SyncDevice: String, CaseIterable, Sendable {
    case desktop, laptop, phone, tablet, cloud

    var symbol: String {
        switch self {
        case .desktop: "desktopcomputer"
        case .laptop: "laptopcomputer"
        case .phone: "iphone"
        case .tablet: "ipad"
        case .cloud: "icloud.fill"
        }
    }

    var name: String {
        switch self {
        case .desktop: "Desktop"
        case .laptop: "Laptop"
        case .phone: "Phone"
        case .tablet: "Tablet"
        case .cloud: "Cloud"
        }
    }
}

/// Who is in a route's diagram and where: the Hub in the middle, every device on its own line to it. On the same Wi‑Fi and through a VPN the Hub is the desktop
/// computer, with a laptop, a phone and a tablet. In the cloud the Hub is the cloud, and the desktop computer is one of the devices.
struct SyncDiagram: Equatable, Sendable {
    let hub: SyncDevice
    /// The devices, each connected straight to the Hub.
    let spokes: [SyncDevice]

    static func of(_ route: SyncRoute) -> SyncDiagram {
        switch route {
        case .wifi, .vpn: SyncDiagram(hub: .desktop, spokes: [.laptop, .phone, .tablet])
        case .cloud: SyncDiagram(hub: .cloud, spokes: [.desktop, .laptop, .phone, .tablet])
        }
    }

    /// Where a device's tile is centred, in a space of 0…1 on each side: the Hub in the middle, the others round it.
    func position(of device: SyncDevice) -> CGPoint {
        if device == hub { return CGPoint(x: 0.5, y: spokes.count == 3 ? 0.44 : 0.46) }
        let slots: [CGPoint] = spokes.count == 3
            ? [CGPoint(x: 0.14, y: 0.16), CGPoint(x: 0.86, y: 0.16), CGPoint(x: 0.5, y: 0.82)]
            : [CGPoint(x: 0.14, y: 0.16), CGPoint(x: 0.86, y: 0.16), CGPoint(x: 0.14, y: 0.8), CGPoint(x: 0.86, y: 0.8)]
        guard let index = spokes.firstIndex(of: device), index < slots.count else { return CGPoint(x: 0.5, y: 0.5) }
        return slots[index]
    }

    /// The lines to draw: from each device to the Hub.
    var lines: [(from: SyncDevice, to: SyncDevice)] { spokes.map { ($0, hub) } }
}

enum SyncTour {
    /// How long each diagram stays before the next shows (a tap on a toggle starts its time again).
    static let seconds: Double = 5

    /// How far through its time a diagram is, 0…1, after `elapsed` seconds.
    static func progress(elapsed: TimeInterval) -> Double { min(1, max(0, elapsed / seconds)) }
}
