import SafariServices
import SwiftUI

/// The top row of Settings: who is signed in, or an offer to sign in.
struct AccountRow: View {
    let environment: AppEnvironment

    var body: some View {
        let account = environment.account
        NavigationLink { AccountView(environment: environment) } label: {
            HStack(spacing: 12) {
                Image(systemName: account.isSignedIn ? "person.crop.circle.fill" : "person.crop.circle.badge.plus")
                    .font(.system(size: 34)).foregroundStyle(Prism.accent)
                VStack(alignment: .leading, spacing: 2) {
                    if let info = account.account {
                        Text(info.name.isEmpty ? info.email : info.name).font(.headline).foregroundStyle(.white)
                        Text(info.name.isEmpty ? "Crescent Browser account" : info.email).font(.footnote).foregroundStyle(SettingsStyle.secondary)
                    } else {
                        Text("Sign in to Crescent Browser").font(.headline).foregroundStyle(.white)
                        Text("Use the account from your computer, or create one").font(.footnote).foregroundStyle(SettingsStyle.secondary)
                    }
                }
                Spacer(minLength: 8)
                SettingsChevron()
            }
            .padding(.horizontal, 14)
            .padding(.vertical, 10)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier("row-account")
    }
}

/// Sign in, the signed-in account, sign out and account deletion (guideline 5.1.1(v)).
struct AccountView: View {
    let environment: AppEnvironment
    @State private var page: SafariPage?
    @State private var confirmingDelete = false
    @State private var password = ""

    var body: some View {
        let account = environment.account
        Form {
            switch account.state {
            case .loading, .starting:
                Section { HStack { ProgressView(); Text("Asking Crescent Cloud for a sign-in code…") } }
            case .signedOut:
                if environment.sync.removedByComputer {
                    Section {
                        Label(environment.sync.isHosted ? SyncStatus.removedFromCloud : SyncStatus.removedTitle + ". " + SyncStatus.removedDetail,
                              systemImage: "exclamationmark.triangle.fill")
                            .foregroundStyle(.orange).accessibilityIdentifier("accountRemovedNotice")
                    }
                }
                Section {
                    Button { signIn() } label: { Label("Sign in or create account", systemImage: "person.crop.circle.badge.plus") }
                        .accessibilityIdentifier("accountSignIn")
                } footer: {
                    Text("Use the same account as in Crescent Browser on your computer, and your phone syncs with it by itself. New here? Create an account on the next page. Browsing never needs one.")
                }
            case .waiting(let userCode, let pageURL):
                Section {
                    VStack(spacing: 6) {
                        Text("Sign-in code").font(.footnote).foregroundStyle(.secondary)
                        Text(AccountRules.displayUserCode(userCode))
                            .font(.system(size: 34, weight: .semibold, design: .monospaced))
                            .accessibilityIdentifier("accountUserCode")
                        Text("Allow this phone on the page that opened. It shows the same code.")
                            .font(.footnote).multilineTextAlignment(.center)
                    }
                    .frame(maxWidth: .infinity)
                    Button("Open the sign-in page") { page = SafariPage(url: pageURL) }
                        .accessibilityIdentifier("accountOpenPage")
                    Button("Cancel", role: .cancel) { account.cancel() }
                } header: { Text("Waiting for approval") }
            case .signedIn(let info):
                Section {
                    LabeledContent("Name", value: info.name.isEmpty ? "—" : info.name)
                    LabeledContent("Email") { Text(info.email).accessibilityIdentifier("accountEmail") }
                    LabeledContent("Plan", value: info.plan.label)
                }
                Section {
                    SyncStatusView(environment: environment).padding(.vertical, 4)
                } header: { Text(environment.syncsThroughCrescentCloud ? "Sync" : "Your computer") }
                if account.deletion != .working {
                    Section {
                        Button("Sign Out") { Task { await account.signOut() } }
                            .accessibilityIdentifier("accountSignOut")
                    } footer: {
                        Text("Signs out this phone only. Your computer and other devices stay signed in."
                             + (environment.sync.hubAccount == nil && !environment.sync.isHosted ? ""
                                : " This phone keeps its tabs, Spaces and pins and stops syncing until you sign in again with the same account."))
                    }
                }
                deletionSection(account)
            }
            if let message = account.message {
                Section { Text(message).foregroundStyle(.orange).accessibilityIdentifier("accountMessage") }
            }
            if account.deletion == .done {
                Section { Label("Your account was deleted.", systemImage: "checkmark.circle").foregroundStyle(.green).accessibilityIdentifier("accountDeleted") }
            }
        }
        .navigationTitle("Crescent Browser Account")
        .navigationBarTitleDisplayMode(.inline)
        .sheet(item: $page) { SafariView(url: $0.url).ignoresSafeArea() }
        .onChange(of: account.isSignedIn) { if account.isSignedIn { page = nil; password = "" } }
        .confirmationDialog("Delete your Crescent Browser account?", isPresented: $confirmingDelete, titleVisibility: .visible) {
            Button("Delete Account", role: .destructive) { Task { await account.deleteAccount() } }
                .accessibilityIdentifier("accountDeleteConfirm")
        } message: {
            // (a pairing held for a library on Crescent Cloud is this account's library too)
            Text(environment.syncsThroughCrescentCloud || (environment.sync.isHeld && environment.sync.hold?.onCloud == true)
                 ? "This deletes your account, including its library on Crescent Cloud, and signs it out on every device. It can’t be undone. Your tabs on this iPhone stay."
                 : "This deletes your account and signs it out on every device, including your computer. It can’t be undone. Your tabs, and sync between your phone and computer, stay.")
        }
        .task { await account.refresh() }
        .onDisappear { account.clearDeletion() }
    }

