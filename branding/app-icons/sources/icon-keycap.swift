// Source of branding/app-icons/masters/keycap.png: run it, copy master-1024.png to masters/keycap.png, then `node tools/app-icons.mjs sync`.
// Crescent desktop alternate icon "Keycap", round-2 full-bleed master.
// Crescent's moon as a sculpted two-shot keycap with a homing bar, on a bone case that now fills the whole square.
// Original, drawn in code. The moon, cap, bar and light are identical to round 1; only the case changed
// (no rounded-square mask, no margin, no drop shadow, opaque).
//   swiftc -O icon.swift -o <folder>/tmp-bin && <folder>/tmp-bin <folder>
// Writes master-1024.png (1024x1024, opaque) and check-mac-128.png (master in an 824 rounded square on a transparent
// 1024 canvas, then 128 px). Make check-64/32/16 with `sips -Z <n> master-1024.png --out check-<n>.png`.
import AppKit
import ImageIO
import UniformTypeIdentifiers

let srgb = CGColorSpace(name: CGColorSpace.sRGB)!
func color(_ hex: UInt32, _ a: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255, blue: CGFloat(hex & 0xFF) / 255, alpha: a)
}
func mix(_ a: UInt32, _ b: UInt32, _ t: CGFloat) -> CGColor {
    func ch(_ s: UInt32) -> CGFloat { let x = CGFloat((a >> s) & 0xFF), y = CGFloat((b >> s) & 0xFF); return (x + (y - x) * t) / 255 }
    return CGColor(srgbRed: ch(16), green: ch(8), blue: ch(0), alpha: 1)
}
/// Crescent's own shape, eroded by e (e = 0 is the exact silhouette), lifted by `lift`.
/// Built from its two exact arcs (no path boolean), so stacked slices stay smooth at the horns.
func moon(_ e: CGFloat = 0, lift: CGFloat = 0) -> CGPath {
    let a = CGPoint(x: 488, y: 528 - lift), b = CGPoint(x: 630, y: 456 - lift), ra = 330 - e, rb = 292 + e
    let dx = b.x - a.x, dy = b.y - a.y, d = hypot(dx, dy), axis = atan2(dy, dx)
    let along = (ra * ra - rb * rb + d * d) / (2 * d)
    let onA = acos(along / ra), onB = acos((along - d) / rb)
    let p = CGMutablePath()
    // y points down: the long way round the outer circle, then back along the inner one.
    p.addArc(center: a, radius: ra, startAngle: axis + onA, endAngle: axis - onA + 2 * .pi, clockwise: false)
    p.addArc(center: b, radius: rb, startAngle: axis - onB, endAngle: axis + onB - 2 * .pi, clockwise: true)
    p.closeSubpath()
    return p
}
/// The macOS rounded square (continuous corners), used only for the check render.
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
func gradient(_ c: CGContext, _ path: CGPath, _ colours: [CGColor], _ from: CGPoint, _ to: CGPoint, _ loc: [CGFloat]? = nil) {
    c.saveGState(); c.addPath(path); c.clip()
    c.drawLinearGradient(CGGradient(colorsSpace: srgb, colors: colours as CFArray, locations: loc)!, start: from, end: to, options: [.drawsBeforeStartLocation, .drawsAfterEndLocation])
    c.restoreGState()
}
/// Fine matte grain, like PBT plastic.
func grain(_ c: CGContext, _ path: CGPath, count: Int, seed: UInt64, alpha: CGFloat) {
    var s = seed
    func next() -> CGFloat { s = s &* 6364136223846793005 &+ 1442695040888963407; return CGFloat(s >> 33) / CGFloat(1 << 31) }
    c.saveGState(); c.addPath(path); c.clip()
    let box = path.boundingBox
    for _ in 0..<count {
        let x = box.minX + next() * box.width, y = box.minY + next() * box.height
        c.setFillColor(color(next() > 0.5 ? 0xFFFFFF : 0x000000, alpha * next()))
        c.fillEllipse(in: CGRect(x: x, y: y, width: 3.2, height: 3.2))
    }
    c.restoreGState()
}

