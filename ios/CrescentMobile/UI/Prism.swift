import SwiftUI
import UIKit

/// The desktop's design system on the phone: "Prism" (chromium/crescent/appearance.h, design/tokens.json). The browser's own surfaces
/// (the tab switcher, the search and page sheets, the Spaces sheet) use the void and ink scales and the accent the desktop's sidebar uses;
/// a Space's colours tint them. Radii follow the tokens (sm 8, md 10, lg 14, xl 20).
enum Prism {
    // Void: darkest to lightest.
    static let void0 = Color(hex: 0x06070B)
    static let void1 = Color(hex: 0x0B0D14)
    static let void2 = Color(hex: 0x11141D)
    static let void3 = Color(hex: 0x181C28)
    static let void4 = Color(hex: 0x222736)
    static let void5 = Color(hex: 0x2D3345)
    // Ink: lightest to darkest.
    static let ink0 = Color(hex: 0xF4F3EF)
    static let ink1 = Color(hex: 0xCFD2DC)
    static let ink2 = Color(hex: 0x979CAB)
    static let ink3 = Color(hex: 0x686D7C)
    static let panel = Color(hex: 0x0E1018)
    /// The Spectrum accent.
    static let accent = Color(hex: 0x8B6CFF)
    static let accentUI = UIColor(hex: 0x8B6CFF)

    enum Radius {
        static let sm: CGFloat = 8
        static let md: CGFloat = 10
        static let lg: CGFloat = 14
        static let xl: CGFloat = 20
        /// A tab card and the sheets: the phone's large surfaces.
        static let card: CGFloat = 26
    }

    /// The dark ground of the switcher and the Spaces sheet: the void, lit from the top by the Space's colours.
    static func ground(_ theme: SpaceTheme, strength: Double = 1) -> some View {
        ZStack {
            void1
            LinearGradient(colors: [theme.colorA.opacity(0.55 * strength), theme.colorB.opacity(0.28 * strength), void1.opacity(0)],
                           startPoint: .topLeading, endPoint: .bottom)
            LinearGradient(colors: [.clear, void0.opacity(0.65)], startPoint: .center, endPoint: .bottom)
        }
        .ignoresSafeArea()
    }
}

/// A round control of the browser's own: an icon in a soft disc.
struct ChromeCircleButton: View {
    let systemImage: String
    let label: String
    var size: CGFloat = 46
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            Image(systemName: systemImage)
                .font(.system(size: size * 0.38, weight: .semibold))
                .frame(width: size, height: size)
                .background(.white.opacity(0.12), in: Circle())
        }
        .buttonStyle(.plain)
        .foregroundStyle(Prism.ink0)
        .accessibilityLabel(label)
    }
}

/// The new-tab control of the browser's own: a plus in a soft capsule.
struct ChromePlusButton: View {
    /// A new private tab: the private tab's violet, as on the bar.
    var isPrivate = false
    /// Standing in the folded phone's side column: the same capsule, its length now the height.
    var vertical = false
    let action: () -> Void
    var body: some View {
        Button(action: action) {
            Image(systemName: "plus")
                .font(.system(size: 20, weight: .semibold))
                .frame(width: vertical ? 46 : 92, height: vertical ? 92 : 46)
                .background(isPrivate ? AnyShapeStyle(Color(uiColor: BottomBarView.privateTint)) : AnyShapeStyle(.white.opacity(0.12)), in: Capsule())
        }
        .buttonStyle(.plain)
        .foregroundStyle(Prism.ink0)
        .accessibilityLabel(isPrivate ? "New Private Tab" : "New Tab")
    }
}
