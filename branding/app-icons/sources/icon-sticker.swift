// Source of branding/app-icons/masters/sticker.png: run it, copy master-1024.png to masters/sticker.png, then `node tools/app-icons.mjs sync`.
// Crescent desktop alternate icon "Sticker" (round-2 master): Crescent's moon as a die-cut vinyl laptop sticker
// with a white kiss-cut border, stuck on a brushed space-grey aluminium lid. Original, drawn in code.
//   swiftc -O icon.swift -o <folder>/tmp-bin && <folder>/tmp-bin <folder>
// Writes master-1024.png (1024x1024, opaque, full-bleed) and check-mac-128.png (master in an 824 rounded square on a
// transparent 1024 canvas, then 128 px). Make check-64/32/16 with `sips -Z <n> master-1024.png --out check-<n>.png`.
import AppKit
import ImageIO
import UniformTypeIdentifiers

let srgb = CGColorSpace(name: CGColorSpace.sRGB)!
func color(_ hex: UInt32, _ a: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255, blue: CGFloat(hex & 0xFF) / 255, alpha: a)
}
/// Crescent's own shape: circle (488, 528, r 330) minus circle (630, 456, r 292), y down, from its two exact arcs.
func moon(dx: CGFloat = 0, dy: CGFloat = 0) -> CGPath {
    let a = CGPoint(x: 488 + dx, y: 528 + dy), b = CGPoint(x: 630 + dx, y: 456 + dy), ra: CGFloat = 330, rb: CGFloat = 292
    let ex = b.x - a.x, ey = b.y - a.y, d = hypot(ex, ey), axis = atan2(ey, ex)
    let along = (ra * ra - rb * rb + d * d) / (2 * d)
    let onA = acos(along / ra), onB = acos((along - d) / rb)
    let p = CGMutablePath()
    p.addArc(center: a, radius: ra, startAngle: axis + onA, endAngle: axis - onA + 2 * .pi, clockwise: false)
    p.addArc(center: b, radius: rb, startAngle: axis - onB, endAngle: axis + onB - 2 * .pi, clockwise: true)
    p.closeSubpath()
    return p
}
/// The die-cut outline: the moon grown by `r` with round corners (stroke the outline, then union with the fill).
func dieCut(_ r: CGFloat) -> CGPath {
    let stroked = moon().copy(strokingWithWidth: 2 * r, lineCap: .round, lineJoin: .round, miterLimit: 1)
    let u = CGMutablePath()
    u.addPath(stroked); u.addPath(moon())
    return u   // fill with the nonzero rule: the union
}
func squircle(_ rect: CGRect, _ radius: CGFloat) -> CGPath {
    let p = CGMutablePath(), k = radius * 1.28, c = k * 0.55
    let (l, t, r, b) = (rect.minX, rect.minY, rect.maxX, rect.maxY)
    p.move(to: CGPoint(x: l + k, y: t))
    p.addLine(to: CGPoint(x: r - k, y: t))
    p.addCurve(to: CGPoint(x: r, y: t + k), control1: CGPoint(x: r - k + c * 1.18, y: t), control2: CGPoint(x: r, y: t + k - c * 1.18))
    p.addLine(to: CGPoint(x: r, y: b - k))
    p.addCurve(to: CGPoint(x: r - k, y: b), control1: CGPoint(x: r, y: b - k + c * 1.18), control2: CGPoint(x: r - k + c * 1.18, y: b))
    p.addLine(to: CGPoint(x: l + k, y: b))
    p.addCurve(to: CGPoint(x: l, y: b - k), control1: CGPoint(x: l + k - c * 1.18, y: b), control2: CGPoint(x: l, y: b - k + c * 1.18))
    p.addLine(to: CGPoint(x: l, y: t + k))
    p.addCurve(to: CGPoint(x: l + k, y: t), control1: CGPoint(x: l, y: t + k - c * 1.18), control2: CGPoint(x: l + k - c * 1.18, y: t))
    p.closeSubpath()
    return p
}
func gradient(_ c: CGContext, _ colours: [CGColor], _ from: CGPoint, _ to: CGPoint, _ loc: [CGFloat]? = nil) {
    c.drawLinearGradient(CGGradient(colorsSpace: srgb, colors: colours as CFArray, locations: loc)!, start: from, end: to, options: [.drawsBeforeStartLocation, .drawsAfterEndLocation])
}
struct RNG {
    var s: UInt64
    mutating func next() -> CGFloat { s = s &* 6364136223846793005 &+ 1442695040888963407; return CGFloat(s >> 33) / CGFloat(1 << 31) }
}

