import CrescentCore
import SwiftUI
import UniformTypeIdentifiers

/// The vault's backup bundle (SPEC 11), as a file the person can keep. It holds the vault's state sealed under the vault's own keys and the chain
/// of devices; it opens only with the Recovery Kit the desktop made, and with it restores the vault when every device is lost. The phone only
/// writes it: creating and confirming the Kit, and restoring from it, are the desktop's.
enum SyncBackup {
    enum Failure: Error, Equatable {
        case noBackupYet
        /// The core would not make a snapshot of what this phone has confirmed (it has not caught up with the journal, or has stopped at an entry it cannot verify):
        /// the bundle would be made from the last one it made, which may not have the latest changes, and says nothing of it.
        case notCurrent(String)
    }

    /// A fresh snapshot of what this phone has confirmed, and the backup bundle made from it, as JSON.
    static func data(from core: SyncCore) async throws -> Data {
        let fresh = try await core.snapshot()
        guard fresh.isOK else { throw Failure.notCurrent(fresh["message"]?.string ?? fresh.errorCode ?? "the phone has not caught up") }
        let answer = try await core.exportBackup()
        guard answer.isOK, let backup = answer["backup"] else { throw Failure.noBackupYet }
        return backup.serialized()
    }

    static var filename: String {
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.dateFormat = "yyyy-MM-dd"
        return "Crescent vault backup \(formatter.string(from: Date()))"
    }
}

/// The file the share sheet's Save to Files writes.
struct BackupDocument: FileDocument {
    static let readableContentTypes: [UTType] = [.json]
    var data: Data

    init(data: Data) { self.data = data }
    init(configuration: ReadConfiguration) throws { data = configuration.file.regularFileContents ?? Data() }
    func fileWrapper(configuration: WriteConfiguration) throws -> FileWrapper { FileWrapper(regularFileWithContents: data) }
}
