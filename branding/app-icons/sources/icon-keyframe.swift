// Source of branding/app-icons/masters/keyframe.png: run it, copy master-1024.png to masters/keyframe.png, then `node tools/app-icons.mjs sync`.
// "Keyframe" (round 2 master): the Crescent moon painted like a hand-made animation cel, laid over a painted night sky.
// Writes the full-bleed 1024 master (opaque, no rounded mask, no shadow) plus the preview checks. The moon and everything inside the old
// 824-pt tile are drawn exactly as in round 1; the painted sky, brush strokes, paper tooth, stars and clouds simply continue to the edges.
// Original drawing in code; no images, no fonts.
//   swiftc -O icon.swift -o tmp-bin && ./tmp-bin <output folder>
import AppKit
import SwiftUI

let srgb = CGColorSpace(name: CGColorSpace.sRGB)!
func color(_ hex: UInt32, _ a: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255, blue: CGFloat(hex & 0xFF) / 255, alpha: a)
}
struct Rng { var s: UInt64; mutating func next() -> CGFloat { s = s &* 6364136223846793005 &+ 1442695040888963407; return CGFloat(s >> 33) / CGFloat(1 << 31) } }

func circle(_ x: CGFloat, _ y: CGFloat, _ r: CGFloat) -> CGPath { CGPath(ellipseIn: CGRect(x: x - r, y: y - r, width: r * 2, height: r * 2), transform: nil) }
/// Crescent's own shape, as in ios/Tools/render-alternate-icons.swift.
let moon = circle(488, 528, 330).subtracting(circle(630, 456, 292))
let moonCentre = CGPoint(x: 457.5, y: 528) // centre of its bounding box

func move(_ p: CGPath, _ dx: CGFloat, _ dy: CGFloat) -> CGPath { var t = CGAffineTransform(translationX: dx, y: dy); return p.copy(using: &t)! }

/// macOS icon tile: 824 pt square with continuous corners on the 1024 canvas.
func tile() -> CGPath { RoundedRectangle(cornerRadius: 185.4, style: .continuous).path(in: CGRect(x: 100, y: 100, width: 824, height: 824)).cgPath }

func linear(_ c: CGContext, _ cols: [CGColor], _ loc: [CGFloat], _ a: CGPoint, _ b: CGPoint) {
    c.drawLinearGradient(CGGradient(colorsSpace: srgb, colors: cols as CFArray, locations: loc)!, start: a, end: b, options: [.drawsBeforeStartLocation, .drawsAfterEndLocation])
}
func radial(_ c: CGContext, _ cols: [CGColor], _ loc: [CGFloat], _ o: CGPoint, _ r: CGFloat) {
    c.drawRadialGradient(CGGradient(colorsSpace: srgb, colors: cols as CFArray, locations: loc)!, startCenter: o, startRadius: 0, endCenter: o, endRadius: r, options: [])
}
func clipped(_ c: CGContext, _ p: CGPath, _ draw: () -> Void) { c.saveGState(); c.addPath(p); c.clip(); draw(); c.restoreGState() }
func fill(_ c: CGContext, _ p: CGPath, _ col: CGColor) { c.addPath(p); c.setFillColor(col); c.fillPath() }
func stroke(_ c: CGContext, _ p: CGPath, _ col: CGColor, _ w: CGFloat) { c.addPath(p); c.setStrokeColor(col); c.setLineWidth(w); c.setLineJoin(.miter); c.setMiterLimit(6); c.strokePath() }

