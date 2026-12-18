import SwiftUI
import UIKit

/// Where this phone stands with the person's computer or with Crescent Cloud, in one place for the Sync screen, the account screen and onboarding. The
/// phone pairs only through the Crescent account (`AccountLink`; owner, 2026-12-02: no QR code, no typed code), so what it can say depends on the
/// engine, the account, the link and `CloudJoin` together. `make` is a pure function of them, tested over every combination; the first match wins.
///
/// A held pairing and a library on Crescent Cloud have states of their own (`held`, `onCloud`), and so does asking to join (`joining`). For a
/// computer's Hub:
///
/// paired (signed out of the account whose Hub it is: asked to sign in; the library moved on, or gone to a computer not found yet: looking for it) → needs an
/// update → removed by the computer (signed out of the account, told so) → a
/// Disconnect that did not finish → a pairing under way (an older version's, with its check number, or the link's) → signed out → Local Network refused →
/// retrying → the accounts service unreachable → waiting for the computer. There is no "paused" state: a signed-in phone is on its account's Hub (owner, 2026-12-06).
struct SyncStatus: Equatable {
    enum Tone: Equatable { case good, working, waiting, problem, offer }

    enum Action: Equatable, Hashable {
        /// Sign in on this phone (the account screen's device flow).
        case signIn
        /// Look again now, in the same link.
        case tryAgain
        /// The Local Network switch is in the app's page of the Settings app.
        case openSettings
        case cancelPairing
        /// A removed phone forgets its old self and joins again as a new phone (after the person confirms).
        case reconnectAsNewPhone
        case retryDisconnect
        /// Stop waiting for a computer to approve this phone.
        case cancelJoin
    }

    struct Input: Equatable {
        var engine: SyncEngine.State
        var signedIn: Bool
        var email: String?
        var link: AccountLink.Status
        var linkOwnsPairing: Bool
        /// Signed out of the account whose Hub this phone is on: paired, but not syncing (`SyncEngine.isSuspended`).
        var suspended = false
        /// The computer removed this phone and the phone is on its account's Hub (`SyncEngine.removedByComputer`): it is signed out and says so.
        var removedByComputer = false
        var localNetwork: LocalNetworkAccess
        var cleanupFailed: Bool
        var cleanupMessage: String?
        /// Asking to join a library on Crescent Cloud (`CloudJoin.status`).
        var cloud: CloudJoin.Status = .idle
        var plan: AccountPlan = .free
        /// This phone's library is on Crescent Cloud (`SyncEngine.isHosted`), and what is true of it.
        var hosted = false
        var syncing = false
        var moved = false
        var problem: SyncEngine.CloudProblem?
        var otherAccount = false
        /// A computer's pairing is held: `true` as the library is on Crescent Cloud, `false` while the account has not said; `nil` when it is not held.
        var heldForCloud: Bool?
        /// The library went to a computer this phone has not reached yet (`SyncEngine.seekingComputer`).
        var seeking = false
        /// Where the end of a Crescent Cloud plan stands, as the account last said.
        var planEnd: PlanEnd? = nil
    }

    /// For UI tests: which state is shown.
    var id: String
    var title: String
    var detail: String?
    /// The six digits to compare with the computer, for a pairing from a code (an older version of the app left it waiting).
    var checkNumber: String?
    /// The code a computer shows when it approves this phone for Crescent Cloud.
    var code: String?
    var tone: Tone
    var actions: [Action] = []

    /// What a phone its computer removed says, in the status and, where the status is not shown, on the account screen (the iOS words of the desktop's notice).
    static let removedTitle = "Your computer signed this phone out"
    static let removedDetail = "Everything on this phone stays here. Sign in again to rejoin your computer."
    static let removedFromCloud = "A computer removed this iPhone. Everything on this iPhone stays here. Sign in again to ask to rejoin."
    static let signedOutTitle = "Sign in to keep syncing"
    static let signedOutDetail = "This phone stays on your computer’s Hub while you’re signed out, but it isn’t syncing. Your tabs, Spaces and pins stay on this phone. Sign in with the same account to carry on."

    private static func held(forCloud: Bool) -> SyncStatus {
        if forCloud {
            return SyncStatus(id: "cloudHeld", title: "Sync is paused",
                              detail: "This account’s library is on Crescent Cloud, and this iPhone is still connected to a library on a computer. It switches over "
                                + "by itself if that library moved from the computer. Nothing is merged or removed, and changes not sent yet stay on this iPhone.",
                              tone: .waiting, actions: [.tryAgain])
        }
        return SyncStatus(id: "cloudChecking", title: "Sync is paused",
                          detail: "Checking where this account’s library is. What you change stays on this iPhone until then.",
                          tone: .waiting, actions: [.tryAgain])
    }

