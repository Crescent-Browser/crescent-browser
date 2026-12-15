import SwiftUI

/// The first launch: a few cards that explain Crescent Browser, swiped through (or skipped), then the page that asks the person to sign in.
///
/// The account says who they are. An account that already uses Crescent Browser on a computer links this phone to it by itself
/// (`AccountLink`): no question to answer, no code. A new account, or one with no computer yet, simply browses with the phone's own
/// Spaces and tabs; when Crescent Browser is signed in on a computer later, the phone links the next time it is open. "Not now" is always
/// there: browsing never needs an account (App Store guideline 5.1.1).
struct OnboardingView: View {
    let environment: AppEnvironment
    let onFinish: () -> Void

    @State private var page: SafariPage?
    /// Which card is showing; the last one is the sign-in page.
    @State private var card = 0
    /// The way of syncing the last card shows (it changes by itself, and with a tap on a toggle).
    @State private var syncRoute: SyncRoute = .wifi

    /// The explainer cards before the sign-in page.
    enum Card: Int, CaseIterable { case welcome, spaces, pins, sync }
    /// The system's side column on the folded iPhone Duo, when there is one: Next stands in it, at the thumb's end.
    @State private var column: SideColumn? = SideColumn.lastKnown

    var body: some View {
        let account = environment.account
        let signInCard = Card.allCases.count
        ZStack {
            LinearGradient(colors: [Prism.accent.opacity(0.30), Color(hex: 0x2F6BFF).opacity(0.10), .clear], startPoint: .top, endPoint: .center)
                .ignoresSafeArea()
            TabView(selection: $card) {
                ForEach(Card.allCases, id: \.rawValue) { explainer($0).tag($0.rawValue) }
                GeometryReader { proxy in
                    // a window this short (a phone on its side) lays the picture beside the words, as the cards do, and anything taller than the window scrolls, clear of the dots
                    let short = proxy.size.height < 500
                    ScrollView(.vertical, showsIndicators: false) {
                        Group {
                            if short {
                                HStack(spacing: 28) {
                                    PrismMark(motion: .tilt).frame(width: 150, height: 150)
                                    signInColumn(account).frame(maxWidth: 420)
                                }
                                .padding(.horizontal, 32).padding(.top, 20).padding(.bottom, 44)       // (clear of the dots)
                            } else {
                                VStack(spacing: 18) {
                                    PrismMark(motion: .tilt).frame(width: 150, height: 150)
                                    signInColumn(account)
                                }
                                .frame(maxWidth: 520)
                                .padding(.horizontal, 28)
                            }
                        }
                        .frame(maxWidth: .infinity, minHeight: proxy.size.height)
                    }
                }
                .tag(signInCard)
            }
            .tabViewStyle(.page(indexDisplayMode: .never))
            VStack {
                if card < signInCard {
                    HStack {
                        Spacer()
                        Button("Skip") { withAnimation { card = signInCard } }
                            .font(.subheadline.weight(.semibold))
                            .foregroundStyle(.secondary)
                            .padding(.horizontal, 20).padding(.top, 8)
                            .accessibilityIdentifier("onboardingIntroSkip")
                    }
                }
                Spacer()
                dots(count: signInCard + 1)
                if card < signInCard, column == nil {
                    primary("Next", id: "onboardingNext") { withAnimation { card += 1 } }
                        .frame(maxWidth: 520)
                        .padding(.horizontal, 28)
                        .padding(.top, 14)
                }
            }
            .padding(.bottom, 20)
        }
        .background(SideColumnReader(column: $column).ignoresSafeArea())
        .overlay {
            // Next stands in the side column on the folded phone, a capsule as long as it is tall, together at the end away from the camera
            GeometryReader { proxy in
                if let column, card < signInCard {
                    Button { withAnimation { card += 1 } } label: {
                        Text("Next").font(.headline).foregroundStyle(.white).lineLimit(1).minimumScaleFactor(0.6).frame(width: 56, height: 112)
                    }
                    .buttonStyle(.plain)
                    .background(Prism.accent, in: Capsule())
                    .accessibilityIdentifier("onboardingNext")
                    .position(x: column.onLeft ? -column.width / 2 : proxy.size.width + column.width / 2,
                              y: column.groupTop(height: 112) - proxy.safeAreaInsets.top + 56)
                }
            }
        }
        .sheet(item: $page) { SafariView(url: $0.url).ignoresSafeArea() }
        .onChange(of: card) { _, new in if new == Card.sync.rawValue { syncRoute = .wifi } }          // (it always begins with the first)
        .onChange(of: account.isSignedIn) { if account.isSignedIn { page = nil } }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("onboarding")
    }

