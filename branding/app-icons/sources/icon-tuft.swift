// Source of branding/app-icons/masters/tuft.png: run it, copy master-1024.png to masters/tuft.png, then `node tools/app-icons.mjs sync`.
// "Tuft" round-2 master: the Crescent moon as a hand-tufted rug seen from above. Cream and butter wool, blended tuft by tuft,
// stands proud of a vermilion field and is outlined with a double row of dark plum yarn, the way a tufter outlines a motif
// before filling it. Every pixel is computed here (cut-pile tufts, radiating fibres, carved edge, cast shadow); nothing is loaded.
// Full-bleed 1024 square: the yarn runs to every edge (no rounded mask, margin or shadow).
//   swiftc -O icon.swift -o <folder>/tmp-bin && <folder>/tmp-bin <folder>   (writes master-1024.png, check-mac-128.png)
import AppKit

typealias V = SIMD3<Double>
func rgb(_ h: UInt32) -> V { V(Double((h >> 16) & 255), Double((h >> 8) & 255), Double(h & 255)) / 255.0 }
func mix(_ a: V, _ b: V, _ t: Double) -> V { a + (b - a) * t }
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

/// Crescent's moon: circle (488,528,330) less circle (630,456,292). Positive inside.
func moon(_ x: Double, _ y: Double) -> Double {
    let a: Double = 330 - hypot(x - 488, y - 528)
    let b: Double = hypot(x - 630, y - 456) - 292
    return min(a, b)
}

let rowPitch = 12.0, tuftPitch = 8.5, ringRows = 3.0
let nA = (2 * Double.pi * 330 / tuftPitch).rounded(), nB = (2 * Double.pi * 292 / tuftPitch).rounded()

// the yarns
let cream = rgb(0xFFF1D6), butter = rgb(0xFFD25E)
let plumA = rgb(0x2B0F2E), plumB = rgb(0x45173F)
let redA = rgb(0xE6472A), redB = rgb(0xD23A22), redC = rgb(0xF2623E)

struct Cell {
    var h: Double      // pile height in px
    var bump: Double   // 0 in the gap between tufts, 1 on top of a tuft
    var strand: Double // radiating fibre modulation, -0.5...0.5
    var id: Int
    var zone: Int      // 0 field, 1 plum ring, 2 moon
}

func cell(_ x: Double, _ y: Double) -> Cell {
    let d = moon(x, y)
    var u: Double, v: Double, n: Double = 0, zone: Int
    if d > -ringRows * rowPitch {
        let a: Double = 330 - hypot(x - 488, y - 528)
        let b: Double = hypot(x - 630, y - 456) - 292
        if a < b {
            v = atan2(y - 528, x - 488) / (2 * Double.pi) * nA; n = nA
        } else {
            v = atan2(y - 456, x - 630) / (2 * Double.pi) * nB; n = nB
        }
        u = d / rowPitch + (noise(x / 55, y / 55, 31) - 0.5) * 0.45
        zone = d >= 0 ? 2 : 1
    } else {
        u = y / rowPitch + (noise(x / 70, y / 70, 32) - 0.5) * 0.9; v = x / tuftPitch + (noise(x / 90, y / 90, 33) - 0.5) * 0.8; zone = 0
    }
    let fl = floor(u)
    let iu = Int(fl)
    let jx = (hash(iu, 17, 41) - 0.5) * 0.0
    var fu = u - fl - 0.5 + jx
    let phase = floor(hash(iu, zone, 91) * 4) + (iu & 1 == 0 ? 0 : 0.5)
    let vv = v + phase
    let ivf = floor(vv)
    var iv = Int(ivf)
    if n > 0 { iv = ((iv % Int(n)) + Int(n)) % Int(n) }
    var fv = vv - ivf - 0.5
    // every tuft sits a little off its slot, as a hand-held gun leaves it
    fu += (hash(iu, iv, 51) - 0.5) * 0.30
    fv += (hash(iu, iv, 52) - 0.5) * 0.30
    let px = fu * rowPitch, py = fv * tuftPitch
    let r = hypot(px, py)
    let bump = 1 - smooth(0.5, 7.0, r)
    let id = iu &* 7919 &+ iv &* 104729 &+ zone &* 31
    let ang = atan2(py, px)
    let sd = Double(id & 1023)
    let strand = noise(cos(ang) * 3.4 + sd, sin(ang) * 3.4 + r * 0.55, 77) - 0.5
    let relief = 7.0 * smooth(0, 14, d)
    let fine = (noise(x / 1.4, y / 1.4, 5) - 0.5) * 0.8
    return Cell(h: relief + 2.6 * bump + 1.4 * strand + fine, bump: bump, strand: strand, id: id, zone: zone)
}