    /// A phone whose library is on Crescent Cloud.
    private static func onCloud(_ input: Input) -> SyncStatus {
        if input.otherAccount {
            return SyncStatus(id: "cloudOtherAccount", title: "Sync is paused",
                              detail: "This iPhone holds the library of another Crescent account, and none of it is sent to this one. "
                                + "Sign in with that account to sync again.", tone: .problem)
        }
        if input.engine == .revoked {
            return SyncStatus(id: "cloudRemoved", title: "A computer removed this iPhone",
                              detail: "Everything on this iPhone stays here. Sign in again to ask to rejoin; a computer approves it.",
                              tone: .problem, actions: [input.signedIn ? .reconnectAsNewPhone : .signIn])
        }
        if !input.signedIn {
            return SyncStatus(id: "cloudSignedOut", title: signedOutTitle,
                              detail: "Your library stays on this iPhone, but it isn’t syncing while you’re signed out. Sign in with the same account to carry on.",
                              tone: .offer, actions: [.signIn])
        }
        // (the plan is over, or the synced data gone: that says more than what the service answered)
        if let notice = PlanNotice.make(input.planEnd, syncsWithComputer: false), notice.blocking {
            return SyncStatus(id: input.planEnd?.phase == .deleted ? "cloudDeleted" : "cloudEnded", title: notice.title ?? PlanNotice.pausedTitle,
                              detail: notice.text, tone: .problem)
        }
        if input.moved {
            return SyncStatus(id: "cloudMoved", title: "Your library moved",
                              detail: "Your library now syncs somewhere else. This iPhone is looking for where it went, and keeps everything, including changes "
                                + "it has not sent.",
                              tone: .waiting, actions: [.tryAgain])
        }
        if input.suspended { return SyncStatus(id: "cloudAccountCheck", title: "Checking your account…", tone: .working) }
        if input.engine == .needsUpdate {
            return SyncStatus(id: "syncNeedsUpdate", title: "Update Crescent to keep syncing",
                              detail: "Your library has changes this version can’t read. Update Crescent from the App Store. Your tabs on this iPhone stay.",
                              tone: .problem)
        }
        switch input.problem {
        case .planEnded:
            return SyncStatus(id: "cloudSyncPlanEnded", title: "Your Crescent Cloud plan has ended",
                              detail: "What you change stays on this iPhone and is sent if the plan is active again. Check your account on your computer.",
                              tone: .problem)
        case .storageFull:
            return SyncStatus(id: "cloudStorageFull", title: "Your Crescent Cloud storage is full",
                              detail: "What you change stays on this iPhone and is sent once there is room. Free up space from your computer.", tone: .problem)
        case .deviceLimit:
            return SyncStatus(id: "cloudSyncDeviceLimit", title: "Device limit reached",
                              detail: "What you change stays on this iPhone. Check your devices in Crescent Browser on your computer.", tone: .problem)
        case .moving:
            return SyncStatus(id: "cloudMoving", title: "Your library is being moved",
                              detail: "What you change stays on this iPhone and is sent when the move is done.", tone: .waiting)
        case .mismatch:
            return SyncStatus(id: "cloudMismatch", title: "Sync is paused",
                              detail: "The copy on Crescent Cloud is older than what this iPhone has, so nothing is sent. Open Crescent Browser on your computer.",
                              tone: .problem)
        case .offline:
            return SyncStatus(id: "cloudOffline", title: "Offline",
                              detail: "Can’t reach Crescent Cloud. What you change stays on this iPhone and syncs when it can.", tone: .problem)
        case nil: break
        }
        if input.syncing { return SyncStatus(id: "cloudSyncing", title: "Syncing…", tone: .working) }
        return SyncStatus(id: "cloudSynced", title: "Synced through Crescent Cloud", tone: .good)
    }