    private func dots(count: Int) -> some View {
        HStack(spacing: 7) {
            ForEach(0..<count, id: \.self) { index in
                Capsule().fill(index == card ? Prism.accent : Color.secondary.opacity(0.35))
                    .frame(width: index == card ? 18 : 7, height: 7)
            }
        }
        .animation(.easeInOut(duration: 0.2), value: card)
        .accessibilityElement()
        .accessibilityLabel("Page \(card + 1) of \(count)")
    }

    // MARK: The cards

    private func explainer(_ card: Card) -> some View {
        GeometryReader { proxy in
            // a window this short (a phone on its side) lays the picture beside the words, and anything taller than the window scrolls
            let short = proxy.size.height < 500
            ScrollView(.vertical, showsIndicators: false) {
                Group {
                    if short {
                        HStack(spacing: 28) {
                            picture(card).frame(width: card == .sync ? 330 : 200, height: card == .sync ? 330 : 160)
                            words(card).frame(maxWidth: 420)
                        }
                        .padding(.horizontal, 32).padding(.top, 44).padding(.bottom, 96)       // (clear of the Skip, the dots and Next)
                    } else {
                        // (a window this low, an iPad's sheet or a small phone, gets the sync card's compact diagram: the dots and Next must not sit on its words)
                        let low = proxy.size.height < 760
                        VStack(spacing: 22) {
                            Spacer(minLength: card == .sync && low ? 12 : 40)
                            picture(card, compact: low).frame(height: card == .sync ? (low ? 350 : 400) : 230)
                            words(card)
                            Spacer(minLength: 140)                          // room for the dots and Next
                        }
                        .frame(maxWidth: 560)
                    }
                }
                .frame(maxWidth: .infinity, minHeight: proxy.size.height)
            }
        }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("onboardingCard-\(card.rawValue)")
    }

