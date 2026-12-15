import SwiftUI

/// Space colours from design/tokens.json ("Prism"). Two stops per theme.
struct SpaceTheme: Identifiable, Equatable, Sendable {
    let id: String
    let name: String
    let a: UInt32
    let b: UInt32

    var colorA: Color { Color(hex: a) }
    var colorB: Color { Color(hex: b) }
    var gradient: LinearGradient {
        LinearGradient(colors: [colorA, colorB], startPoint: .topLeading, endPoint: .bottomTrailing)
    }

    static let all: [SpaceTheme] = [
        .init(id: "aurora", name: "Aurora", a: 0x8B6CFF, b: 0x3CF0C5),
        .init(id: "nebula", name: "Nebula", a: 0xFF4FD8, b: 0x5B5BFF),
        .init(id: "solar-flare", name: "Solar Flare", a: 0xFF5E5B, b: 0xFFB547),
        .init(id: "tidepool", name: "Tidepool", a: 0x2F6BFF, b: 0x33D6FF),
        .init(id: "ultraviolet", name: "Ultraviolet", a: 0x6C5BFF, b: 0xFF6CCB),
        .init(id: "ember", name: "Ember", a: 0xFF3D6E, b: 0xFF7A45),
        .init(id: "glacier", name: "Glacier", a: 0x7AA7FF, b: 0xBFE9FF),
        .init(id: "verdant", name: "Verdant", a: 0x2BD9A0, b: 0x9DFF6C),
        .init(id: "amethyst", name: "Amethyst", a: 0x9B6BFF, b: 0xE2B6FF),
        .init(id: "citrine", name: "Citrine", a: 0xF5C66B, b: 0xFF8F5A),
    ]

    static func theme(_ id: String) -> SpaceTheme {
        all.first { $0.id == id } ?? all[0]
    }
}

extension Color {
    init(hex: UInt32) {
        self.init(.sRGB,
                  red: Double((hex >> 16) & 0xFF) / 255,
                  green: Double((hex >> 8) & 0xFF) / 255,
                  blue: Double(hex & 0xFF) / 255)
    }
}
