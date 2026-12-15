import CoreGraphics
import CrescentCore
import Foundation
import UIKit
import WebKit

/// Screenshots of the parts of a page the extractor lists as assets (docs/page-snapshots-ios.md, section 2, step 3): a rectangle in CSS pixels from the top
/// left of the document, which may be taller than the screen. The page is scrolled a screen at a time, each screen is taken once with `takeSnapshot`, and
/// each asset's rectangle is cut out of the screens it spans and put together. Only what is drawn is captured, so every screen is scrolled into view and
/// waited for first. The page's fixed and sticky elements are hidden for all of it, and the page goes back to where it was.
@MainActor
enum SnapshotShots {
    /// Where the page's visual viewport is, in CSS pixels, once a scroll has settled.
    struct Viewport: Equatable {
        var left: Double
        var top: Double
        var width: Double
        var height: Double
    }

    /// Where the visual viewport begins in a picture of the web view, in pixels from its top: the page's own area starts below any inset the scroll view keeps
    /// (the status bar, when the web view does not ignore the safe area).
    static func topOfViewport(inset points: Double, boundsWidth: Double, frameWidth: Double) -> Double {
        points * frameWidth / max(1, boundsWidth)
    }

    /// A growing picture of one asset: `scale` pixels to a CSS pixel, filled screen by screen.
    private final class Canvas {
        let asset: SnapshotExtractor.Asset
        let scale: Double
        let width: Int
        let height: Int
        let context: CGContext?

        /// `SnapshotShots.maxCanvasHeight` keeps a very tall part from growing without limit (the extractor limits a screenshot's height; a page image has none).
        init(_ asset: SnapshotExtractor.Asset, scale wanted: Double) {
            self.asset = asset
            scale = min(wanted, SnapshotShots.maxCanvasHeight / max(1, asset.rect.height))
            width = max(1, Int((asset.rect.width * scale).rounded()))
            height = max(1, Int((asset.rect.height * scale).rounded()))
            context = CGContext(data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4,
                                space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        }

        /// The part of this asset's rectangle that is on the screen `frame` (taken at `viewport`), cut out of it and put in its place.
        func fill(from frame: CGImage, viewport: Viewport, frameScale: Double, topInset: Double) {
            guard let context else { return }
            let r = asset.rect
            let left = max(r.minX, viewport.left), right = min(r.maxX, viewport.left + viewport.width)
            let top = max(r.minY, viewport.top), bottom = min(r.maxY, viewport.top + viewport.height)
            guard right > left, bottom > top else { return }
            let source = CGRect(x: (left - viewport.left) * frameScale, y: topInset + (top - viewport.top) * frameScale,
                                width: (right - left) * frameScale, height: (bottom - top) * frameScale).integral
            guard let piece = frame.cropping(to: source.intersection(CGRect(x: 0, y: 0, width: frame.width, height: frame.height))) else { return }
            // CoreGraphics counts from the bottom: the rectangle's top is the canvas's top
            let target = CGRect(x: (left - r.minX) * scale, y: Double(height) - (bottom - r.minY) * scale, width: (right - left) * scale, height: (bottom - top) * scale)
            context.interpolationQuality = .high
            context.draw(piece, in: target)
        }

        var image: CGImage? { context?.makeImage() }
    }

    /// The most screens one page is scrolled through (a very long page's assets past this are left out; the writer says what it could not keep).
    static let maxScreens = 60
    /// The tallest a picture of one part may be, in pixels.
    nonisolated static let maxCanvasHeight = 6000.0
    /// The most one scroll and one picture of a screen may take.
    static let screenSeconds = 6.0
    /// The most reading the page images may take, and the most all the screenshots may take after that: each phase has its own time, so slow images cannot
    /// leave the screenshots (video, canvas, frames) none. (The plan's capture time of 20 s is the extractor's settle, scroll and write; this is the pictures'.)
    static let imageSeconds = 8.0
    static let shotSeconds = 12.0

