// Source of branding/app-icons/masters/overprint.png: run it, copy master-1024.png to masters/overprint.png, then `node tools/app-icons.mjs sync`.
// "Overprint" round-2 master: the Crescent moon as a two-ink risograph pull (fluorescent pink plate + blue plate, slightly out of
// register) on uncoated cream paper. The paper now runs to every edge of the 1024 square (no rounded mask, shadow or margin).
// Every pixel is computed here; nothing is loaded.
//   swiftc -O icon.swift -o <folder>/tmp-bin && <folder>/tmp-bin <folder>   (writes master-1024.png, check-mac-128.png)
import AppKit

typealias V = SIMD3<Double>
func rgb(_ h: UInt32) -> V { V(Double((h >> 16) & 255), Double((h >> 8) & 255), Double(h & 255)) / 255.0 }
func mix(_ a: V, _ b: V, _ t: Double) -> V { a + (b - a) * t }
func grey(_ v: Double) -> V { V(v, v, v) }
func clamp(_ x: Double, _ a: Double = 0, _ b: Double = 1) -> Double { min(b, max(a, x)) }
func smooth(_ a: Double, _ b: Double, _ x: Double) -> Double { let t = clamp((x - a) / (b - a)); return t * t * (3 - 2 * t) }
func hash(_ x: Int, _ y: Int, _ s: Int) -> Double {
    var h = UInt64(bitPattern: Int64(x &* 374761393 &+ y &* 668265263 &+ s &* 1442695041))
    h = (h ^ (h >> 13)) &* 1274126177
    h ^= h >> 16
    return Double(h & 0xFFFFFF) / Double(0xFFFFFF)
}
func noise(_ x: Double, _ y: Double, _ s: Int) -> Double {
    let xf = floor(x), yf = floor(y)
    let xi = Int(xf), yi = Int(yf)
    let fx = x - xf, fy = y - yf
    let u: Double = fx * fx * (3 - 2 * fx)
    let v: Double = fy * fy * (3 - 2 * fy)
    let a = hash(xi, yi, s), b = hash(xi + 1, yi, s), c = hash(xi, yi + 1, s), d = hash(xi + 1, yi + 1, s)
    let top: Double = a + (b - a) * u
    let bottom: Double = c + (d - c) * u
    return top + (bottom - top) * v
}
/// Inside distance of Crescent's moon: circle (488,528,330) less circle (630,456,292). Positive inside.
func moon(_ x: Double, _ y: Double) -> Double {
    let a: Double = 330 - hypot(x - 488, y - 528)
    let b: Double = hypot(x - 630, y - 456) - 292
    return min(a, b)
}
/// The macOS rounded square: 824 pt on the 1024 canvas (a thinner margin for the 16-32 pt glyphs). Negative inside.
var squircleHalf: Double = 412
func squircle(_ x: Double, _ y: Double) -> Double {
    let half: Double = squircleHalf
    let r: Double = squircleHalf * 0.534, n: Double = 2.6
    let qx: Double = abs(x - 512) - (half - r)
    let qy: Double = abs(y - 512) - (half - r)
    if qx > 0 && qy > 0 { return pow(pow(qx, n) + pow(qy, n), 1 / n) - r }
    return max(qx, qy) - r
}
/// Round halftone dots on a rotated screen; coverage 0...1 becomes dot area.
func halftone(_ x: Double, _ y: Double, _ cover: Double, angle: Double, pitch: Double) -> Double {
    if cover >= 0.985 { return 1 }
    if cover <= 0.015 { return 0 }
    let c = cos(angle), s = sin(angle)
    let u: Double = (x * c + y * s) / pitch
    let v: Double = (y * c - x * s) / pitch
    let d: Double = hypot(u - floor(u) - 0.5, v - floor(v) - 0.5)
    var radius: Double = (cover / Double.pi).squareRoot()
    if cover > 0.7 { radius *= 1 + (cover - 0.7) * 0.95 }
    return d < radius ? 1 : 0
}

let paper = rgb(0xF3ECDC), pink = rgb(0xFF4F9A), blue = rgb(0x2B4FC4)

func registrationMark(_ x: Double, _ y: Double) -> Bool {
    let r: Double = hypot(x, y)
    if abs(r - 17) < 1.7 { return true }
    if abs(x) < 1.6 && abs(y) < 31 { return true }
    return abs(y) < 1.6 && abs(x) < 31
}

