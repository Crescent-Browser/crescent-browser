// Source of branding/app-icons/masters/daybreak.png: run it, copy master-1024.png to masters/daybreak.png, then `node tools/app-icons.mjs sync`.
// "Daybreak" (round 2 master): the faceted Crescent moon in dawn colours (cream-gold at the horizon, coral, rose, dusk rose at the top)
// over a black sky, with first light running along its lower edge and a low horizon glow under it. Writes the full-bleed 1024 master
// (opaque, no rounded mask, no shadow) plus the preview check. Original drawing in code; no images, no fonts.
//   swiftc -O icon.swift -o tmp-bin && ./tmp-bin <output folder>
import AppKit
import SwiftUI

let srgb = CGColorSpace(name: CGColorSpace.sRGB)!
func color(_ hex: UInt32, _ a: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255, blue: CGFloat(hex & 0xFF) / 255, alpha: a)
}
struct Rng { var s: UInt64; mutating func next() -> CGFloat { s = s &* 6364136223846793005 &+ 1442695040888963407; return CGFloat(s >> 33) / CGFloat(1 << 31) } }

/// The edge colour of the whole master (and the Android adaptive background colour).
let sky: UInt32 = 0x060405

func circle(_ x: CGFloat, _ y: CGFloat, _ r: CGFloat) -> CGPath { CGPath(ellipseIn: CGRect(x: x - r, y: y - r, width: r * 2, height: r * 2), transform: nil) }
/// Crescent's own shape: circle (488, 528, r 330) minus circle (630, 456, r 292), y down.
let O = CGPoint(x: 488, y: 528), R: CGFloat = 330, I = CGPoint(x: 630, y: 456), r: CGFloat = 292
let moon = circle(O.x, O.y, R).subtracting(circle(I.x, I.y, r))
let hornTop = CGPoint(x: 493.2, y: 198.0), hornLow = CGPoint(x: 757.2, y: 718.8)
func ang(_ p: CGPoint, _ o: CGPoint) -> CGFloat { atan2(p.y - o.y, p.x - o.x) * 180 / .pi }

func lerp(_ a: CGFloat, _ b: CGFloat, _ t: CGFloat) -> CGFloat { a + (b - a) * t }
func rgb(_ hex: UInt32) -> (CGFloat, CGFloat, CGFloat) { (CGFloat((hex >> 16) & 0xFF) / 255, CGFloat((hex >> 8) & 0xFF) / 255, CGFloat(hex & 0xFF) / 255) }
/// Dawn ramp, from the dark top of the moon (0) down to the horizon (1).
let ramp: [(CGFloat, UInt32)] = [(0.0, 0xA9446F), (0.30, 0xDE5C78), (0.58, 0xFF8C5A), (0.80, 0xFFC274), (1.0, 0xFFF1C9)]
func dawn(_ t: CGFloat) -> (CGFloat, CGFloat, CGFloat) {
    let t = max(0, min(1, t))
    for i in 1..<ramp.count where t <= ramp[i].0 {
        let a = ramp[i - 1], b = ramp[i], u = (t - a.0) / (b.0 - a.0), ca = rgb(a.1), cb = rgb(b.1)
        return (lerp(ca.0, cb.0, u), lerp(ca.1, cb.1, u), lerp(ca.2, cb.2, u))
    }
    return rgb(ramp.last!.1)
}

func radial(_ c: CGContext, _ cols: [CGColor], _ loc: [CGFloat], _ o: CGPoint, _ rad: CGFloat) {
    c.drawRadialGradient(CGGradient(colorsSpace: srgb, colors: cols as CFArray, locations: loc)!, startCenter: o, startRadius: 0, endCenter: o, endRadius: rad, options: [])
}
func linear(_ c: CGContext, _ cols: [CGColor], _ loc: [CGFloat], _ a: CGPoint, _ b: CGPoint) {
    c.drawLinearGradient(CGGradient(colorsSpace: srgb, colors: cols as CFArray, locations: loc)!, start: a, end: b, options: [.drawsBeforeStartLocation, .drawsAfterEndLocation])
}

let horizonY: CGFloat = 912

