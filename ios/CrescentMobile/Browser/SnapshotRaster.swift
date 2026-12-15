import CoreGraphics
import CrescentCore
import Foundation
import ImageIO

/// Pictures for the snapshot writer: decoded, scaled to at most 1000 pixels wide, as straight RGBA (docs/page-snapshots-ios.md, section 2, step 3).
/// The writer encodes WebP; the phone only decodes and scales.
enum SnapshotRaster {
    /// The widest a picture goes in a snapshot.
    static let maxWidth = 1000
    /// Beyond this a picture is refused rather than decoded (50 megapixels, as the writer takes at most).
    static let maxPixels = 50_000_000

    struct Decoded {
        var width: Int
        var height: Int
        var rgba: Data
    }

    /// Draws `image` at most `maxWidth` pixels wide into 8-bit RGBA with straight alpha (CoreGraphics draws premultiplied; this undoes it).
    static func rgba(from image: CGImage, maxWidth: Int = SnapshotRaster.maxWidth) -> Decoded? {
        guard image.width > 0, image.height > 0, image.width * image.height <= maxPixels else { return nil }
        let scale = min(1.0, Double(maxWidth) / Double(image.width))
        let width = max(1, Int((Double(image.width) * scale).rounded()))
        let height = max(1, Int((Double(image.height) * scale).rounded()))
        guard let space = CGColorSpace(name: CGColorSpace.sRGB) else { return nil }
        var data = Data(count: width * height * 4)
        let drawn = data.withUnsafeMutableBytes { raw -> Bool in
            guard let context = CGContext(data: raw.baseAddress, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4,
                                          space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return false }
            context.interpolationQuality = .high
            context.draw(image, in: CGRect(x: 0, y: 0, width: width, height: height))
            unpremultiply(raw.bindMemory(to: UInt8.self))
            return true
        }
        return drawn ? Decoded(width: width, height: height, rgba: data) : nil
    }

    /// Premultiplied to straight alpha, in place: a transparent pixel is black, an opaque one is left as it is.
    static func unpremultiply(_ pixels: UnsafeMutableBufferPointer<UInt8>) {
        var index = 0
        while index + 3 < pixels.count {
            let alpha = Int(pixels[index + 3])
            if alpha == 0 {
                pixels[index] = 0; pixels[index + 1] = 0; pixels[index + 2] = 0
            } else if alpha < 255 {
                for channel in 0..<3 { pixels[index + channel] = UInt8(min(255, (Int(pixels[index + channel]) * 255 + alpha / 2) / alpha)) }
            }
            index += 4
        }
    }

    /// The first frame of an encoded picture (JPEG, PNG, GIF, WebP, HEIC…), or nil when it cannot be read or is too big.
    static func decode(_ data: Data) -> CGImage? {
        guard let source = CGImageSourceCreateWithData(data as CFData, [kCGImageSourceShouldCache: false] as CFDictionary),
              CGImageSourceGetCount(source) > 0,
              let properties = CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any],
              let width = properties[kCGImagePropertyPixelWidth] as? Int, let height = properties[kCGImagePropertyPixelHeight] as? Int,
              width > 0, height > 0, width * height <= maxPixels else { return nil }
        return CGImageSourceCreateImageAtIndex(source, 0, nil)
    }

    /// A photo (lossy) or a graphic (lossless first) by what the file is: JPEG and HEIC are photos; PNG, GIF and the rest are flat colour more often than not.
    static func kind(forType type: String?) -> SnapshotImage.Kind {
        let type = (type ?? "").lowercased()
        return type.contains("jpeg") || type.contains("jpg") || type.contains("heic") || type.contains("heif") ? .photo : .graphic
    }

    /// A writer picture from encoded bytes, or nil (unreadable, or too big). `kind` is the extractor's word for it, else the type's.
    static func image(id: String, from data: Data, mimeType: String?, kind: SnapshotImage.Kind? = nil) -> SnapshotImage? {
        guard let decoded = decode(data), let scaled = rgba(from: decoded) else { return nil }
        return SnapshotImage(id: id, kind: kind ?? Self.kind(forType: mimeType), width: scaled.width, height: scaled.height, rgba: scaled.rgba)
    }
}
