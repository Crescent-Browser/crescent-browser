// Image helper for tools/app-icons.mjs (macOS only: it uses CoreGraphics and ImageIO). Copyright 2026 Crescent Authors. MIT License.
// Every platform icon is derived from a 1024 x 1024 master in branding/app-icons/masters; this file does the pixel work.
//   swiftc -O tools/app-icons-image.swift -o <scratch>/app-icons-image
//   app-icons-image scale   <master> <out.png> <px>             the master, resampled to px x px
//   app-icons-image desktop <master> <out.png> <px>             the master inside the macOS plate (824 of 1024, continuous corners,
//                                                               transparent margin, no shadow), same geometry as the Dock icon
//   app-icons-image launcher <master> <out.png> <px> <square|round>   a legacy Android launcher icon: the master cut to a rounded
//                                                               square or a circle that fills the canvas
//   app-icons-image foreground <master> <out.png> <px>          an Android adaptive foreground layer: the master scaled to the
//                                                               72 dp visible area (2/3 of the layer), centred, transparent around it
//   app-icons-image edge <master>                               prints the mean colour of the outer 8 px as #RRGGBB
import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

let srgb = CGColorSpace(name: CGColorSpace.sRGB)!

func fail(_ message: String) -> Never {
    FileHandle.standardError.write(Data((message + "\n").utf8))
    exit(1)
}

func load(_ path: String) -> CGImage {
    guard let source = CGImageSourceCreateWithURL(URL(fileURLWithPath: path) as CFURL, nil),
          let image = CGImageSourceCreateImageAtIndex(source, 0, nil) else { fail("cannot read \(path)") }
    return image
}

func canvas(_ px: Int) -> CGContext {
    guard let context = CGContext(data: nil, width: px, height: px, bitsPerComponent: 8, bytesPerRow: 0, space: srgb,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { fail("cannot make a \(px) px canvas") }
    context.interpolationQuality = .high
    context.setShouldAntialias(true)
    context.clear(CGRect(x: 0, y: 0, width: px, height: px))
    return context
}

func save(_ context: CGContext, _ path: String) {
    guard let image = context.makeImage(),
          let destination = CGImageDestinationCreateWithURL(URL(fileURLWithPath: path) as CFURL, UTType.png.identifier as CFString, 1, nil)
    else { fail("cannot write \(path)") }
    CGImageDestinationAddImage(destination, image, nil)
    guard CGImageDestinationFinalize(destination) else { fail("cannot write \(path)") }
}

/// The continuous-corner plate of the macOS icon grid: a superellipse of exponent 5, the one chromium/crescent/prism_mark.cc draws.
func squircle(_ rect: CGRect) -> CGPath {
    let path = CGMutablePath()
    let steps = 512
    let exponent = 2.0 / 5.0
    for i in 0..<steps {
        let t = 2 * Double.pi * Double(i) / Double(steps)
        let c = cos(t), s = sin(t)
        let x = rect.midX + rect.width / 2 * CGFloat((c < 0 ? -1 : 1) * pow(abs(c), exponent))
        let y = rect.midY + rect.height / 2 * CGFloat((s < 0 ? -1 : 1) * pow(abs(s), exponent))
        if i == 0 { path.move(to: CGPoint(x: x, y: y)) } else { path.addLine(to: CGPoint(x: x, y: y)) }
    }
    path.closeSubpath()
    return path
}

let args = CommandLine.arguments
guard args.count >= 3 else { fail("usage: app-icons-image scale|desktop|launcher|foreground|edge <master> [out.png px [shape]]") }
let image = load(args[2])
guard image.width == 1024, image.height == 1024 else { fail("\(args[2]) must be 1024 x 1024") }

if args[1] == "edge" {
    // Mean of the outermost 8 px, read from an opaque RGBA copy.
    let context = canvas(1024)
    context.draw(image, in: CGRect(x: 0, y: 0, width: 1024, height: 1024))
    guard let data = context.data else { fail("no pixels") }
    let bytes = data.bindMemory(to: UInt8.self, capacity: 1024 * 1024 * 4)
    let stride = context.bytesPerRow
    var sum = [Double](repeating: 0, count: 3)
    var count = 0.0
    for y in 0..<1024 {
        for x in 0..<1024 where x < 8 || x >= 1016 || y < 8 || y >= 1016 {
            for channel in 0..<3 { sum[channel] += Double(bytes[y * stride + x * 4 + channel]) }
            count += 1
        }
    }
    let hex = sum.map { String(format: "%02X", Int((($0 / count)).rounded())) }.joined()
    print("#\(hex)")
    exit(0)
}

guard args.count >= 5, let px = Int(args[4]), px >= 8, px <= 4096 else { fail("need <out.png> <px>") }
let size = CGFloat(px)
let context = canvas(px)
let full = CGRect(x: 0, y: 0, width: size, height: size)

switch args[1] {
case "scale":
    context.draw(image, in: full)
case "desktop":
    let inset = size * 100 / 1024
    let plate = full.insetBy(dx: inset, dy: inset)
    context.addPath(squircle(plate))
    context.clip()
    context.draw(image, in: plate)
case "launcher":
    guard args.count >= 6 else { fail("need square or round") }
    switch args[5] {
    case "round": context.addEllipse(in: full)
    case "square": context.addPath(CGPath(roundedRect: full, cornerWidth: size * 0.18, cornerHeight: size * 0.18, transform: nil))
    default: fail("shape must be square or round")
    }
    context.clip()
    context.draw(image, in: full)
case "foreground":
    let visible = size * 72 / 108
    let inset = (size - visible) / 2
    context.draw(image, in: CGRect(x: inset, y: inset, width: visible, height: visible))
default:
    fail("unknown command \(args[1])")
}
save(context, args[3])
