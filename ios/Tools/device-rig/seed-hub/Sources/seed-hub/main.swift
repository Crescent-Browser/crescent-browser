import CrescentCore
import Foundation

func argument(_ name: String) -> String? {
    guard let i = CommandLine.arguments.firstIndex(of: name), CommandLine.arguments.indices.contains(i + 1) else { return nil }
    return CommandLine.arguments[i + 1]
}

func noise(_ w: Int, _ h: Int, seed: UInt64) -> Data {
    var state = seed
    var data = Data(count: w * h * 4)
    data.withUnsafeMutableBytes { raw in
        let p = raw.bindMemory(to: UInt8.self)
        for i in 0..<(w * h) {
            state = state &* 6364136223846793005 &+ 1442695040888963407
            p[i * 4] = UInt8(truncatingIfNeeded: state >> 33)
            p[i * 4 + 1] = UInt8(truncatingIfNeeded: state >> 41)
            p[i * 4 + 2] = UInt8(truncatingIfNeeded: state >> 49)
            p[i * 4 + 3] = 255
        }
    }
    return data
}

func gradient(_ w: Int, _ h: Int) -> Data {
    var data = Data(count: w * h * 4)
    data.withUnsafeMutableBytes { raw in
        let p = raw.bindMemory(to: UInt8.self)
        for y in 0..<h { for x in 0..<w {
            let i = (y * w + x) * 4
            p[i] = UInt8(40 + x * 200 / w); p[i + 1] = UInt8(60 + y * 150 / h); p[i + 2] = 210; p[i + 3] = 255
        } }
    }
    return data
}

guard let code = argument("--code") else { print("usage: seed-hub --code <crescent-pair://…>"); exit(2) }
let crypto = CryptoProvider()
let key = crypto.generateSoftwareKey()
let core = try await SyncCore.open(crypto: crypto, store: SQLiteStore(inMemory: MemorySealer()))
let set = try await core.setDeviceKey(handle: key.handle, publicKey: key.publicKey)
let device = set["device"]!.string!
let client = HubClient(core: core, crypto: crypto, keyHandle: key.handle, deviceID: device)
try await client.restore()
let started = try await client.pairStart(code: code, deviceName: "Seed (fake phone)")
guard case .pending = started else { print("pairing did not start: \(started)"); exit(1) }
var progress = try await client.pairPoll()
for _ in 0..<60 where progress != .approved { try await Task.sleep(for: .milliseconds(500)); progress = try await client.pairPoll() }
guard progress == .approved else { print("not approved: \(progress)"); exit(1) }
var report = try await client.sync()
guard report.ok else { print("first sync: \(report)"); exit(1) }
let status = try await core.status()
let vault = status["vault"]!.string!
let view = try await core.viewJSON()
guard let space = (view["state"]?["nodes"]?.array ?? []).first(where: { $0["type"]?.string == "space" })?["id"]?.string else { print("no Space on the Hub: send `pin https://example.com/ Example` to it first"); exit(1) }

