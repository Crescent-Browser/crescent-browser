import SwiftUI
import UIKit
import UniformTypeIdentifiers

/// "Pin to Crescent" in the Share sheet. It never opens the app and never needs
/// the network: it writes one command to the shared outbox, which the app (and
/// later the sync core) delivers to the desktop when it can.
final class ShareViewController: UIViewController {
    override func viewDidLoad() {
        super.viewDidLoad()
        view.backgroundColor = .clear
        Task { @MainActor in
            let shared = await loadSharedPage()
            let model = SnapshotFile.standard.loadWithoutSettingAside()          // (never moves a damaged model aside: only the app does, with its Snapshots)
            let host = UIHostingController(rootView: ShareSheetView(
                page: shared, spaces: model?.spaces ?? [], profiles: model?.profiles ?? [],
                lastSpaceID: model?.lastSpaceID,
                onPin: { [weak self] spaceID, profileID in
                    guard let url = shared.url else { return "This item has no web address to pin." }
                    // Crescent's shared folder only. A private fallback would look saved and reach no one.
                    guard let outbox = Outbox.sharedWithApp else {
                        return "Crescent can’t save shared pages on this device. Open Crescent, then try again."
                    }
                    let command = OutboxCommand(id: UUID(), kind: .pinURL, createdAt: Date(), url: url,
                                                title: shared.title, spaceID: spaceID, profileID: profileID, origin: "share").bounded()
                    guard command.isAcceptable else { return "Only web addresses can be pinned." }
                    do { try outbox.append(command) } catch {
                        return "Couldn’t save this page: \(error.localizedDescription)"
                    }
                    self?.finish()
                    return nil
                },
                onCancel: { [weak self] in self?.cancel() }))
            addChild(host)
            host.view.frame = view.bounds
            host.view.autoresizingMask = [.flexibleWidth, .flexibleHeight]
            host.view.backgroundColor = .clear
            view.addSubview(host.view)
            host.didMove(toParent: self)
        }
    }

    private func finish() { extensionContext?.completeRequest(returningItems: nil) }
    private func cancel() {
        extensionContext?.cancelRequest(withError: NSError(domain: NSCocoaErrorDomain, code: NSUserCancelledError))
    }

    struct SharedPage: Sendable { var url: URL?; var title: String? }

    private func loadSharedPage() async -> SharedPage {
        let items = (extensionContext?.inputItems as? [NSExtensionItem]) ?? []
        var title = items.compactMap { $0.attributedTitle?.string ?? $0.attributedContentText?.string }.first
        for provider in items.flatMap({ $0.attachments ?? [] }) {
            if provider.hasItemConformingToTypeIdentifier(UTType.url.identifier),
               let item = try? await provider.loadItem(forTypeIdentifier: UTType.url.identifier),
               let url = (item as? URL) ?? (item as? String).flatMap(URL.init(string:)),
               ["http", "https"].contains(url.scheme?.lowercased() ?? "") {
                if title?.isEmpty ?? true { title = provider.suggestedName }
                return SharedPage(url: url, title: title.map { String($0.prefix(OutboxCommand.maxTitleLength)) })
            }
        }
        return SharedPage(url: nil, title: title)
    }
}

struct ShareSheetView: View {
    let page: ShareViewController.SharedPage
    let spaces: [Space]
    let profiles: [Profile]
    let lastSpaceID: UUID?
    /// Returns an error to show, or `nil` once the pin is safely saved.
    let onPin: (UUID?, UUID?) -> String?
    let onCancel: () -> Void

    @State private var selected: UUID?
    @State private var errorText: String?

    var body: some View {
        NavigationStack {
            Form {
                if let url = page.url {
                    Section {
                        Text(page.title ?? URLResolver.displayHost(url)).lineLimit(2)
                        Text(url.absoluteString).font(.footnote).foregroundStyle(.secondary).lineLimit(2)
                    }
                    if spaces.count > 1 {
                        Section("Pin in") {
                            Picker("Space", selection: Binding(get: { selected ?? lastSpaceID ?? spaces.first?.id }, set: { selected = $0 })) {
                                ForEach(spaces) { space in
                                    Text("\(space.name) · \(profiles.first { $0.id == space.profileID }?.name ?? "")").tag(Optional(space.id))
                                }
                            }
                            .pickerStyle(.inline)
                            .labelsHidden()
                        }
                    }
                    Section {
                        Text("Pinned items appear in Crescent the next time it opens, and reach your desktop when it is reachable.")
                            .font(.footnote).foregroundStyle(.secondary)
                        if let errorText { Text(errorText).font(.footnote).foregroundStyle(.red) }
                    }
                } else {
                    Section { Text("This item has no web address to pin.") }
                }
            }
            .navigationTitle("Pin to Crescent")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Cancel", action: onCancel) }
                ToolbarItem(placement: .confirmationAction) {
                    Button("Pin") {
                        let spaceID = selected ?? lastSpaceID ?? spaces.first?.id
                        errorText = onPin(spaceID, spaces.first { $0.id == spaceID }?.profileID)
                    }
                    .disabled(page.url == nil)
                }
            }
        }
    }
}
