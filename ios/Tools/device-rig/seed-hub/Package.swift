// swift-tools-version: 6.0
import PackageDescription

// A test tool (never shipped): it pairs a fake phone with a running crescent_dev_hub and publishes snapshots the way the desktop does, so a real
// iPhone can read them from the computer. See ../README.md.
let package = Package(
    name: "seed-hub",
    platforms: [.macOS(.v14)],
    dependencies: [.package(path: "../../../Packages/CrescentCore")],
    targets: [
        .executableTarget(name: "seed-hub", dependencies: [.product(name: "CrescentCore", package: "CrescentCore")], path: "Sources/seed-hub"),
    ]
)
