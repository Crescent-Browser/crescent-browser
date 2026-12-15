import CoreMotion
import SwiftUI
import UIKit

/// Crescent Browser's mark: the faceted Prism moon, the same 3D mesh, colours and light as the desktop (design/prism-engine.js,
/// `crescentMesh` and `drawMark`), drawn live in perspective. It tilts with the phone (the gyroscope turns the moon and moves its light,
/// so its facets catch the light as a real cut stone would), floats gently by itself where there is no gyroscope or `motion` is `.float`,
/// and holds still with Reduce Motion, in Low Power Mode, and while the app is in the background.
struct PrismMark: View {
    enum Motion { case tilt, float }

    var motion: Motion = .tilt
    /// How much of the frame the moon fills (the desktop's mark uses 0.36 of the smaller side as its radius).
    var fill: CGFloat = 0.42
    var glow = true

    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    /// The app is in the background. Not `scenePhase`: the app's screens are hosted in UIKit, where it is not kept up to date, and it read as "not in front" for
    /// good, so the moon was drawn once and never moved (found on the owner's iPhone, 2026-12-01). The app's own notices are the truth.
    @State private var inBackground = UIApplication.shared.applicationState == .background
    @State private var start = Date()
    /// Each mark eases on its own, and registers with the gyroscope under its own name.
    @State private var token = UUID()
    @State private var lowPower = ProcessInfo.processInfo.isLowPowerModeEnabled

    /// Still with Reduce Motion, in Low Power Mode, and while the app is in the background: the rest pose, drawn once.
    private var still: Bool { Self.isStill(reduceMotion: reduceMotion, lowPower: lowPower, inBackground: inBackground) }

    nonisolated static func isStill(reduceMotion: Bool, lowPower: Bool, inBackground: Bool) -> Bool { reduceMotion || lowPower || inBackground }

    var body: some View {
        // at most 30 frames a second: smooth for a slow tilt, and a fraction of a full-rate redraw's battery
        TimelineView(.periodic(from: .now, by: 1.0 / 30)) { context in
            // ease toward where the phone (or the float) puts it, kept outside the view's state so a frame stays cheap
            let target = still ? PrismPose.rest : target(at: context.date.timeIntervalSince(start))
            let pose = still ? target : PrismPoseFollower.shared.follow(to: target, key: token, at: context.date)
            Canvas { canvas, size in PrismMesh.draw(in: &canvas, size: size, pose: pose, fill: fill, glow: glow) }
        }
        .onAppear { if motion == .tilt, !reduceMotion { DeviceTilt.shared.start(token) } }
        .onDisappear { DeviceTilt.shared.stop(token) }
        .onReceive(NotificationCenter.default.publisher(for: .NSProcessInfoPowerStateDidChange)) { _ in
            lowPower = ProcessInfo.processInfo.isLowPowerModeEnabled
        }
        .onReceive(NotificationCenter.default.publisher(for: UIApplication.didEnterBackgroundNotification)) { _ in inBackground = true }
        .onReceive(NotificationCenter.default.publisher(for: UIApplication.willEnterForegroundNotification)) { _ in inBackground = false }
        .accessibilityHidden(true)
    }

    private func target(at t: Double) -> PrismPose {
        if motion == .tilt, let tilt = DeviceTilt.shared.reading {
            // the phone's tilt turns the moon (yaw ±0.8, pitch ±0.55, as the desktop's pointer does) and the light follows it
            let yaw = PrismPose.rest.yaw + max(-0.8, min(0.8, tilt.roll * 1.2))
            let pitch = PrismPose.rest.pitch + max(-0.55, min(0.55, tilt.pitch * 1.0))
            return PrismPose(yaw: yaw, pitch: pitch, roll: PrismPose.rest.roll,
                             light: SIMD3(-0.45 + max(-0.5, min(0.5, tilt.roll)) * 0.6, 0.55 - max(-0.5, min(0.5, tilt.pitch)) * 0.4, 0.75))
        }
        return PrismPose(yaw: PrismPose.rest.yaw + sin(t * 0.6) * 0.32, pitch: PrismPose.rest.pitch + sin(t * 0.43) * 0.1,
                         roll: PrismPose.rest.roll, light: SIMD3(-0.45 + sin(t * 0.5) * 0.25, 0.55, 0.75))
    }
}

