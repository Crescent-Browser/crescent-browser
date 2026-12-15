import SwiftUI

/// What a tab shows in place of a page that did not load: what went wrong, the address, and a button to try again. (WebKit shows nothing
/// at all for a page that never started, so without this a tab opened while offline is a blank screen that looks broken.)
struct LoadFailureView: View {
    let failure: TabSession.LoadFailure
    let retry: () -> Void

    var body: some View {
        VStack(spacing: 16) {
            Image(systemName: failure.isConnectivity ? "wifi.slash" : "exclamationmark.triangle")
                .font(.system(size: 44, weight: .regular))
                .foregroundStyle(.secondary)
                .accessibilityHidden(true)
            Text("Can’t open this page").font(.title3.weight(.semibold))
            Text(failure.message)
                .font(.subheadline)
                .foregroundStyle(.secondary)
                .multilineTextAlignment(.center)
            Text(failure.url.host ?? failure.url.absoluteString)
                .font(.footnote)
                .foregroundStyle(.tertiary)
                .lineLimit(1)
            Button(action: retry) {
                Label("Try Again", systemImage: "arrow.clockwise")
                    .font(.body.weight(.semibold))
                    .padding(.horizontal, 20).padding(.vertical, 10)
            }
            .buttonStyle(.borderedProminent)
            .accessibilityIdentifier("loadFailureRetry")
        }
        .padding(32)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(Color(uiColor: .systemBackground))
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("loadFailure")
    }
}
