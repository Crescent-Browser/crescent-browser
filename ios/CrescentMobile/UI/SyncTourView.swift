import SwiftUI
import UIKit

/// The welcome's last card: three toggles (the same Wi‑Fi, your own VPN, Crescent Cloud) over one diagram each. The diagram changes by itself every few seconds,
/// from the left toggle to the right and round again, and the selected toggle fills like a progress bar to show how long is left; a tap on a toggle shows its
/// diagram and starts its time again. With Reduce Motion or VoiceOver on nothing changes by itself: the toggles are the only way on.
struct SyncTourView: View {
    @Binding var route: SyncRoute
    /// The card is the one on screen: the time runs only while it is.
    let isCurrent: Bool
    /// A short window (an iPad's sheet, the folded phone): a wider, lower diagram, and no label under it (the toggle and the line below it say the same).
    var compact = false

    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.accessibilityVoiceOverEnabled) private var voiceOver
    /// How far through its time the diagram on screen is, 0…1.
    @State private var progress = 0.0
    /// Bumped by a tap, so a tap on the toggle that is already selected starts its time again too.
    @State private var restarts = 0

    private struct Clock: Hashable {
        var route: SyncRoute
        var restarts: Int
        var running: Bool
    }

    private var changesByItself: Bool { isCurrent && !reduceMotion && !voiceOver }

    var body: some View {
        VStack(spacing: compact ? 10 : 16) {
            tabs
            SyncDiagramView(route: route)
                .id(route)
                .transition(.opacity)
                .frame(maxWidth: compact ? 420 : 340)
                .aspectRatio(compact ? 1.5 : 1.12, contentMode: .fit)
            VStack(spacing: 4) {
                if !compact {
                    Label(route.medium, systemImage: route.mediumSymbol)
                        .font(.footnote.weight(.semibold))
                        .padding(.horizontal, 12).padding(.vertical, 6)
                        .background(Prism.accent.opacity(0.16), in: Capsule())
                        .accessibilityHidden(true)
                }
                Text(route.tag)
                    .font(.caption.weight(.semibold))
                    .foregroundStyle(.secondary)
                    .accessibilityIdentifier("syncTag")
            }
        }
        .animation(.easeInOut(duration: 0.3), value: route)
        .task(id: Clock(route: route, restarts: restarts, running: changesByItself)) { await run() }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("syncTour")
    }

    /// Counts the diagram's time out, then shows the next one (a change of toggle, a tap, or the card going away ends this and starts another).
    private func run() async {
        progress = 0
        guard changesByItself else { return }
        let start = ContinuousClock.now
        while !Task.isCancelled {
            let elapsed = start.duration(to: .now)
            let seconds = Double(elapsed.components.seconds) + Double(elapsed.components.attoseconds) / 1e18
            let done = SyncTour.progress(elapsed: seconds)
            if done >= 1 {
                route = route.next
                return
            }
            progress = done
            try? await Task.sleep(for: .milliseconds(33))
        }
    }

    private var tabs: some View {
        HStack(spacing: 0) {
            ForEach(SyncRoute.allCases) { candidate in
                let selected = candidate == route
                Button {
                    route = candidate
                    restarts += 1
                } label: {
                    Text(candidate.tabTitle)
                        .font(.subheadline.weight(.semibold))
                        .lineLimit(1)
                        .minimumScaleFactor(0.8)
                        .frame(maxWidth: .infinity)
                        .padding(.vertical, 10)
                        .background(alignment: .leading) {
                            if selected {
                                // the time left on the diagram, filling the toggle from its left edge
                                GeometryReader { box in
                                    Rectangle().fill(Prism.accent.opacity(0.5)).frame(width: box.size.width * progress)
                                }
                            }
                        }
                        .background(selected ? Prism.accent.opacity(0.18) : .clear)
                        .clipShape(Capsule())
                        .contentShape(Capsule())
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(selected ? .isSelected : [])
                .accessibilityIdentifier("syncRoute-\(candidate.key)")
            }
        }
        .padding(3)
        .background(Color.secondary.opacity(0.14), in: Capsule())
        .frame(maxWidth: 360)
    }
}

/// One route's diagram: the Hub in the middle, every device on its own line to it, a lock on each line, and (unless Reduce Motion or Low Power Mode is on) little
/// packets running along the lines.
struct SyncDiagramView: View {
    let route: SyncRoute

    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @State private var lowPower = ProcessInfo.processInfo.isLowPowerModeEnabled