/// How the moon is turned and lit.
struct PrismPose: Equatable {
    var yaw: Double
    var pitch: Double
    var roll: Double
    var light: SIMD3<Double>
    /// The desktop's rest pose (design/tokens.json logo.restPose).
    static let rest = PrismPose(yaw: -0.42, pitch: 0.22, roll: -0.18, light: SIMD3(-0.45, 0.55, 0.75))

    func eased(toward target: PrismPose, by k: Double) -> PrismPose {
        PrismPose(yaw: yaw + (target.yaw - yaw) * k, pitch: pitch + (target.pitch - pitch) * k, roll: roll + (target.roll - roll) * k,
                  light: light + (target.light - light) * k)
    }
}

/// Keeps each mark's last pose between frames, so it eases toward the gyroscope instead of jumping.
@MainActor
final class PrismPoseFollower {
    static let shared = PrismPoseFollower()
    private var poses: [UUID: (pose: PrismPose, at: Date)] = [:]

    /// Eases by time, not by frames: 12% of the way per 60th of a second (as the desktop's 9% a frame), however often it redraws.
    func follow(to target: PrismPose, key: UUID, at now: Date) -> PrismPose {
        guard let last = poses[key] else {
            poses[key] = (target, now)
            return target
        }
        let elapsed = min(0.25, max(0, now.timeIntervalSince(last.at)))
        let next = last.pose.eased(toward: target, by: 1 - pow(0.88, elapsed * 60))
        poses[key] = (next, now)
        if poses.count > 64 { poses.removeAll() }         // marks come and go; a fresh start costs one frame
        return next
    }
}

/// The phone's tilt from the gyroscope (Core Motion device motion; no permission needed and nothing leaves the phone), relative to how it
/// was held when the first mark appeared. Nil where there is no gyroscope (the Simulator).
@MainActor
final class DeviceTilt {
    static let shared = DeviceTilt()
    private let manager = CMMotionManager()
    /// The marks using it, by name: an appear without its disappear (or the other way round) cannot leave it running.
    private var users: Set<UUID> = []
    private var reference: CMAttitude?

    func start(_ user: UUID) {
        users.insert(user)
        guard !manager.isDeviceMotionActive, manager.isDeviceMotionAvailable else { return }
        manager.deviceMotionUpdateInterval = 1.0 / 30
        manager.startDeviceMotionUpdates()
    }

    func stop(_ user: UUID) {
        users.remove(user)
        guard users.isEmpty, manager.isDeviceMotionActive else { return }
        manager.stopDeviceMotionUpdates()
        reference = nil
    }

    /// Pitch and roll in radians from the pose the phone was in when the marks started.
    var reading: (pitch: Double, roll: Double)? {
        guard let motion = manager.deviceMotion, let attitude = motion.attitude.copy() as? CMAttitude else { return nil }
        if reference == nil { reference = attitude.copy() as? CMAttitude }
        if let reference { attitude.multiply(byInverseOf: reference) }      // on a copy: Core Motion's own sample is left as it is
        return (attitude.pitch, attitude.roll)
    }
}

/// The Prism crescent: a mesh of triangles built once, as design/prism-engine.js builds it.
enum PrismMesh {
    struct Triangle {
        var p: [SIMD3<Double>]
        var u: Double
        var j: Int
        var k: Double
    }

    static let spectrum: [SIMD3<Double>] = [0xFFE2B8, 0xFF9AB0, 0xC08CFF, 0x7A5CF0, 0x46D9FF, 0x9FF3E0].map {
        SIMD3(Double(($0 >> 16) & 0xFF), Double(($0 >> 8) & 0xFF), Double($0 & 0xFF))
    }

    static let triangles: [Triangle] = make()

