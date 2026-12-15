import Foundation
import SwiftUI
import TipKit

/// The tip that teaches the touch and hold on the tab switcher's cloud tabs button (a menu of every Space). Shown once (closed, or left behind
/// by leaving the switcher, it does not return), in context, when it
/// would help: after the person has opened the Spaces page with a tap twice, or after a week of use without ever holding the button.
/// Never when the person already holds it. Everything it counts stays on the phone (TipKit's own store and `SpacesHoldNudge`).
struct SpacesHoldTip: Tip {
    /// Set by `SpacesHoldNudge` (TipKit's rules cannot say "this event or that one").
    @Parameter static var isDue: Bool = false

    // TipKit decides when the tip is due and remembers that it was seen; the bubble itself is `SpacesTipBubble` (TipKit's own view has no
    // room for the animation). The words are kept for TipKit and VoiceOver.
    var title: Text { Text("Hold for Spaces") }
    var image: Image? { Image(systemName: "hand.tap.fill") }
    var rules: [Rule] { #Rule(Self.$isDue) { $0 == true } }
}

/// The Spaces tip's bubble, shown in the tab switcher over its cloud tabs button: a clear hand icon, a short line, and below it a little film
/// of what the hold does, played on a loop: in the switcher, a finger comes to the cloud tabs button and holds it; the Spaces menu opens
/// with its "Spaces" heading and three example Spaces; the finger slides up through them without lifting and lets go on the first; that
/// Space's page slides in from the right. Drawn live, so it is
/// sharp; with Reduce Motion it holds still on the moment the finger rests on the first Space.
struct SpacesTipBubble: View {
    let onClose: () -> Void
    /// Holds the film still at this second (for pictures of it); nil plays it.
    var frozenAt: Double? = nil
    static let width: CGFloat = 264
    /// One loop of the film, in seconds.
    static let loop: Double = 6.4

    /// Example Spaces (not the person's own: the film shows how it works, not what they have).
    static let examples: [(symbol: String, name: String, theme: String)] = [
        ("person.fill", "Personal", "ultraviolet"), ("briefcase.fill", "Work", "tidepool"), ("airplane", "Travel", "solar-flare"),
    ]

    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    /// A phone on its side has no room for the film: the hand and the line say it.
    @Environment(\.verticalSizeClass) private var verticalSizeClass
    @State private var start = Date()

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 9) {
                Image(systemName: "hand.tap.fill")
                    .font(.system(size: 14, weight: .semibold))
                    .foregroundStyle(.white)
                    .frame(width: 28, height: 28)
                    .background(SpaceTheme.theme("ultraviolet").gradient, in: Circle())
                Text("Hold for Spaces")
                    .font(.subheadline.weight(.semibold))
                    .foregroundStyle(Prism.ink0)
                    .lineLimit(1)
                    .minimumScaleFactor(0.85)
                Spacer(minLength: 4)
                Button(action: onClose) {
                    Image(systemName: "xmark")
                        .font(.system(size: 11, weight: .bold))
                        .foregroundStyle(Prism.ink1)
                        .frame(width: 24, height: 24)
                        .background(.white.opacity(0.12), in: Circle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel("Close")
                .accessibilityIdentifier("spacesTipClose")
            }
            if verticalSizeClass != .compact || frozenAt != nil { Group {
                if let frozenAt {
                    film(at: frozenAt)
                } else if reduceMotion {
                    film(at: 2.75)
                } else {
                    TimelineView(.animation) { context in
                        film(at: context.date.timeIntervalSince(start).truncatingRemainder(dividingBy: Self.loop))
                    }
                }
            }
            .frame(height: Self.filmHeight)
            .frame(maxWidth: .infinity)
            .background(Prism.void2, in: RoundedRectangle(cornerRadius: Prism.Radius.lg, style: .continuous))
            .clipShape(RoundedRectangle(cornerRadius: Prism.Radius.lg, style: .continuous))
            // to VoiceOver the film is one quiet box of its own size (its moving parts can stand outside it between frames)
            .accessibilityRepresentation { Color.clear.frame(height: Self.filmHeight) }
            .accessibilityHidden(true) }
        }
        .padding(12)
        .frame(width: Self.width)
        .background(Prism.void4)
        .environment(\.colorScheme, .dark)
        .accessibilityElement(children: .contain)
        .accessibilityLabel("Touch and hold the Spaces button, slide to a Space and let go")
        .accessibilityIdentifier("spacesTip")
    }

    // MARK: The film

    static let filmHeight: CGFloat = 178
    private static let filmWidth: CGFloat = width - 24
    private static let bar: CGFloat = 34
    private static let rowHeight: CGFloat = 26
    private static let header: CGFloat = 22
    private static let menuWidth: CGFloat = 128