/// A painted cumulus bank: overlapping puffs, a lit upper-left rim and a darker belly, like poster-colour background clouds.
func cloud(_ c: CGContext, _ s: CGFloat, _ puffs: [(CGFloat, CGFloat, CGFloat)], body: UInt32, lit: UInt32, belly: UInt32, detail: Bool, seed: UInt64) {
    var path: CGPath = circle(puffs[0].0, puffs[0].1, puffs[0].2)
    for p in puffs.dropFirst() { path = path.union(circle(p.0, p.1, p.2)) }
    c.saveGState()
    c.setShadow(offset: .zero, blur: 14 * s, color: color(lit, 0.45))
    fill(c, path, color(lit))
    c.restoreGState()
    clipped(c, path) {
        // the mass sits a little down and right of the rim, with a soft brush edge
        c.saveGState(); c.setShadow(offset: .zero, blur: 22 * s, color: color(body))
        fill(c, move(path, 12, 18), color(body)); c.restoreGState()
        for p in puffs {
            c.saveGState()
            radial(c, [color(lit, 0.55), color(lit, 0)], [0, 1], CGPoint(x: p.0 - p.2 * 0.35, y: p.1 - p.2 * 0.55), p.2 * 0.95)
            c.restoreGState()
        }
        linear(c, [color(belly, 0), color(belly, 0.95)], [0, 1], CGPoint(x: 0, y: puffs.map { $0.1 - $0.2 * 0.2 }.min()! + 40), CGPoint(x: 0, y: 930))
    }
    if detail { // dry-brush dabs along the lit rims
        var g = Rng(s: seed)
        for p in puffs {
            for _ in 0..<26 {
                let a = -CGFloat.pi * (0.35 + 0.6 * g.next()) , rr = p.2 * (0.9 + 0.14 * g.next())
                let q = CGPoint(x: p.0 + cos(a) * rr, y: p.1 + sin(a) * rr)
                c.saveGState(); c.translateBy(x: q.x, y: q.y); c.rotate(by: a + .pi / 2 + (g.next() - 0.5) * 0.5)
                c.setFillColor(color(lit, 0.18 + 0.25 * g.next()))
                c.fillEllipse(in: CGRect(x: -14, y: -3, width: 20 + 14 * g.next(), height: 3 + 4 * g.next()))
                c.restoreGState()
            }
        }
    }
}