let light: V = {
    let l = V(-0.55, -0.62, 0.56)
    return l / (l * l).sum().squareRoot()
}()

func shade(_ x: Double, _ y: Double) -> V {
    let c0 = cell(x, y)
    let cx = cell(x + 1, y), cy = cell(x, y + 1)
    var nx = -(cx.h - c0.h), ny = -(cy.h - c0.h), nz = 1.0
    let nl = (nx * nx + ny * ny + nz * nz).squareRoot()
    nx /= nl; ny /= nl; nz /= nl
    let lit = clamp(nx * light.x + ny * light.y + nz * light.z)

    // yarn colour, chosen tuft by tuft
    let hh = hash(c0.id, 3, 11)
    var yarn: V
    switch c0.zone {
    case 2:
        // a blended gradient: the tufter mixes cream and butter yarn, more butter toward the belly
        let t: Double = clamp(((y - 190) * 0.93 - (x - 500) * 0.37) / 700)
        let p: Double = smooth(0.22, 0.78, t) * 0.97
        yarn = hh < p ? butter : cream
        yarn = mix(yarn, V(1, 1, 1), 0.04 * (hash(c0.id, 5, 12) - 0.5) * 2)
    case 1:
        yarn = hh < 0.5 ? plumA : plumB
    default:
        yarn = hh < 0.5 ? redA : (hh < 0.78 ? redB : redC)
    }
    // shade: gaps between tufts are deep, tuft tops catch the light, fibres streak
    let ao = 0.66 + 0.34 * smooth(0.0, 0.6, c0.bump)
    let strandMul = 1 + c0.strand * 0.95
    let dye = 1 + (noise(x / 45, y / 45, 8) - 0.5) * 0.10
    var k = (0.62 + 0.62 * lit) * ao * strandMul * dye
    if c0.zone == 1 { k *= 1.12 }
    if c0.zone == 2 { k *= 1.2 }
    var c = yarn * k
    // sheen on the lit side of tuft tops
    c += V(1, 0.95, 0.85) * pow(max(0, lit - 0.8), 2) * 0.5 * (c0.zone == 1 ? 0.5 : 1) * c0.bump
    // the moon stands proud and throws a soft shadow down and to the right onto the yarn around it
    if c0.zone != 2 {
        let s = smooth(-14, 22, moon(x - 15, y - 17))
        c *= 1 - 0.45 * s
    }
    return V(clamp(c.x), clamp(c.y), clamp(c.z))
}

func renderMaster() -> CGImage {
    let px = 1024, ss = 2
    var bytes = [UInt8](repeating: 255, count: px * px * 4)
    bytes.withUnsafeMutableBufferPointer { buf in
        let out = buf.baseAddress!
        DispatchQueue.concurrentPerform(iterations: px) { (j: Int) in
            for i in 0..<px {
                var sum = V(0, 0, 0)
                for b in 0..<ss {
                    for a in 0..<ss {
                        sum += shade(Double(i) + (Double(a) + 0.5) / Double(ss), Double(j) + (Double(b) + 0.5) / Double(ss))
                    }
                }
                let n = Double(ss * ss)
                let o = (j * px + i) * 4
                for k in 0..<3 { out[o + k] = UInt8(clamp(sum[k] / n) * 255 + 0.5) }
                out[o + 3] = 255
            }
        }
    }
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
