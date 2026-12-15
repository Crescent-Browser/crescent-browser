#!/usr/bin/env swift
// Renders the Crescent app icon (a faceted crescent from design/tokens.json
// "Prism") to a 1024x1024 PNG. Usage: swift make-icon.swift <out.png> [spectrum|mono]
// This draws the Prism design (spectrum) and its Mono variant. The shipped files are branding/app-icons/masters/prism.png and mono.png;
// to change one, replace the master and run `node tools/app-icons.mjs sync`. (The "daybreak" variant of this script is the retired light-gradient Daybreak; the shipped
// Daybreak is drawn by icon-daybreak.swift in this folder.)
import AppKit
import CoreGraphics

let args = CommandLine.arguments
guard args.count >= 2 else { print("usage: make-icon.swift out.png [variant]"); exit(1) }
let variant = args.count > 2 ? args[2] : "spectrum"
let size = 1024
let space = CGColorSpace(name: CGColorSpace.sRGB)!
guard let ctx = CGContext(data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: 0, space: space,
                          bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else { exit(1) }

func color(_ hex: UInt32) -> CGColor {
    CGColor(srgbRed: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255, blue: CGFloat(hex & 0xFF) / 255, alpha: 1)
}
let bg: (UInt32, UInt32)
let stops: [UInt32]
switch variant {
case "mono": bg = (0x181C28, 0x06070B); stops = [0xF2F4F7, 0xAEB6C2, 0xE8EEF6]
case "daybreak": bg = (0xF4F3EF, 0xE6E5E0); stops = [0x7A5CF0, 0xC08CFF, 0xFF9AB0]
default: bg = (0x181C28, 0x06070B); stops = [0xFFE2B8, 0xFF9AB0, 0xC08CFF, 0x7A5CF0, 0x46D9FF]
}
let full = CGRect(x: 0, y: 0, width: size, height: size)
let background = CGGradient(colorsSpace: space, colors: [color(bg.0), color(bg.1)] as CFArray, locations: [0, 1])!
ctx.drawLinearGradient(background, start: CGPoint(x: 0, y: CGFloat(size)), end: CGPoint(x: CGFloat(size), y: 0), options: [])

// Crescent: outer circle minus an inner circle offset up and to the right.
let c = CGPoint(x: 500, y: 500)
let outer = CGPath(ellipseIn: CGRect(x: c.x - 330, y: c.y - 330, width: 660, height: 660), transform: nil)
let inner = CGPath(ellipseIn: CGRect(x: c.x - 262 + 120, y: c.y - 262 + 90, width: 524, height: 524), transform: nil)
ctx.saveGState()
ctx.addPath(outer)
ctx.addPath(inner)
ctx.clip(using: .evenOdd)
let fill = CGGradient(colorsSpace: space, colors: stops.map(color) as CFArray,
                      locations: stops.indices.map { CGFloat($0) / CGFloat(stops.count - 1) })!
ctx.drawLinearGradient(fill, start: CGPoint(x: 200, y: 800), end: CGPoint(x: 820, y: 180), options: [])
ctx.restoreGState()
// Facet lines give the low-poly look without a mesh renderer.
ctx.saveGState()
ctx.addPath(outer); ctx.addPath(inner); ctx.clip(using: .evenOdd)
ctx.setStrokeColor(CGColor(srgbRed: 1, green: 1, blue: 1, alpha: 0.22))
ctx.setLineWidth(3)
for angle in stride(from: 0.0, to: Double.pi * 2, by: Double.pi / 7) {
    ctx.move(to: c)
    ctx.addLine(to: CGPoint(x: c.x + CGFloat(cos(angle)) * 360, y: c.y + CGFloat(sin(angle)) * 360))
}
ctx.strokePath()
ctx.restoreGState()

guard let image = ctx.makeImage() else { exit(1) }
let rep = NSBitmapImageRep(cgImage: image)
try rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: args[1]))
print("wrote \(args[1]) (\(variant))")