    /// A phone with no Hub yet whose library is on Crescent Cloud; `nil` when it is not (the computer's states apply).
    private static func joining(_ input: Input) -> SyncStatus? {
        switch input.cloud {
        case .idle:
            // (a plan with Crescent Cloud and no computer asked: the account has not said yet where the library is)
            guard input.plan == .cloud, input.link == .idle else { return nil }
            return SyncStatus(id: "cloudLooking", title: "Looking for your library…", tone: .working)
        case .waiting(let code):
            return SyncStatus(id: "cloudWaiting", title: "Approve this iPhone on your Mac",
                              detail: "On your Mac, open Crescent Browser > Settings > Account and approve this iPhone. It shows the same code. "
                                + "If your Mac says the device limit is reached, remove a device there first.",
                              code: code, tone: .working, actions: [.cancelJoin])
        case .joining:
            return SyncStatus(id: "cloudJoining", title: "Setting up sync…", tone: .working)
        case .expired:
            return SyncStatus(id: "cloudExpired", title: "The request ran out",
                              detail: "A request lasts ten minutes. Try again, then approve this iPhone on your Mac.", tone: .problem, actions: [.tryAgain])
        case .cancelled:
            return SyncStatus(id: "cloudCancelled", title: "Sync isn’t set up",
                              detail: "You cancelled the request. Try again when you’re ready. This iPhone keeps its own Spaces and tabs.",
                              tone: .offer, actions: [.tryAgain])
        case .unverified:
            return SyncStatus(id: "cloudUnverified", title: "The approval couldn’t be checked",
                              detail: "Nothing was added to this iPhone. Try again.", tone: .problem, actions: [.tryAgain])
        case .planEnded:
            return SyncStatus(id: "cloudPlanEnded", title: "Your Crescent Cloud plan has ended",
                              detail: "This iPhone can’t join your library. Check your account on your computer.", tone: .problem)
        case .deviceLimit:
            return SyncStatus(id: "cloudDeviceLimit", title: "Device limit reached",
                              detail: "Your plan has no room for another device. Remove one in Crescent Browser on your computer, then try again.",
                              tone: .problem, actions: [.tryAgain])
        case .busy:
            return SyncStatus(id: "cloudBusy", title: "Too many requests",
                              detail: "Wait a few minutes. This iPhone tries again by itself.", tone: .waiting)
        case .unreachable:
            return SyncStatus(id: "cloudUnreachable", title: "Can’t reach Crescent Cloud",
                              detail: "Check this iPhone’s internet connection. Trying again shortly.", tone: .problem, actions: [.tryAgain])
        }
    }

