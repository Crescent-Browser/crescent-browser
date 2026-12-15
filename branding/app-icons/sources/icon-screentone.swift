// Source of branding/app-icons/masters/screentone.png: run it, copy master-1024.png to masters/screentone.png, then `node tools/app-icons.mjs sync`.
// "Screentone" (round 2 master): the Crescent moon as a hand-inked manga panel, shaded with dot tone and scratched highlights, with one
// misregistered spot colour, as a self-printed fan book would do it. Writes the full-bleed 1024 master (opaque; no rounded mask, no
// shadow, no panel border) plus the preview check. The moon and the paper inside the old 824-pt tile are drawn as in round 1; the paper
// fibre and the concentration lines simply continue to the edges of the square.
// Original drawing in code; no images, no fonts.
//   swiftc -O icon.swift -o tmp-bin && ./tmp-bin <output folder>
import AppKit
import SwiftUI

let srgb = CGColorSpace(name: CGColorSpace.sRGB)!
func color(_ hex: UInt32, _ a: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255, blue: CGFloat(hex & 0xFF) / 255, alpha: a)
}
struct Rng { var s: UInt64; mutating func next() -> CGFloat { s = s &* 6364136223846793005 &+ 1442695040888963407; return CGFloat(s >> 33) / CGFloat(1 << 31) } }

let paper: UInt32 = 0xF7F3EA, ink: UInt32 = 0x141118, spot: UInt32 = 0xFF4A8B

func circle(_ x: CGFloat, _ y: CGFloat, _ r: CGFloat) -> CGPath { CGPath(ellipseIn: CGRect(x: x - r, y: y - r, width: r * 2, height: r * 2), transform: nil) }
/// Crescent's own shape, as in ios/Tools/render-alternate-icons.swift.
let c1 = CGPoint(x: 488, y: 528), c2 = CGPoint(x: 630, y: 456)
let r1: CGFloat = 330, r2: CGFloat = 292
let moon = circle(c1.x, c1.y, r1).subtracting(circle(c2.x, c2.y, r2))
let moonCentre = CGPoint(x: 457.5, y: 528)

func move(_ p: CGPath, _ dx: CGFloat, _ dy: CGFloat) -> CGPath { var t = CGAffineTransform(translationX: dx, y: dy); return p.copy(using: &t)! }
/// macOS icon tile: 824 pt square with continuous corners on the 1024 canvas.
func tile() -> CGPath { RoundedRectangle(cornerRadius: 185.4, style: .continuous).path(in: CGRect(x: 100, y: 100, width: 824, height: 824)).cgPath }
func fill(_ c: CGContext, _ p: CGPath, _ col: CGColor) { c.addPath(p); c.setFillColor(col); c.fillPath() }
func stroke(_ c: CGContext, _ p: CGPath, _ col: CGColor, _ w: CGFloat) { c.addPath(p); c.setStrokeColor(col); c.setLineWidth(w); c.setMiterLimit(8); c.strokePath() }
func clipped(_ c: CGContext, _ p: CGPath, _ draw: () -> Void) { c.saveGState(); c.addPath(p); c.clip(); draw(); c.restoreGState() }

/// A tapered pen or knife stroke: a thin lens from a to b, widest part at `peak` (0...1).
func taper(_ c: CGContext, _ a: CGPoint, _ b: CGPoint, _ w: CGFloat, _ col: CGColor, peak: CGFloat = 0.4) {
    let d = CGPoint(x: b.x - a.x, y: b.y - a.y), len = max(hypot(d.x, d.y), 0.001)
    let n = CGPoint(x: -d.y / len, y: d.x / len)
    let m = CGPoint(x: a.x + d.x * peak, y: a.y + d.y * peak)
    c.move(to: a); c.addLine(to: CGPoint(x: m.x + n.x * w / 2, y: m.y + n.y * w / 2)); c.addLine(to: b)
    c.addLine(to: CGPoint(x: m.x - n.x * w / 2, y: m.y - n.y * w / 2)); c.closePath()
    c.setFillColor(col); c.fillPath()
}

/// A pen line along an arc whose weight follows the hand: round stamps with a pressure curve.
func penArc(_ c: CGContext, _ o: CGPoint, _ r: CGFloat, from a0: CGFloat, to a1: CGFloat, width: (CGFloat) -> CGFloat) {
    let steps = 1400
    c.setFillColor(color(ink))
    for i in 0...steps {
        let u = CGFloat(i) / CGFloat(steps), a = (a0 + (a1 - a0) * u) * .pi / 180, w = width(u)
        let p = CGPoint(x: o.x + cos(a) * r, y: o.y + sin(a) * r)
        c.fillEllipse(in: CGRect(x: p.x - w / 2, y: p.y - w / 2, width: w, height: w))
    }
}
let deg: CGFloat = 180 / .pi
let hornTop = CGPoint(x: 493.2, y: 198.0), hornLow = CGPoint(x: 757.2, y: 718.8)
func angle(_ p: CGPoint, _ o: CGPoint) -> CGFloat { atan2(p.y - o.y, p.x - o.x) * deg }

