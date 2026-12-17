// Copyright 2026 Crescent Authors. MIT License.
// The reporter of the hosted vault's sweep (sweep_report.h; SPEC 8.8, "The hosted vault's sweep", every duty of the reporter): real hosted replicas and a phone against a Crescent Cloud played
// here, which keeps the journal and the files by the Hub's own rules and decides the sweep with the Hub's PlanBlobSweep, as the service does. Every report is checked against a reading of the
// journal that shares nothing with the reporter's: an observer of the whole tree before and after each entry. Each duty and each doubtful case has its test; a randomized run mixes them all.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/bytes.h"
#include "native/core/sync/desktop_replica.h"
#include "native/core/sync/hub.h"
#include "native/core/sync/membership.h"
#include "native/core/sync/model.h"
#include "native/core/sync/pos.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/store.h"
#include "native/core/sync/sweep_report.h"
#include "native/core/sync/transport.h"

using namespace crescent::sync;

namespace {

int checks = 0;
std::string doing;  // what the run was doing, said with a failure
#define CHECK(condition)                                                                     \
  do {                                                                                       \
    ++checks;                                                                                \
    if (!(condition)) {                                                                      \
      std::fprintf(stderr, "Failed at line %d: %s [%s]\n", __LINE__, #condition, doing.c_str()); \
      std::exit(1);                                                                          \
    }                                                                                        \
  } while (false)

constexpr int64_t kHour = 60LL * 60 * 1000;
constexpr int64_t kDay = 24 * kHour;

std::string Str(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_string() ? v->as_string() : std::string(); }
int64_t Int(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_int() ? v->as_int() : -1; }
bool True(const Json& o, const char* key = "ok") { const Json* v = o.Get(key); return v && v->is_bool() && v->as_bool(); }
Json Obj(std::initializer_list<std::pair<const char*, Json>> fields) {
  Json o = Json::MakeObject();
  for (const auto& [key, value] : fields) o.Set(key, value);
  return o;
}
Json List(const std::vector<Json>& items) {
  Json a = Json::MakeArray();
  for (const Json& item : items) a.Push(item);
  return a;
}
std::set<std::string> Strings(const Json& array) {
  std::set<std::string> out;
  for (const Json& item : array.items()) out.insert(item.as_string());
  return out;
}
std::set<std::string> NamesIn(const Json& tree) {
  std::set<std::string> out;
  for (const Json& node : tree.Get("nodes")->items()) {
    if (const Json* capture = node.Get("capture")) out.insert(Str(*capture, "hash"));
  }
  return out;
}

// ---------------------------------------------------------------- Crescent Cloud, played --

// The service's files. (MemoryBlobStore counts every file at each put, which is too slow for the tens of thousands that one case needs.)
struct Files : BlobStore {
  std::map<std::string, Bytes> kept;
  bool Has(const std::string& hash) override { return kept.count(hash) > 0; }
  bool Put(const std::string& hash, const Bytes& sealed) override {
    kept[hash] = sealed;
    return true;
  }
  std::optional<Bytes> Get(const std::string& hash) override {
    const auto it = kept.find(hash);
    return it == kept.end() ? std::nullopt : std::optional<Bytes>(it->second);
  }
  bool Delete(const std::string& hash) override { return kept.erase(hash) > 0; }
  std::vector<std::pair<std::string, int64_t>> List() override {
    std::vector<std::pair<std::string, int64_t>> out;
    for (const auto& [hash, bytes] : kept) out.emplace_back(hash, static_cast<int64_t>(bytes.size()));
    return out;
  }
};

struct Cloud {
  providers::OpenSslCrypto provider;
  Crypto crypto{provider.table()};
  KeyPair signer = crypto.Generate();
  Hub hub{&crypto};
  Files files;
  int64_t now = 1800000000000;
  // The vault's sweep, as sweep.mjs keeps it.
  std::map<std::string, BlobNote> notes;
  int64_t swept_at = 0, swept_head = 0;
  std::map<std::string, int64_t> acks;
  // Faults, each for the requests whose route starts with the key: `refuse` answers every sweep and file request with a signed refusal; `lose` loses one answer after the service acted;
  // `drop` loses one request before it arrives.
  std::string refusal;
  std::multiset<std::string> lose, drop;
  bool offline = false;
  bool lose_report = false;  // the next report is kept, and its answer is lost
  std::vector<std::string> routes;
  std::vector<Json> reports;                                           // every accepted report
  std::function<void(const Json& report, const std::string& device)> on_report;  // before it is applied
  std::function<void()> after_status;                                  // after an answer to GET /v2/sweep was made
  std::function<void()> on_append;
  std::function<void(const std::string& route, Json* body)> alter;

  Cloud() { hub.set_blobs(&files); }
  ~Cloud() { crypto.Release(signer.handle); }

  std::vector<std::string> Stored() {
    std::vector<std::string> out;
    for (const auto& [hash, bytes] : files.List()) out.push_back(hash);
    return out;
  }
  bool Has(const std::string& hash) { return files.Has(hash); }
  int Count(const std::string& route) const {
    return static_cast<int>(std::count_if(routes.begin(), routes.end(), [&](const std::string& r) { return r.rfind(route, 0) == 0; }));
  }

  static Json Refusal(const std::string& code) { return Obj({{"ok", false}, {"error", code}}); }

  Json SweepStatus() {
    if (refusal == "MOVING") return Obj({{"ok", true}, {"head", hub.head()}, {"compactedThrough", 0}, {"lastSweepHead", swept_head}, {"due", false}, {"nextDueInMs", 0}, {"moving", true}});
    if (!refusal.empty()) return Refusal(refusal);
    const int64_t due_in = swept_at == 0 || now < swept_at ? 0 : std::max<int64_t>(0, swept_at + 6 * kHour - now);
    return Obj({{"ok", true}, {"head", hub.head()}, {"compactedThrough", 0}, {"lastSweepHead", swept_head}, {"due", due_in == 0}, {"nextDueInMs", due_in}});
  }

  Json RunSweep(const std::string& device, const std::string& text) {
    if (text.size() > 4u * 1024 * 1024) return Refusal("TOO_LARGE");
    const Json report = ParseJson(text);
    const Json* listed_field = report.Get("unnamed");
    CHECK(listed_field && listed_field->is_array() && Int(report, "since") >= 0 && Int(report, "head") >= 0);
    const std::set<std::string> listed = Strings(*listed_field);
    CHECK(listed.size() == listed_field->items().size());  // a hash listed twice is refused
    const auto member = hub.MemberOf(device);
    if (!member || !member->active) return Refusal("DEVICE_REVOKED");
    if (!refusal.empty()) return Refusal(refusal);
    if (!(swept_at == 0 || now < swept_at || now - swept_at >= 6 * kHour)) return Refusal("NOT_DUE");
    if (Int(report, "head") != hub.head() || Int(report, "since") != swept_head) return Refusal("CHANGED");
    if (acks[device] < Int(report, "head")) return Refusal("NOT_SYNCED");
    if (on_report) on_report(report, device);
    const bool all = True(report, "touchedAll") || swept_head > Int(report, "head");
    const std::vector<std::string> stored = Stored();
    std::set<std::string> named;
    for (const std::string& hash : stored) {
      if (all || !listed.count(hash)) named.insert(hash);
    }
    const BlobSweepPlan plan = PlanBlobSweep(notes, stored, named, now, swept_at, kFileSweepMaxStepMs, kUnusedFileGraceMs);
    for (const std::string& hash : plan.remove) files.Delete(hash);
    notes = plan.notes;
    swept_at = now;
    swept_head = Int(report, "head");
    reports.push_back(report);
    return Obj({{"ok", true}, {"stored", static_cast<int64_t>(stored.size())}, {"named", static_cast<int64_t>(named.size())},
                {"unnamed", static_cast<int64_t>(stored.size() - named.size() - plan.remove.size())}, {"deleted", static_cast<int64_t>(plan.remove.size())}, {"head", swept_head}, {"allNamed", all}});
  }

  Json Answer(const std::string& route, const HttpRequest& request, const std::string& device) {
    const auto after = [&](const char* key) {
      const size_t at = route.find(std::string(key) + "=");
      return at == std::string::npos ? std::string() : route.substr(at + std::string(key).size() + 1, route.find('&', at) - at - std::string(key).size() - 1);
    };
    if (route == "/v2/vault") return hub.CreateVault(ParseJson(request.body), now);
    if (route.rfind("/v2/ops?", 0) == 0) return hub.Pull(device, std::stoll(after("after")), 1000, now);
    if (route == "/v2/ops") {
      Json made = hub.Append(ParseJson(request.body), now);
      if (True(made) && on_append) on_append();
      return made;
    }
    if (route == "/v2/members") {
      Json made = hub.AppendMember(ParseJson(request.body), now);
      if (True(made) && on_append) on_append();
      return made;
    }
    if (route == "/v2/ack") {
      const Json seq = *ParseJson(request.body).Get("seq");
      Json made = hub.Ack(device, seq, now);
      if (True(made)) acks[device] = std::max(acks[device], seq.as_int());
      return made;
    }
    if (route == "/v2/bootstrap") return hub.Bootstrap(device, now);
    if (route == "/v2/snapshot") return hub.PutSnapshot(ParseJson(request.body), now);
    if (route.rfind("/v2/blobs?", 0) == 0) {
      if (!refusal.empty() && refusal != "MOVING") return Refusal(refusal);
      return hub.Call("listBlobs", List({Json(device), Json(after("after")), Json(static_cast<int64_t>(std::stoll(after("limit"))))}), now);
    }
    if (route.rfind("/v2/blob/", 0) == 0) {
      if (!refusal.empty()) return Refusal(refusal);
      const std::string hash = route.substr(9);
      Json made = hub.PutBlob(device, hash, ToBytes(request.body), now);
      if (True(made)) notes[hash] = BlobNote{.put_at = now};
      return made;
    }
    if (route == "/v2/sweep" && request.method == "GET") {
      Json made = SweepStatus();
      if (const auto hook = after_status) hook();  // (a copy: a hook may take itself away)
      return made;
    }
    if (route == "/v2/sweep") return RunSweep(device, request.body);
    CHECK(false);
    return Json();
  }

  HttpResponse Handle(const HttpRequest& request) {
    CHECK(request.target.rfind("/v2/vaults/", 0) == 0);
    const std::string route = request.target.substr(11 + 22);
    const std::string device = request.headers.at("Crescent-Device");
    routes.push_back(route);
    const auto take = [&](std::multiset<std::string>& faults) {
      for (auto it = faults.begin(); it != faults.end(); ++it) {
        if (route.rfind(*it, 0) == 0) {
          faults.erase(it);
          return true;
        }
      }
      return false;
    };
    if (offline || take(drop)) return {.status = 0, .headers = {}, .body = {}};
    Json body;
    try {
      body = Answer(route, request, device);
    } catch (const ProtocolError& error) {  // the Hub's own calls throw what a service answers
      body = Refusal(error.code());
    }
    if (alter) alter(route, &body);
    if (take(lose)) return {.status = 0, .headers = {}, .body = {}};
    if (lose_report && request.method == "POST" && route == "/v2/sweep") {
      lose_report = false;
      return {.status = 0, .headers = {}, .body = {}};
    }
    int status = 200;
    if (!True(body)) {
      const ErrorInfo* error = LookupError(Str(body, "error"));
      status = error ? error->status : 400;
    }
    body.Erase("ok");
    const std::string payload = CanonicalJson(body);
    return {.status = status, .headers = {{"Crescent-Hub-Signature",
        SignResponse(crypto, signer.handle, {request.headers.at("Crescent-Signature"), status, ToBytes(payload)})}}, .body = payload};
  }

  Transport Send() {
    return [this](const HttpRequest& request) { return Handle(request); };
  }
  std::function<int64_t()> Clock() {
    return [this] { return now; };
  }
};

// ---------------------------------------------------------------- a Mac, a phone, and the files --

struct Mac {
  Cloud& cloud;
  MemoryStore disk;
  MemoryBlobStore held;  // files this computer keeps
  std::unique_ptr<DesktopReplica> replica;
  explicit Mac(Cloud& c) : cloud(c) { Open(); }
  void Open() {
    replica = std::make_unique<DesktopReplica>(DesktopReplica::Config{.crypto = cloud.provider.table(), .store = disk.table(), .transport = {}, .now = cloud.Clock(),
        .hosted_transport = cloud.Send(), .hosted_realm = "production", .files = &held});
    CHECK(True(replica->Open()));
  }
  Json Hosted(const char* action, const Json& arguments = Json::MakeObject()) { return replica->Hosted(action, arguments); }
  Json Sweep() { return Hosted("sweep"); }
  Json Sync() { return replica->Sync(); }
  Json Pull() { return replica->SyncPull(); }
  Json Command(const std::string& id, const std::vector<Json>& ops) {
    return ParseJson(replica->CallText("command", CanonicalJson(Obj({{"command", Obj({{"id", id}, {"actor", Obj({{"type", "user"}})}, {"ops", List(ops)}})}}))));
  }
  Json Tree() { return *ParseJson(replica->CallText("tree", "{}"), ParseOptions{false, 128}).Get("state"); }
  std::string Device() { return Str(replica->Status(), "device"); }
  int64_t Cursor() { return Int(replica->Status(), "cursor"); }
  std::map<std::string, std::string> Rows(const char* space) {
    Store store(disk.table());
    std::map<std::string, std::string> out;
    for (const auto& [key, value] : store.Scan(space)) out[key] = value;
    return out;
  }
  Json Record() {
    Store store(disk.table());
    const auto state = store.GetJson(kSweepRecordSpace, "state");
    return state ? *state : Json::MakeObject();
  }
  void Lose() {  // the record alone, not the watch
    Store store(disk.table());
    store.Begin();
    store.Del(kSweepRecordSpace, "state");
    for (const auto& [key, value] : store.Scan(kSweepNamesSpace)) store.Del(kSweepNamesSpace, key);
    store.Commit();
  }
  void Forget() {  // as a version that kept no record left the store
    Store store(disk.table());
    store.Begin();
    for (const char* space : {kSweepNamesSpace, kSweepRecordSpace}) {
      for (const auto& [key, value] : store.Scan(space)) store.Del(space, key);
    }
    store.Commit();
  }
};

struct Phone {
  Cloud& cloud;
  MemoryStore disk;
  std::unique_ptr<DeviceCore> core;
  std::unique_ptr<HubClient> client;
  KeyPair key;
  explicit Phone(Cloud& c) : cloud(c) {}
  ~Phone() {
    if (core) cloud.crypto.Release(key.handle);
  }
  void Join(Mac& founder, const Json& grant) {
    core = std::make_unique<DeviceCore>(cloud.provider.table(), disk.table());
    key = cloud.crypto.Generate();
    CHECK(True(core->SetDeviceKey(key.handle, key.public_key)));
    const Json approval = founder.Hosted("approve", Obj({{"device", DeviceIdOf(cloud.crypto, key.public_key)}, {"publicKey", Base64(key.public_key)}, {"nonce", std::string(32, 'a')}}));
    CHECK(True(approval));
    CHECK(True(core->AcceptHostedMembership(Obj({{"vault", Str(grant, "vault")}, {"hubPublicKey", Str(grant, "hubPublicKey")}, {"membership", *approval.Get("membership")}, {"record", *approval.Get("record")}}))));
    client = std::make_unique<HubClient>(&cloud.crypto, core.get(), cloud.Send(), cloud.Clock(), "/v2/vaults/" + Str(grant, "vault"), cloud.signer.public_key);
    CHECK(True(client->Sync()));
  }
  void Queue(const std::vector<Json>& ops) {
    const Json made = core->Command(Obj({{"actor", Obj({{"type", "user"}})}, {"ops", List(ops)}}));
    if (!True(made)) std::fprintf(stderr, "Phone command: %s\n", CanonicalJson(made).c_str());
    CHECK(True(made));
  }
  void Do(const std::vector<Json>& ops) {
    Queue(ops);
    Sync();
  }
  void Sync() {
    const Json done = client->Sync();
    CHECK(True(done) && True(done, "complete"));
  }
  Json Tree() { return *core->ViewJson().Get("state"); }
  // A sealed file of this text, put at the service; its hash.
  std::string Put(const std::string& text) {
    const std::string hash = Hex(cloud.crypto.Sha256(ToBytes(text)));
    const Json put = client->PutFile(hash, ToBytes(text));
    CHECK(True(put));
    return hash;
  }
};

Json Capture(const std::string& hash, int64_t at) {
  return Obj({{"hash", hash}, {"bytes", 10}, {"key", Base64(Bytes(32, 7))}, {"capturedAt", at}, {"mode", "page"}});
}
std::string Pos(const std::string& id) {
  char suffix[9];
  std::snprintf(suffix, sizeof(suffix), "%08zx", std::hash<std::string>{}(id) & 0xffffffffu);
  return PosBetween(nullptr, nullptr, suffix);
}
Json Page(const std::string& id) { return Obj({{"url", "https://example.test/" + id}, {"title", id}}); }
Json Named(const std::string& name) { return Obj({{"name", name}}); }
Json Node(const std::string& id, const std::string& type, const std::string& parent, const std::string& hash = std::string()) {
  Json op = Obj({{"op", "node.create"}, {"id", id}, {"type", type}, {"parent", parent}, {"pos", Pos(id)}});
  if (type == "pin" || type == "tab") op.Set("content", Page(id));
  else if (type == "split") op.Set("layout", Obj({{"orientation", "horizontal"}, {"children", Json::MakeArray()}, {"ratios", Json::MakeArray()}, {"focus", Json()}}));
  else op.Set("meta", Named(id));
  if (!hash.empty()) op.Set("capture", Capture(hash, 1000));
  return op;
}
Json Held(const std::string& id, const std::string& hash) {
  Json op = Node(id, "tab", "today:space1", hash);
  op.Set("hold", true);
  return op;
}
Json SetCapture(const std::string& id, const std::string& hash) { return Obj({{"op", "node.setCapture"}, {"id", id}, {"capture", hash.empty() ? Json() : Capture(hash, 2000)}}); }
Json Move(const std::string& id, const std::string& parent) { return Obj({{"op", "node.move"}, {"id", id}, {"parent", parent}, {"pos", Pos(id)}}); }
Json Trash(const std::string& id) { return Obj({{"op", "node.trash"}, {"id", id}}); }
Json Purge(const std::string& id) { return Obj({{"op", "node.purge"}, {"id", id}}); }
Json Rename(const std::string& id, const std::string& title) { Json c = Page(id); c.Set("title", title); return Obj({{"op", "node.setContent"}, {"id", id}, {"content", c}}); }

// The journal read apart from the reporter: after each entry, the files the tree names and the files of the nodes that entry made or changed, found by comparing the tree before and after.
struct Oracle {
  State state;
  int64_t cursor = 0;
  std::map<int64_t, std::set<std::string>> by_entry;

  static std::map<std::string, std::string> Shapes(const State& state) {
    std::map<std::string, std::string> out;
    for (const auto& [id, node] : state.nodes) {
      const auto text = [](const std::optional<Json>& value) { return value ? CanonicalJson(*value) : std::string(); };
      out[id] = node.parent + "|" + node.pos + "|" + node.type + "|" + text(node.meta) + "|" + text(node.content) + "|" + text(node.layout) + "|" + text(node.capture) + "|" + text(node.held);
    }
    return out;
  }
  void Update(Cloud& cloud, Phone& reader) {
    for (;;) {
      const Json page = cloud.hub.Pull(reader.core->device_id(), cursor, 1000, cloud.now);
      CHECK(True(page));
      if (page.Get("entries")->items().empty()) return;
      for (const Json& entry : page.Get("entries")->items()) {
        cursor = Int(entry, "seq");
        if (Str(entry, "kind") != "op") continue;
        const Json& envelope = *entry.Get("envelope");
        const Json opened = reader.core->OpenEntry(envelope);
        CHECK(True(opened));
        const std::map<std::string, std::string> before = Shapes(state);
        ApplyContext context;
        context.seq = cursor; context.device = Str(envelope, "device"); context.base_seq = Int(envelope, "baseSeq"); context.min_reader_version = Int(envelope, "minReaderVersion");
        ApplyCommand(&state, *opened.Get("command"), context);
        for (const auto& [id, shape] : Shapes(state)) {
          const auto was = before.find(id);
          if (was != before.end() && was->second == shape) continue;
          if (const std::string hash = NamedFile(state.nodes.at(id)); !hash.empty()) by_entry[cursor].insert(hash);
        }
      }
    }
  }
  // What a report at the journal's head, after a sweep at `since`, may not list.
  std::set<std::string> Named(int64_t since) const {
    std::set<std::string> out;
    for (const auto& [id, node] : state.nodes) {
      if (const std::string hash = NamedFile(node); !hash.empty()) out.insert(hash);
    }
    for (auto it = by_entry.upper_bound(since); it != by_entry.end(); ++it) out.insert(it->second.begin(), it->second.end());
    return out;
  }
};

// A library on Crescent Cloud: the founding Mac (linked), a phone, the oracle, and a Space with a folder to put pages in.
struct Library {
  Cloud cloud;
  Mac mac{cloud};
  Phone phone{cloud};
  Oracle oracle;
  Json grant;
  Library() {
    const Json identity = mac.Hosted("prepare", Obj({{"founder", true}}));
    CHECK(True(identity));
    grant = Obj({{"vault", Str(identity, "vault")}, {"hubPublicKey", Base64(cloud.signer.public_key)}});
    CHECK(True(mac.Hosted("bind", grant)));
    const Json profile = Obj({{"local", "Default"}, {"profile", "profile1"}, {"name", "Default"}});
    CHECK(True(mac.Hosted("setup", profile)));
    CHECK(True(mac.Hosted("confirmKit", profile)));
    phone.Join(mac, grant);
    phone.Do({Node("space1", "space", "profile1"), Node("folder1", "folder", "space1"), Node("space2", "space", "profile1")});
    Level();
    // Every report that is accepted is checked against the journal as the oracle reads it.
    cloud.on_report = [this](const Json& report, const std::string&) {
      if (True(report, "touchedAll")) return;
      oracle.Update(cloud, phone);
      CHECK(oracle.cursor == Int(report, "head"));
      const std::set<std::string> named = oracle.Named(Int(report, "since"));
      for (const Json& hash : report.Get("unnamed")->items()) CHECK(!named.count(hash.as_string()));
    };
    cloud.on_append = [this] { oracle.Update(cloud, phone); };
    oracle.Update(cloud, phone);
  }
  void Level() { CHECK(True(mac.Sync(), "complete")); }
  // A second Mac, joined and linked.
  std::unique_ptr<Mac> Join() {
    auto second = std::make_unique<Mac>(cloud);
    const Json identity = second->Hosted("prepare");
    CHECK(True(identity));
    CHECK(True(second->Hosted("bind", grant)));
    Level();
    const Json approval = mac.Hosted("approve", identity);
    CHECK(True(approval));
    CHECK(True(second->Hosted("accept", Obj({{"record", *approval.Get("record")}, {"membership", *approval.Get("membership")}})), "complete"));
    CHECK(True(second->replica->LinkProfile("Default", "profile1")));
    phone.Sync();
    Level();
    return second;
  }
  // The next round of `m`, level and 6 hours on; it must be a report.
  Json Report(Mac& m) {
    cloud.now += 6 * kHour;
    CHECK(True(m.Sync(), "complete"));
    const size_t before = cloud.reports.size();
    const Json answer = m.Sweep();
    if (!True(answer, "reported")) std::fprintf(stderr, "Not reported: %s\n", CanonicalJson(answer).c_str());
    CHECK(True(answer, "reported") && cloud.reports.size() == before + 1);
    return answer;
  }
  std::set<std::string> Unnamed() { return Strings(*cloud.reports.back().Get("unnamed")); }
};

Json Sweep(Mac& m, const char* reason) {
  const Json answer = m.Sweep();
  if (!True(answer) || True(answer, "reported") || Str(answer, "reason") != reason)
    std::fprintf(stderr, "Wanted %s: %s\n", reason, CanonicalJson(answer).c_str());
  CHECK(True(answer) && !True(answer, "reported") && Str(answer, "reason") == reason && Int(answer, "againInMs") >= 10 * 60 * 1000);
  return answer;
}

// ---------------------------------------------------------------- the duties --

// A node names its file in every container, and only the files nothing names are listed.
void EveryContainer() {
  doing = "every container";
  Library l;
  const std::string space = l.phone.Put("space"), folder = l.phone.Put("folder"), today = l.phone.Put("today"), favorite = l.phone.Put("favorite"), archive = l.phone.Put("archive"),
                    split = l.phone.Put("split"), trash = l.phone.Put("trash"), open = l.phone.Put("open"), unused = l.phone.Put("unused");
  l.phone.Do({Node("p1", "pin", "space1", space), Node("p2", "pin", "folder1", folder), Node("t1", "tab", "today:space1", today), Node("p3", "pin", "fav:profile1", favorite),
              Node("p4", "pin", "archive:space1", archive), Node("s1", "split", "space2"), Node("p5", "pin", "s1", split), Node("p6", "pin", "s1"), Node("p7", "pin", "space1", trash), Held("h1", open)});
  l.phone.Do({Trash("p7")});
  CHECK(l.phone.Tree().Get("nodes")->items().size() >= 12);
  l.Report(l.mac);
  CHECK(l.Unnamed() == std::set<std::string>{unused});
  CHECK(!True(l.cloud.reports.back(), "touchedAll"));  // the founder has recorded from the first entry
  // And again at the next sweep, when no entry since names any of them: the tree alone does.
  l.Report(l.mac);
  CHECK(l.Unnamed() == std::set<std::string>{unused});
  // The open tab is closed, the trashed page and the split's page purged: those are unnamed now.
  l.phone.Do({Purge("p7"), Obj({{"op", "tab.close"}, {"id", "h1"}}), Trash("p5")});
  l.phone.Do({Purge("p5")});
  l.Report(l.mac);
  // (p5 was put in the Trash since the last sweep, which named its file once more)
  CHECK((l.Unnamed() == std::set<std::string>{unused, trash, open}));
  l.Report(l.mac);
  CHECK((l.Unnamed() == std::set<std::string>{unused, trash, open, split}));
}

// Duty (a): what an entry named between two sweeps counts, though nothing names it at the second.
void NamedSinceTheLastSweep() {
  doing = "named since the last sweep";
  Library l;
  l.Report(l.mac);
  const std::string first = l.phone.Put("first"), second = l.phone.Put("second"), renamed = l.phone.Put("renamed"), brief = l.phone.Put("brief");
  l.phone.Do({Node("p1", "pin", "space1", first), Node("p2", "pin", "space1", renamed)});
  l.phone.Do({SetCapture("p1", second)});
  l.phone.Do({Node("p3", "pin", "space1", brief)});
  l.phone.Do({Trash("p3"), Purge("p3")});  // made and gone within the same six hours
  l.phone.Do({Rename("p2", "other"), Trash("p2"), Purge("p2")});
  l.Level();
  l.Report(l.mac);
  CHECK(l.Unnamed().empty());
  // Nothing has named them since that sweep: they are listed now.
  l.Report(l.mac);
  CHECK((l.Unnamed() == std::set<std::string>{first, renamed, brief}));
  // The record was trimmed to what a later sweep may still ask about.
  CHECK(l.mac.Rows(kSweepNamesSpace).empty());
  // A change that is not to its capture is still a naming: a page renamed and then purged since the last sweep.
  l.phone.Do({Node("p4", "pin", "space1", first)});
  l.Report(l.mac);
  l.phone.Do({Rename("p4", "again")});
  l.phone.Do({Trash("p4"), Purge("p4")});
  l.Report(l.mac);
  CHECK(!l.Unnamed().count(first));
  l.Report(l.mac);
  CHECK(l.Unnamed().count(first));
}

// Duty (a): the record and the cursor are saved in one write, before the acknowledgement. A write that fails anywhere keeps both as they were.
void RecordAndCursorTogether() {
  doing = "record and cursor together";
  Library l;
  l.Report(l.mac);
  const std::string named = l.phone.Put("atomic");
  l.phone.Do({Node("p1", "pin", "space1", named)});
  l.phone.Do({Trash("p1"), Purge("p1")});
  const int64_t cursor = l.mac.Cursor();
  const Json record = l.mac.Record();
  const int64_t acked = l.cloud.acks[l.mac.Device()];
  CHECK(Int(record, "upTo") == cursor && acked == cursor);
  int failed = 0;
  for (int operation = 0; operation < 64; ++operation) {
    l.mac.disk.FailAfter(operation);
    const Json pulled = l.mac.Pull();
    l.mac.disk.FailAfter(-1);
    if (l.mac.Record().Get("upTo")->as_int() != cursor) break;  // the write went through
    CHECK(!True(pulled, "complete"));
    ++failed;
    l.mac.Open();
    CHECK(l.mac.Cursor() == cursor && l.cloud.acks[l.mac.Device()] == acked && !l.mac.Rows(kSweepNamesSpace).count(named));
  }
  CHECK(failed > 3);
  l.mac.Open();
  l.Level();
  CHECK(Int(l.mac.Record(), "upTo") == l.mac.Cursor() && l.mac.Cursor() > cursor && l.mac.Rows(kSweepNamesSpace).count(named));
  l.Report(l.mac);
  CHECK(!l.Unnamed().count(named) && !True(l.cloud.reports.back(), "touchedAll"));
}

// Duty (b): a record is of one journal, and of every entry up to the cursor it was saved with. Another journal (the library moved) and a cursor that moved over entries the record was not told of start it again.
void AnotherJournal() {
  doing = "another journal";
  MemoryStore disk;
  Store store(disk.table());
  SweepRecord record;
  const std::string hash(64, 'a');
  const auto apply = [&](int64_t after, int64_t through) {
    struct Node node;
    node.capture = Obj({{"hash", hash}});
    record.Changed(node, through);
    record.Applied(after, through);
  };
  const auto save = [&](const char* journal, int64_t cursor) {
    store.Begin();
    record.Save(store, journal, cursor);
    store.Commit();
  };
  const auto from = [&] { return Int(*store.GetJson(kSweepRecordSpace, "state"), "from"); };
  const auto kept = [&] { return store.Get(kSweepNamesSpace, hash).has_value(); };
  save("one", 5);
  CHECK(from() == 5 && !kept());
  apply(5, 7);
  save("one", 7);
  CHECK(from() == 5 && kept());
  save("two", 7);  // the same cursor in another journal
  CHECK(from() == 7 && !kept());
  apply(7, 9);
  save("two", 9);
  CHECK(from() == 7 && kept());
  apply(9, 11);
  save("three", 11);  // told of its entries, but what was recorded before is another journal's
  CHECK(from() == 9 && kept());
  save("three", 14);  // moved, and nothing was told (a snapshot, a restore, a version that kept no record)
  CHECK(from() == 14 && !kept());
  apply(16, 18);
  save("three", 18);  // a gap between what was saved and what was told
  CHECK(from() == 16 && kept());
}

// Duties (b) and (e): a member that starts recording late, or lost its record, or moved on without one, says touchedAll, and only after the sweep has stayed due for 18 hours of its watching.
void UpgradedAndLost() {
  doing = "upgraded and lost";
  Library l;
  l.Report(l.mac);
  const std::string named = l.phone.Put("before upgrade"), unused = l.phone.Put("unused");
  l.phone.Do({Node("p1", "pin", "space1", named)});
  l.phone.Do({Trash("p1"), Purge("p1")});
  l.Level();
  // An earlier version applied those entries and kept no record of them.
  l.mac.Forget();
  l.cloud.now += 6 * kHour;
  const size_t reports = l.cloud.reports.size();
  const int listed = l.cloud.Count("/v2/blobs");
  for (int look = 0; look < 6; ++look) {
    const Json waiting = Sweep(l.mac, "waiting");
    CHECK(Int(waiting, "againInMs") == kSweepWatchLookMs);
    if (look == 2) l.mac.Open();  // a restart keeps the watch
    l.cloud.now += kSweepWatchLookMs;
  }
  CHECK(l.cloud.reports.size() == reports && l.cloud.Count("/v2/blobs") == listed);
  const Json all = l.mac.Sweep();
  CHECK(True(all, "reported") && True(all, "touchedAll") && True(all, "allNamed") && Int(all, "deleted") == 0);
  CHECK(l.cloud.reports.back().Get("unnamed")->items().empty());
  // Its record is complete from that head on.
  l.Report(l.mac);
  CHECK(!True(l.cloud.reports.back(), "touchedAll") && (l.Unnamed() == std::set<std::string>{named, unused}));

  // A version without a record moved the cursor past a record that is still in the store.
  const std::string later = l.phone.Put("skipped");
  const std::map<std::string, std::string> names = l.mac.Rows(kSweepNamesSpace), record = l.mac.Rows(kSweepRecordSpace);
  l.phone.Do({Node("p2", "pin", "space1", later)});
  l.phone.Do({Trash("p2"), Purge("p2")});
  l.Level();
  l.mac.Forget();
  {
    Store store(l.mac.disk.table());
    store.Begin();
    for (const auto& [key, value] : names) store.Put(kSweepNamesSpace, key, value);
    for (const auto& [key, value] : record) store.Put(kSweepRecordSpace, key, value);
    store.Commit();
  }
  l.cloud.now += 6 * kHour;
  Sweep(l.mac, "waiting");
  CHECK(Int(l.mac.Record(), "from") == l.mac.Cursor());
  // The same for an entry pulled after the record fell behind: the pull itself finds it.
  l.phone.Do({Node("p3", "pin", "space1")});
  l.Level();
  CHECK(Int(l.mac.Record(), "upTo") == l.mac.Cursor() && Int(l.mac.Record(), "from") == l.mac.Cursor() - 1);
}

// Duty (e): the 18 hours are of this member's own watching. Time it did not look does not count, and another member's sweep starts the watch again.
void Watching() {
  doing = "watching";
  Library l;
  l.Report(l.mac);
  auto second = l.Join();
  second->Forget();
  l.cloud.now += 6 * kHour;
  Sweep(*second, "waiting");
  for (int look = 0; look < 3; ++look) {
    l.cloud.now += 30 * kHour;  // asleep: not watching
    Sweep(*second, "waiting");
  }
  for (int look = 0; look < 5; ++look) {
    l.cloud.now += kSweepWatchLookMs;
    Sweep(*second, "waiting");
  }
  // The member with a whole record reports first: the other one's watch is over, and its record is complete again from that sweep.
  l.Report(l.mac);
  l.cloud.now += kHour;
  const Json not_due = Sweep(*second, "notDue");
  CHECK(Int(not_due, "againInMs") >= kSweepNotDueFloorMs && !second->Rows(kSweepRecordSpace).count("watch"));
  l.cloud.now += 6 * kHour;
  CHECK(True(second->Sync(), "complete"));
  CHECK(True(second->Sweep(), "reported") && !True(l.cloud.reports.back(), "touchedAll"));

  // Another member's sweep between two looks too far apart to see it as not due: the vault's last head moved, so the watch starts again.
  l.phone.Do({Node("other", "pin", "space1")});
  CHECK(True(second->Sync(), "complete"));
  second->Lose();
  l.cloud.now += 6 * kHour;
  for (int look = 0; look < 5; ++look) {
    Sweep(*second, "waiting");
    l.cloud.now += kSweepWatchLookMs;
  }
  l.Report(l.mac);
  l.phone.Do({Node("after", "pin", "space1")});
  CHECK(True(second->Sync(), "complete"));
  second->Lose();
  l.cloud.now += 6 * kHour;
  for (int look = 0; look < 6; ++look) {
    Sweep(*second, "waiting");
    l.cloud.now += kSweepWatchLookMs;
  }
  CHECK(True(second->Sweep(), "reported") && True(l.cloud.reports.back(), "touchedAll"));

  // A look that finds the sweep not due starts the watch again: it did not stay due.
  l.phone.Do({Node("more", "pin", "space1")});
  CHECK(True(second->Sync(), "complete"));
  second->Forget();
  l.cloud.now += 6 * kHour;
  for (int look = 0; look < 4; ++look) {
    Sweep(*second, "waiting");
    l.cloud.now += kSweepWatchLookMs;
  }
  l.cloud.swept_at = l.cloud.now;  // another member's sweep, as far as this one can see
  Sweep(*second, "notDue");
  l.cloud.now += 6 * kHour;
  for (int look = 0; look < 6; ++look) {
    Sweep(*second, "waiting");
    l.cloud.now += kSweepWatchLookMs;
  }
  CHECK(True(second->Sweep(), "reported") && True(l.cloud.reports.back(), "touchedAll"));

  // With nothing applied since the last sweep, a record that starts now is whole: there was nothing to record.
  second->Forget();
  l.cloud.now += 6 * kHour;
  CHECK(True(second->Sweep(), "reported") && !True(l.cloud.reports.back(), "touchedAll"));
}

// Duty (b): a replica that started again from a snapshot does not know what was named before it.
void RebasedFromASnapshot() {
  doing = "rebased from a snapshot";
  Library l;
  auto second = l.Join();
  l.Report(l.mac);
  const std::string named = l.phone.Put("compacted"), kept = l.phone.Put("still named");
  l.phone.Do({Node("p1", "pin", "space1", named), Node("p2", "pin", "space1", kept)});
  l.phone.Do({Trash("p1"), Purge("p1")});
  l.phone.Do({Node("p3", "pin", "space1")});
  CHECK(True(l.phone.client->PutSnapshot()));
  CHECK(True(l.cloud.hub.Compact(l.cloud.now + 100 * kDay)));
  CHECK(True(second->Sync(), "complete"));
  CHECK(Int(second->Record(), "from") == second->Cursor() && second->Rows(kSweepNamesSpace).empty());
  l.cloud.now += 6 * kHour;
  Sweep(*second, "waiting");
  for (int look = 0; look < 5; ++look) {
    l.cloud.now += kSweepWatchLookMs;
    Sweep(*second, "waiting");
  }
  l.cloud.now += kSweepWatchLookMs;
  const Json all = second->Sweep();
  CHECK(True(all, "reported") && True(all, "touchedAll"));
  l.Level();  // the founder pulled nothing across the compaction, and must rebase too
  l.Report(*second);
  CHECK(l.Unnamed() == std::set<std::string>{named});

  // A second computer that joins from a snapshot starts its record there as well.
  auto third = l.Join();
  CHECK(Int(third->Record(), "from") > 0);
}

// Duty (c): a replica stopped at an entry it cannot read, or behind the vault, reports nothing.
void BlockedAndBehind() {
  doing = "blocked and behind";
  Library l;
  l.Report(l.mac);
  l.phone.Put("unused");
  l.cloud.now += 6 * kHour;
  l.phone.Do({Node("p1", "pin", "space1")});
  const size_t reports = l.cloud.reports.size();
  const Json behind = Sweep(l.mac, "behind");
  CHECK(Int(behind, "againInMs") == kSweepSoonMs && l.cloud.reports.size() == reports);
  // The vault goes on while the report is being made.
  l.Level();
  l.cloud.after_status = [&] {
    l.cloud.after_status = nullptr;
    l.phone.Do({Node("p2", "pin", "space1")});
  };
  Sweep(l.mac, "CHANGED");
  CHECK(l.cloud.reports.size() == reports);
  // An entry this version cannot read: from a newer version, or damaged.
  l.cloud.alter = [&](const std::string& route, Json* body) {
    if (route.rfind("/v2/ops?", 0) != 0 || !body->Get("entries") || body->Get("entries")->items().empty()) return;
    Json entries = Json::MakeArray();
    for (Json entry : body->Get("entries")->items()) {
      if (Str(entry, "kind") == "op") {
        Json envelope = *entry.Get("envelope");
        envelope.Set("minReaderVersion", kReaderVersion + 1);
        entry.Set("envelope", envelope);
      }
      entries.Push(entry);
    }
    body->Set("entries", entries);
  };
  const int64_t cursor = l.mac.Cursor();
  const Json pulled = l.mac.Pull();
  CHECK(True(pulled) && !True(pulled, "complete") && pulled.Has("blocked") && l.mac.Cursor() == cursor);
  l.cloud.alter = nullptr;
  const int asked = l.cloud.Count("/v2/sweep");
  Sweep(l.mac, "blocked");
  CHECK(l.cloud.reports.size() == reports && l.cloud.Count("/v2/sweep") == asked);
}

// Duty (d): the tree at the head that is sent, and what this Mac has not sent yet.
void UnsentEdits() {
  doing = "unsent edits";
  Library l;
  l.Report(l.mac);
  const std::string waiting = l.phone.Put("waiting"), orphan = l.phone.Put("orphan"), unused = l.phone.Put("unused");
  l.cloud.drop.insert("/v2/ops");  // (the command stays in the outbox)
  CHECK(True(l.mac.Command("unsent", {Node("m1", "pin", "space1", waiting)})));
  CHECK(True(l.mac.Command("unsent-folder", {Node("m2", "pin", "folder1", orphan)})));
  l.cloud.drop.clear();
  // Another device removes the folder: in this Mac's view the waiting command makes nothing any more, and it still keeps its file.
  l.phone.Do({Trash("folder1")});
  l.phone.Do({Purge("folder1")});
  CHECK(True(l.mac.Pull(), "complete"));
  CHECK(Int(l.mac.replica->Status(), "pending") == 2 && !NamesIn(l.mac.Tree()).count(orphan) && NamesIn(l.mac.Tree()).count(waiting));
  l.cloud.now += 6 * kHour;
  CHECK(True(l.mac.Sweep(), "reported"));
  CHECK(l.Unnamed() == std::set<std::string>{unused});
}

// A move, a lapsed plan, a removed device: ordinary answers that stop nothing.
void Refusals() {
  doing = "refusals";
  Library l;
  l.Report(l.mac);
  l.phone.Put("unused");
  l.cloud.now += 6 * kHour;
  const size_t reports = l.cloud.reports.size();
  for (const char* code : {"MOVING", "HUB_MOVED", "ENTITLEMENT_INACTIVE", "DEVICE_REVOKED", "NOT_FOUND", "RATE_LIMITED"}) {
    l.cloud.refusal = code;
    const Json answer = Sweep(l.mac, std::string(code) == "MOVING" ? "moving" : code);
    CHECK(Int(answer, "againInMs") >= (std::string(code) == "RATE_LIMITED" ? kSweepRetryMs : kSweepNotDueFloorMs));
    CHECK(!l.mac.replica->Status().Has("stopped") && Str(l.mac.replica->Status(), "phase") == "ready");
  }
  l.cloud.refusal.clear();
  CHECK(l.cloud.reports.size() == reports);
  // The same said to the report, and to the list of files, after the status was fine.
  for (const char* code : {"MOVING", "HUB_MOVED", "ENTITLEMENT_INACTIVE", "DEVICE_REVOKED", "NOT_DUE"}) {
    l.cloud.after_status = [&] { l.cloud.refusal = code; };
    const Json answer = l.mac.Sweep();
    CHECK(True(answer) && !True(answer, "reported") && !l.mac.replica->Status().Has("stopped"));
    l.cloud.refusal.clear();
    l.cloud.after_status = nullptr;
    CHECK(l.cloud.reports.size() == reports);
  }
  CHECK(True(l.mac.Sweep(), "reported"));
  // A personal Hub's replica, and one that has not finished joining, have no sweep to report to.
  Mac fresh(l.cloud);
  CHECK(Str(fresh.Sweep(), "error") == "NOT_READY");
  CHECK(True(fresh.Hosted("prepare")));
  CHECK(Str(fresh.Sweep(), "error") == "NOT_READY");
}

// Safe to repeat: a lost request or answer at every step, and a restart between rounds.
void LostAnswers() {
  doing = "lost answers";
  Library l;
  l.Report(l.mac);
  const std::string unused = l.phone.Put("unused"), named = l.phone.Put("named");
  l.phone.Do({Node("p1", "pin", "space1", named)});
  for (const char* route : {"/v2/sweep", "/v2/blobs"}) {
    for (const bool after : {false, true}) {
      l.cloud.now += 6 * kHour;
      CHECK(True(l.mac.Sync(), "complete"));
      (after ? l.cloud.lose : l.cloud.drop).insert(route);
      const Json answer = l.mac.Sweep();
      CHECK(True(answer) && !True(answer, "reported") && Str(answer, "reason") == "UNAVAILABLE" && Int(answer, "againInMs") == kSweepRetryMs);
      CHECK(True(l.mac.Sweep(), "reported") && l.Unnamed() == std::set<std::string>{unused});
    }
  }
  // The report arrived and its answer did not: the vault has it, and the next look reads that from the vault.
  l.cloud.now += 6 * kHour;
  CHECK(True(l.mac.Sync(), "complete"));
  const size_t reports = l.cloud.reports.size();
  l.cloud.lose_report = true;
  Sweep(l.mac, "UNAVAILABLE");
  CHECK(l.cloud.reports.size() == reports + 1);
  l.mac.Open();
  Sweep(l.mac, "notDue");
  l.Report(l.mac);
  CHECK(!True(l.cloud.reports.back(), "touchedAll") && l.Unnamed() == std::set<std::string>{unused});

  // The vault did not get this Mac's acknowledgement (7.4): it is sent and the report made again.
  l.phone.Do({Node("p2", "pin", "space1")});
  l.cloud.now += 6 * kHour;
  l.cloud.drop.insert("/v2/ack");
  CHECK(True(l.mac.Sync(), "complete") && l.cloud.acks[l.mac.Device()] < l.mac.Cursor());
  const int asked = l.cloud.Count("/v2/sweep");
  CHECK(True(l.mac.Sweep(), "reported") && l.cloud.Count("/v2/sweep") == asked + 3);
}

// Not due: one request. Due: the status, the files, the report.
void Cost() {
  doing = "cost";
  Library l;
  l.Report(l.mac);
  size_t before = l.cloud.routes.size();
  Sweep(l.mac, "notDue");
  CHECK(l.cloud.routes.size() == before + 1 && l.cloud.routes.back() == "/v2/sweep");
  l.cloud.now += 6 * kHour;
  before = l.cloud.routes.size();
  CHECK(True(l.mac.Sweep(), "reported"));
  CHECK(l.cloud.routes.size() == before + 3);
}

// A file the tree names that the vault lost goes back from a computer that has it; nothing else does (SPEC 8.8).
void PutBack() {
  doing = "put back";
  Library l;
  l.Report(l.mac);
  const std::string lost = l.phone.Put("lost"), damaged = l.phone.Put("damaged"), unused = l.phone.Put("unused");
  l.phone.Do({Node("p1", "pin", "space1", lost), Node("p2", "pin", "space1", damaged)});
  l.mac.held.Put(lost, ToBytes("lost"));
  l.mac.held.Put(damaged, ToBytes("not those bytes"));
  l.mac.held.Put(unused, ToBytes("unused"));
  for (const std::string& hash : {lost, damaged, unused}) l.cloud.files.Delete(hash);
  const Json answer = l.Report(l.mac);
  CHECK(Int(answer, "putBack") == 1 && l.cloud.Has(lost) && !l.cloud.Has(damaged) && !l.cloud.Has(unused));
}

// More unnamed files than a report holds: the first that fit, in hash order.
void ManyFiles() {
  doing = "many files";
  Library l;
  l.Report(l.mac);
  std::set<std::string> all;
  for (size_t i = 0; i < kSweepListed + 100; ++i) {
    const Bytes sealed = ToBytes("file " + std::to_string(i));
    const std::string hash = Hex(l.cloud.crypto.Sha256(sealed));
    CHECK(l.cloud.files.Put(hash, sealed));
    all.insert(hash);
  }
  l.Report(l.mac);
  const std::set<std::string> listed = l.Unnamed();
  CHECK(listed.size() == kSweepListed && std::equal(listed.begin(), listed.end(), all.begin()));
  CHECK(CanonicalJson(l.cloud.reports.back()).size() <= kSweepReportBytes);
  CHECK(RequestBodyLimit("/v2/sweep") == kSweepReportBytes);
}

// The vault deletes a file after 30 of its days unnamed, and keeps one that is named again in time.
void ThirtyDays() {
  doing = "thirty days";
  Library l;
  const std::string goes = l.phone.Put("goes"), returns = l.phone.Put("returns");
  l.phone.Do({Node("p1", "pin", "space1", returns)});
  l.phone.Do({SetCapture("p1", "")});
  l.Report(l.mac);  // (both named since the last sweep, or never: `returns` was)
  l.Report(l.mac);
  CHECK((l.Unnamed() == std::set<std::string>{goes, returns}));
  for (int i = 0; i < 60; ++i) {
    l.cloud.now += 6 * kHour;  // (12 hours between sweeps, the most one counts)
    l.Report(l.mac);
    if (i == 40) l.phone.Do({SetCapture("p1", returns)});
  }
  CHECK(!l.cloud.Has(goes) && l.cloud.Has(returns));
}

// ---------------------------------------------------------------- everything at once --

struct Counts {
  int reports = 0, with_files = 0, touched_all = 0, deleted = 0, put_back = 0, refused = 0, waiting = 0, behind = 0, rebases = 0, forgotten = 0, failed_writes = 0;
};

// The phone and two Macs edit, save, restore, delete, purge and sync in a random order, with restarts, lost requests and answers, failed writes, compactions, refusals and versions without a record.
// The oracle checks every report; here it is also checked against every replica that is level with the vault.
void Random(uint32_t seed, int steps, Counts* counts) {
  doing = "random seed " + std::to_string(seed);
  std::mt19937 random(seed);
  const auto pick = [&](int n) { return static_cast<int>(random() % static_cast<uint32_t>(n)); };
  Library l;
  std::unique_ptr<Mac> other = l.Join();
  const std::vector<Mac*> macs = {&l.mac, other.get()};
  std::vector<std::string> files, nodes;
  int next = 0;
  const auto check = l.cloud.on_report;
  l.cloud.on_report = [&](const Json& report, const std::string& device) {
    check(report, device);
    const std::set<std::string> listed = Strings(*report.Get("unnamed"));
    ++counts->reports;
    if (True(report, "touchedAll")) ++counts->touched_all;
    if (!listed.empty()) ++counts->with_files;
    // The reporter's tree with its unsent edits; every other replica's as far as it is the vault's (what another device has not sent, nobody can know).
    for (Mac* mac : macs) {
      if (mac->Device() != device && (mac->Cursor() != Int(report, "head") || Int(mac->replica->Status(), "pending") != 0)) continue;
      for (const std::string& hash : NamesIn(mac->Tree())) CHECK(!listed.count(hash));
    }
    if (l.phone.core->cursor() == Int(report, "head")) {
      for (const auto& [id, node] : l.phone.core->replica()->confirmed().nodes) CHECK(NamedFile(node).empty() || !listed.count(NamedFile(node)));
    }
  };
  const auto put = [&](Mac* keeper) {
    const std::string text = "file " + std::to_string(seed) + "." + std::to_string(files.size());
    files.push_back(l.phone.Put(text));
    if (keeper) keeper->held.Put(files.back(), ToBytes(text));
    return files.back();
  };
  // A file to name: a new one, or one that was put before, which is put again first, as a client does (SPEC 6.9).
  const auto file = [&]() -> std::string {
    if (files.empty() || pick(3) == 0) return put(pick(2) ? macs[pick(2)] : nullptr);
    const std::string hash = files[pick(static_cast<int>(files.size()))];
    for (Mac* mac : macs) {
      if (const auto bytes = mac->held.Get(hash)) {
        l.phone.client->PutFile(hash, *bytes);
        return hash;
      }
    }
    return put(nullptr);
  };
  const auto page = [&]() -> std::string { return nodes.empty() ? std::string() : nodes[pick(static_cast<int>(nodes.size()))]; };
  const auto parent = [&] {
    static const char* kParents[] = {"space1", "folder1", "space2", "fav:profile1", "archive:space1"};
    return std::string(kParents[pick(5)]);
  };
  const auto fresh = [&] { nodes.push_back("n" + std::to_string(++next)); return nodes.back(); };
  for (int step = 0; step < steps; ++step) {
    doing = "random seed " + std::to_string(seed) + " step " + std::to_string(step);
    l.cloud.now += pick(8) == 0 ? (pick(30) + 1) * kHour : pick(60) * 60 * 1000;
    Mac& mac = *macs[pick(2)];
    switch (pick(28)) {
      case 0: l.phone.Queue({Node(fresh(), "pin", parent(), pick(4) ? file() : std::string())}); break;
      case 1: l.phone.Queue({Held(fresh(), pick(4) ? file() : std::string())}); break;
      case 2: if (const std::string id = page(); !id.empty()) l.phone.Queue({SetCapture(id, pick(3) ? file() : std::string())}); break;
      case 3: if (const std::string id = page(); !id.empty()) l.phone.Queue({Move(id, parent())}); break;  // (a move out of the Trash restores)
      case 4: if (const std::string id = page(); !id.empty()) l.phone.Queue({Trash(id)}); break;
      case 5: if (const std::string id = page(); !id.empty()) l.phone.Queue({Purge(id)}); break;
      case 6: if (const std::string id = page(); !id.empty()) l.phone.Queue({Obj({{"op", "tab.close"}, {"id", id}})}); break;
      case 7: {
        const std::string split = fresh();
        l.phone.Queue({Node(split, "split", "space2"), Node(fresh(), "pin", split, file()), Node(fresh(), "pin", split)});
        break;
      }
      case 8: put(pick(2) ? &mac : nullptr); break;  // a file nothing ever names
      case 9: l.phone.Sync(); break;
      case 10: case 11: {
        // A Mac's own edit, sent now or left waiting.
        const bool offline = pick(3) == 0;
        if (offline) l.cloud.drop.insert("/v2/ops");
        const std::string command = "mac-" + std::to_string(++next);
        const int what = pick(3);
        if (what == 0) mac.Command(command, {Node(fresh(), "pin", pick(2) ? "space1" : "folder1", pick(2) ? file() : std::string())});
        else if (const std::string id = page(); !id.empty()) mac.Command(command, {what == 1 ? Move(id, parent()) : Trash(id)});
        if (!offline) mac.Sync();
        l.cloud.drop.clear();
        break;
      }
      case 12: mac.Sync(); break;
      case 13: mac.Pull(); break;
      case 14: mac.Open(); break;
      case 15:
        if (pick(2)) l.cloud.lose.insert(pick(3) == 0 ? "/v2/ack" : pick(2) ? "/v2/sweep" : "/v2/blobs");
        else l.cloud.drop.insert(pick(3) == 0 ? "/v2/ack" : pick(2) ? "/v2/sweep" : "/v2/blobs");
        break;
      case 16:
        // A write fails somewhere in a pull.
        mac.disk.FailAfter(pick(12));
        mac.Pull();
        mac.disk.FailAfter(-1);
        mac.Open();
        ++counts->failed_writes;
        break;
      case 17:
        if (pick(6) == 0) {
          l.phone.Sync();
          if (True(l.phone.client->PutSnapshot())) {
            const Json done = l.cloud.hub.Compact(l.cloud.now + 100 * kDay);
            if (True(done)) ++counts->rebases;
          }
        }
        break;
      case 18:
        if (pick(6) == 0) {
          mac.Forget();
          ++counts->forgotten;
        }
        break;
      case 19:
        if (pick(4) == 0) {
          static const char* kRefusals[] = {"MOVING", "HUB_MOVED", "ENTITLEMENT_INACTIVE"};
          l.cloud.refusal = kRefusals[pick(3)];
          mac.Sweep();
          l.cloud.refusal.clear();
          ++counts->refused;
        }
        break;
      case 21:
        // One Mac looks often for a day, which is how a member with an incomplete record comes to report (duty (e)).
        if (pick(4) == 0) {
          if (pick(2)) {
            l.phone.Queue({Node(fresh(), "pin", parent(), file())});
            l.phone.Sync();
            mac.Sync();
            mac.Forget();
            ++counts->forgotten;
          }
          for (int look = 0; look < 9; ++look) {
            l.cloud.now += kSweepWatchLookMs;
            mac.Sync();
            const Json answer = mac.Sweep();
            if (Str(answer, "reason") == "waiting") ++counts->waiting;
            if (!True(answer, "reported")) continue;
            counts->deleted += static_cast<int>(Int(answer, "deleted"));
            counts->put_back += static_cast<int>(Int(answer, "putBack"));
            break;
          }
        }
        break;
      case 22:
        // A page holds a file for one entry only: nothing but the record says it was named.
        if (const std::string id = page(); !id.empty()) {
          l.phone.Queue({SetCapture(id, file())});
          l.phone.Queue({SetCapture(id, std::string())});
          l.phone.Sync();
        }
        break;
      case 23:
        // A Mac reports while its own edit still waits to be sent.
        mac.Sync();
        mac.Command("waiting-" + std::to_string(++next), {Node(fresh(), "pin", "space1", file())});
        l.cloud.now += 6 * kHour;
        mac.Sweep();
        break;
      case 20:
        // The vault loses a file.
        if (!files.empty() && pick(4) == 0) l.cloud.files.Delete(files[pick(static_cast<int>(files.size()))]);
        break;
      default: {
        // A round, sometimes level first and sometimes as it is, sometimes with the vault going on meanwhile.
        if (pick(4)) mac.Sync();
        if (pick(8) == 0) {
          l.cloud.after_status = [&] {
            l.cloud.after_status = nullptr;
            l.phone.Queue({Node(fresh(), "pin", parent(), file())});
            l.phone.Sync();
          };
        }
        const Json answer = mac.Sweep();
        l.cloud.after_status = nullptr;
        if (Str(answer, "reason") == "waiting") ++counts->waiting;
        if (Str(answer, "reason") == "behind") ++counts->behind;
        if (True(answer, "reported")) {
          counts->deleted += static_cast<int>(Int(answer, "deleted"));
          counts->put_back += static_cast<int>(Int(answer, "putBack"));
        }
        break;
      }
    }
  }
}

// Watching takes many looks close together, which a random walk rarely gives: this run looks often and edits rarely.
void RandomWatching(uint32_t seed, int steps, Counts* counts) {
  doing = "watching seed " + std::to_string(seed);
  std::mt19937 random(seed);
  const auto pick = [&](int n) { return static_cast<int>(random() % static_cast<uint32_t>(n)); };
  Library l;
  std::unique_ptr<Mac> other = l.Join();
  std::vector<std::string> files;
  for (int step = 0; step < steps; ++step) {
    l.cloud.now += (pick(3) + 1) * kHour;
    Mac& mac = pick(40) == 0 ? l.mac : *other;
    if (pick(12) == 0) {
      files.push_back(l.phone.Put("watched " + std::to_string(seed) + "." + std::to_string(step)));
      l.phone.Do({Node("w" + std::to_string(step), "pin", "space1", files.back())});
      if (pick(2)) l.phone.Do({Trash("w" + std::to_string(step)), Purge("w" + std::to_string(step))});
    }
    CHECK(True(mac.Sync(), "complete"));
    if (pick(20) == 0) other->Forget();  // (after it applied what is there: what was named since the last sweep is gone from its record)
    const Json answer = mac.Sweep();
    if (Str(answer, "reason") == "waiting") ++counts->waiting;
    if (True(answer, "reported")) {
      ++counts->reports;
      if (True(answer, "touchedAll")) ++counts->touched_all;
      counts->deleted += static_cast<int>(Int(answer, "deleted"));
    }
  }
  // Then nothing changes for 40 of the vault's days. What nothing names goes, and every file the tree names is still there.
  for (int look = 0; look < 80; ++look) {
    l.cloud.now += kFileSweepMaxStepMs;
    CHECK(True(other->Sync(), "complete"));
    const Json answer = other->Sweep();
    if (True(answer, "reported")) counts->deleted += static_cast<int>(Int(answer, "deleted"));
  }
  l.Level();
  const std::set<std::string> named = NamesIn(l.mac.Tree());
  CHECK(!named.empty());
  for (const std::string& hash : named) CHECK(l.cloud.Has(hash));
}

}  // namespace

int main(int argc, char** argv) {
  EveryContainer();
  NamedSinceTheLastSweep();
  RecordAndCursorTogether();
  AnotherJournal();
  UpgradedAndLost();
  Watching();
  RebasedFromASnapshot();
  BlockedAndBehind();
  UnsentEdits();
  Refusals();
  LostAnswers();
  Cost();
  PutBack();
  ManyFiles();
  ThirtyDays();
  // `--seeds n [steps]` runs more of the random walk than the suite does.
  const int seeds = argc > 2 && std::string(argv[1]) == "--seeds" ? std::atoi(argv[2]) : 6;
  const int steps = argc > 3 ? std::atoi(argv[3]) : 900;
  Counts counts;
  for (int seed = 1; seed <= seeds; ++seed) Random(static_cast<uint32_t>(seed), steps, &counts);
  Counts watching;
  for (int seed = 1; seed <= 2; ++seed) RandomWatching(static_cast<uint32_t>(seed), 400, &watching);
  doing = "the walks did what they are for";
  std::printf("random: %d reports (%d listed files, %d touchedAll), %d deleted, %d put back, %d refused, %d waiting, %d behind, %d compactions, %d records dropped, %d failed writes\n",
              counts.reports, counts.with_files, counts.touched_all, counts.deleted, counts.put_back, counts.refused, counts.waiting, counts.behind, counts.rebases, counts.forgotten, counts.failed_writes);
  std::printf("watching: %d reports (%d touchedAll), %d deleted, %d waiting\n", watching.reports, watching.touched_all, watching.deleted, watching.waiting);
  CHECK(counts.reports > 5 * seeds && counts.with_files > 3 * seeds && counts.touched_all > 0 && counts.put_back > 0 && counts.refused > 0 && counts.waiting > 0 && counts.behind > 0 &&
        counts.rebases > 0 && counts.forgotten > 0 && counts.failed_writes > 0);
  CHECK(watching.touched_all > 0 && watching.waiting > 0 && watching.deleted > 0);
  std::printf("%d checks, 0 failures\n", checks);  // (a check that fails ends the run)
  return 0;
}