    @ViewBuilder private func deletionSection(_ account: AccountModel) -> some View {
        Section {
            switch account.deletion {
            case .working:
                HStack { ProgressView(); Text("Deleting your account…") }
            case .confirmIdentity(let why):
                Text(why).font(.footnote)
                Button("Sign In Again") { signIn() }.accessibilityIdentifier("accountReauthenticate")
                SecureField("Password", text: $password).textContentType(.password).accessibilityIdentifier("accountPassword")
                Button("Delete With Password", role: .destructive) { Task { await account.deleteAccount(password: password) } }
                    .disabled(password.isEmpty)
            case .failed(let why):
                Text(why).foregroundStyle(.red).font(.footnote).accessibilityIdentifier("accountDeleteError")
                Button("Delete Account…", role: .destructive) { confirmingDelete = true }
            case .idle, .done:
                Button("Delete Account…", role: .destructive) { confirmingDelete = true }
                    .accessibilityIdentifier("accountDelete")
            }
        } footer: {
            Text("Deletes your Crescent Browser account, every sign-in method linked to it and its sessions on all devices. Sign in with Apple access is removed too.")
        }
    }

    private func signIn() {
        Task { if let url = await environment.account.startSignIn() { page = SafariPage(url: url) } }
    }
}

/// A plain sentence about how this phone syncs, for the account, sync and onboarding screens.
enum SyncSummary {
    @MainActor
    static func text(plan: AccountPlan, state: SyncEngine.State, connectedOver: RouteKind?) -> String {
        guard state == .paired else {
            return plan == .cloud
                ? "Your plan includes Crescent Cloud, which syncs from anywhere."
                : "Free sync works on the same Wi-Fi, or anywhere both devices are on your own Tailscale network."
        }
        let over = connectedOver.map { " Last connected over: \($0.label)." } ?? ""
        switch plan {
        case .free:
            return "Free sync: on the same Wi-Fi, or anywhere both devices are on your own Tailscale network. Your phone picks the one that works." + over
        case .cloud:
            return "Your plan includes Crescent Cloud. This phone syncs with your computer on the same Wi-Fi or your Tailscale network." + over
        }
    }
}

struct SafariPage: Identifiable, Equatable {
    let url: URL
    var id: String { url.absoluteString }
}

/// The accounts page in Safari's own view: the person sees the real address, and the app never sees what they type.
struct SafariView: UIViewControllerRepresentable {
    let url: URL

    func makeUIViewController(context: Context) -> SFSafariViewController {
        let configuration = SFSafariViewController.Configuration()
        configuration.entersReaderIfAvailable = false
        configuration.barCollapsingEnabled = false
        let controller = SFSafariViewController(url: url, configuration: configuration)
        controller.dismissButtonStyle = .close
        controller.preferredControlTintColor = Prism.accentUI
        return controller
    }

    func updateUIViewController(_ controller: SFSafariViewController, context: Context) {}
}