func draw(_ c: CGContext) {
    // MARK: black sky
    c.setFillColor(color(sky)); c.fill(CGRect(x: 0, y: 0, width: 1024, height: 1024))

    // a few stars still out in the dark top, fading as the light comes up
    var g = Rng(s: 21)
    for (x, y, rr) in [(CGFloat(140), CGFloat(140), CGFloat(3.4)), (250, 84, 2.6), (672, 96, 3.0), (806, 188, 3.6), (918, 120, 2.6), (880, 332, 2.4), (84, 330, 2.4), (606, 58, 2.2)] {
        let a = 0.45 + 0.3 * g.next()
        c.saveGState(); c.setShadow(offset: .zero, blur: 8, color: color(0xFFE6D0, 0.7))
        c.setFillColor(color(0xFFEBDD, a)); c.fillEllipse(in: CGRect(x: x - rr, y: y - rr, width: rr * 2, height: rr * 2)); c.restoreGState()
    }

    // MARK: the low horizon glow: a wide ellipse of dawn light that sits on the horizon line and dies out before the edges of the square
    c.saveGState()
    c.clip(to: CGRect(x: 0, y: 0, width: 1024, height: horizonY))
    c.translateBy(x: 512, y: horizonY); c.scaleBy(x: 1, y: 0.66)
    radial(c, [color(0xFF8040, 1.0), color(0xE9504A, 0.66), color(0x9A3058, 0.34), color(0x3E1436, 0.12), color(0x2A0E2C, 0)], [0, 0.26, 0.54, 0.8, 1], .zero, 505)
    c.restoreGState()
    // the horizon line itself: a hairline of light, brightest in the middle
    c.saveGState()
    c.clip(to: CGRect(x: 90, y: horizonY - 1.5, width: 844, height: 3))
    linear(c, [color(0xFFC98A, 0), color(0xFFD9A0, 0.95), color(0xFFC98A, 0)], [0, 0.5, 1], CGPoint(x: 90, y: 0), CGPoint(x: 934, y: 0))
    c.restoreGState()
    // ground: black below the line
    c.setFillColor(color(sky)); c.fill(CGRect(x: 0, y: horizonY + 1.5, width: 1024, height: 1024 - horizonY))
    // faint bloom under the line so it reads as light on a surface
    c.saveGState(); c.clip(to: CGRect(x: 0, y: horizonY + 1.5, width: 1024, height: 70))
    c.translateBy(x: 512, y: horizonY); c.scaleBy(x: 1, y: 0.10)
    radial(c, [color(0xFF8A4A, 0.30), color(0xFF8A4A, 0)], [0, 1], .zero, 430)
    c.restoreGState()

    // MARK: the faceted moon
    let a0 = ang(hornLow, O), a1 = ang(hornTop, O) + 360      // outer arc, through the left
    let b0 = ang(hornLow, I), b1 = ang(hornTop, I) + 360      // inner arc, through the left
    let steps = 15
    var us: [CGFloat] = [0]
    var h = Rng(s: 5)
    for i in 1..<steps { us.append((CGFloat(i) + (h.next() - 0.5) * 0.42) / CGFloat(steps)) }
    us.append(1)
    func pt(_ o: CGPoint, _ rad: CGFloat, _ deg: CGFloat) -> CGPoint { CGPoint(x: o.x + cos(deg * .pi / 180) * rad, y: o.y + sin(deg * .pi / 180) * rad) }
    // each section is one segment of the arc; the ridge runs between the two edges, so every section is two rows of two triangles
    var outerP: [CGPoint] = [], innerP: [CGPoint] = [], ridgeP: [CGPoint] = []
    // vertices sit a little outside their circles so each facet edge runs tangent to the true edge instead of cutting inside it
    let half = (a1 - a0) / CGFloat(steps) / 2 * .pi / 180, halfI = (b1 - b0) / CGFloat(steps) / 2 * .pi / 180
    for (i, u) in us.enumerated() {
        let po = i == 0 ? hornLow : i == us.count - 1 ? hornTop : pt(O, R / cos(half), lerp(a0, a1, u))
        let pi = i == 0 ? hornLow : i == us.count - 1 ? hornTop : pt(I, r / cos(halfI), lerp(b0, b1, u))
        let k: CGFloat = (i == 0 || i == us.count - 1) ? 0.5 : 0.5 + (h.next() - 0.5) * 0.10
        outerP.append(po); innerP.append(pi); ridgeP.append(CGPoint(x: lerp(po.x, pi.x, k), y: lerp(po.y, pi.y, k)))
    }
    struct Facet { var pts: [CGPoint]; var row: Int; var odd: Bool }
    var facets: [Facet] = []
    for i in 0..<(us.count - 1) {
        let o0 = outerP[i], o1 = outerP[i + 1], m0 = ridgeP[i], m1 = ridgeP[i + 1], n0 = innerP[i], n1 = innerP[i + 1]
        let flip = i % 2 == 0
        // outer row (faces the lower left, toward the light) and inner row (faces up and right, away from it)
        if flip { facets.append(Facet(pts: [o0, o1, m0], row: 0, odd: false)); facets.append(Facet(pts: [o1, m1, m0], row: 0, odd: true)) }
        else { facets.append(Facet(pts: [o0, m1, m0], row: 0, odd: false)); facets.append(Facet(pts: [o0, o1, m1], row: 0, odd: true)) }
        if flip { facets.append(Facet(pts: [m0, m1, n0], row: 1, odd: false)); facets.append(Facet(pts: [m1, n1, n0], row: 1, odd: true)) }
        else { facets.append(Facet(pts: [m0, n1, n0], row: 1, odd: false)); facets.append(Facet(pts: [m0, m1, n1], row: 1, odd: true)) }
    }
    var jit = Rng(s: 77)
    for f in facets {
        let cx = (f.pts[0].x + f.pts[1].x + f.pts[2].x) / 3, cy = (f.pts[0].y + f.pts[1].y + f.pts[2].y) / 3
        // the light comes from the horizon, so height sets the hue and brightness; the inner row turns away from it
        let t = (cy - 198) / (860 - 198)
        var col = dawn(t)
        var shade: CGFloat = f.row == 0 ? 1.0 : 0.80
        shade *= f.odd ? 0.93 : 1.0
        shade *= 0.93 + 0.14 * jit.next()
        col = (min(1, col.0 * shade), min(1, col.1 * shade), min(1, col.2 * shade * (f.row == 0 ? 1 : 0.96)))
        let fill = CGColor(srgbRed: col.0, green: col.1, blue: col.2, alpha: 1)
        c.setFillColor(fill); c.setStrokeColor(fill); c.setLineWidth(1.4); c.setLineJoin(.round)
        c.move(to: f.pts[0]); c.addLine(to: f.pts[1]); c.addLine(to: f.pts[2]); c.closePath(); c.drawPath(using: .fillStroke)
    }
    // a faint light edge on a few facets, as the Prism family has
    c.setLineWidth(1.6)
    for (n, f) in facets.enumerated() where n % 3 == 0 {
        c.setStrokeColor(color(0xFFFFFF, 0.14)); c.move(to: f.pts[0]); c.addLine(to: f.pts[1]); c.strokePath()
    }

    // MARK: first light along the lower edge
    let meshPath = CGMutablePath()
    meshPath.move(to: outerP[0])
    for p in outerP.dropFirst() { meshPath.addLine(to: p) }
    for p in innerP.reversed() { meshPath.addLine(to: p) }
    meshPath.closeSubpath()
    // sun-side wash: the glow warms the underside of the whole moon
    c.saveGState(); c.addPath(meshPath); c.clip()
    radial(c, [color(0xFFD9A0, 0.42), color(0xFFB070, 0.14), color(0xFF9A5A, 0)], [0, 0.5, 1], CGPoint(x: 560, y: 905), 330)
    // a thin bright rim along the outer edge, strongest at the lower horn and fading up the left side
    for i in 0..<(outerP.count - 1) {
        let u = (us[i] + us[i + 1]) / 2
        let strength = pow(max(0, 1 - u * 1.35), 1.2)       // 1 at the lower horn, 0 by about three quarters of the way round
        if strength < 0.02 { continue }
        c.move(to: outerP[i]); c.addLine(to: outerP[i + 1]); c.setLineWidth(11); c.setLineCap(.butt)
        c.setStrokeColor(color(0xFFF4DC, 0.18 + 0.80 * strength)); c.strokePath()
    }
    c.restoreGState()
    // the first spark of the sun on the lower horn
    c.saveGState()
    radial(c, [color(0xFFF6E0, 0.95), color(0xFFD08A, 0.38), color(0xFF9A5A, 0.10), color(0xFF9A5A, 0)], [0, 0.22, 0.6, 1], CGPoint(x: 750, y: 722), 66)
    c.restoreGState()
}