    /// A picture of each asset the page could give, by the id the extractor named it (an asset that could not be taken is left out; the writer says so).
    /// A page image is read from the page, or fetched with no cookies (`SnapshotImageSource`); only what that cannot give, and every screenshot of a part
    /// that is not text, is taken from the screen.
    static func capture(_ assets: [SnapshotExtractor.Asset], in webView: WKWebView, images imageSeconds: Double = imageSeconds,
                        screenshots shotSeconds: Double = shotSeconds) async -> [SnapshotImage] {
        guard !assets.isEmpty else { return [] }
        let imageDeadline = Date().addingTimeInterval(imageSeconds)
        var pictures: [String: SnapshotImage] = [:]
        for asset in assets where !asset.isShot && Date() < imageDeadline {
            if let picture = await SnapshotImageSource.image(for: asset, in: webView, deadline: imageDeadline) { pictures[asset.id] = picture }
        }
        let needScreen = assets.filter { pictures[$0.id] == nil }
        if !needScreen.isEmpty {
            let deadline = Date().addingTimeInterval(shotSeconds)
            for picture in await screenshots(of: needScreen, in: webView, deadline: deadline) { pictures[picture.id] = picture }
        }
        return assets.compactMap { pictures[$0.id] }
    }

    /// Scrolls through the page a screen at a time and takes the assets from the screens they span, with the page's fixed and sticky elements hidden. The page
    /// is put back where it was, the fixed elements shown and the finger back on it, whatever happened in between.
    private static func screenshots(of assets: [SnapshotExtractor.Asset], in webView: WKWebView, deadline: Date) async -> [SnapshotImage] {
        // a page that is not on screen draws nothing: there is nothing to take, and nothing to wait for
        guard webView.window != nil else { return [] }
        let wasInteractive = webView.isUserInteractionEnabled
        webView.isUserInteractionEnabled = false                    // a finger on the page now would move it between screens
        // where the page is now: without it the page could not be put back, so nothing is scrolled
        guard let start = await SnapshotExtractor.within(screenSeconds, { await viewport(in: webView, scrollingTo: nil) }) else {
            webView.isUserInteractionEnabled = wasInteractive
            return []
        }
        await SnapshotExtractor.hideFixed(true, in: webView)
        let pictures = await takeScreens(of: assets, in: webView, deadline: deadline)
        await SnapshotExtractor.hideFixed(false, in: webView)
        _ = await SnapshotExtractor.within(screenSeconds) { await viewport(in: webView, scrollingTo: CGPoint(x: start.left, y: start.top)) }
        webView.isUserInteractionEnabled = wasInteractive
        return pictures
    }

    /// Fills each asset's canvas from the screens it spans, and hands each over as soon as it is whole (so only the parts in view are held). A part the time
    /// ran out on, or the page left the screen on, is not whole and is left out.
    private static func takeScreens(of assets: [SnapshotExtractor.Asset], in webView: WKWebView, deadline: Date) async -> [SnapshotImage] {
        var finished: [SnapshotImage] = []
        var open: [String: Canvas] = [:]
        var done: Set<String> = []                                          // handed over: a later screen that overlaps it must not make it again
        let ordered = assets.sorted { $0.rect.minY < $1.rect.minY }
        let reach = ordered.map { $0.rect.maxY }.max() ?? 0
        var y = max(0, ordered[0].rect.minY)
        var previousTop = -1.0
        for _ in 0..<maxScreens {
            // a page that is not on screen draws nothing (it waits for the next frame for ever): stop rather than hold the capture
            guard !Task.isCancelled, Date() < deadline, webView.window != nil,
                  let port = await SnapshotExtractor.within(screenSeconds, { await viewport(in: webView, scrollingTo: CGPoint(x: 0, y: y)) }), port.width > 0 else { break }
            guard let frame = await stableScreen(of: webView) else { break }
            let frameScale = Double(frame.width) / port.width               // pixels to a CSS pixel
            let topInset = topOfViewport(inset: Double(webView.scrollView.adjustedContentInset.top), boundsWidth: Double(webView.bounds.width), frameWidth: Double(frame.width))
            for asset in ordered where !done.contains(asset.id) && asset.rect.maxY > port.top && asset.rect.minY < port.top + port.height {
                let canvas = open[asset.id] ?? Canvas(asset, scale: min(frameScale, 1000 / max(1, asset.rect.width)))
                open[asset.id] = canvas
                canvas.fill(from: frame, viewport: port, frameScale: frameScale, topInset: topInset)
                if asset.rect.maxY <= port.top + port.height + 0.5 {      // its last screen: whole now
                    open[asset.id] = nil
                    done.insert(asset.id)
                    if let image = canvas.image, let decoded = SnapshotRaster.rgba(from: image) {
                        finished.append(SnapshotImage(id: asset.id, kind: asset.kind, width: decoded.width, height: decoded.height, rgba: decoded.rgba))
                    }
                }
            }
            let next = port.top + port.height
            if next >= reach || port.top <= previousTop { break }          // everything is covered, or the page cannot scroll any further
            previousTop = port.top
            y = next
        }
        return finished
    }

