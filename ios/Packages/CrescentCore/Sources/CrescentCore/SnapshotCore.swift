import CCrescentCore
import Foundation

/// The shared snapshot core (`native/core/snapshot`, docs/page-snapshots.md): the writer that turns the extractor's JSON and the pictures into Crescent Snapshot
/// HTML, and the check of a saved file before it is shown. Swift never writes snapshot HTML itself: one writer means one list of what a copy may hold.
public enum SnapshotCore {
    /// The C interface's version (`CRESCENT_SNAPSHOT_ABI_VERSION`).
    public static var abiVersion: Int { Int(crescent_snapshot_abi_version()) }
    /// The newest file format this build writes and reads (major, minor).
    public static var formatVersion: (major: Int, minor: Int) { (Int(CRESCENT_SNAPSHOT_FORMAT_MAJOR), Int(CRESCENT_SNAPSHOT_FORMAT_MINOR)) }

    /// Writes a snapshot from the extractor's JSON (UTF-8) and the pictures it names, by id. `limits` is nil for the defaults, or JSON overriding some of them
    /// (`{"maxBytes":…, "maxText":…, "maxImages":…, "maxShots":…}`).
    ///
    /// Throws `SnapshotWriteError` for a page the writer refused (what the person should hear is the app's to word) and `CoreError` is never thrown here.
    public static func write(extract: Data, images: [SnapshotImage], limits: String? = nil) throws -> SnapshotWritten {
        // what the C side reads: one pixel is four bytes, a picture's name is text with no NUL in it
        for image in images {
            // (the sides are each up to Int32.max, and their product times four can overflow an Int: checked, not multiplied)
            let pixels = image.width.multipliedReportingOverflow(by: image.height)
            let bytes = pixels.overflow ? nil : pixels.partialValue.multipliedReportingOverflow(by: 4)
            guard image.width > 0, image.height > 0, image.width <= Int(Int32.max), image.height <= Int(Int32.max),
                  let bytes, !bytes.overflow, image.rgba.count == bytes.partialValue, !image.id.utf8.contains(0) else { throw SnapshotWriteError.badInput }
        }
        if let limits, limits.utf8.contains(0) { throw SnapshotWriteError.badInput }
        var html = crescent_buffer(data: nil, size: 0)
        var info = crescent_buffer(data: nil, size: 0)
        defer { crescent_buffer_free(&html); crescent_buffer_free(&info) }
        let status: crescent_status = extract.withUnsafeBytes { json in
            withCImages(images) { cImages in
                let text = json.bindMemory(to: CChar.self).baseAddress ?? UnsafePointer<CChar>(bitPattern: 1)!
                let call = { (limits: UnsafePointer<CChar>?) -> crescent_status in
                    crescent_snapshot_write(text, json.count, cImages.baseAddress, cImages.count, limits, &html, &info)
                }
                return limits.map { $0.withCString { call($0) } } ?? call(nil)
            }
        }
        guard status == CRESCENT_OK else { throw SnapshotWriteError.core(CoreError.name(Int32(status.rawValue))) }
        guard let answer = try? JSON(parsing: bytes(of: info)) else { throw SnapshotWriteError.core("BAD_ANSWER") }
        if answer["ok"]?.bool != true {
            switch answer["error"]?.string {
            case "BAD_INPUT": throw SnapshotWriteError.badInput
            case "BAD_VERSION": throw SnapshotWriteError.badVersion
            case "NO_CONTENT": throw SnapshotWriteError.noContent
            case "TOO_LARGE": throw SnapshotWriteError.tooLarge
            default: throw SnapshotWriteError.core(answer["error"]?.string ?? "UNKNOWN")
            }
        }
        func number(_ key: String) -> Int { Int(answer[key]?.int ?? 0) }
        let notes: [String]
        if case .array(let items)? = answer["notes"] { notes = items.compactMap(\.string) } else { notes = [] }
        return SnapshotWritten(html: bytes(of: html), bytes: number("bytes"), images: number("images"), shots: number("shots"),
                               leftOut: number("leftOut"), text: number("text"), notes: notes)
    }

    /// What a saved file says about itself, read before it is shown: nil for a file that is not a Crescent snapshot. `canShow` is false for a newer major
    /// version (the app needs an update to show it).
    public static func inspect(_ file: Data) throws -> SnapshotFileInfo? {
        var info = crescent_buffer(data: nil, size: 0)
        defer { crescent_buffer_free(&info) }
        let status: crescent_status = file.withUnsafeBytes { raw in
            crescent_snapshot_inspect(raw.bindMemory(to: UInt8.self).baseAddress ?? UnsafePointer<UInt8>(bitPattern: 1)!, raw.count, &info)
        }
        guard status == CRESCENT_OK else { throw CoreError.status(Int(status.rawValue), CoreError.name(Int32(status.rawValue))) }
        guard let answer = try? JSON(parsing: bytes(of: info)), answer["ok"]?.bool == true else { return nil }
        return SnapshotFileInfo(major: Int(answer["major"]?.int ?? 0), minor: Int(answer["minor"]?.int ?? 0), canShow: answer["canShow"]?.bool ?? false,
                                source: answer["source"]?.string ?? "", captured: answer["captured"]?.string ?? "", site: answer["site"]?.string ?? "",
                                title: answer["title"]?.string ?? "", mode: answer["mode"]?.string ?? "")
    }

    // MARK: Plumbing

    private static func bytes(of buffer: crescent_buffer) -> Data {
        buffer.data.map { Data(bytes: $0, count: buffer.size) } ?? Data()
    }

    /// The pictures as the C interface wants them, for the length of `body`: each name as C text and each picture's pixels where they are (no copy: a
    /// picture is up to four megabytes and there may be sixty).
    private static func withCImages<R>(_ images: [SnapshotImage], _ body: (UnsafeBufferPointer<crescent_snapshot_image>) -> R) -> R {
        var cImages: [crescent_snapshot_image] = []
        cImages.reserveCapacity(images.count)
        var names: [UnsafeMutablePointer<CChar>] = []
        defer { names.forEach { free($0) } }
        func step(_ index: Int) -> R {
            if index == images.count { return cImages.withUnsafeBufferPointer(body) }
            let image = images[index]
            return image.rgba.withUnsafeBytes { raw in
                let name = strdup(image.id)!
                names.append(name)
                cImages.append(crescent_snapshot_image(id: name, kind: crescent_snapshot_image_kind(rawValue: UInt32(image.kind.rawValue)),
                                                       width: Int32(image.width), height: Int32(image.height),
                                                       rgba: raw.bindMemory(to: UInt8.self).baseAddress))
                return step(index + 1)
            }
        }
        return step(0)
    }
}
