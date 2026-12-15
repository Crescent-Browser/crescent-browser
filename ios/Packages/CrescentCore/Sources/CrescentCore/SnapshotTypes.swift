import Foundation

// The values the snapshot core (native/core/snapshot, docs/page-snapshots.md) takes and gives. The calls themselves are in `SnapshotCore`.

/// One decoded picture for the writer: straight (not premultiplied) RGBA, 8 bits a channel, rows of exactly `width * 4` bytes. The caller scales it to at most
/// 1000 pixels wide first; the writer scales anything wider down.
public struct SnapshotImage: Sendable, Equatable {
    public enum Kind: Int32, Sendable {
        /// A photo or a video frame: lossy WebP.
        case photo = 0
        /// Text, UI, a chart, flat colour: lossless WebP, unless that comes out over three times the lossy size.
        case graphic = 1
    }

    /// The extractor's `src` for it: what the JSON's `img` and `shot` blocks name.
    public var id: String
    public var kind: Kind
    public var width: Int
    public var height: Int
    public var rgba: Data

    public init(id: String, kind: Kind, width: Int, height: Int, rgba: Data) {
        self.id = id
        self.kind = kind
        self.width = width
        self.height = height
        self.rgba = rgba
    }
}

/// What the writer made: the file, and what it kept of the page.
public struct SnapshotWritten: Sendable, Equatable {
    /// Crescent Snapshot HTML, UTF-8.
    public var html: Data
    public var bytes: Int
    public var images: Int
    public var shots: Int
    /// Pictures and screenshots the size cap left out.
    public var leftOut: Int
    public var text: Int
    /// Codes for what the copy lost or the page showed only part of (`shortened`, `images-left-out`, `images-reduced`, `preview`, `pages:50:312`, …).
    public var notes: [String]

    public init(html: Data, bytes: Int, images: Int, shots: Int, leftOut: Int, text: Int, notes: [String]) {
        self.html = html
        self.bytes = bytes
        self.images = images
        self.shots = shots
        self.leftOut = leftOut
        self.text = text
        self.notes = notes
    }
}

/// A page the writer would not make a snapshot of.
public enum SnapshotWriteError: Error, Equatable, Sendable {
    /// The extractor's JSON was malformed, or named a picture that was not passed.
    case badInput
    /// The JSON is of a newer version than this build writes.
    case badVersion
    /// There was nothing left to keep.
    case noContent
    /// Even with everything reduced the copy is over the cap.
    case tooLarge
    /// The core itself failed (out of memory, misuse): its status name.
    case core(String)
}

/// What a saved file says about itself, read before it is shown.
public struct SnapshotFileInfo: Sendable, Equatable {
    public var major: Int
    public var minor: Int
    /// False for a newer major version: the app needs an update to show it.
    public var canShow: Bool
    public var source: String
    public var captured: String
    public var site: String
    public var title: String
    public var mode: String

    public init(major: Int, minor: Int, canShow: Bool, source: String, captured: String, site: String, title: String, mode: String) {
        self.major = major
        self.minor = minor
        self.canShow = canShow
        self.source = source
        self.captured = captured
        self.site = site
        self.title = title
        self.mode = mode
    }
}