func master() -> CGImage {
    let px = 1024
    let c = CGContext(data: nil, width: px, height: px, bitsPerComponent: 8, bytesPerRow: 0, space: srgb, bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)!
    c.translateBy(x: 0, y: CGFloat(px)); c.scaleBy(x: 1, y: -1)
    c.interpolationQuality = .high
    let full = CGRect(x: 0, y: 0, width: 1024, height: 1024)

    // 1. The lid: space-grey anodised aluminium, lit from the upper left, with a broad soft sheen.
    gradient(c, [color(0x696E76), color(0x575C64), color(0x4A4F56)], CGPoint(x: 0, y: 0), CGPoint(x: 1024, y: 1024), [0, 0.5, 1])
    c.saveGState()
    c.clip(to: full)
    gradient(c, [color(0xFFFFFF, 0), color(0xFFFFFF, 0.13), color(0xFFFFFF, 0)], CGPoint(x: 80, y: 760), CGPoint(x: 900, y: 120), [0.25, 0.5, 0.75])
    c.restoreGState()
    // Brushed grain: thousands of fine horizontal strokes, almost straight, in light and dark.
    var rng = RNG(s: 11)
    for _ in 0..<5200 {
        let x = rng.next() * 1300 - 150, y = rng.next() * 1024, len = 60 + rng.next() * 520
        let light = rng.next() > 0.5
        c.setStrokeColor(color(light ? 0xFFFFFF : 0x000000, 0.02 + rng.next() * (light ? 0.07 : 0.06)))
        c.setLineWidth(0.7 + rng.next() * 1.3)
        c.move(to: CGPoint(x: x, y: y)); c.addLine(to: CGPoint(x: x + len, y: y + (rng.next() - 0.5) * 1.5)); c.strokePath()
    }
    // A few light scuffs where the lid has met a bag.
    for _ in 0..<26 {
        let x = rng.next() * 1024, y = rng.next() * 1024, len = 14 + rng.next() * 60, ang = (rng.next() - 0.5) * 0.9 + 0.5
        c.setStrokeColor(color(0xFFFFFF, 0.05 + rng.next() * 0.09)); c.setLineWidth(0.8 + rng.next() * 0.8); c.setLineCap(.round)
        c.move(to: CGPoint(x: x, y: y)); c.addLine(to: CGPoint(x: x + cos(ang) * len, y: y + sin(ang) * len)); c.strokePath()
    }

    // 2. The sticker: contact shadow, then the white die-cut vinyl (the moon grown by 46).
    let cut = dieCut(46)
    c.saveGState()
    c.setShadow(offset: CGSize(width: 4, height: -9), blur: 16, color: color(0x000000, 0.46))
    c.addPath(cut); c.setFillColor(color(0xFFFFFF)); c.fillPath()
    c.restoreGState()
    c.saveGState()
    c.setShadow(offset: CGSize(width: 0, height: 0), blur: 3, color: color(0x000000, 0.35))
    c.addPath(cut); c.setFillColor(color(0xF4F5F7)); c.fillPath()
    c.restoreGState()
    c.saveGState()
    c.addPath(cut); c.clip()
    gradient(c, [color(0xFFFFFF), color(0xE9ECF1)], CGPoint(x: 200, y: 140), CGPoint(x: 800, y: 900))
    c.restoreGState()
    // 3. The print: Crescent's exact moon, a smooth digital-print gradient (no hard shadow or ink lines).
    c.saveGState()
    c.addPath(moon()); c.clip()
    gradient(c, [color(0x2BE6C0), color(0x10BDB0), color(0x0A8F9E)], CGPoint(x: 200, y: 220), CGPoint(x: 720, y: 860), [0, 0.5, 1])
    c.restoreGState()

    // 4. Laminate: a faint diagonal glare across the whole sticker.
    c.saveGState()
    c.addPath(cut); c.clip()
    gradient(c, [color(0xFFFFFF, 0), color(0xFFFFFF, 0.2), color(0xFFFFFF, 0.0), color(0xFFFFFF, 0.08), color(0xFFFFFF, 0)],
             CGPoint(x: 160, y: 200), CGPoint(x: 700, y: 740), [0.22, 0.34, 0.45, 0.52, 0.64])
    c.restoreGState()
    return c.makeImage()!
}

func checkMac(_ m: CGImage, _ px: Int) -> CGImage {
    let c = CGContext(data: nil, width: px, height: px, bitsPerComponent: 8, bytesPerRow: 0, space: srgb, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    let s = CGFloat(px) / 1024
    c.interpolationQuality = .high
    c.translateBy(x: 0, y: CGFloat(px)); c.scaleBy(x: s, y: -s)
    c.saveGState()
    c.addPath(squircle(CGRect(x: 100, y: 100, width: 824, height: 824), 824 * 0.225)); c.clip()
    c.translateBy(x: 0, y: 1024); c.scaleBy(x: 1, y: -1)
    c.draw(m, in: CGRect(x: 100, y: 100, width: 824, height: 824))
    c.restoreGState()
    return c.makeImage()!
}
func write(_ image: CGImage, _ path: String) {
    let d = CGImageDestinationCreateWithURL(URL(fileURLWithPath: path) as CFURL, UTType.png.identifier as CFString, 1, nil)!
    CGImageDestinationAddImage(d, image, nil)
    precondition(CGImageDestinationFinalize(d))
}

let out = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "."
let m = master()
write(m, "\(out)/master-1024.png")
write(checkMac(m, 128), "\(out)/check-mac-128.png")