/// The inked outline: heavy on the lower left, hair-fine at the horns, each horn finished with a flick of the nib.
func outline(_ c: CGContext, heavy: CGFloat, light: CGFloat, tip: CGFloat, flick: Bool) {
    let outer0 = angle(hornLow, c1), outer1 = angle(hornTop, c1) + 360
    penArc(c, c1, r1, from: outer0, to: outer1) { u in tip + (heavy - tip) * pow(sin(.pi * pow(u, 0.86)), 1.5) }
    let inner0 = angle(hornLow, c2), inner1 = angle(hornTop, c2) + 360
    penArc(c, c2, r2, from: inner0, to: inner1) { u in tip + (light - tip) * pow(sin(.pi * u), 0.9) }
    if flick {
        // the nib leaves the paper along the outer curve, just past each horn
        for (horn, sign) in [(hornTop, CGFloat(1)), (hornLow, CGFloat(-1))] {
            let a = angle(horn, c1) / deg
            let tangent = CGPoint(x: -sin(a) * sign, y: cos(a) * sign)
            let end = CGPoint(x: horn.x + tangent.x * 56, y: horn.y + tangent.y * 56)
            taper(c, CGPoint(x: horn.x - tangent.x * 20, y: horn.y - tangent.y * 20), end, tip + 3, color(ink), peak: 0.22)
        }
    }
}

/// Dot tone on a 45 degree screen: open at the inner edge, closing to solid ink toward the outer lower left.
func tone(_ c: CGContext, pitch: CGFloat) {
    let a = CGFloat.pi / 4
    c.setFillColor(color(ink))
    let span = Int(760 / pitch)
    for i in -span...span {
        for j in -span...span {
            let u = CGFloat(i) * pitch, v = CGFloat(j) * pitch
            let p = CGPoint(x: 488 + u * cos(a) - v * sin(a), y: 528 + u * sin(a) + v * cos(a))
            let toOuter = r1 - hypot(p.x - c1.x, p.y - c1.y), toInner = hypot(p.x - c2.x, p.y - c2.y) - r2
            if toOuter < -pitch || toInner < -pitch { continue }
            let t = max(0, min(1, toInner / max(toInner + toOuter, 1)))
            let k = max(0, min(1, (t - 0.05) / 0.74))
            if k <= 0.015 { continue }
            let rad = pitch * 0.80 * pow(k, 0.60)
            c.fillEllipse(in: CGRect(x: p.x - rad, y: p.y - rad, width: rad * 2, height: rad * 2))
        }
    }
}

