import SwiftUI

/// What a window shows when no tab is open. There is no empty "new tab" page (as on Arc, and as on the desktop since #126): + opens the
/// search sheet, and a tab exists only once there is a page to show; the tabs button shows the phone's open tabs, its hold the Spaces.
/// It follows the phone's light or dark appearance, as the bar below it does.
struct NoTabsView: View {
    let onNewTab: () -> Void
    /// Nil where the Spaces are already beside it (an iPad's column).
    let onSpaces: (() -> Void)?

    var body: some View {
        ZStack {
            Color(uiColor: .systemBackground).ignoresSafeArea()
            VStack(spacing: 12) {
                PrismMark(motion: .tilt)                     // the Prism moon, turning as the phone tilts
                    .frame(width: 150, height: 150)
                    .padding(.bottom, -6)
                Text("No open tabs").font(.title3.weight(.semibold)).foregroundStyle(.primary)
                Text("Tap + to search or open a page. Your pinned pages are in your Spaces.")
                    .font(.subheadline).foregroundStyle(.secondary).multilineTextAlignment(.center)
                HStack(spacing: 12) {
                    if let onSpaces { Button(action: onSpaces) {
                        Label("Spaces", systemImage: "square.grid.2x2").font(.subheadline.weight(.semibold))
                            .foregroundStyle(.primary)
                            .padding(.horizontal, 16).padding(.vertical, 10)
                            .background(Color(uiColor: .secondarySystemFill), in: Capsule())
                    }
                    .accessibilityIdentifier("noTabsSpaces") }
                    Button(action: onNewTab) {
                        Label("New Tab", systemImage: "plus").font(.subheadline.weight(.semibold))
                            .foregroundStyle(.white)
                            .padding(.horizontal, 16).padding(.vertical, 10)
                            .background(Prism.accent, in: Capsule())
                    }
                    .accessibilityIdentifier("noTabsNewTab")
                }
                .buttonStyle(.plain)
                .padding(.top, 6)
            }
            .padding(32)
        }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("noTabsPage")
    }
}