    private var still: Bool { reduceMotion || lowPower }

    var body: some View {
        let diagram = SyncDiagram.of(route)
        GeometryReader { proxy in
            let size = proxy.size
            let point: (SyncDevice) -> CGPoint = { device in
                let unit = diagram.position(of: device)
                return CGPoint(x: unit.x * size.width, y: unit.y * size.height)
            }
            ZStack {
                lines(diagram, point)
                ForEach(diagram.spokes, id: \.self) { device in
                    let a = point(device), b = point(diagram.hub)
                    lock.position(x: (a.x + b.x) / 2, y: (a.y + b.y) / 2)
                }
                ForEach(diagram.spokes, id: \.self) { device in
                    node(device, isHub: false).position(point(device))
                }
                node(diagram.hub, isHub: true).position(point(diagram.hub))
            }
            .frame(width: size.width, height: size.height)
        }
        .onReceive(NotificationCenter.default.publisher(for: .NSProcessInfoPowerStateDidChange)) { _ in
            lowPower = ProcessInfo.processInfo.isLowPowerModeEnabled
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(route.spoken)
        .accessibilityValue(route.key)
        .accessibilityIdentifier("syncDiagram")
    }

    private func lines(_ diagram: SyncDiagram, _ point: @escaping (SyncDevice) -> CGPoint) -> some View {
        TimelineView(.animation(minimumInterval: 1.0 / 30, paused: still)) { timeline in
            Canvas { canvas, _ in
                let t = still ? 0 : timeline.date.timeIntervalSinceReferenceDate
                for (index, line) in diagram.lines.enumerated() {
                    let a = point(line.from), b = point(line.to)
                    var path = Path()
                    path.move(to: a)
                    path.addLine(to: b)
                    canvas.stroke(path, with: .color(Prism.accent.opacity(0.55)),
                                  style: StrokeStyle(lineWidth: 3, lineCap: .round, dash: route.isTunnel ? [8, 7] : []))
                    if !still {
                        // a packet runs from the device to the Hub; the lines are not in step with each other
                        let f = (t * 0.45 + Double(index) * 0.27).truncatingRemainder(dividingBy: 1)
                        let dot = CGPoint(x: a.x + (b.x - a.x) * f, y: a.y + (b.y - a.y) * f)
                        canvas.fill(Path(ellipseIn: CGRect(x: dot.x - 4, y: dot.y - 4, width: 8, height: 8)), with: .color(Prism.accent))
                    }
                }
            }
        }
    }

    private var lock: some View {
        Image(systemName: "lock.fill")
            .font(.system(size: 10, weight: .bold))
            .foregroundStyle(.white)
            .frame(width: 22, height: 22)
            .background(Prism.accent, in: Circle())
            .overlay(Circle().strokeBorder(Color(uiColor: .systemBackground), lineWidth: 2))
    }

    /// A device's tile, centred where `position` puts it, its name below (above, for the Hub, whose line to the device below it would run through one).
    private func node(_ device: SyncDevice, isHub: Bool) -> some View {
        let side: CGFloat = isHub ? 64 : 52
        return RoundedRectangle(cornerRadius: isHub ? 18 : 14, style: .continuous)
            .fill(Color(uiColor: .secondarySystemBackground))
            .overlay(RoundedRectangle(cornerRadius: isHub ? 18 : 14, style: .continuous)
                .strokeBorder(isHub ? AnyShapeStyle(Prism.accent) : AnyShapeStyle(Color.secondary.opacity(0.35)), lineWidth: isHub ? 2 : 1))
            .overlay(Image(systemName: device.symbol).font(.system(size: isHub ? 30 : 25, weight: .light)).foregroundStyle(.primary))
            .shadow(color: isHub ? Prism.accent.opacity(0.35) : .clear, radius: 12)
            .frame(width: side, height: side)
            .overlay(alignment: isHub ? .bottom : .top) {
                Group {
                    if isHub {
                        Text("Hub").font(.caption.weight(.bold)).foregroundStyle(Prism.accent).offset(y: -(side + 4))
                    } else {
                        Text(device.name).font(.caption2.weight(.semibold)).foregroundStyle(.secondary).offset(y: side + 4)
                    }
                }
                .fixedSize()
            }
    }
}
