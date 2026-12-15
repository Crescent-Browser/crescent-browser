import SwiftUI

/// "Private Browsing is Locked" (Safari's words), over the dark violet ground the private tabs are shown on.
struct PrivateShieldView: View {
    let model: ShieldModel
    let lock: PrivateLock
    let onLeave: () -> Void

    var body: some View {
        ZStack {
            if model.phase != .hidden {
                TabSwitcherView.privateGround
                switch model.phase {
                case .hidden: EmptyView()
                case .covering: emblem
                case .locked: locked
                }
            }
        }
        .preferredColorScheme(.dark)
    }

    private var emblem: some View {
        ZStack {
            Circle().fill(.white.opacity(0.08))
            Image(systemName: "lock.fill").font(.system(size: 34, weight: .semibold)).foregroundStyle(Prism.ink0)
        }
        .frame(width: 88, height: 88)
        .accessibilityHidden(true)
    }

    private var detail: String {
        lock.method == .passcode || lock.method == .none
            ? "You can unlock Private Browsing with your passcode."
            : "You can unlock Private Browsing with \(lock.method.name) or your passcode."
    }

    private var locked: some View {
        VStack(spacing: 14) {
            Spacer()
            emblem
            Text("Private Browsing is Locked").font(.title3.weight(.semibold)).foregroundStyle(Prism.ink0)
                .accessibilityAddTraits(.isHeader)
            Text(detail).font(.subheadline).foregroundStyle(Prism.ink2)
                .multilineTextAlignment(.center)
                .padding(.horizontal, 44)
            Button { Task { await lock.unlock() } } label: {
                HStack(spacing: 8) {
                    Image(systemName: lock.method.symbol)
                    Text("Unlock")
                }
                .font(.headline)
                .foregroundStyle(.white)
                .frame(minWidth: 168)
                .frame(height: 50)
                .background(Prism.accent, in: Capsule())
            }
            .buttonStyle(.plain)
            .padding(.top, 10)
            .accessibilityLabel("Unlock")
            .accessibilityIdentifier("privateUnlock")
            Spacer()
            Button("Leave Private Browsing", action: onLeave)
                .font(.subheadline.weight(.semibold))
                .foregroundStyle(Prism.ink1)
                .padding(.bottom, 30)
                .accessibilityIdentifier("privateLeave")
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .accessibilityElement(children: .contain)
        .accessibilityAddTraits(.isModal)
        .accessibilityIdentifier("privateLocked")
    }
}

/// The offer, when the first private tab is made on a phone that can ask for Face ID or the passcode (Safari's words).
struct PrivateLockOfferView: View {
    let lock: PrivateLock
    let onDone: () -> Void
    @State private var working = false

    private var device: String { UIDevice.current.userInterfaceIdiom == .pad ? "iPad" : "iPhone" }
    private var unlockWith: String { lock.method == .passcode ? "your passcode" : "\(lock.method.name) or your passcode" }

    var body: some View {
        VStack(spacing: 12) {
            ZStack {
                Circle().fill(Prism.accent.opacity(0.22))
                Image(systemName: lock.method.symbol).font(.system(size: 32, weight: .medium)).foregroundStyle(Prism.accent)
            }
            .frame(width: 72, height: 72)
            .padding(.top, 22)
            .accessibilityHidden(true)
            Text("Locked Private Browsing").font(.title3.weight(.bold)).foregroundStyle(Prism.ink0)
                .accessibilityAddTraits(.isHeader)
            Text("Private Browsing locks when not in use.").font(.subheadline.weight(.semibold)).foregroundStyle(Prism.ink1)
            Text("Private Browsing will lock when you leave Crescent, leave Private Browsing, or lock your \(device). You can unlock Private Browsing with \(unlockWith).")
                .font(.subheadline).foregroundStyle(Prism.ink2)
                .multilineTextAlignment(.center)
                .fixedSize(horizontal: false, vertical: true)
                .padding(.horizontal, 6)
            Spacer(minLength: 8)
            Button {
                working = true
                Task {
                    await lock.setOn(true)
                    onDone()
                }
            } label: {
                Text("Turn On Locked Private Browsing")
                    .font(.headline)
                    .foregroundStyle(.white)
                    .frame(maxWidth: .infinity)
                    .frame(height: 50)
                    .background(Prism.accent, in: Capsule())
            }
            .buttonStyle(.plain)
            .disabled(working)
            .accessibilityIdentifier("privateLockTurnOn")
            Button("Not Now", action: onDone)
                .font(.headline)
                .foregroundStyle(Prism.ink1)
                .frame(height: 44)
                .disabled(working)
                .accessibilityIdentifier("privateLockNotNow")
        }
        .padding(.horizontal, 24)
        .padding(.bottom, 12)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(Prism.void2.ignoresSafeArea())
        .preferredColorScheme(.dark)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("privateLockOffer")
    }
}

/// The switch in Settings: "Require Face ID to Unlock Private Browsing" (named for what this phone has: Touch ID, Optic ID, or the passcode). Turning it on or off asks first.
struct PrivateLockRow: View {
    let lock: PrivateLock
    let settings: AppSettings
    @State private var asking = false

    var body: some View {
        let available = lock.method != .none
        let isOn = Binding(
            get: { settings.lockPrivateBrowsing && available },
            set: { on in
                guard !asking else { return }
                asking = true
                Task {
                    await lock.setOn(on)
                    asking = false
                }
            })
        VStack(alignment: .leading, spacing: 0) {
            SettingsToggleRow("Require \(lock.method.name) to Unlock Private Browsing", lock.method.symbol, Color(hex: 0x5E4BB8), isOn: isOn, id: "toggle-lockPrivateBrowsing")
                .disabled(!available || asking)
            if !available {
                Text("Set a passcode on this \(UIDevice.current.userInterfaceIdiom == .pad ? "iPad" : "iPhone") to lock Private Browsing.")
                    .font(.footnote)
                    .foregroundStyle(SettingsStyle.secondary)
                    .padding(.horizontal, 14)
                    .padding(.bottom, 12)
                    .accessibilityIdentifier("lockPrivateNeedsPasscode")
            }
        }
    }
}