    /// The card's title and words, read as one.
    private func words(_ card: Card) -> some View {
        VStack(spacing: 12) {
            Text(title(card)).font(.title2.weight(.bold)).multilineTextAlignment(.center)
            if card == .sync {
                // all three ways' words stacked, the one shown visible: the space is that of the longest, so the diagram and its toggles above do not move when the words change
                ZStack {
                    ForEach(SyncRoute.allCases) { route in
                        let shown = route == syncRoute
                        Text(route.text).font(.body).foregroundStyle(.secondary).multilineTextAlignment(.center)
                            .fixedSize(horizontal: false, vertical: true)
                            .opacity(shown ? 1 : 0)
                            .accessibilityHidden(!shown)
                            .accessibilityIdentifier(shown ? "onboardingText-\(card.rawValue)" : "onboardingTextHidden-\(route.key)")
                    }
                }
            } else {
                Text(text(card)).font(.body).foregroundStyle(.secondary).multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
                    .accessibilityIdentifier("onboardingText-\(card.rawValue)")
            }
            if card == .sync {
                Text("Your logins, cookies and site data never leave this phone.")
                    .font(.footnote.weight(.semibold)).foregroundStyle(.secondary).multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .padding(.horizontal, 32)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("onboardingWords-\(card.rawValue)")
    }

    private func title(_ card: Card) -> String {
        switch card {
        case .welcome: "Welcome to Crescent Browser"
        case .spaces: "A Space for each part of your life"
        case .pins: "Pin it now, see it later"
        case .sync: "In step with your computer"
        }
    }

    private func text(_ card: Card) -> String {
        switch card {
        case .welcome:
            "A calmer way to browse. Your tabs, pins and Spaces, kept the way you think, on your phone and on your computer."
        case .spaces:
            "Work, home, the trip you're planning: give each its own Space, with its own pinned pages and tabs. Open your tabs, then hold the Spaces button to jump between them."
        case .pins:
            "Pin any page to a Space or a folder. Choose Remind me and it steps aside, then comes back exactly when you need it, marked Due."
        case .sync:
            syncRoute.text
        }
    }

    @ViewBuilder
    private func picture(_ card: Card, compact: Bool = false) -> some View {
        switch card {
        case .welcome:
            PrismMark(motion: .tilt).frame(width: 230, height: 230)
        case .spaces:
            VStack(alignment: .leading, spacing: 0) {
                Text("SPACES").font(.caption2.weight(.bold)).foregroundStyle(.secondary).padding(.horizontal, 14).padding(.vertical, 8)
                ForEach(Array(SpacesTipBubble.examples.enumerated()), id: \.offset) { index, space in
                    HStack(spacing: 10) {
                        SpaceGlyph(symbol: space.symbol, size: 13).foregroundStyle(.white)
                            .frame(width: 28, height: 28)
                            .background(SpaceTheme.theme(space.theme).gradient, in: RoundedRectangle(cornerRadius: 8, style: .continuous))
                        Text(space.name).font(.body.weight(.medium))
                        Spacer()
                        Text("\([6, 4, 3][index]) pins").font(.caption).foregroundStyle(.secondary)
                    }
                    .padding(.horizontal, 14)
                    .frame(height: 46)
                    .background(index == 0 ? Prism.accent.opacity(0.18) : .clear)
                }
            }
            .frame(width: 250)
            .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 18, style: .continuous))
            .shadow(color: .black.opacity(0.15), radius: 16, y: 8)
        case .pins:
            VStack(alignment: .leading, spacing: 12) {
                HStack(spacing: 10) {
                    Image(systemName: "folder.fill").foregroundStyle(SpaceTheme.theme("solar-flare").colorA)
                    Text("Travel › Lisbon").font(.subheadline.weight(.semibold))
                }
                HStack(spacing: 6) {
                    ForEach(["Off", "1h", "3h", "Tomorrow"], id: \.self) { chip in
                        Text(chip).font(.caption.weight(.semibold))
                            .padding(.horizontal, 9).frame(height: 28)
                            .background(chip == "Tomorrow" ? Prism.accent : Color.secondary.opacity(0.15), in: Capsule())
                            .foregroundStyle(chip == "Tomorrow" ? Color.white : Color.primary)
                    }
                }
                Label("Back tomorrow 9:00, marked Due", systemImage: "alarm").font(.caption).foregroundStyle(.secondary)
            }
            .padding(18)
            .frame(width: 270, alignment: .leading)
            .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 18, style: .continuous))
            .shadow(color: .black.opacity(0.15), radius: 16, y: 8)
        case .sync:
            // the three ways to stay in step, one diagram each (`SyncTourView`): the same Wi‑Fi, the person's own VPN (Tailscale is the example), Crescent Cloud
            SyncTourView(route: $syncRoute, isCurrent: self.card == Card.sync.rawValue, compact: compact)          // (`self.card`: the card showing, not the one being drawn)
        }
    }

    // MARK: Sign in

    private func signInColumn(_ account: AccountModel) -> some View {
        VStack(spacing: 18) {
            if let info = account.account {
                signedIn(info)
            } else {
                signIn(account)
            }
        }
    }

    @ViewBuilder private func signIn(_ account: AccountModel) -> some View {
        Text("Sign in to Crescent Browser").font(.title.weight(.bold)).multilineTextAlignment(.center)
        Text("Sign in to keep your Spaces, pins and tabs in sync with Crescent Browser on your computer. New here? Create an account on the next page.")
            .font(.body).foregroundStyle(.secondary).multilineTextAlignment(.center).fixedSize(horizontal: false, vertical: true)
        VStack(spacing: 12) {
            if case .starting = account.state {
                ProgressView().frame(height: 50)
            } else {
                primary("Continue", id: "onboardingSignIn") { signIn() }
            }
            secondary("Not now", id: "onboardingSkip") { account.cancel(); onFinish() }
            if let message = account.message { Text(message).font(.footnote).foregroundStyle(.orange).multilineTextAlignment(.center) }
        }
        .padding(.top, 10)
        Text("Apple, Google, Microsoft or email. The app never sees your password.")
            .font(.footnote).foregroundStyle(.secondary).multilineTextAlignment(.center)
    }

    @ViewBuilder private func signedIn(_ info: AccountInfo) -> some View {
        Text("You’re signed in").font(.title.weight(.bold))
        Label(info.email, systemImage: "person.crop.circle.badge.checkmark")
            .font(.callout).foregroundStyle(.secondary).accessibilityIdentifier("onboardingEmail")
        SyncStatusView(environment: environment, centred: true).padding(.vertical, 6)
        primary("Start Browsing", id: "onboardingFinish") { onFinish() }.padding(.top, 6)
    }

    private func signIn() {
        Task { if let url = await environment.account.startSignIn() { page = SafariPage(url: url) } }
    }

    private func primary(_ title: String, id: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title).font(.headline).frame(maxWidth: .infinity).padding(.vertical, 14)
        }
        .buttonStyle(.borderedProminent)
        .tint(Prism.accent)
        .clipShape(RoundedRectangle(cornerRadius: Prism.Radius.lg, style: .continuous))
        .accessibilityIdentifier(id)
    }

    private func secondary(_ title: String, id: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title).font(.headline).frame(maxWidth: .infinity).padding(.vertical, 12)
        }
        .buttonStyle(.plain)
        .foregroundStyle(Prism.accent)
        .accessibilityIdentifier(id)
    }
}
