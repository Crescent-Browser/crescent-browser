import SwiftUI

/// The native bar above a Snapshot's copy: "Snapshot · site · date", and Open Live Page. It is drawn by the app, never part of the saved file.
struct SnapshotBarView: View {
    let site: String
    let date: Date
    /// A line under it when there is something to say ("Saved on this iPhone."), else none.
    var note: String? = nil
    /// Open Live Page.
    let onOpenLive: () -> Void

    /// "Nov 26", or with the year for another year ("Nov 26, 2025").
    static func dateText(_ date: Date, now: Date = Date(), calendar: Calendar = .current) -> String {
        let sameYear = calendar.component(.year, from: date) == calendar.component(.year, from: now)
        return date.formatted(sameYear ? .dateTime.month(.abbreviated).day() : .dateTime.month(.abbreviated).day().year())
    }

    private var summary: String { "\(site) · \(Self.dateText(date))" }

    var body: some View {
        HStack(spacing: 10) {
            Image(systemName: "camera.viewfinder")
                .font(.system(size: 15, weight: .semibold))
                .foregroundStyle(Prism.ink2)
                .accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 1) {
                (Text("Snapshot").fontWeight(.semibold).foregroundStyle(Prism.ink0) + Text(" · \(summary)").foregroundStyle(Prism.ink2))
                    .font(.footnote)
                    .fixedSize(horizontal: false, vertical: true)
                    .accessibilityElement(children: .ignore)
                    .accessibilityLabel("Snapshot, \(summary)")
                    .accessibilityIdentifier("snapshotBarText")
                if let note {
                    Text(note).font(.caption2).foregroundStyle(Prism.ink2).accessibilityIdentifier("snapshotBarNote")
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            Button(action: onOpenLive) {
                Text("Open Live Page")
                    .font(.footnote.weight(.semibold))
                    .foregroundStyle(Prism.accent)
                    .frame(minHeight: 36)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityHint("Opens the page this was saved from in a new tab")
            .accessibilityIdentifier("snapshotOpenLive")
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 6)
        .frame(minHeight: 48)
        .background(Prism.void4, in: RoundedRectangle(cornerRadius: 16, style: .continuous))
        .environment(\.colorScheme, .dark)
        .padding(.horizontal, 10)
        .padding(.vertical, 6)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("snapshotBar")
    }
}

/// In place of a Snapshot's copy while it comes from the computer, and when it cannot be shown: what is happening or happened, in a line, and what to do. Never a
/// blank page, never a spinner that does not end (docs/page-snapshots-ios.md, section 4).
struct SnapshotNoticeView: View {
    let state: SnapshotState
    /// When this phone last heard its computer, for "Last connected to your computer …".
    var lastReached: Date? = nil
    /// The library is on Crescent Cloud: the words name it, not a computer.
    var onCloud = false
    var now: Date = Date()
    let onAction: (SnapshotAction) -> Void
    let onOpenLive: () -> Void
    let onDelete: () -> Void

    private var problem: SnapshotProblem? { if case .problem(let problem) = state { problem } else { nil } }

    /// "2.4 of 8.1 MB".
    static func progressText(received: Int64, total: Int64) -> String {
        guard total > 0 else { return ByteCountFormatter.string(fromByteCount: received, countStyle: .file) }
        if received <= 0 { return "Connecting…" }
        let unit: ByteCountFormatter.Units = total >= 1_000_000 ? .useMB : .useKB
        let formatter = ByteCountFormatter()
        formatter.countStyle = .file
        formatter.allowedUnits = unit
        formatter.includesUnit = false
        let got = formatter.string(fromByteCount: min(received, total))
        formatter.includesUnit = true
        return "\(got) of \(formatter.string(fromByteCount: total))"
    }

    static func lastConnectedText(_ date: Date, now: Date, onCloud: Bool = false) -> String {
        let formatter = RelativeDateTimeFormatter()
        formatter.unitsStyle = .full
        return "Last connected to \(onCloud ? "Crescent Cloud" : "your computer") \(formatter.localizedString(for: date, relativeTo: now))"
    }

    private var symbol: String { problem?.symbol ?? "arrow.down.circle" }
    private var title: String {
        switch state {
        case .loading: onCloud ? "Loading from Crescent Cloud…" : "Loading from your computer…"
        case .problem(let problem): problem.title(onCloud: onCloud)
        case .shown: ""
        }
    }

    var body: some View {
        VStack(spacing: 12) {
            Image(systemName: symbol)
                .font(.system(size: 26, weight: .regular))
                .foregroundStyle(Prism.ink1)
                .frame(width: 64, height: 64)
            .background(Prism.void4, in: RoundedRectangle(cornerRadius: 20, style: .continuous))
            .accessibilityHidden(true)
            Text(title)
                .font(.title3.weight(.bold))
                .foregroundStyle(Prism.ink0)
                .multilineTextAlignment(.center)
                .accessibilityIdentifier("snapshotNoticeTitle")
            detail
            if let lastReached, problem.map({ $0.retriesItself || $0 == .failed || $0 == .fileGone }) ?? false {
                Text(Self.lastConnectedText(lastReached, now: now, onCloud: onCloud))
                    .font(.footnote)
                    .foregroundStyle(Prism.ink2)
                    .multilineTextAlignment(.center)
                    .accessibilityIdentifier("snapshotNoticeLastConnected")
            }
            VStack(spacing: 10) {
                if case .loading = state { button(SnapshotAction.cancel.label, id: "snapshotNoticeAction", primary: false) { onAction(.cancel) } }
                if let action = problem?.action {
                    button(action.label(onCloud: onCloud), id: "snapshotNoticeAction", primary: true) { onAction(action) }
                    button("Open Live Page", id: "snapshotNoticeOpenLive", primary: false, action: onOpenLive)
                } else {
                    button("Open Live Page", id: "snapshotNoticeOpenLive", primary: true, action: onOpenLive)
                }
                if problem?.offersDelete == true { button("Delete Snapshot", id: "snapshotNoticeDelete", primary: false, action: onDelete) }
            }
            .padding(.top, 14)
        }
        .padding(.horizontal, 28)
        .frame(maxWidth: 420, maxHeight: .infinity)
        .frame(maxWidth: .infinity)
        .background(Prism.void2)
        .environment(\.colorScheme, .dark)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("snapshotNotice")
    }

    @ViewBuilder private var detail: some View {
        switch state {
        case .loading(let received, let total):
            VStack(spacing: 8) {
                ProgressView(value: total > 0 ? min(Double(received) / Double(total), 1) : 0)
                    .tint(Prism.accent)
                    .accessibilityIdentifier("snapshotNoticeProgress")
                Text(Self.progressText(received: received, total: total))
                    .font(.subheadline.monospacedDigit())
                    .foregroundStyle(Prism.ink2)
                    .accessibilityIdentifier("snapshotNoticeProgressText")
            }
        case .problem(let problem):
            Text(problem.detail(onCloud: onCloud))
                .font(.subheadline)
                .foregroundStyle(Prism.ink2)
                .multilineTextAlignment(.center)
                .accessibilityIdentifier("snapshotNoticeDetail")
        case .shown: EmptyView()
        }
    }

    private func button(_ label: String, id: String, primary: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(label).font(.body.weight(.semibold)).frame(maxWidth: .infinity, minHeight: 50)
                .background(primary ? Prism.accent : Prism.void4, in: RoundedRectangle(cornerRadius: 14, style: .continuous))
                .foregroundStyle(primary ? Color(hex: 0x14101F) : Prism.ink0)
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier(id)
    }
}