func shade(_ x: Double, _ y: Double, _ px: Int) -> (V, Double) {
    let small = px <= 32
    let mid = px <= 128 && !small
    // paper: fibre and tooth
    var c = paper
    if !small {
        let tooth: Double = (noise(x / 3.1, y / 3.1, 3) - 0.5) * 0.045
        let cloud: Double = (noise(x / 34, y / 34, 4) - 0.5) * 0.03
        c += grey(tooth + cloud)
        if noise(x / 14, y / 2.2, 9) > 0.86 { c -= grey(0.025) }
    }

    let scale: Double = small ? 1.14 : 0.965
    let mx: Double = (x - 512) / scale + 512 - 55
    let my: Double = (y - 512) / scale + 512 + 4
    // plates out of register: pink sits up and to the left of blue
    let ox: Double = small ? -19 : -25
    let oy: Double = small ? -15 : -19
    let roughB: Double = small ? 0 : (noise(mx / 5, my / 5, 21) - 0.5) * 3.2
    let roughP: Double = small ? 0 : (noise(mx / 5, my / 5, 22) - 0.5) * 3.2
    let db = moon(mx, my) + roughB
    let dp = moon(mx - ox, my - oy) + roughP
    // how far along the moon, from the top horn (0) to the bottom of its belly (1)
    let t: Double = clamp(((my - 190) * 0.93 - (mx - 500) * 0.37) / 700)
    var blueCover: Double = small ? 0.62 + 0.38 * smooth(0.05, 0.45, t) : 0.12 + 0.90 * smooth(0.04, 0.62, t)
    var pinkCover: Double = small ? 1.0 - 0.15 * smooth(0.6, 1, t) : 1.04 - 0.74 * smooth(0.52, 1.0, t)
    // the lower horn lifts back toward pink, as a split-fountain pull does
    let lower = smooth(560, 760, mx)
    blueCover = clamp(blueCover - lower * (small ? 0.22 : 0.55))
    pinkCover = clamp(pinkCover + lower * 0.6)
    let pitch: Double = mid ? 30 : 17

    func lay(_ inside: Double, _ cover: Double, _ ink: V, _ angle: Double, _ seed: Int) {
        if inside <= 0 { return }
        var a: Double = small ? cover : halftone(mx, my, cover, angle: angle, pitch: pitch)
        if !small {
            // uneven drum pressure and pinholes where the ink misses the tooth
            a *= 0.90 + 0.10 * smooth(0.25, 0.75, noise(mx / 70, my / 22, seed))
            if noise(mx / 3.4, my / 3.4, seed + 1) > 0.80 { a *= mid ? 0.85 : 0.62 }
            a *= 0.95 + 0.05 * noise(mx / 1.7, my / 1.7, seed + 2)
        }
        c *= mix(grey(1), ink, a) // transparent ink multiplies
    }
    lay(dp, pinkCover, pink, 1.31, 51)
    lay(db, blueCover, blue, 0.26, 61)
    // a registration target, only where it can be seen
    if px > 128 {
        if registrationMark(x - 800, y - 815) { c *= mix(grey(1), blue, 0.85) }
        if registrationMark(x - 794, y - 810) { c *= mix(grey(1), pink, 0.85) }
    }
    return (c, 1)
}

func renderMaster() -> CGImage {
    let px = 1024, ss = 3
    var bytes = [UInt8](repeating: 255, count: px * px * 4)
    bytes.withUnsafeMutableBufferPointer { buf in
        let out = buf.baseAddress!
        DispatchQueue.concurrentPerform(iterations: px) { (j: Int) in
            for i in 0..<px {
                var sum = V(0, 0, 0)
                for b in 0..<ss {
                    for a in 0..<ss {
                        let sx: Double = Double(i) + (Double(a) + 0.5) / Double(ss)
                        let sy: Double = Double(j) + (Double(b) + 0.5) / Double(ss)
                        sum += shade(sx, sy, 1024).0
                    }
                }
                let n = Double(ss * ss)
                let o = (j * px + i) * 4
                for k in 0..<3 { out[o + k] = UInt8(clamp(sum[k] / n) * 255 + 0.5) }
                out[o + 3] = 255
            }
        }
    }
    // opaque: no alpha channel at all
    let ctx = bytes.withUnsafeMutableBytes { raw in
        CGContext(data: raw.baseAddress, width: px, height: px, bitsPerComponent: 8, bytesPerRow: px * 4,
                  space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)!
    }
    return ctx.makeImage()!
}

func writePNG(_ img: CGImage, _ path: String) {
    let rep = NSBitmapImageRep(cgImage: img)
    try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: path))
}

/// Check image only (not shipped): the master inside an 824 rounded square on a transparent 1024 canvas, scaled to 128.
func macCheck(_ master: CGImage) -> CGImage {
    let ctx = CGContext(data: nil, width: 1024, height: 1024, bitsPerComponent: 8, bytesPerRow: 0,
                        space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    let path = CGMutablePath()
    var first = true
    for k in 0...720 {
        let t = Double(k) / 720 * 2 * Double.pi
        let ct = cos(t), st = sin(t)
        let n = 5.0 // superellipse approximation of the macOS squircle
        let x = 512 + 412 * (ct < 0 ? -1 : 1) * pow(abs(ct), 2 / n)
        let y = 512 + 412 * (st < 0 ? -1 : 1) * pow(abs(st), 2 / n)
        if first { path.move(to: CGPoint(x: x, y: y)); first = false } else { path.addLine(to: CGPoint(x: x, y: y)) }
    }
    path.closeSubpath()
    ctx.addPath(path); ctx.clip()
    ctx.draw(master, in: CGRect(x: 100, y: 100, width: 824, height: 824))
    let big = ctx.makeImage()!
    let small = CGContext(data: nil, width: 128, height: 128, bitsPerComponent: 8, bytesPerRow: 0,
                          space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    small.interpolationQuality = .high
    small.draw(big, in: CGRect(x: 0, y: 0, width: 128, height: 128))
    return small.makeImage()!
}

let folder = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "."
let master = renderMaster()
writePNG(master, "\(folder)/master-1024.png")
writePNG(macCheck(master), "\(folder)/check-mac-128.png")
