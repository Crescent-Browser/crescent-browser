// swift-tools-version: 6.0
import PackageDescription

// CrescentCore: Swift access to the shared sync core in `native/core/sync` (protocol v2, #64, #65).
//
// SwiftPM cannot compile sources outside the package root, so `Sources/CCrescentCore/native/core` is a
// symlink to the repo's `native/core` directory. The C++ is compiled from the one source of truth; nothing
// is copied. The core's only interface is the C header `crescent_sync.h`, so Swift needs no C++ interop.

/// The library sources of the core: exactly the lines of `native/core/sync/sources.txt` and `native/core/snapshot/sources.txt` (a test checks both).
/// `test/`, `tools/`, `providers/` and the desktop-only files are not part of the library.
let coreSources = [
    "native/core/sync/bytes.cc",
    "native/core/sync/client.cc",
    "native/core/sync/core.cc",
    "native/core/sync/crescent_sync.cc",
    "native/core/sync/crypto.cc",
    "native/core/sync/envelope.cc",
    "native/core/sync/hosting_transfer.cc",
    "native/core/sync/hub.cc",
    "native/core/sync/hub_hosting.cc",
    "native/core/sync/hub_client.cc",
    "native/core/sync/hub_move.cc",
    "native/core/sync/hub_server.cc",
    "native/core/sync/json.cc",
    "native/core/sync/kit.cc",
    "native/core/sync/membership.cc",
    "native/core/sync/model.cc",
    "native/core/sync/pairing.cc",
    "native/core/sync/pos.cc",
    "native/core/sync/replica.cc",
    "native/core/sync/store.cc",
    "native/core/sync/transport.cc",
    // the snapshot core: the writer, its WebP encoder (libwebp, the CWebP target) and the C interface
    "native/core/snapshot/snapshot.cc",
    "native/core/snapshot/webp.cc",
    "native/core/snapshot/crescent_snapshot.cc",
]

let package = Package(
    name: "CrescentCore",
    platforms: [.iOS(.v17), .macOS(.v14)],
    products: [
        .library(name: "CrescentCore", targets: ["CrescentCore"]),
    ],
    targets: [
        // libwebp, vendored at the revision Chromium ships (see Sources/CWebP/README.crescent.md): the snapshot core's WebP encoder. The settings the
        // core encodes with are the desktop's (native/core/snapshot/webp.h), so a snapshot looks the same whichever device took it.
        .target(
            name: "CWebP",
            path: "Sources/CWebP",
            sources: ["src/dec", "src/dsp", "src/enc", "src/utils", "sharpyuv"],
            publicHeadersPath: "include",
            cSettings: [
                .headerSearchPath("."),  // libwebp includes its own files as "src/…" and "sharpyuv/…"
            ]
        ),
        .target(
            name: "CCrescentCore",
            dependencies: ["CWebP"],
            path: "Sources/CCrescentCore",
            sources: coreSources,
            publicHeadersPath: "include",
            cxxSettings: [
                .headerSearchPath("."),  // so "native/core/sync/…" resolves through the symlink
            ]
        ),
        .target(
            name: "CrescentCore",
            dependencies: ["CCrescentCore"],
            path: "Sources/CrescentCore"
        ),
        .testTarget(
            name: "CrescentCoreTests",
            dependencies: ["CrescentCore"],
            path: "Tests/CrescentCoreTests"
        ),
    ],
    cxxLanguageStandard: .cxx20
)