    static func make(_ input: Input) -> SyncStatus {
        if input.engine != .unpaired {
            if let forCloud = input.heldForCloud { return held(forCloud: forCloud) }
            if input.hosted { return onCloud(input) }
        }
        switch input.engine {
        case .paired:
            if input.suspended {
                return SyncStatus(id: "syncSignedOut", title: signedOutTitle, detail: signedOutDetail, tone: .offer, actions: [.signIn])
            }
            if input.moved {
                return SyncStatus(id: "syncMoved", title: "Your library moved",
                                  detail: (input.signedIn ? "This iPhone is looking for where it went."
                                           : "Sign in to the account your computer uses, and this iPhone follows it.")
                                    + " It keeps everything, including changes it has not sent.",
                                  tone: input.signedIn ? .waiting : .offer, actions: [input.signedIn ? .tryAgain : .signIn])
            }
            if input.seeking {
                return SyncStatus(id: "syncSeeking", title: "Looking for \(input.planEnd?.movedTo ?? "your computer")",
                                  detail: "Your synced data is on a computer now. Open Crescent Browser there, on the same Wi-Fi or your own tailnet. "
                                    + "What you change stays on this iPhone until then.",
                                  tone: .waiting, actions: [.tryAgain])
            }
            // (said only now that the phone syncs there)
            if let name = input.planEnd?.movedTo, input.planEnd?.phase == .moved || input.planEnd?.phase == .returning {
                return SyncStatus(id: input.planEnd?.phase == .returning ? "syncReturning" : "syncThrough", title: "Syncing through \(name)",
                                  detail: input.planEnd?.phase == .returning ? "Until your synced data is back on Crescent Cloud." : nil, tone: .good)
            }
            return SyncStatus(id: "linkSynced", title: "Connected to your computer", tone: .good)
        case .needsUpdate:
            return SyncStatus(id: "syncNeedsUpdate", title: "Update Crescent to keep syncing",
                              detail: "Your computer sent changes this version can’t read. Update Crescent from the App Store. Your tabs on this phone stay.",
                              tone: .problem)
        case .revoked:
            if input.removedByComputer {
                return SyncStatus(id: "syncSignedOutByComputer", title: removedTitle, detail: removedDetail, tone: .problem, actions: input.signedIn ? [] : [.signIn])
            }
            return SyncStatus(id: "syncRemoved", title: "Your computer removed this phone",
                              detail: "This phone keeps what it has but no longer syncs. Reconnecting makes it a new phone on your computer"
                                + (input.signedIn ? "." : ", after you sign in."),
                              tone: .problem, actions: [.reconnectAsNewPhone])
        case .pairing(let number):
            if input.cleanupFailed { break }
            if input.linkOwnsPairing {
                return SyncStatus(id: "linkPairing", title: "Connecting to your computer…", tone: .working)
            }
            return SyncStatus(id: "syncCheckNumber", title: "Approve this phone on your computer",
                              detail: "Your computer shows the same number. If it does, approve this phone there.",
                              checkNumber: number.isEmpty ? "…" : number, tone: .working, actions: [.cancelPairing])
        case .unpaired:
            break
        }
        if input.cleanupFailed {
            return SyncStatus(id: "syncCleanupFailed", title: "Disconnect didn’t finish",
                              detail: input.cleanupMessage ?? "Something from the old connection is still on this phone.",
                              tone: .problem, actions: [.retryDisconnect])
        }
        if !input.signedIn {
            return SyncStatus(id: "syncSignIn", title: "Sign in to sync with your computer",
                              detail: "Sign in with the account you use in Crescent Browser on your computer, and this phone connects by itself. You can browse without signing in.",
                              tone: .offer, actions: [.signIn])
        }
        if let status = joining(input) { return status }
        if input.localNetwork == .denied {
            return SyncStatus(id: "syncLocalNetwork", title: "Allow Local Network for Crescent",
                              detail: "Your phone reaches your computer over your Wi-Fi. Turn on Local Network for Crescent in Settings.",
                              tone: .problem, actions: [.openSettings])
        }
        switch input.link {
        case .retrying(let why):
            return SyncStatus(id: "linkRetrying", title: "Couldn’t connect to your computer", detail: why + " Trying again shortly.",
                              tone: .problem, actions: [.tryAgain])
        case .serviceUnreachable:
            return SyncStatus(id: "linkServiceProblem", title: "Can’t reach your Crescent account",
                              detail: "Check this phone’s internet connection. Trying again shortly.", tone: .problem, actions: [.tryAgain])
        case .pairing:
            return SyncStatus(id: "linkPairing", title: "Connecting to your computer…", tone: .working)
        case .idle, .waitingForComputer, .linked:
            let who = input.email.map { "sign in as \($0)" } ?? "sign in with this account"
            return SyncStatus(id: "linkWaiting", title: "Waiting for your computer",
                              detail: "On your computer, open Crescent Browser, \(who), turn on Phone sync and save your Recovery Kit. Only one Profile there can be signed in to Crescent. "
                                + "Both need the same Wi-Fi or your own tailnet. Until then, this phone keeps its own Spaces and tabs.",
                              tone: .waiting, actions: [.tryAgain])
        }
    }
}

/// `SyncStatus` drawn, with its actions. It checks Local Network access while it is on screen and the phone is looking for its computer (in the
/// foreground, where iOS may show its prompt), and again when the person comes back from the Settings app.
struct SyncStatusView: View {
    let environment: AppEnvironment
    /// Centred text (onboarding) or a list row (Settings, the account screen).
    var centred = false
    /// Where "Sign In" goes: the account screen. Nil where the phone is always signed in already.
    var signIn: (() -> Void)?

    @State private var localNetwork: LocalNetworkAccess = .unknown
    @State private var confirmingReconnect = false

    private var input: SyncStatus.Input {
        let sync = environment.sync
        let link = environment.accountLink
        return SyncStatus.Input(engine: sync.state, signedIn: environment.account.isSignedIn, email: environment.account.account?.email,
                                link: link.status, linkOwnsPairing: link.ownsPairing, suspended: sync.isSuspended, removedByComputer: sync.removedByComputer,
                                localNetwork: localNetwork, cleanupFailed: sync.cleanupFailed, cleanupMessage: sync.lastError,
                                cloud: environment.cloudJoin.status, plan: environment.account.plan, hosted: sync.isHosted, syncing: sync.isSyncing,
                                moved: sync.moved != nil, problem: sync.cloudProblem, otherAccount: sync.isForAnotherAccount,
                                heldForCloud: sync.isHeld ? sync.hold?.onCloud : nil, seeking: sync.seekingComputer,
                                planEnd: environment.account.account?.planEnd)
    }

