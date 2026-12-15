import SwiftUI

/// Extensions, per Profile (iOS 18.4 and later). On iOS 17 the settings row says why
/// extensions are missing instead of showing this screen.
@available(iOS 18.4, *)
struct ExtensionsView: View {
    let environment: AppEnvironment

    @State private var profileID: UUID?
    @State private var records: [ExtensionRecord] = []
    @State private var input = ""
    @State private var message: String?
    @State private var busy = false
    @State private var prepared: ExtensionManager.Prepared?

    private var manager: ExtensionManager? { environment.extensions }
    private var store: TabStore { environment.store }

    var body: some View {
        let profile = profileID.flatMap(store.profile) ?? store.profiles[0]
        Form {
            if store.profiles.count > 1 {
                Section {
                    Picker("Profile", selection: Binding(get: { profile.id }, set: { profileID = $0; reload() })) {
                        ForEach(store.profiles) { Text($0.name).tag($0.id) }
                    }
                } footer: { Text("Each Profile has its own extensions, and they cannot see each other’s tabs or data.") }
            }
            Section("Installed in \(profile.name)") {
                if records.isEmpty { Text("No extensions yet.").foregroundStyle(.secondary) }
                ForEach(records) { record in
                    VStack(alignment: .leading, spacing: 4) {
                        Toggle(isOn: Binding(get: { record.enabled }, set: { enable($0, record) })) {
                            VStack(alignment: .leading) {
                                Text(record.name)
                                Text("Version \(record.version)").font(.caption).foregroundStyle(.secondary)
                            }
                        }
                        ForEach(record.notes, id: \.self) { note in
                            Label(note, systemImage: "exclamationmark.triangle").font(.footnote).foregroundStyle(.orange)
                        }
                        if let failure = manager?.loadFailures[record.key] {
                            Label("Couldn’t start: \(failure)", systemImage: "xmark.octagon").font(.footnote).foregroundStyle(.red)
                        }
                        if record.origin == .synced {
                            Label("Added from your desktop", systemImage: "arrow.triangle.2.circlepath").font(.footnote).foregroundStyle(.secondary)
                        }
                    }
                    .accessibilityIdentifier("extension-\(record.name)")
                    .swipeActions { Button("Remove", role: .destructive) { remove(record) } }
                }
            }
            Section {
                TextField("Extension ID or Web Store address", text: $input)
                    .textInputAutocapitalization(.never).autocorrectionDisabled()
                    .accessibilityIdentifier("extensionIDField")
                Button { Task { await add(to: profile.id) } } label: {
                    HStack { Text("Add Extension"); if busy { Spacer(); ProgressView() } }
                }
                .disabled(input.trimmingCharacters(in: .whitespaces).isEmpty || busy)
                .accessibilityIdentifier("addExtension")
                if let message { Text(message).font(.footnote).foregroundStyle(.red).accessibilityIdentifier("extensionError") }
            } header: { Text("Add") } footer: {
                Text("Crescent runs extensions with Safari’s engine, so some Chrome extensions will not work. Anything an extension needs that iOS cannot do is listed after it is added.")
            }
        }
        .navigationTitle("Extensions")
        .navigationBarTitleDisplayMode(.inline)
        .onAppear { if profileID == nil { profileID = store.profiles[0].id }; reload() }
        .sheet(item: $prepared) { item in
            ConsentView(prepared: item) { approved in
                prepared = nil
                Task {
                    if approved {
                        do { _ = try await manager?.commit(item); input = ""; message = nil } catch { message = Self.describe(error) }
                    } else { manager?.discard(item) }
                    reload()
                }
            }
        }
    }

    private func reload() {
        let id = profileID ?? store.profiles[0].id
        records = manager?.registry.records(for: id) ?? []
    }

    private func add(to profile: UUID) async {
        guard let id = ExtensionIDParser.id(from: input) else { message = ExtensionManager.ExtensionError.invalidID.localizedDescription; return }
        busy = true; message = nil
        defer { busy = false }
        do { prepared = try await manager?.prepare(id: id, profileID: profile) }
        catch { message = Self.describe(error) }
    }

    private func enable(_ on: Bool, _ record: ExtensionRecord) {
        Task {
            do { try await manager?.setEnabled(on, id: record.id, profileID: record.profileID); message = nil }
            catch ExtensionManager.ExtensionError.needsReview {
                // Added from the desktop: look at what it asks for on this phone before it runs.
                do { prepared = try await manager?.prepareReview(id: record.id, profileID: record.profileID) }
                catch { message = Self.describe(error) }
            } catch { message = Self.describe(error) }
            reload()
        }
    }

    private func remove(_ record: ExtensionRecord) {
        Task { await manager?.remove(id: record.id, profileID: record.profileID); reload() }
    }

    static func describe(_ error: Error) -> String {
        switch error {
        case let error as CRXPackage.CRXError:
            switch error {
            case .idMismatch, .noPublisherKey, .badSignature: "The downloaded package did not match that extension’s ID, so it was not installed."
            default: "The downloaded file is not a valid Chrome extension."
            }
        case let error as WebStoreSource.FetchError:
            switch error {
            case .http(let code): code == 404 ? "The Web Store has no extension with that ID." : "The Web Store answered with an error (\(code))."
            case .tooLarge: "That extension is too large to install."
            default: "The Web Store did not return a package."
            }
        case let error as ZipArchive.ZipError:
            "The extension’s files were refused: \(error)."
        case let error as ExtensionManager.ExtensionError:
            error.localizedDescription
        default:
            error.localizedDescription
        }
    }
}

@available(iOS 18.4, *)
private struct ConsentView: View {
    let prepared: ExtensionManager.Prepared
    let onDecision: (Bool) -> Void

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    VStack(alignment: .leading) {
                        Text(prepared.name).font(.headline)
                        Text("Version \(prepared.version)").font(.footnote).foregroundStyle(.secondary)
                    }
                }
                if !prepared.hosts.isEmpty {
                    Section("It can read and change") {
                        ForEach(prepared.hosts, id: \.self) { Text(Self.plain(host: $0)) }
                    }
                }
                if !prepared.permissions.isEmpty {
                    Section("It can also use") {
                        ForEach(prepared.permissions, id: \.self) { Text($0) }
                    }
                }
                if !prepared.notes.isEmpty {
                    Section("May not work on iOS") {
                        ForEach(prepared.notes, id: \.self) { Text($0).font(.footnote) }
                    }
                }
            }
            .navigationTitle(prepared.isReview ? "Review Extension" : "Add Extension")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Cancel") { onDecision(false) } }
                ToolbarItem(placement: .confirmationAction) { Button(prepared.isReview ? "Allow" : "Add") { onDecision(true) }.accessibilityIdentifier("approveExtension") }
            }
        }
        .interactiveDismissDisabled()
    }

    private static func plain(host pattern: String) -> String {
        pattern == "<all_urls>" || pattern.hasPrefix("*://*/") ? "All websites" : pattern
    }
}