/// The opaque, full-bleed 1024 master (no alpha channel).
func master() -> CGImage {
    let px = 1024
    let c = CGContext(data: nil, width: px, height: px, bitsPerComponent: 8, bytesPerRow: 0, space: srgb, bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)!
    let s: CGFloat = 1
    c.translateBy(x: 0, y: CGFloat(px)); c.scaleBy(x: s, y: -s)
    c.interpolationQuality = .high
    let depth: CGFloat = 62, erode: CGFloat = 17

    // Case: bone ABS lit from the upper left, filling the whole square. Same light and grain density as round 1.
    let plate = CGPath(rect: CGRect(x: 0, y: 0, width: 1024, height: 1024), transform: nil)
    c.addPath(plate); c.setFillColor(color(0xE4DDCE)); c.fillPath()
    gradient(c, plate, [color(0xF6F2E9), color(0xE7E0D1), color(0xD3CAB7)], CGPoint(x: 200, y: 100), CGPoint(x: 780, y: 940), [0, 0.5, 1])
    grain(c, plate, count: 23000, seed: 7, alpha: 0.10)

    // The moon keycap: footprint is the exact moon; the top face is eroded and lifted, giving the taper of a keycap skirt.
    c.saveGState()
    c.translateBy(x: 512, y: 512); c.scaleBy(x: 0.915, y: 0.915); c.translateBy(x: -458, y: -506)
    // Recess in the case under the cap, then the cap's cast shadow.
    c.saveGState()
    c.setShadow(offset: CGSize(width: 30 * s, height: -46 * s), blur: 48 * s, color: color(0x24201A, 0.46))
    c.addPath(moon()); c.setFillColor(color(0x15246E)); c.fillPath()
    c.restoreGState()
    // Skirt: stacked slices from the base to the top.
    let steps = max(24, Int(depth * s * 6) + 8)
    for i in 0...steps {
        let t = CGFloat(i) / CGFloat(steps)
        gradient(c, moon(erode * t, lift: depth * t), [mix(0x2A44C0, 0x3A5AE4, t), mix(0x14226C, 0x22389E, t)], CGPoint(x: 160, y: 250), CGPoint(x: 600, y: 860))
    }
    // Top face, dished: darker toward the upper left, brighter where the light pools lower right.
    let top = moon(erode, lift: depth)
    gradient(c, top, [color(0x3151E4), color(0x4466FA), color(0x6C8BFF)], CGPoint(x: 230, y: 220), CGPoint(x: 560, y: 820), [0, 0.55, 1])
    grain(c, top, count: 9000, seed: 23, alpha: 0.13)
    // Rim light on the outer edge of the top face, a soft shade on the inner one.
    c.saveGState(); c.addPath(top); c.clip()
    c.setLineWidth(11); c.addPath(top); c.replacePathWithStrokedPath(); c.clip()
    c.drawLinearGradient(CGGradient(colorsSpace: srgb, colors: [color(0xE3EAFF, 0.95), color(0x9DB2FF, 0.35), color(0x0F1D6B, 0.35)] as CFArray, locations: [0, 0.55, 1])!,
                         start: CGPoint(x: 170, y: 250), end: CGPoint(x: 690, y: 770), options: [.drawsBeforeStartLocation, .drawsAfterEndLocation])
    c.restoreGState()
    // The homing bar: the second shot of plastic, where a finger rests.
    let w: CGFloat = 128, h: CGFloat = 34
    let bar = CGPath(roundedRect: CGRect(x: 281 - w / 2, y: 633 - depth - h / 2, width: w, height: h), cornerWidth: h / 2, cornerHeight: h / 2, transform: nil)
    c.saveGState()
    c.setShadow(offset: CGSize(width: 6 * s, height: -11 * s), blur: 9 * s, color: color(0x0A1450, 0.65))
    c.addPath(bar); c.setFillColor(color(0xF4F0E6)); c.fillPath()
    c.restoreGState()
    gradient(c, bar, [color(0xFFFDF8), color(0xDDD6C6)], CGPoint(x: 0, y: 633 - depth - h / 2), CGPoint(x: 0, y: 633 - depth + h / 2))
    c.restoreGState()
    return c.makeImage()!
}

/// Check render: the master inside an 824 rounded square on a transparent 1024 canvas, then 128 px.
func checkMac(_ m: CGImage, _ px: Int) -> CGImage {
    let c = CGContext(data: nil, width: px, height: px, bitsPerComponent: 8, bytesPerRow: 0, space: srgb, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    let s = CGFloat(px) / 1024
    c.interpolationQuality = .high
    c.translateBy(x: 0, y: CGFloat(px)); c.scaleBy(x: s, y: -s)
    let rect = CGRect(x: 100, y: 100, width: 824, height: 824)
    c.saveGState()
    c.addPath(squircle(rect, 824 * 0.225)); c.clip()
    c.translateBy(x: 0, y: 1024); c.scaleBy(x: 1, y: -1)   // CGImage draws upright in y-up space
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
