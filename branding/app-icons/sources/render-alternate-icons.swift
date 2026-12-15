// Renders Crescent's alternate app icons at 1024 x 1024 (opaque PNG, as App Store icons must be). Every icon is original and drawn here in
// code; Signature sets "Crescent" in Instrument Serif italic (SIL Open Font License, chromium/crescent/onboarding/fonts), which only
// draws the picture and is not shipped in the app.
//   swiftc -O branding/app-icons/sources/render-alternate-icons.swift -o <scratch>/render-icons
//   <scratch>/render-icons <output folder> chromium/crescent/onboarding/fonts/InstrumentSerif-Italic.ttf
// It writes IconWorld, IconOrbit, IconAurora, IconGlass, IconPixel and IconSignature.png. Each is the master of its icon: copy it to
// branding/app-icons/masters/<id>.png (world, orbit, aurora, glass, pixel, signature) and run `node tools/app-icons.mjs sync`;
// never edit a platform copy. The newer icons are drawn by icon-<id>.swift in this folder.
import AppKit
import CoreText
import CoreImage

let size: CGFloat = 1024
let canvas = CGRect(x: 0, y: 0, width: size, height: size)
let srgb = CGColorSpace(name: CGColorSpace.sRGB)!
let ci = CIContext(options: [.workingColorSpace: srgb, .outputColorSpace: srgb])

func color(_ hex: UInt32, _ alpha: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255, blue: CGFloat(hex & 0xFF) / 255, alpha: alpha)
}

/// A transparent layer drawn with y pointing down.
func layer(_ draw: (CGContext) -> Void) -> CIImage {
    let context = CGContext(data: nil, width: Int(size), height: Int(size), bitsPerComponent: 8, bytesPerRow: 0, space: srgb,
                            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    context.translateBy(x: 0, y: size)
    context.scaleBy(x: 1, y: -1)
    context.setShouldAntialias(true)
    draw(context)
    return CIImage(cgImage: context.makeImage()!)
}

func blur(_ image: CIImage, _ sigma: CGFloat) -> CIImage { image.clampedToExtent().applyingGaussianBlur(sigma: sigma).cropped(to: canvas) }
func stack(_ layers: [CIImage]) -> CIImage { layers.dropFirst().reduce(layers[0]) { $1.composited(over: $0) } }
func masked(_ image: CIImage, by mask: CIImage) -> CIImage {
    image.applyingFilter("CIBlendWithAlphaMask", parameters: [kCIInputBackgroundImageKey: CIImage.empty(), kCIInputMaskImageKey: mask]).cropped(to: canvas)
}

func circle(_ x: CGFloat, _ y: CGFloat, _ r: CGFloat) -> CGPath { CGPath(ellipseIn: CGRect(x: x - r, y: y - r, width: r * 2, height: r * 2), transform: nil) }
/// A crescent: the first circle less the second.
func crescent(_ a: (CGFloat, CGFloat, CGFloat), _ b: (CGFloat, CGFloat, CGFloat)) -> CGPath {
    circle(a.0, a.1, a.2).subtracting(circle(b.0, b.1, b.2))
}
/// Crescent's own shape: thick on the left, its horns to the upper right.
let moon = crescent((488, 528, 330), (630, 456, 292))

func linear(_ context: CGContext, _ colours: [CGColor], _ from: CGPoint, _ to: CGPoint, locations: [CGFloat]? = nil) {
    let gradient = CGGradient(colorsSpace: srgb, colors: colours as CFArray, locations: locations)!
    context.drawLinearGradient(gradient, start: from, end: to, options: [.drawsBeforeStartLocation, .drawsAfterEndLocation])
}
func radial(_ context: CGContext, _ colours: [CGColor], _ centre: CGPoint, _ radius: CGFloat, locations: [CGFloat]? = nil) {
    let gradient = CGGradient(colorsSpace: srgb, colors: colours as CFArray, locations: locations)!
    context.drawRadialGradient(gradient, startCenter: centre, startRadius: 0, endCenter: centre, endRadius: radius, options: [.drawsAfterEndLocation])
}
func fill(_ path: CGPath, _ context: CGContext, _ paint: (CGContext) -> Void) {
    context.saveGState(); context.addPath(path); context.clip(); paint(context); context.restoreGState()
}
func stars(_ context: CGContext, count: Int, seed: UInt64, avoid: CGPath? = nil, alpha: CGFloat = 0.7) {
    var state = seed
    func next() -> CGFloat { state = state &* 6364136223846793005 &+ 1442695040888963407; return CGFloat(state >> 33) / CGFloat(1 << 31) }
    for _ in 0..<count {
        let p = CGPoint(x: next() * size, y: next() * size)
        if let avoid, avoid.contains(p) { continue }
        let r = 1.5 + next() * 3
        context.setFillColor(color(0xFFFFFF, alpha * (0.4 + next() * 0.6)))
        context.fillEllipse(in: CGRect(x: p.x - r, y: p.y - r, width: r * 2, height: r * 2))
    }
}

func save(_ image: CIImage, _ path: String) {
    let rendered = ci.createCGImage(image.cropped(to: canvas), from: canvas, format: .RGBA8, colorSpace: srgb)!
    // opaque: no alpha channel
    let opaque = CGContext(data: nil, width: Int(size), height: Int(size), bitsPerComponent: 8, bytesPerRow: 0, space: srgb,
                           bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)!
    opaque.setFillColor(color(0x000000)); opaque.fill(canvas)
    opaque.draw(rendered, in: canvas)
    let rep = NSBitmapImageRep(cgImage: opaque.makeImage()!)
    try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: path))
}