    /// The engine's seeded random numbers (`rand(11)`), so the facets are cut as on the desktop.
    private struct Seeded {
        var seed: Int32
        mutating func next() -> Double {
            seed = seed &+ 0x6D2B79F5
            let s = UInt32(bitPattern: seed)
            var t = (s ^ (s >> 15)) &* (s | 1)
            t = (t &+ ((t ^ (t >> 7)) &* (t | 61))) ^ t
            return Double(t ^ (t >> 14)) / 4_294_967_296
        }
    }

    private static func cross(_ a: SIMD3<Double>, _ b: SIMD3<Double>) -> SIMD3<Double> {
        SIMD3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x)
    }

    private static func normalized(_ v: SIMD3<Double>) -> SIMD3<Double> {
        let length = (v * v).sum().squareRoot()
        return length > 0 ? v / length : v
    }

    private static func make() -> [Triangle] {
        let u = 14
        let c2 = SIMD2<Double>(0.36, 0.27), r2 = 0.79, r1 = 1.0
        let phi = atan2(c2.y, c2.x)
        let d = (c2 * c2).sum().squareRoot()
        let a = (r1 * r1 - r2 * r2 + d * d) / (2 * d)
        let alpha = acos(a / r1)
        let t0 = phi + alpha, t1 = phi - alpha + .pi * 2
        func point(_ t: Double) -> SIMD2<Double> { SIMD2(cos(t), sin(t)) }
        func beta(_ p: SIMD2<Double>) -> Double { atan2(p.y - c2.y, p.x - c2.x) }
        let b0 = beta(point(t0)), b1 = beta(point(t1))
        let facing = atan2(-c2.y, -c2.x)
        func wrap(_ v: Double) -> Double { (v.truncatingRemainder(dividingBy: 2 * .pi) + 2 * .pi).truncatingRemainder(dividingBy: 2 * .pi) }
        var span = wrap(b1 - b0)
        if wrap(facing - b0) > wrap(b1 - b0) { span -= 2 * .pi }
        let rows: [Double] = [0, 0.3, 0.64, 1], front: [Double] = [0, 0.5, 0.38, 0], back: [Double] = [0, -0.24, -0.18, 0]
        var random = Seeded(seed: 11)
        var grid: [[SIMD3<Double>]] = [], grid2: [[SIMD3<Double>]] = []
        for i in 0...u {
            let f = Double(i) / Double(u)
            let o = point(t0 + (t1 - t0) * f)
            let bi = b0 + span * f
            let n = SIMD2(c2.x + r2 * cos(bi), c2.y + r2 * sin(bi))
            let taper = pow(sin(.pi * f), 0.75)
            let jitter = 0.85 + random.next() * 0.3
            let vs = rows.enumerated().map { j, v in j == 0 || j == rows.count - 1 ? v : v + (random.next() - 0.5) * 0.12 }
            grid.append(vs.enumerated().map { j, v in SIMD3(o.x + (n.x - o.x) * v, o.y + (n.y - o.y) * v, front[j] * taper * jitter) })
            grid2.append(vs.enumerated().map { j, v in SIMD3(o.x + (n.x - o.x) * v, o.y + (n.y - o.y) * v, back[j] * taper) })
        }
        let all = grid.flatMap { $0 }
        let xs = all.map(\.x), ys = all.map(\.y)
        let cx = (xs.min()! + xs.max()!) / 2, cy = (ys.min()! + ys.max()!) / 2
        let s = 2 / max(xs.max()! - xs.min()!, ys.max()! - ys.min()!)
        func fix(_ p: SIMD3<Double>) -> SIMD3<Double> { SIMD3((p.x - cx) * s, (p.y - cy) * s, p.z * s) }
        var triangles: [Triangle] = []
        func add(_ g: [[SIMD3<Double>]], flip: Bool) {
            for i in 0..<u {
                for j in 0..<(rows.count - 1) {
                    let A = fix(g[i][j]), B = fix(g[i + 1][j]), C = fix(g[i + 1][j + 1]), D = fix(g[i][j + 1])
                    let quad = (i + j) % 2 == 1 ? [[A, B, C], [A, C, D]] : [[A, B, D], [B, C, D]]
                    for t in quad {
                        if abs(cross(t[1] - t[0], t[2] - t[0]).z) < 1e-5 { continue }
                        triangles.append(Triangle(p: flip ? [t[0], t[2], t[1]] : t, u: (Double(i) + 0.5) / Double(u), j: j, k: random.next() * 2 - 1))
                    }
                }
            }
        }
        add(grid, flip: false)
        add(grid2, flip: true)
        // every triangle faces away from the mesh's middle plane
        for index in triangles.indices {
            let t = triangles[index]
            let n = cross(t.p[1] - t.p[0], t.p[2] - t.p[0])
            let zc = (t.p[0].z + t.p[1].z + t.p[2].z) / 3
            if (zc >= 0 && n.z < 0) || (zc < 0 && n.z > 0) { triangles[index].p = [t.p[0], t.p[2], t.p[1]] }
        }
        return triangles
    }

    private static func color(_ t: Triangle) -> SIMD3<Double> {
        let x = min(0.999, max(0, t.u)) * Double(spectrum.count - 1)
        let k = Int(x)
        let base = spectrum[k] + (spectrum[k + 1] - spectrum[k]) * (x - Double(k))
        // alternate rows lean toward a neighbouring tone, so adjacent facets read as cut glass
        return t.j % 2 == 1 ? base + (spectrum[(k + 2) % spectrum.count] - base) * 0.28 : base
    }

    private static func rotate(_ p: SIMD3<Double>, _ pose: PrismPose) -> SIMD3<Double> {
        var (x, y, z) = (p.x, p.y, p.z)
        var c = cos(pose.roll), s = sin(pose.roll)
        (x, y) = (x * c - y * s, x * s + y * c)
        c = cos(pose.yaw); s = sin(pose.yaw)
        (x, z) = (x * c + z * s, -x * s + z * c)
        c = cos(pose.pitch); s = sin(pose.pitch)
        (y, z) = (y * c - z * s, y * s + z * c)
        return SIMD3(x, y, z)
    }

    /// Draws the moon in perspective: facets back to front, each lit (Lambert, with a specular glint and a white edge where it shines).
    static func draw(in context: inout GraphicsContext, size: CGSize, pose: PrismPose, fill: CGFloat, glow: Bool) {
        let scale = Double(min(size.width, size.height) * fill)
        let cx = Double(size.width) / 2, cy = Double(size.height) / 2, f = 5.2
        let light = normalized(pose.light)
        let half = normalized(light + SIMD3(0, 0, 1))
        var faces: [(points: [CGPoint], z: Double, color: Color, edge: Bool)] = []
        faces.reserveCapacity(triangles.count)
        for t in triangles {
            let p = t.p.map { rotate($0, pose) }
            let n = normalized(cross(p[1] - p[0], p[2] - p[0]))
            if n.z <= 0 { continue }
            let lambert = max(0, (n * light).sum())
            let spec = pow(max(0, (n * half).sum()), 28)
            let k = (0.4 + 0.8 * lambert) * (1 + t.k * 0.09)
            let lit = color(t) * k
            let white = min(1, spec * 0.55)
            let final = lit + (SIMD3<Double>(repeating: 255) - lit) * white
            let points = p.map { v -> CGPoint in
                let q = f / (f - v.z)
                return CGPoint(x: cx + v.x * q * scale, y: cy - v.y * q * scale)
            }
            faces.append((points, (p[0].z + p[1].z + p[2].z) / 3,
                          Color(red: min(255, final.x) / 255, green: min(255, final.y) / 255, blue: min(255, final.z) / 255), spec > 0.35))
        }
        faces.sort { $0.z < $1.z }
        var drawing = context
        if glow { drawing.addFilter(.shadow(color: Color(red: 170 / 255, green: 130 / 255, blue: 1, opacity: 0.45), radius: scale * 0.25)) }
        drawing.drawLayer { layer in
            for face in faces {
                var path = Path()
                path.addLines(face.points)
                path.closeSubpath()
                layer.fill(path, with: .color(face.color))
                layer.stroke(path, with: .color(face.color), lineWidth: max(0.6, scale / 180))
                if face.edge { layer.stroke(path, with: .color(.white.opacity(0.55)), lineWidth: max(0.5, scale / 260)) }
            }
        }
    }
}
