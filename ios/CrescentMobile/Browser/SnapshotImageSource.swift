import CrescentCore
import Foundation
import WebKit

/// The bytes of a page image for a Snapshot (docs/page-snapshots-ios.md, section 2, step 3), in this order:
/// 1. the image as the page loaded it, read in the extractor's own world (a canvas copy: works for images of the page's own origin and for ones that allow
///    it, and gives the picture at its natural size, not as it is cropped or covered on the screen);
/// 2. else the address fetched with no cookies at all (never the person's: a signed-in image simply is not fetched this way);
/// 3. else nil, and the screenshot of its area takes its place.
@MainActor
enum SnapshotImageSource {
    /// The most bytes one image may be (an image address that answers with more is not kept as a picture).
    static let maxBytes = 5 * 1024 * 1024
    /// What one image may take to read or fetch.
    static let seconds = 5.0

    static func image(for asset: SnapshotExtractor.Asset, in webView: WKWebView, deadline: Date) async -> SnapshotImage? {
        guard let address = asset.url, !address.isEmpty else { return nil }
        // an address that is itself the data
        if address.hasPrefix("data:") { return decode(dataURL: address, asset: asset) }
        if let loaded = await within(deadline, { await loadedImage(address, as: asset.kind, in: webView) }), let image = decode(dataURL: loaded, asset: asset) { return image }
        guard let url = URL(string: address), ["http", "https"].contains(url.scheme?.lowercased() ?? "") else { return nil }
        guard let data = await within(deadline, { try? await SnapshotTaker.fetchWithoutCookies(url, maxBytes: maxBytes, tooLarge: "") }) else { return nil }
        return SnapshotRaster.image(id: asset.id, from: data, mimeType: nil, kind: asset.kind)
    }

    private static func within<T: Sendable>(_ deadline: Date, _ operation: @escaping @MainActor () async -> T?) async -> T? {
        let left = deadline.timeIntervalSinceNow
        guard left > 0 else { return nil }
        return await SnapshotExtractor.within(min(seconds, left), operation)
    }

    /// The image as a `data:` address, drawn from the page's own copy of it: PNG for a graphic, JPEG for a photo (large photos are scaled to the width the copy keeps).
    private static func loadedImage(_ address: String, as kind: SnapshotImage.Kind, in webView: WKWebView) async -> String? {
        // at most 1000 wide (what the copy keeps) and 6000 tall: a very tall picture must not become tens of megabytes in the page's process
        let body = """
        const image = [...document.images].find((i) => i.currentSrc === url || i.src === url);
        if (!image || !image.complete || image.naturalWidth < 1) return null;
        const k = Math.min(1, 1000 / image.naturalWidth, 6000 / image.naturalHeight);
        const w = Math.max(1, Math.round(image.naturalWidth * k)), h = Math.max(1, Math.round(image.naturalHeight * k));
        const canvas = document.createElement('canvas');
        canvas.width = w; canvas.height = h;
        canvas.getContext('2d').drawImage(image, 0, 0, w, h);
        try { return canvas.toDataURL(png ? 'image/png' : 'image/jpeg', 0.92); } catch (e) { return null; }   // a picture the page may not read
        """
        return try? await webView.callAsyncJavaScript(body, arguments: ["url": address, "png": kind == .graphic], in: nil, contentWorld: SnapshotExtractor.world) as? String
    }

    /// `data:image/…;base64,…` to a writer picture.
    static func decode(dataURL: String, asset: SnapshotExtractor.Asset) -> SnapshotImage? {
        guard dataURL.hasPrefix("data:"), let comma = dataURL.firstIndex(of: ",") else { return nil }
        let header = dataURL[dataURL.index(dataURL.startIndex, offsetBy: 5)..<comma]
        guard header.hasSuffix(";base64"), let data = Data(base64Encoded: String(dataURL[dataURL.index(after: comma)...])), data.count <= maxBytes * 2 else { return nil }
        return SnapshotRaster.image(id: asset.id, from: data, mimeType: String(header.split(separator: ";").first ?? ""), kind: asset.kind)
    }
}