// MARK: World — the whole web

/// A wireframe globe at night, the web itself, with a crescent of light across its edge where its grid shines.
func world() -> CIImage {
    let cx: CGFloat = 512, cy: CGFloat = 512, r: CGFloat = 330
    let sphere = circle(cx, cy, r)
    let lit = crescent((cx, cy, r), (cx + 118, cy - 64, r - 6))
    let sky = layer { c in
        radial(c, [color(0x16204A), color(0x070A1C), color(0x030409)], CGPoint(x: 512, y: 470), 760, locations: [0, 0.55, 1])
        stars(c, count: 60, seed: 41, avoid: circle(cx, cy, r + 30), alpha: 0.7)
    }
    /// Lines of latitude and longitude, seen a little from above.
    func grid(_ c: CGContext, width: CGFloat, colour: CGColor) {
        let tilt: CGFloat = 0.32
        c.setStrokeColor(colour); c.setLineWidth(width)
        for lat in stride(from: -60.0, through: 60.0, by: 30.0) {
            let phi = CGFloat(lat) * .pi / 180
            let w = 2 * r * cos(phi), h = w * tilt, y = cy - r * sin(phi) * cos(tilt)
            c.strokeEllipse(in: CGRect(x: cx - w / 2, y: y - h / 2, width: w, height: h))
        }
        for lon in stride(from: 0.0, to: 180.0, by: 30.0) {
            let w = 2 * r * abs(cos(CGFloat(lon) * .pi / 180))
            c.saveGState()
            c.translateBy(x: cx, y: cy); c.rotate(by: -0.18); c.translateBy(x: -cx, y: -cy)
            c.strokeEllipse(in: CGRect(x: cx - w / 2, y: cy - r, width: max(w, 2), height: 2 * r))
            c.restoreGState()
        }
    }
    let night = layer { c in
        fill(sphere, c) { c in
            radial(c, [color(0x101A44), color(0x060A1E)], CGPoint(x: cx + 80, y: cy - 60), r * 1.2)
            grid(c, width: 4, colour: color(0x5B7CFF, 0.28))
        }
    }
    let day = layer { c in
        fill(lit, c) { c in
            linear(c, [color(0x8FF3FF), color(0x8B6CFF), color(0xFF7AD9)], CGPoint(x: 220, y: 230), CGPoint(x: 600, y: 860))
            grid(c, width: 7, colour: color(0xFFFFFF, 0.75))
        }
    }
    let rim = layer { c in
        c.addPath(sphere); c.setLineWidth(10); c.replacePathWithStrokedPath(); c.clip()
        linear(c, [color(0x9FF6FF, 0.9), color(0x8B6CFF, 0.5), color(0x5B7CFF, 0.15)], CGPoint(x: 200, y: 300), CGPoint(x: 820, y: 700))
    }
    let atmosphere = blur(day, 42).applyingFilter("CIColorMatrix", parameters: ["inputAVector": CIVector(x: 0, y: 0, z: 0, w: 0.9)])
    return stack([sky, atmosphere, night, rim, blur(day, 8), day])
}