struct Seed { var title: String; var url: String; var mode: String; var json: String; var images: [SnapshotImage] }
let now = Int64(Date().timeIntervalSince1970 * 1000)
let filler = (1...25).map { #"{"t":"p","c":["Paragraph \#($0): this copy was taken on another device and read here from your computer, so there is enough text to scroll."]}"# }.joined(separator: ",")
var seeds: [Seed] = []
func small(_ title: String, _ slug: String) -> Seed {
    Seed(title: title, url: "https://example.com/\(slug)", mode: "page", json: """
    {"v":1,"mode":"page","url":"https://example.com/\(slug)","title":"\(title)","site":"The Daily Example","capturedAt":\(now),"blocks":[
     {"t":"p","c":["\(title): a small copy for one test, taken on another device."]},
     {"t":"figure","c":[{"t":"img","src":"i1","alt":"A picture"},{"t":"figcaption","c":["A picture"]}]},\(filler)]}
    """, images: [SnapshotImage(id: "i1", kind: .graphic, width: 240, height: 160, rgba: gradient(240, 160))])
}
if CommandLine.arguments.contains("--batch7") {
    for (title, slug) in [("T4 Airplane 1", "t4-airplane-1"), ("T4 Airplane 2", "t4-airplane-2"), ("T4 Hub-off 1", "t4-hub-off-1"), ("T4 Hub-off 2", "t4-hub-off-2"),
                          ("T4 Wi-Fi-off 1", "t4-wifi-off-1"), ("T4 Local Network 1", "t4-local-network-1"), ("T4 Local Network 2", "t4-local-network-2"),
                          ("T4 Spare 1", "t4-spare-1"), ("T4 Spare 2", "t4-spare-2")] { seeds.append(small(title, slug)) }
} else if CommandLine.arguments.contains("--batch6") {
    for (title, slug) in [("T3 Spare 1", "t3-spare-1"), ("T3 Spare 2", "t3-spare-2"), ("T3 Spare 3", "t3-spare-3"), ("T3 Spare 4", "t3-spare-4")] { seeds.append(small(title, slug)) }
} else if CommandLine.arguments.contains("--batch5") {
    for (title, slug) in [("T3 Airplane 1", "t3-airplane-1"), ("T3 Airplane 2", "t3-airplane-2"), ("T3 Hub-off 1", "t3-hub-off-1"), ("T3 Hub-off 2", "t3-hub-off-2"),
                          ("T3 Wi-Fi-off 1", "t3-wifi-off-1"), ("T3 Local Network 1", "t3-local-network-1"), ("T3 Local Network 2", "t3-local-network-2"),
                          ("T3 Extra 1", "t3-extra-1"), ("T3 Extra 2", "t3-extra-2")] { seeds.append(small(title, slug)) }
} else if CommandLine.arguments.contains("--batch4") {
    for (title, slug) in [("NEW Airplane 1", "new-airplane-1"), ("NEW Airplane 2", "new-airplane-2"), ("NEW Hub-off 1", "new-hub-off-1"), ("NEW Hub-off 2", "new-hub-off-2"),
                          ("NEW Wi-Fi-off 1", "new-wifi-off-1"), ("NEW Wi-Fi-off 2", "new-wifi-off-2"), ("NEW Local Network 1", "new-local-network-1"),
                          ("NEW File-gone 1", "new-file-gone-1"), ("NEW Extra 1", "new-extra-1")] { seeds.append(small(title, slug)) }
} else if CommandLine.arguments.contains("--batch3") {
    for (title, slug) in [("Retest A", "retest-a"), ("Retest B", "retest-b"), ("Retest C", "retest-c"), ("Retest D", "retest-d"), ("Retest E", "retest-e"), ("Retest F", "retest-f")] { seeds.append(small(title, slug)) }
} else if CommandLine.arguments.contains("--batch2") {
    // about 9 MB (twenty photographs that do not compress), so a load on a 15 Mbps link lasts long enough to see its progress and to cancel
    var photos: [SnapshotImage] = []
    var figs: [String] = []
    for k in 1...20 { photos.append(SnapshotImage(id: "p\(k)", kind: .photo, width: 1000, height: 1000, rgba: noise(1000, 1000, seed: UInt64(k) * 104729))); figs.append(#"{"t":"figure","c":[{"t":"img","src":"p\#(k)","alt":"Photo \#(k)"},{"t":"figcaption","c":["Photo \#(k)"]}]}"#) }
    seeds.append(Seed(title: "Cancel test (about 9 MB)", url: "https://example.com/cancel-test", mode: "page", json: """
    {"v":1,"mode":"page","url":"https://example.com/cancel-test","title":"Cancel test (about 9 MB)","site":"The Daily Example","capturedAt":\(now),"blocks":[
     {"t":"p","c":["Twenty large photographs follow."]},\(figs.joined(separator: ","))]}
    """, images: photos))
    for (title, slug) in [("Offline test", "offline-test"), ("Tailscale-off test", "tailscale-off-test"), ("Wi-Fi-off test", "wifi-off-test"), ("Local Network test", "local-network-test"),
                          ("File-gone test", "file-gone-test"), ("Spare 1", "spare-1"), ("Spare 2", "spare-2")] { seeds.append(small(title, slug)) }
} else {
seeds.append(Seed(title: "The quiet return of RSS", url: "https://example.com/rss", mode: "page", json: """
{"v":1,"mode":"page","url":"https://example.com/rss","title":"The quiet return of RSS","site":"The Daily Example","byline":"Sam Lee","published":"2026-11-20","capturedAt":\(now),"blocks":[
 {"t":"p","c":["Feeds never went away. ",{"t":"a","href":"https://example.com/feeds","c":["A new wave"]}," of readers is bringing them back."]},
 {"t":"figure","c":[{"t":"img","src":"i1","alt":"A feed reader"},{"t":"figcaption","c":["The reader in 2026"]}]},
 \(filler)]}
""", images: [SnapshotImage(id: "i1", kind: .graphic, width: 240, height: 160, rgba: gradient(240, 160))]))
// a larger one, so a load shows progress (noise does not compress)
var big: [SnapshotImage] = []
var figures: [String] = []
for n in 1...3 { big.append(SnapshotImage(id: "p\(n)", kind: .photo, width: 1000, height: 1000, rgba: noise(1000, 1000, seed: UInt64(n) * 7919))); figures.append(#"{"t":"figure","c":[{"t":"img","src":"p\#(n)","alt":"Photo \#(n)"},{"t":"figcaption","c":["Photo \#(n)"]}]}"#) }
seeds.append(Seed(title: "A long read with big pictures", url: "https://example.com/long-read", mode: "page", json: """
{"v":1,"mode":"page","url":"https://example.com/long-read","title":"A long read with big pictures","site":"The Daily Example","capturedAt":\(now),"blocks":[
 {"t":"p","c":["Three large photographs follow, so this snapshot is a few megabytes."]},\(figures.joined(separator: ",")),\(filler)]}
""", images: big))
seeds.append(Seed(title: "Why feeds matter (Reader)", url: "https://example.com/reader", mode: "reader", json: """
{"v":1,"mode":"reader","url":"https://example.com/reader","title":"Why feeds matter","site":"The Daily Example","byline":"Ana Silva","published":"2026-11-21","capturedAt":\(now),"blocks":[\(filler)]}
""", images: []))

}
var n = 0
for seed in seeds {
    let written = try SnapshotCore.write(extract: Data(seed.json.utf8), images: seed.images)
    let sealed = try SnapshotSeal.seal(written.html, vault: vault, crypto: crypto)
    let put = await client.putFile(hash: sealed.hash, sealed: sealed.sealed)
    guard case .stored = put else { print("put failed for \(seed.title): \(put)"); exit(1) }
    let reference = SnapshotReference(hash: sealed.hash, bytes: sealed.bytes, key: sealed.key, capturedAt: now - Int64(n) * 60_000, mode: seed.mode)
    let id = UUID().uuidString
    n += 1
    let made = try await core.command(["id": .string(id), "actor": ["type": "user", "name": "seed"], "cause": .string(id), "ops": [
        ["op": "node.create", "id": .string(id), "type": "pin", "parent": .string(space), "pos": .string("zz\(n)"),
         "content": ["url": .string(seed.url), "title": .string(seed.title)], "capture": reference.json]]])
    guard made.isOK else { print("command refused: \(made.text)"); exit(1) }
    print("sealed \(seed.title): \(sealed.bytes) bytes (\(String(format: "%.1f", Double(sealed.bytes) / 1_048_576)) MB) hash \(sealed.hash)")
}
report = try await client.sync()
print(report.ok && report.complete ? "SEEDED \(n) snapshots (sent \(report.sent))" : "sync: \(report)")