    /// Looking for the computer: the only time Local Network access matters here.
    private var looking: Bool {
        environment.sync.state == .unpaired && environment.account.isSignedIn && environment.cloudJoin.status == .idle && environment.account.plan != .cloud
    }

    var body: some View {
        let status = SyncStatus.make(input)
        VStack(alignment: centred ? .center : .leading, spacing: 8) {
            HStack(spacing: 8) {
                if status.tone == .working || status.tone == .waiting { ProgressView() }
                else if status.tone == .offer { Image(systemName: status.id.hasPrefix("cloud") ? "icloud" : "desktopcomputer").foregroundStyle(Prism.accent) }
                else { Image(systemName: status.tone == .good ? "checkmark.circle.fill" : "exclamationmark.triangle.fill").foregroundStyle(status.tone == .good ? .green : .orange) }
                Text(status.title).font(.headline)
            }
            .accessibilityElement(children: .combine)
            .accessibilityIdentifier(status.id)
            if let number = status.checkNumber {
                Text(number).font(.system(size: 40, weight: .semibold, design: .rounded).monospacedDigit()).accessibilityIdentifier("checkNumber")
                    .frame(maxWidth: .infinity, alignment: centred ? .center : .leading)
            }
            if let code = status.code {
                // (one line at any text size, and read out letter by letter: it is compared with what the computer shows)
                Text(code).font(.system(.title, design: .monospaced).weight(.semibold)).lineLimit(1).minimumScaleFactor(0.5)
                    .speechSpellsOutCharacters()
                    .accessibilityIdentifier("cloudCode")
                    .frame(maxWidth: .infinity, alignment: centred ? .center : .leading)
            }
            if let detail = status.detail {
                Text(detail).font(.footnote).foregroundStyle(.secondary).multilineTextAlignment(centred ? .center : .leading)
                    .fixedSize(horizontal: false, vertical: true)
            }
            ForEach(status.actions, id: \.self) { action in button(action).padding(.top, 2) }
        }
        .frame(maxWidth: .infinity, alignment: centred ? .center : .leading)
        .onAppear {
            environment.accountLink.start()
            checkLocalNetwork()
        }
        .onReceive(NotificationCenter.default.publisher(for: UIApplication.didBecomeActiveNotification)) { _ in checkLocalNetwork() }
        .onChange(of: looking) { checkLocalNetwork() }
        .confirmationDialog("Reconnect as a new phone?", isPresented: $confirmingReconnect, titleVisibility: .visible) {
            Button("Reconnect") { Task { await environment.reconnectAsNewPhone() } }.accessibilityIdentifier("syncReconnectConfirm")
        } message: {
            Text(environment.sync.isHosted
                 ? "This iPhone forgets its old connection and asks to join your library again; a computer approves it. Your tabs on this iPhone stay."
                 : "This phone forgets its old connection and joins your computer again as a new phone. Your tabs on this phone stay.")
        }
    }

    private func checkLocalNetwork() {
        guard looking else { localNetwork = .unknown; return }
        Task { localNetwork = await LocalNetworkAccess.check() }
    }

    @ViewBuilder private func button(_ action: SyncStatus.Action) -> some View {
        switch action {
        case .signIn:
            if let signIn { Button("Sign In") { signIn() }.accessibilityIdentifier("syncSignInButton") }
        case .tryAgain:
            Button("Try Again") { environment.lookAgain(); checkLocalNetwork() }.accessibilityIdentifier("syncTryAgain")
        case .openSettings:
            Button("Open Settings") {
                if let url = URL(string: UIApplication.openSettingsURLString) { UIApplication.shared.open(url) }
            }.accessibilityIdentifier("syncOpenSettings")
        case .cancelPairing:
            Button("Cancel", role: .cancel) { Task { await environment.cancelPairing() } }.accessibilityIdentifier("syncCancelPairing")
        case .reconnectAsNewPhone:
            Button("Reconnect as a New Phone…") { confirmingReconnect = true }.accessibilityIdentifier("syncReconnect")
        case .retryDisconnect:
            Button("Try Disconnect Again", role: .destructive) { Task { await environment.retryDisconnect() } }.accessibilityIdentifier("syncRetryDisconnect")
        case .cancelJoin:
            Button("Cancel", role: .cancel) { environment.cloudJoin.cancel() }.accessibilityIdentifier("syncCancelJoin")
        }
    }
}