func draw(_ c: CGContext, size n: Int) {
    let s = CGFloat(n) / 1024
    // full-bleed: no tile mask and no tile shadow
    c.saveGState(); c.clip(to: CGRect(x: 0, y: 0, width: 1024, height: 1024))
    // MARK: painted background
    linear(c, [color(0x0B1140), color(0x172C6E), color(0x2C5896), color(0x4E86AE)], [0, 0.42, 0.74, 1], CGPoint(x: 512, y: 100), CGPoint(x: 512, y: 924))
    let (scale, centre): (CGFloat, CGPoint) = n <= 20 ? (1.04, CGPoint(x: 508, y: 510)) : n <= 32 ? (0.97, CGPoint(x: 508, y: 488))
        : n <= 64 ? (0.88, CGPoint(x: 508, y: 488)) : (0.80, CGPoint(x: 505, y: 470))
    radial(c, [color(0xBFD6FF, 0.30), color(0x8FB0FF, 0.10), color(0x8FB0FF, 0)], [0, 0.55, 1], CGPoint(x: centre.x - 40, y: centre.y), 440)
    if n >= 128 {
        var x = Rng(s: 8) // the same brush strokes, continued into the margin
        for _ in 0..<110 {
            let w = 70 + x.next() * 230, h = 5 + x.next() * 15
            var px = x.next() * 1024, py = x.next() * 1024
            if px > 100 && px < 924 && py > 100 && py < 924 { px = x.next() < 0.5 ? px * 0.09 : 1024 - (1024 - px) * 0.09 }
            c.setFillColor(x.next() > 0.5 ? color(0x9DBBEF, 0.020 + 0.030 * x.next()) : color(0x050A2A, 0.040 + 0.045 * x.next()))
            c.fillEllipse(in: CGRect(x: px - w / 2, y: py - h / 2, width: w, height: h))
        }
        var g = Rng(s: 7)
        for _ in 0..<150 { // horizontal brush strokes in the sky
            let w = 70 + g.next() * 230, h = 5 + g.next() * 15
            let x = 60 + g.next() * 860, y = 90 + g.next() * 700
            c.setFillColor(g.next() > 0.5 ? color(0x9DBBEF, 0.020 + 0.030 * g.next()) : color(0x050A2A, 0.040 + 0.045 * g.next()))
            c.fillEllipse(in: CGRect(x: x - w / 2, y: y - h / 2, width: w, height: h))
        }
    }
    if n >= 64 {
        let stars: [(CGFloat, CGFloat, CGFloat)] = [(196, 214, 5), (282, 160, 3), (386, 190, 4), (642, 168, 7), (736, 232, 3.5), (836, 196, 4), (808, 330, 5.5), (706, 404, 3), (866, 462, 3.5), (622, 300, 3), (150, 372, 3.5), (780, 560, 4), (566, 142, 3), (876, 610, 3), (690, 520, 2.5)]
        let margin: [(CGFloat, CGFloat, CGFloat)] = [(46, 120, 4), (118, 52, 3), (232, 70, 3.5), (470, 52, 3), (560, 40, 2.5), (702, 74, 4), (930, 90, 4), (980, 262, 3), (968, 420, 3.5), (52, 520, 3), (40, 270, 3), (990, 700, 3), (36, 700, 3)]
        for (i, st) in (stars + margin).enumerated() {
            let r = n <= 64 ? st.2 * 1.8 : st.2
            c.saveGState(); c.setShadow(offset: .zero, blur: 10 * s, color: color(0xCFE2FF, 0.9))
            c.setFillColor(color(i % 4 == 0 ? 0xFFF1CF : 0xE4EEFF, 0.92)); c.fillEllipse(in: CGRect(x: st.0 - r, y: st.1 - r, width: r * 2, height: r * 2))
            c.restoreGState()
        }
    }
    // MARK: cloud banks
    if n >= 32 {
        c.saveGState(); if n == 32 { c.translateBy(x: 0, y: 40) }
        cloud(c, s, [(760, 820, 92), (850, 778, 104), (935, 830, 90), (672, 872, 80), (600, 915, 70), (800, 905, 120)],
              body: 0x35609E, lit: 0x84AFD6, belly: 0x1E3C76, detail: n >= 256, seed: 11)
        cloud(c, s, [(120, 868, 96), (210, 892, 90), (310, 935, 96), (430, 962, 86), (560, 966, 90), (700, 968, 100), (860, 940, 110), (60, 940, 100)],
              body: 0x5A8CBC, lit: 0xBFDDEB, belly: 0x2A5089, detail: n >= 256, seed: 23)
        c.restoreGState()
        // one more bank along the bottom edge, drawn only below the old tile line so the round-1 picture is untouched
        clipped(c, CGPath(rect: CGRect(x: 0, y: 924, width: 1024, height: 100), transform: nil)) {
            cloud(c, s, [(70, 1010, 70), (190, 1030, 84), (330, 1018, 76), (470, 1040, 90), (610, 1022, 78), (760, 1036, 88), (900, 1020, 80), (1000, 1040, 70)],
                  body: 0x3A6AA8, lit: 0x8FB9DA, belly: 0x2A5089, detail: n >= 256, seed: 41)
        }
    }
    if n >= 256 { // paper tooth of the background board
        var x = Rng(s: 98) // continued into the margin
        for _ in 0..<2600 {
            var px = x.next() * 1024, py = x.next() * 1024; let r = 0.8 + x.next() * 1.7
            if px > 100 && px < 924 && py > 100 && py < 924 { px = x.next() < 0.5 ? px * 0.09 : 1024 - (1024 - px) * 0.09 }
            c.setFillColor(x.next() > 0.5 ? color(0xFFFFFF, 0.075) : color(0x020620, 0.12))
            c.fillEllipse(in: CGRect(x: px, y: py, width: r * 2, height: r * 2))
        }
        var g = Rng(s: 99)
        for _ in 0..<5200 {
            let x = 100 + g.next() * 824, y = 100 + g.next() * 824, r = 0.8 + g.next() * 1.7
            c.setFillColor(g.next() > 0.5 ? color(0xFFFFFF, 0.075) : color(0x020620, 0.12))
            c.fillEllipse(in: CGRect(x: x, y: y, width: r * 2, height: r * 2))
        }
    }

    // MARK: the clear sheet
    let sheet: CGPath = {
        var t = CGAffineTransform(translationX: 512, y: 520).rotated(by: -0.055).translatedBy(x: -512, y: -520)
        return CGPath(roundedRect: CGRect(x: 166, y: 160, width: 692, height: 732), cornerWidth: 12, cornerHeight: 12, transform: &t)
    }()
    if n >= 64 {
        c.saveGState(); c.setShadow(offset: CGSize(width: 8 * s, height: -12 * s), blur: 20 * s, color: color(0x02051C, 0.45))
        c.beginTransparencyLayer(auxiliaryInfo: nil)
        fill(c, sheet, color(0xDCEBFF, 0.075))
        c.endTransparencyLayer(); c.restoreGState()
        clipped(c, sheet) { // glare across the film
            c.setFillColor(color(0xFFFFFF, 0.085))
            c.move(to: CGPoint(x: 560, y: 80)); c.addLine(to: CGPoint(x: 770, y: 80)); c.addLine(to: CGPoint(x: 330, y: 980)); c.addLine(to: CGPoint(x: 120, y: 980)); c.fillPath()
            c.setFillColor(color(0xFFFFFF, 0.10))
            c.move(to: CGPoint(x: 800, y: 80)); c.addLine(to: CGPoint(x: 836, y: 80)); c.addLine(to: CGPoint(x: 396, y: 980)); c.addLine(to: CGPoint(x: 360, y: 980)); c.fillPath()
        }
        stroke(c, sheet, color(0xE8F2FF, n <= 64 ? 0.55 : 0.50), n <= 64 ? 12 : 4)
    }
    if n >= 128 { // peg holes: one round, two slots, so every sheet registers
        c.saveGState(); c.translateBy(x: 512, y: 520); c.rotate(by: -0.055); c.translateBy(x: -512, y: -520)
        let holes = [CGPath(ellipseIn: CGRect(x: 495, y: 828, width: 34, height: 34), transform: nil),
                     CGPath(roundedRect: CGRect(x: 322, y: 835, width: 78, height: 21), cornerWidth: 5, cornerHeight: 5, transform: nil),
                     CGPath(roundedRect: CGRect(x: 624, y: 835, width: 78, height: 21), cornerWidth: 5, cornerHeight: 5, transform: nil)]
        for h in holes {
            fill(c, h, color(0x081338, 0.78))
            stroke(c, h, color(0xF2F8FF, 0.95), 4.5)
        }
        c.restoreGState()
    }

    // MARK: the moon, painted flat on the back of the film
    var t = CGAffineTransform(translationX: centre.x, y: centre.y).scaledBy(x: scale, y: scale).translatedBy(x: -moonCentre.x, y: -moonCentre.y)
    let m = moon.copy(using: &t)!
    let k = scale
    c.saveGState()
    if n >= 32 { c.setShadow(offset: CGSize(width: 22 * s, height: -30 * s), blur: 26 * s, color: color(0x040827, 0.58)) }
    fill(c, m, color(0xFFEDB4))
    c.restoreGState()
    if n <= 20 { stroke(c, m, color(0xFFE3A6), 24) } // keep both horns at tab size
    let shadowCut = move(m, 60 * k, -46 * k)
    let lightCut = move(m, -19 * k, 14 * k)
    clipped(c, m) {
        fill(c, m.subtracting(shadowCut), color(n <= 32 ? 0xF59D66 : 0xF5AE79))
        if n >= 64 { fill(c, m.subtracting(move(m, 23 * k, -18 * k)), color(0xD9787F)) }
        if n >= 64 { fill(c, m.subtracting(lightCut), color(0xFFFCEB)) }
        if n >= 128 { // colour trace: the coloured lines that bound each paint area
            stroke(c, shadowCut, color(0xD4503C), 5)
            stroke(c, move(m, 23 * k, -18 * k), color(0x8F3F68), 4)
            stroke(c, lightCut, color(0x4A9FDB), 4.5)
        }
    }
    // the trace line, heavier toward the lower left as an inker's hand presses
    let ink = color(0x2A1538)
    if n >= 128 {
        fill(c, m.subtracting(move(m, 9 * k, -8 * k)), ink)
        stroke(c, m, ink, 9)
    } else if n >= 64 { stroke(c, m, ink, 16) } else if n >= 32 { stroke(c, m, ink, 22) }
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