// MARK: Signature — the name itself

/// "Crescent" in Instrument Serif italic (the desktop's welcome screen; OFL, chromium/crescent/onboarding/fonts) under a small glowing
/// crescent. The font only draws the picture; it is not shipped in the app.
func signature(fontFile: String) -> CIImage {
    let sky = layer { c in
        linear(c, [color(0x120E2E), color(0x2B1858), color(0x43207A)], CGPoint(x: 0, y: 0), CGPoint(x: 0, y: size), locations: [0, 0.6, 1])
        radial(c, [color(0xB28CFF, 0.35), color(0xB28CFF, 0)], CGPoint(x: 512, y: 600), 460)
    }
    let small = crescent((512 - 18, 352, 112), (512 + 34, 330, 98))
    let moonLayer = layer { c in
        fill(small, c) { c in linear(c, [color(0xFFE3F4), color(0xC7B4FF), color(0x8FE6FF)], CGPoint(x: 400, y: 240), CGPoint(x: 600, y: 470)) }
    }
    let descriptors = CTFontManagerCreateFontDescriptorsFromURL(URL(fileURLWithPath: fontFile) as CFURL) as! [CTFontDescriptor]
    let font = CTFontCreateWithFontDescriptor(descriptors[0], 250, nil)
    let word = layer { c in
        let text = NSAttributedString(string: "Crescent", attributes: [.font: font, .foregroundColor: NSColor.white, .kern: 2])
        let line = CTLineCreateWithAttributedString(text)
        let bounds = CTLineGetImageBounds(line, c)
        c.saveGState()
        // CoreText draws with y up: undo the layer's flip for the text
        c.translateBy(x: 0, y: size); c.scaleBy(x: 1, y: -1)
        c.textPosition = CGPoint(x: (size - bounds.width) / 2 - bounds.minX, y: size - 690)
        CTLineDraw(line, c)
        c.restoreGState()
    }
    let glow = blur(stack([moonLayer, word]), 24).applyingFilter("CIColorMatrix", parameters: ["inputAVector": CIVector(x: 0, y: 0, z: 0, w: 0.55)])
    return stack([sky, glow, moonLayer, word])
}

// MARK: Orbit — your computer and phone, in sync

func orbit() -> CIImage {
    let sky = layer { c in
        linear(c, [color(0x0E1433), color(0x24145A), color(0x3A1A6E)], CGPoint(x: 0, y: 0), CGPoint(x: 0, y: size), locations: [0, 0.6, 1])
        stars(c, count: 40, seed: 11, alpha: 0.5)
    }
    let ellipse = CGRect(x: 512 - 430, y: 548 - 128, width: 860, height: 256)
    func ring(front: Bool) -> CIImage {
        layer { c in
            c.translateBy(x: 512, y: 548); c.rotate(by: -0.33); c.translateBy(x: -512, y: -548)
            c.saveGState()
            // the half of the ring nearer the viewer is the lower one
            c.clip(to: front ? CGRect(x: 0, y: 548, width: size, height: size) : CGRect(x: 0, y: -size, width: size, height: size + 548))
            c.setLineWidth(front ? 16 : 12)
            c.setStrokeColor(color(0xFFFFFF, front ? 0.92 : 0.45))
            c.strokeEllipse(in: ellipse)
            c.restoreGState()
            // the two devices on the ring: the computer behind, the phone in front
            let point: CGPoint = front ? CGPoint(x: 512 + 330, y: 548 + 82) : CGPoint(x: 512 - 360, y: 548 - 70)
            let r: CGFloat = front ? 30 : 22
            c.setFillColor(color(front ? 0x7FF0FF : 0xC9B8FF))
            c.fillEllipse(in: CGRect(x: point.x - r, y: point.y - r, width: r * 2, height: r * 2))
        }
    }
    let back = ring(front: false), front = ring(front: true)
    let body = layer { c in
        fill(moon, c) { c in linear(c, [color(0x9C7BFF), color(0x6F8CFF), color(0x4FD8FF)], CGPoint(x: 200, y: 260), CGPoint(x: 700, y: 860)) }
    }
    return stack([sky, blur(back, 10), back, blur(body, 40), body, blur(front, 14), front])
}

