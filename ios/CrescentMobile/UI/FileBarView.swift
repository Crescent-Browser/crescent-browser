import SwiftUI

/// The small Download button over a file the browser shows by itself (a PDF, a picture…). A web page has buttons of its own; a file has none, and there was
/// nothing to tap to save it (owner, 2026-12-01). It floats at the top right, quiet (a frosted capsule, no colour of its own), goes away while the file is read
/// downwards and comes back on the way up and at the top, so it never sits on the text. Drawn by the app, never part of the file.
struct FileBarView: View {
    let file: FilePage
    /// Shown at the top of the file and while it is scrolled up; away while it is scrolled down (then it is not in the view at all).
    let isShown: Bool
    let onDownload: () -> Void

    var body: some View {
        ZStack {
            if isShown {
                Button(action: onDownload) {
                    Label("Download", systemImage: "arrow.down.circle")
                        .font(.footnote.weight(.medium))
                        .foregroundStyle(.secondary)
                        .padding(.horizontal, 12)
                        .frame(minHeight: 36)
                        .background(.ultraThinMaterial, in: Capsule())
                        .overlay(Capsule().strokeBorder(.primary.opacity(0.08), lineWidth: 0.5))
                        .shadow(color: .black.opacity(0.06), radius: 6, y: 2)
                        .contentShape(Capsule())
                }
                .buttonStyle(.plain)
                .accessibilityLabel("Download \(file.kindName), \(file.name)")
                .accessibilityHint("Saves the file to Downloads")
                .accessibilityIdentifier("fileBarDownload")
                .transition(.move(edge: .top).combined(with: .opacity))
            }
        }
        .animation(.easeInOut(duration: 0.22), value: isShown)
    }
}