func renderMaster() -> CGImage {
    let n = 1024
    let c = CGContext(data: nil, width: n, height: n, bitsPerComponent: 8, bytesPerRow: 0, space: srgb, bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)!
    c.translateBy(x: 0, y: CGFloat(n)); c.scaleBy(x: 1, y: -1)
    c.setShouldAntialias(true); c.interpolationQuality = .high
    draw(c)
    return c.makeImage()!
}
func savePNG(_ image: CGImage, _ path: String) {
    let d = CGImageDestinationCreateWithURL(URL(fileURLWithPath: path) as CFURL, "public.png" as CFString, 1, nil)!
    CGImageDestinationAddImage(d, image, nil); CGImageDestinationFinalize(d)
}
/// Preview only (not shipped): the master inside a macOS-style 824-pt rounded tile with a soft shadow, scaled to 128 px.
func macCheck(_ master: CGImage) -> CGImage {
    let n = 1024
    let c = CGContext(data: nil, width: n, height: n, bitsPerComponent: 8, bytesPerRow: 0, space: srgb, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    let shape = RoundedRectangle(cornerRadius: 185.4, style: .continuous).path(in: CGRect(x: 100, y: 100, width: 824, height: 824)).cgPath
    c.setShadow(offset: CGSize(width: 0, height: -11), blur: 24, color: color(0x000000, 0.34)); c.addPath(shape); c.setFillColor(color(0x808080)); c.fillPath()
    c.setShadow(offset: .zero, blur: 0, color: nil)
    c.saveGState(); c.addPath(shape); c.clip(); c.draw(master, in: CGRect(x: 100, y: 100, width: 824, height: 824)); c.restoreGState()
    let small = CGContext(data: nil, width: 128, height: 128, bitsPerComponent: 8, bytesPerRow: 0, space: srgb, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    small.interpolationQuality = .high; small.draw(c.makeImage()!, in: CGRect(x: 0, y: 0, width: 128, height: 128))
    return small.makeImage()!
}

let out = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "."
let master = renderMaster()
savePNG(master, "\(out)/master-1024.png")
savePNG(macCheck(master), "\(out)/check-mac-128.png")