    /// 0…1 between `from` and `to` seconds, eased.
    private func phase(_ t: Double, _ from: Double, _ to: Double) -> Double {
        let x = min(1, max(0, (t - from) / (to - from)))
        return x * x * (3 - 2 * x)
    }

    /// Where a menu row's middle is (rows counted from the top: 0 is the first Space).
    private func rowY(_ index: Int) -> CGFloat {
        let H = Self.filmHeight, menuBottom = H - Self.bar - 8
        let top = menuBottom - Self.header - CGFloat(Self.examples.count) * Self.rowHeight
        return top + Self.header + (CGFloat(index) + 0.5) * Self.rowHeight
    }

    private func film(at t: Double) -> some View {
        let W = Self.filmWidth, H = Self.filmHeight
        let button = CGPoint(x: 24, y: H - Self.bar / 2)
        // the finger: comes in (0.2–0.8), holds (0.8–1.6), slides up to the first Space (1.9–2.9), lets go (2.9–3.2)
        let arrive = phase(t, 0.2, 0.8), slide = phase(t, 1.9, 2.9)
        let startPoint = CGPoint(x: W * 0.75, y: H + 30)
        let onButton = CGPoint(x: startPoint.x + (button.x - startPoint.x) * arrive, y: startPoint.y + (button.y - startPoint.y) * arrive)
        let firstRow = CGPoint(x: 64, y: rowY(0))
        let finger = CGPoint(x: onButton.x + (firstRow.x - onButton.x) * slide, y: onButton.y + (firstRow.y - onButton.y) * slide)
        let holding = t >= 0.8 && t < 3.0
        let hold = phase(t, 0.8, 1.6)                       // the ring fills while the finger holds
        let release = phase(t, 2.95, 3.3)
        let menuOpen = phase(t, 1.55, 1.85) * (1 - phase(t, 3.2, 3.5))
        let panel = phase(t, 3.3, 3.85) * (1 - phase(t, 5.8, 6.3))
        let fingerShown = arrive * (1 - release)
        // the row under the finger lights up as it passes
        let lit: Int? = menuOpen > 0.5 ? (0..<Self.examples.count).first { abs(finger.y - rowY($0)) < Self.rowHeight / 2 } : nil

        return ZStack(alignment: .topLeading) {
            // the tab switcher: two tab cards, and its bar with the cloud tabs button, + and Settings
            HStack(spacing: -26) {
                ForEach(0..<2, id: \.self) { i in
                    RoundedRectangle(cornerRadius: 9, style: .continuous)
                        .fill(.white.opacity(i == 1 ? 0.16 : 0.09))
                        .overlay(alignment: .top) {
                            RoundedRectangle(cornerRadius: 3).fill(.white.opacity(0.18)).frame(width: 40, height: 6).padding(.top, 9)
                        }
                        .frame(width: 70, height: 98)
                        .zIndex(Double(i))
                }
            }
            .frame(width: W)
            .padding(.top, 14)
            HStack {
                CloudTabsGlyph(size: 11, weight: .semibold).foregroundStyle(Prism.ink0)
                    .frame(width: 26, height: 26).background(.white.opacity(0.14), in: Circle())
                    .scaleEffect(holding && slide == 0 ? 0.86 : 1).frame(width: 34)
                Spacer()
                Image(systemName: "plus").font(.system(size: 13, weight: .semibold)).foregroundStyle(Prism.ink0)
                    .frame(width: 42, height: 24).background(.white.opacity(0.14), in: Capsule())
                Spacer()
                Image(systemName: "gearshape").font(.system(size: 11, weight: .semibold)).foregroundStyle(Prism.ink1)
                    .frame(width: 26, height: 26).background(.white.opacity(0.14), in: Circle()).frame(width: 34)
            }
            .padding(.horizontal, 7)
            .frame(width: W, height: Self.bar)
            .background(.white.opacity(0.06))
            .offset(y: H - Self.bar)

            // the Spaces menu, opening from the button
            VStack(alignment: .leading, spacing: 0) {
                Text("SPACES").font(.system(size: 9, weight: .bold)).foregroundStyle(Prism.ink2)
                    .padding(.horizontal, 10).frame(height: Self.header, alignment: .bottomLeading)
                ForEach(Array(Self.examples.enumerated()), id: \.offset) { index, space in
                    HStack(spacing: 7) {
                        SpaceGlyph(symbol: space.symbol, size: 9).foregroundStyle(.white)
                            .frame(width: 18, height: 18)
                            .background(SpaceTheme.theme(space.theme).gradient, in: RoundedRectangle(cornerRadius: 5, style: .continuous))
                        Text(space.name).font(.system(size: 12, weight: .medium)).foregroundStyle(Prism.ink0)
                        Spacer(minLength: 0)
                    }
                    .padding(.horizontal, 9)
                    .frame(height: Self.rowHeight)
                    .background(lit == index ? Prism.accent.opacity(0.45) : .clear)
                }
            }
            .frame(width: Self.menuWidth)
            .background(Prism.void5, in: RoundedRectangle(cornerRadius: 11, style: .continuous))
            .clipShape(RoundedRectangle(cornerRadius: 11, style: .continuous))
            .shadow(color: .black.opacity(0.4), radius: 8, y: 3)
            .scaleEffect(0.5 + 0.5 * menuOpen, anchor: .bottomLeading)
            .opacity(menuOpen)
            .offset(x: 10, y: H - Self.bar - 8 - Self.header - CGFloat(Self.examples.count) * Self.rowHeight)

            // the chosen Space's tabs, sliding in from the right (drawn only while in view)
            if panel > 0.001 { VStack(alignment: .leading, spacing: 7) {
                HStack(spacing: 6) {
                    SpaceGlyph(symbol: Self.examples[0].symbol, size: 9).foregroundStyle(.white)
                        .frame(width: 18, height: 18)
                        .background(SpaceTheme.theme(Self.examples[0].theme).gradient, in: RoundedRectangle(cornerRadius: 5, style: .continuous))
                    Text(Self.examples[0].name).font(.system(size: 12, weight: .bold)).foregroundStyle(Prism.ink0)
                }
                ForEach(0..<3, id: \.self) { i in
                    HStack(spacing: 7) {
                        RoundedRectangle(cornerRadius: 4).fill([Color(hex: 0xFF8A3D), Color(hex: 0x2F6BFF), Color(hex: 0x2BB84F)][i])
                            .frame(width: 16, height: 16)
                        RoundedRectangle(cornerRadius: 3).fill(.white.opacity(0.55)).frame(width: [70, 54, 62][i], height: 7)
                        Spacer(minLength: 0)
                    }
                    .padding(.horizontal, 8)
                    .frame(height: 26)
                    .background(.white.opacity(i == 0 ? 0.14 : 0.07), in: RoundedRectangle(cornerRadius: 7, style: .continuous))
                }
            }
            .padding(10)
            .frame(width: W * 0.62, height: H - Self.bar, alignment: .topLeading)
            .background(Prism.void4)
            .overlay(alignment: .leading) { Rectangle().fill(.white.opacity(0.1)).frame(width: 1) }
            .offset(x: W - W * 0.62 * panel)
            }

            // the finger: a ring that fills while it holds, and the hand (drawn only while in view)
            if fingerShown > 0.001 { ZStack {
                Circle().fill(.white.opacity(holding ? 0.28 : 0.12)).frame(width: 30, height: 30)
                Circle().trim(from: 0, to: hold).stroke(.white, style: StrokeStyle(lineWidth: 2.5, lineCap: .round))
                    .rotationEffect(.degrees(-90)).frame(width: 30, height: 30)
                    .opacity(slide > 0 ? 0 : 1)
                Image(systemName: "hand.point.up.left.fill")
                    .font(.system(size: 26))
                    .foregroundStyle(.white)
                    .shadow(color: .black.opacity(0.5), radius: 3, y: 2)
                    .offset(x: 13, y: 16)                      // the fingertip at the ring's middle
            }
            .scaleEffect(1 + 0.25 * release)
            .opacity(fingerShown)
            .position(finger)
            }
        }
        .frame(width: W, height: H, alignment: .topLeading)
    }
}