// MARK: Aurora — a colour for every Space

func aurora() -> CIImage {
    let sky = layer { c in
        linear(c, [color(0x03101C), color(0x082A38), color(0x050D16)], CGPoint(x: 0, y: 0), CGPoint(x: 0, y: size), locations: [0, 0.55, 1])
        stars(c, count: 60, seed: 23, alpha: 0.6)
    }
    /// A curtain of aurora: thin vertical rays whose lower edge follows a wave, bright at the bottom and fading upwards.
    func curtain(_ colour: UInt32, base: CGFloat, wave: CGFloat, period: CGFloat, phase: CGFloat, height: CGFloat) -> CIImage {
        layer { c in
            var x: CGFloat = -20
            var seed: UInt64 = UInt64(colour)
            func noise() -> CGFloat { seed = seed &* 6364136223846793005 &+ 1442695040888963407; return CGFloat(seed >> 33) / CGFloat(1 << 31) }
            while x < size + 20 {
                let bottom = base + wave * sin((x / period) * .pi * 2 + phase) + 18 * sin(x / 37 + phase * 2)
                let top = bottom - height * (0.55 + 0.45 * noise())
                let gradient = CGGradient(colorsSpace: srgb, colors: [color(colour, 0), color(colour, 0.55), color(colour, 1)] as CFArray,
                                          locations: [0, 0.7, 1])!
                c.saveGState()
                c.clip(to: CGRect(x: x, y: top, width: 7, height: bottom - top))
                c.drawLinearGradient(gradient, start: CGPoint(x: x, y: top), end: CGPoint(x: x, y: bottom), options: [])
                c.restoreGState()
                x += 6
            }
        }
    }
    let lights = stack([curtain(0x2EF5A0, base: 430, wave: 70, period: 620, phase: 0.3, height: 330),
                        curtain(0x2BC6FF, base: 360, wave: 55, period: 480, phase: 2.1, height: 260),
                        curtain(0xD36BFF, base: 250, wave: 45, period: 700, phase: 4.0, height: 200)])
    let body = layer { c in
        fill(moon, c) { c in linear(c, [color(0xFFFFFF), color(0xE2F4FF), color(0xBFE3FF)], CGPoint(x: 220, y: 240), CGPoint(x: 680, y: 860)) }
    }
    let glow = blur(body, 36).applyingFilter("CIColorMatrix", parameters: ["inputAVector": CIVector(x: 0, y: 0, z: 0, w: 0.8)])
    return stack([sky, blur(lights, 30), blur(lights, 6), glow, body])
}

// MARK: Glass — light and quick

