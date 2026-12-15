import CrescentCore
import Foundation

/// A picture's own address as a snapshot (docs/page-snapshots.md, section 2): kept when it decodes within the limits (over 25 MB or 50 megapixels it is
/// refused), written as one figure with the picture's name as its caption.
enum SnapshotImagePage {
    static let maxBytes = 25 * 1024 * 1024

    static func input(image data: Data, mimeType: String?, url: URL, capturedAt: Date = Date()) -> Result<SnapshotInput, SnapshotRefusal> {
        guard data.count <= maxBytes else { return .failure(.init(message: "This picture is too large to save a small copy of.")) }
        guard let image = SnapshotRaster.image(id: "i1", from: data, mimeType: mimeType) else {
            return .failure(.init(message: "This picture is too large to save a small copy of, or can’t be read."))
        }
        let name = url.deletingPathExtension().lastPathComponent.removingPercentEncoding ?? url.lastPathComponent
        let json = SnapshotJSON.document(url: url, title: name, site: URLResolver.displayHost(url), capturedAt: capturedAt, notes: [],
                                         blocks: [SnapshotJSON.figure(imageID: "i1", alt: name)])
        return .success(SnapshotInput(extract: json, images: [image]))
    }
}
