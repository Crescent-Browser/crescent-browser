import SwiftUI

/// What is to be said about a Crescent Cloud plan that is ending, in the lists where sync matters (the Spaces sheet, the sidebar, Settings › Sync). Nothing
/// to buy and nothing to choose: the person acts on a computer.
struct PlanBanner: View {
    let notice: PlanNotice
    @Environment(\.dynamicTypeSize) private var typeSize

    var body: some View {
        // (with the largest text the icon goes above the words: beside them it takes a quarter of the width)
        let layout = typeSize.isAccessibilitySize ? AnyLayout(VStackLayout(alignment: .leading, spacing: 8))
            : AnyLayout(HStackLayout(alignment: .firstTextBaseline, spacing: 10))
        layout {
            Image(systemName: notice.blocking ? "exclamationmark.icloud" : "icloud").foregroundStyle(notice.blocking ? Color.orange : .secondary)
            VStack(alignment: .leading, spacing: 4) {
                if let title = notice.title { Text(title).font(.subheadline.weight(.semibold)) }
                Text(notice.text).font(.footnote).foregroundStyle(notice.title == nil ? .primary : .secondary)
            }
            .fixedSize(horizontal: false, vertical: true)
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier(notice.id)
    }
}

/// `PlanBlockView` as the browser window presents it: it knows what it says, so that the window can tell when that is over.
final class PlanBlockController: UIHostingController<PlanBlockView> {
    let notice: PlanNotice

    init(notice: PlanNotice, onDismiss: @escaping () -> Void) {
        self.notice = notice
        super.init(rootView: PlanBlockView(notice: notice, onDismiss: onDismiss))
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("not from a storyboard") }
}

/// The screen for a plan that has stopped sync. It takes the screen once, and can be put away: the pages and tabs on this iPhone need no sync.
struct PlanBlockView: View {
    let notice: PlanNotice
    let onDismiss: () -> Void

    var body: some View {
        ScrollView {
            VStack(spacing: 16) {
                Image(systemName: "exclamationmark.icloud").font(.system(size: 52)).foregroundStyle(Color.orange).accessibilityHidden(true)
                Text(notice.title ?? PlanNotice.pausedTitle).font(.title2.weight(.bold)).multilineTextAlignment(.center).accessibilityAddTraits(.isHeader)
                Text(notice.text).font(.body).foregroundStyle(.secondary).multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
                    .accessibilityIdentifier(notice.id)
            }
            .padding(.horizontal, 28)
            .padding(.top, 72)
            .padding(.bottom, 24)
            .frame(maxWidth: 560)
            .frame(maxWidth: .infinity)
        }
        .safeAreaInset(edge: .bottom) {
            Button(action: onDismiss) { Text("Keep Browsing").frame(maxWidth: .infinity) }
                .buttonStyle(.borderedProminent)
                .controlSize(.large)
                .accessibilityIdentifier("planKeepBrowsing")
                .padding(.horizontal, 28)
                .padding(.vertical, 12)
                .frame(maxWidth: 560)
                .frame(maxWidth: .infinity)
                .background(.bar)
        }
        .background(Color(.systemBackground))
    }
}