    /// The screen, once it has stopped changing: a picture taken right after a scroll can still show the page where it was (the screen takes a moment, longer on a
    /// busy phone, to catch up with a scroll the page has already made), so the screen is taken again until two pictures in a row are alike. A page that never
    /// settles (a video playing, a carousel) is taken as it is after a few tries.
    private static func stableScreen(of webView: WKWebView) async -> CGImage? {
        var previous: [UInt8]?
        var last: CGImage?
        for _ in 0..<5 {
            guard let frame = await SnapshotExtractor.within(screenSeconds, { await screen(of: webView) }) else { return last }
            let now = signature(of: frame)
            if let previous, previous == now { return frame }
            previous = now
            last = frame
            try? await Task.sleep(for: .milliseconds(40))
        }
        return last
    }

    /// A small picture of a frame, to tell whether two are alike.
    private static func signature(of frame: CGImage) -> [UInt8] {
        let width = 48, height = 96
        var bytes = [UInt8](repeating: 0, count: width * height * 4)
        bytes.withUnsafeMutableBytes { raw in
            guard let context = CGContext(data: raw.baseAddress, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4,
                                          space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return }
            context.interpolationQuality = .low
            context.draw(frame, in: CGRect(x: 0, y: 0, width: width, height: height))
        }
        return bytes
    }

    /// The web view as it is drawn now.
    private static func screen(of webView: WKWebView) async -> CGImage? {
        let configuration = WKSnapshotConfiguration()
        configuration.afterScreenUpdates = true
        return (try? await webView.takeSnapshot(configuration: configuration))?.cgImage
    }

    /// Scrolls the page to `point` (when given; CSS pixels from the top left of the document), waits two frames for it to draw, and says where the visual
    /// viewport is. The scroll is made on the scroll view, not by the page: a snapshot is cut from the scroll position the screen knows, and a scroll the page
    /// makes on its own reaches the screen a moment later (longer on a busy phone), so a picture taken then showed the page where it had been.
    private static func viewport(in webView: WKWebView, scrollingTo point: CGPoint?) async -> Viewport? {
        if let point, let current = await readViewport(in: webView) {
            let pointsPerPixel = webView.bounds.width / max(1, current.width)
            let scroll = webView.scrollView
            let inset = scroll.adjustedContentInset
            let lowest = -inset.top
            let highest = max(lowest, scroll.contentSize.height - scroll.bounds.height + inset.bottom)
            scroll.setContentOffset(CGPoint(x: scroll.contentOffset.x, y: min(max(point.y * pointsPerPixel - inset.top, lowest), highest)), animated: false)
        }
        return await readViewport(in: webView)
    }

    /// Where the visual viewport is, after two frames of the page's own.
    private static func readViewport(in webView: WKWebView) async -> Viewport? {
        let body = """
        await new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));
        const v = window.visualViewport;
        return v ? [v.pageLeft, v.pageTop, v.width, v.height] : [window.scrollX, window.scrollY, window.innerWidth, window.innerHeight];
        """
        guard let values = try? await webView.callAsyncJavaScript(body, arguments: [:], in: nil, contentWorld: SnapshotExtractor.world) as? [NSNumber],
              values.count == 4 else { return nil }
        return Viewport(left: values[0].doubleValue, top: values[1].doubleValue, width: values[2].doubleValue, height: values[3].doubleValue)
    }
}