func glass() -> CIImage {
    let blobs = layer { c in
        c.setFillColor(color(0x2A1760)); c.fill(canvas)
        c.setFillColor(color(0xFF6A3D)); c.fillEllipse(in: CGRect(x: -140, y: 520, width: 640, height: 640))
        c.setFillColor(color(0xFF3D9A)); c.fillEllipse(in: CGRect(x: 520, y: -160, width: 640, height: 640))
        c.setFillColor(color(0x6C4DFF)); c.fillEllipse(in: CGRect(x: 300, y: 300, width: 520, height: 520))
        c.setFillColor(color(0xFFC83D)); c.fillEllipse(in: CGRect(x: 640, y: 700, width: 360, height: 360))
    }
    let background = blur(blobs, 120)
    let shape = layer { c in c.addPath(moon); c.setFillColor(color(0xFFFFFF)); c.fillPath() }
    let frosted = masked(blur(background, 40).applyingFilter("CIColorControls", parameters: [kCIInputBrightnessKey: 0.16, kCIInputSaturationKey: 1.15]), by: shape)
    let tint = layer { c in fill(moon, c) { c in linear(c, [color(0xFFFFFF, 0.34), color(0xFFFFFF, 0.08)], CGPoint(x: 200, y: 200), CGPoint(x: 760, y: 860)) } }
    let edge = layer { c in
        c.addPath(moon); c.setLineWidth(9); c.replacePathWithStrokedPath(); c.clip()
        linear(c, [color(0xFFFFFF, 0.95), color(0xFFFFFF, 0.2), color(0xFFFFFF, 0.65)], CGPoint(x: 180, y: 220), CGPoint(x: 760, y: 860), locations: [0, 0.6, 1])
    }
    let shadow = layer { c in c.translateBy(x: 0, y: 26); c.addPath(moon); c.setFillColor(color(0x12002A, 0.45)); c.fillPath() }
    return stack([background, blur(shadow, 34), frosted, tint, edge])
}

// MARK: Pixel — open source, built in public

func pixel() -> CIImage {
    let grid: CGFloat = 16, cell: CGFloat = 50, origin = (size - grid * cell) / 2
    let small = crescent((500, 520, 356), (610, 468, 318))   // three pixels thick at the back, the horns kept
    let screen = layer { c in
        radial(c, [color(0x161A26), color(0x0A0C12)], CGPoint(x: 512, y: 512), 760)
        c.setStrokeColor(color(0x232838)); c.setLineWidth(2)
        for i in 0...Int(grid) {
            let v = origin + CGFloat(i) * cell
            c.move(to: CGPoint(x: v, y: origin)); c.addLine(to: CGPoint(x: v, y: origin + grid * cell))
            c.move(to: CGPoint(x: origin, y: v)); c.addLine(to: CGPoint(x: origin + grid * cell, y: v))
        }
        c.strokePath()
    }
    let palette: [UInt32] = [0xFF5BD8, 0xF35CE0, 0xD963EA, 0xB96CF2, 0x9A77F8, 0x7C83FB, 0x6290FC, 0x4E9EFB, 0x3FACF8, 0x37BAF3, 0x36C6EC, 0x3AD1E3]
    let pixels = layer { c in
        for row in 0..<Int(grid) {
            for column in 0..<Int(grid) {
                let x = origin + CGFloat(column) * cell, y = origin + CGFloat(row) * cell
                guard small.contains(CGPoint(x: x + cell / 2, y: y + cell / 2)) else { continue }
                let shade = palette[min(palette.count - 1, max(0, (row - 2) * palette.count / 12))]
                c.setFillColor(color(shade))
                c.addPath(CGPath(roundedRect: CGRect(x: x + 4, y: y + 4, width: cell - 8, height: cell - 8), cornerWidth: 6, cornerHeight: 6, transform: nil))
                c.fillPath()
            }
        }
        // the cursor of a terminal, after the moon
        c.setFillColor(color(0x44F28A))
        c.fill(CGRect(x: origin + 12 * cell + 4, y: origin + 11 * cell + 8, width: cell * 1.6, height: cell - 16))
    }
    return stack([screen, blur(pixels, 22), pixels])
}

let out = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "."
let serif = CommandLine.arguments.count > 2 ? CommandLine.arguments[2] : "chromium/crescent/onboarding/fonts/InstrumentSerif-Italic.ttf"
for (name, render) in [("IconWorld", world), ("IconOrbit", orbit), ("IconAurora", aurora), ("IconGlass", glass), ("IconPixel", pixel),
                       ("IconSignature", { signature(fontFile: serif) })] {
    save(render(), "\(out)/\(name).png")
    print("wrote \(name)")
}