/// What decides that the tip is due, counted on this phone only.
@MainActor
struct SpacesHoldNudge {
    static let week: TimeInterval = 7 * 86_400
    let defaults: UserDefaults
    var now: () -> Date = Date.init

    private enum Key {
        static let firstUse = "spacesHold.firstUse", longWay = "spacesHold.longWay", used = "spacesHold.used"
    }

    init(defaults: UserDefaults = .standard, now: @escaping () -> Date = Date.init) {
        self.defaults = defaults
        self.now = now
    }

    var usedHold: Bool { defaults.bool(forKey: Key.used) }
    var longWayCount: Int { defaults.integer(forKey: Key.longWay) }
    var firstUse: Date? { defaults.object(forKey: Key.firstUse) as? Date }

    /// Due when the person never held the button, and either went the long way twice or has used Crescent for a week.
    var isDue: Bool {
        guard !usedHold else { return false }
        if longWayCount >= 2 { return true }
        guard let firstUse else { return false }
        return now().timeIntervalSince(firstUse) >= Self.week
    }

    /// The first launch starts the week.
    func noteLaunch() { if firstUse == nil { defaults.set(now(), forKey: Key.firstUse) } }

    /// The Spaces opened from the tab switcher (the long way).
    func noteLongWay() { defaults.set(longWayCount + 1, forKey: Key.longWay) }

    /// The person held the cloud tabs button: the tip has nothing left to teach.
    func noteHold() { defaults.set(true, forKey: Key.used) }

    func reset() { for key in [Key.firstUse, Key.longWay, Key.used] { defaults.removeObject(forKey: key) } }
}