func draw(_ c: CGContext, size n: Int) {
    let s = CGFloat(n) / 1024
    c.saveGState(); c.clip(to: CGRect(x: 0, y: 0, width: 1024, height: 1024))
    c.setFillColor(color(paper)); c.fill(CGRect(x: 0, y: 0, width: 1024, height: 1024))
    let (scale, centre): (CGFloat, CGPoint) = n <= 20 ? (1.02, CGPoint(x: 490, y: 500)) : n <= 32 ? (0.96, CGPoint(x: 494, y: 502))
        : n <= 64 ? (0.86, CGPoint(x: 498, y: 506)) : (0.78, CGPoint(x: 500, y: 508))

    if n >= 256 { // fibre in the paper
        var g = Rng(s: 5)
        for _ in 0..<4200 {
            let x = 100 + g.next() * 824, y = 100 + g.next() * 824
            c.setFillColor(g.next() > 0.5 ? color(0x8C7B62, 0.13) : color(0xFFFFFF, 0.55))
            c.fillEllipse(in: CGRect(x: x, y: y, width: 1.2 + g.next() * 4, height: 1.2 + g.next() * 1.6))
        }
    }
    if n >= 256 { // the same fibre, continued into the margin
        var x = Rng(s: 6)
        for _ in 0..<2600 {
            var px = x.next() * 1024, py = x.next() * 1024; let w = 1.2 + x.next() * 4, h = 1.2 + x.next() * 1.6, k = x.next() > 0.5
            if px > 100 && px < 924 && py > 100 && py < 924 { px = x.next() < 0.5 ? px * 0.09 : 1024 - (1024 - px) * 0.09 }
            c.setFillColor(k ? color(0x8C7B62, 0.13) : color(0xFFFFFF, 0.55))
            c.fillEllipse(in: CGRect(x: px, y: py, width: w, height: h))
        }
    }
    // MARK: concentration lines, drawn from the panel edge toward the moon
    if n >= 64 {
        var g = Rng(s: 31)
        let count = n <= 64 ? 46 : 150
        for i in 0..<count {
            let a = (CGFloat(i) + g.next() * 0.8) / CGFloat(count) * 2 * .pi
            let burst = pow(g.next(), 2.2)
            let inner = (n <= 64 ? 420 : 372) + (1 - burst) * 130
            let o = CGPoint(x: 512, y: 512), dir = CGPoint(x: cos(a), y: sin(a))
            let w = (n <= 64 ? 24 : 7) + g.next() * (n <= 64 ? 16 : 15)
            taper(c, CGPoint(x: o.x + dir.x * 660, y: o.y + dir.y * 660), CGPoint(x: o.x + dir.x * inner, y: o.y + dir.y * inner), w, color(ink), peak: 0.03)
            // round 1 clipped each line at the tile edge; here it runs on past the corners of the full-bleed square
            let nrm = CGPoint(x: -dir.y, y: dir.x), hw = w * 0.5 * 0.97
            c.move(to: CGPoint(x: o.x + dir.x * 655 + nrm.x * hw, y: o.y + dir.y * 655 + nrm.y * hw)); c.addLine(to: CGPoint(x: o.x + dir.x * 820 + nrm.x * hw, y: o.y + dir.y * 820 + nrm.y * hw))
            c.addLine(to: CGPoint(x: o.x + dir.x * 820 - nrm.x * hw, y: o.y + dir.y * 820 - nrm.y * hw)); c.addLine(to: CGPoint(x: o.x + dir.x * 655 - nrm.x * hw, y: o.y + dir.y * 655 - nrm.y * hw))
            c.closePath(); c.setFillColor(color(ink)); c.fillPath()
        }
    }

    var t = CGAffineTransform(translationX: centre.x, y: centre.y).scaledBy(x: scale, y: scale).translatedBy(x: -moonCentre.x, y: -moonCentre.y)
    let placed = moon.copy(using: &t)!
    // MARK: the spot colour, printed a little out of register
    let off: (CGFloat, CGFloat) = n <= 20 ? (78, 52) : n <= 32 ? (68, 46) : n <= 64 ? (54, 40) : (44, 34)
    fill(c, move(placed, off.0, off.1), color(spot))

    c.saveGState(); c.concatenate(t)
    // MARK: the moon
    if n <= 20 {
        fill(c, moon, color(ink)); stroke(c, moon, color(ink), 22)
    } else if n <= 32 {
        fill(c, moon, color(ink)); stroke(c, moon, color(ink), 14)
        clipped(c, moon) { // one band of light along the inner edge, one scratch of the knife
            fill(c, moon.subtracting(move(moon, -52, 36)), color(0xA9A3AC))
            stroke(c, circle(c2.x, c2.y, r2), color(ink), 30)
        }
    } else {
        fill(c, moon, color(0xFFFEFA))
        clipped(c, moon) {
            tone(c, pitch: n <= 64 ? 48 : n <= 128 ? 36 : 22)
            // flat black where the light never reaches
            fill(c, moon.subtracting(move(moon, 38, -27)), color(ink))
            if n >= 128 { // highlights scratched into the shade with a tone knife: two quick fans of parallel cuts
                var g = Rng(s: 12)
                for (base, count, reach) in [(CGFloat(163), 11, CGFloat(1.0)), (108, 7, 0.78)] {
                    for k in 0..<count {
                        let u = CGFloat(k) / CGFloat(count - 1)
                        let a = (base + (u - 0.5) * 21 + (g.next() - 0.5) * 1.4) / deg
                        let rr = r1 - 22 - g.next() * 20
                        let start = CGPoint(x: c1.x + cos(a) * rr, y: c1.y + sin(a) * rr)
                        let len = (34 + 112 * sin(.pi * (0.12 + 0.76 * u)) * (0.6 + 0.4 * g.next())) * reach
                        // cut inward from the rim
                        let dir = a + .pi + 0.62
                        taper(c, start, CGPoint(x: start.x + cos(dir) * len, y: start.y + sin(dir) * len), 4.5 + g.next() * 3.5, color(0xFFFEFA), peak: 0.22)
                    }
                }
            }
        }
        if n <= 64 { outline(c, heavy: 38, light: 26, tip: 12, flick: false) }
        else if n <= 128 { outline(c, heavy: 34, light: 19, tip: 7, flick: true) }
        else { outline(c, heavy: 30, light: 15, tip: 4, flick: true) }
    }
    c.restoreGState()

    c.restoreGState()
}

func renderMaster() -> CGImage {
    let n = 1024
    let c = CGContext(data: nil, width: n, height: n, bitsPerComponent: 8, bytesPerRow: 0, space: srgb, bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)!
    c.translateBy(x: 0, y: CGFloat(n)); c.scaleBy(x: 1, y: -1)
    c.setShouldAntialias(true); c.interpolationQuality = .high
    draw(c, size: n)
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
    let shape = tile()
    c.setShadow(offset: CGSize(width: 0, height: -11), blur: 24, color: color(0x000000, 0.34)); fill(c, shape, color(0x808080))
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
