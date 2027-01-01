// Copyright 2026 Crescent Authors. MIT License.
// Moving the whole Hub between a computer and Crescent Cloud: the native Hub's authority state, its rules against the move from one computer to another
// (SPEC 8.9), and the staging of both directions. The computer is a real DesktopHub (and later a real hosted DesktopReplica), a phone is a real client of it, and
// Crescent Cloud is played by the test: the signed records are the real ones and its copy of the vault is a Hub.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/desktop.h"
#include "native/core/sync/desktop_replica.h"
#include "native/core/sync/hosting_transfer.h"
#include "native/core/sync/hub_client.h"
#include "native/core/sync/membership.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/store.h"
#include "native/core/sync/transport.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;

namespace {
int g_failures = 0, g_checks = 0;
std::string g_scenario;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures < 60) std::fprintf(stderr, "FAIL [%s] %s\n", g_scenario.c_str(), what.c_str());
  }
}
std::string S(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_string() ? v->as_string() : std::string(); }
bool Ok(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
bool True(const Json& r, const char* k) { const Json* v = r.Get(k); return v && v->is_bool() && v->as_bool(); }
int64_t IntOf(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_int() ? v->as_int() : 0; }
const Json& At(const Json& o, const char* k) { static const Json none; const Json* v = o.Get(k); return v ? *v : none; }
// A call that must be refused with exactly `code`.
void Refused(const Json& r, const std::string& code, const std::string& what) { Check(!Ok(r) && S(r, "error") == code, what + ": " + code + " expected, got " + CanonicalJson(r).substr(0, 300)); }
Json Must(const Json& r, const std::string& what) { Check(Ok(r), what + ": " + CanonicalJson(r).substr(0, 300)); return r; }

int64_t g_now = 1'800'000'000'000;
int64_t Now() { return ++g_now; }
int g_ids = 0;
std::string Uuid() { char buf[64]; std::snprintf(buf, sizeof(buf), "00000000-0000-4000-8000-%012d", ++g_ids); return buf; }

Json Object(std::initializer_list<std::pair<const char*, Json>> fields) {
  Json o = Json::MakeObject();
  for (const auto& f : fields) o.Set(f.first, f.second);
  return o;
}
Json List(std::initializer_list<Json> items) { Json a = Json::MakeArray(); for (const Json& i : items) a.Push(i); return a; }
Json ArrayOf(const std::vector<Json>& items) { Json a = Json::MakeArray(); for (const Json& i : items) a.Push(i); return a; }
Json FilesOf(BlobStore* blobs) {
  Json a = Json::MakeArray();
  for (const auto& [hash, bytes] : blobs->List()) a.Push(Object({{"hash", Json(hash)}, {"bytes", Json(bytes)}}));
  return a;
}
Json PinCommand(const std::string& id, const std::string& parent) {
  Json op = Object({{"op", Json("node.create")}, {"id", Json(id)}, {"type", Json("pin")}, {"parent", Json(parent)}, {"pos", Json("n")},
                    {"content", Object({{"url", Json("https://example.com/" + id)}, {"title", Json(id)}})}});
  return Object({{"id", Json("cmd-" + id)}, {"actor", Object({{"type", Json("user")}})}, {"ops", List({op})}});
}
Json SpaceCommand() {
  Json profile = Object({{"op", Json("node.create")}, {"id", Json("pa")}, {"type", Json("profile")}, {"parent", Json("root")}, {"pos", Json("a")},
                         {"meta", Object({{"name", Json("Default")}})}});
  Json space = Object({{"op", Json("node.create")}, {"id", Json("sa")}, {"type", Json("space")}, {"parent", Json("pa")}, {"pos", Json("a")},
                       {"meta", Object({{"name", Json("Home")}})}});
  return Object({{"id", Json("cmd-space")}, {"actor", Object({{"type", Json("user")}})}, {"ops", List({profile, space})}});
}
std::map<std::string, std::string> Lower(const std::map<std::string, std::string>& in) {
  std::map<std::string, std::string> out;
  for (const auto& [k, v] : in) {
    std::string lower = k;
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    out[lower] = v;
  }
  return out;
}

// Everything a Hub keeps in its store, as text.
std::string Everything(MemoryStore* store) {
  std::string out;
  const Store rows(store->table());
  for (const char* space : {"hub.meta", "hub.records", "hub.journal", "hub.snapshot", "hub.nonces", "hub.move", "hub.moves", "hub.blobs", "hub.hosting"})
    for (const auto& [key, value] : rows.Scan(space)) out += std::string(space) + " " + key + " " + value + "\n";
  return out;
}

// A row of the Hub's store written or taken out by hand: states that no crash leaves, for the rules that hold even then.
void SetRow(MemoryStore* rows, const std::string& key, const std::optional<std::string>& value) {
  Store store(rows->table());
  store.Begin();
  if (value) store.Put("hub.hosting", key, *value);
  else store.Del("hub.hosting", key);
  store.Commit();
}
const char kInjectedFrozen[] = "{\"offer\":null,\"phase\":\"frozen\",\"receipt\":null}";

// ---- the computer ----
struct World {
  OpenSslCrypto* provider;
  Bytes scalar;
  std::unique_ptr<MemoryStore> device = std::make_unique<MemoryStore>(), journal = std::make_unique<MemoryStore>();
  MemoryBlobStore files;
  std::unique_ptr<DesktopHub> hub;
  Json prompt;
  std::vector<std::string> move_events;
  bool hands_over = true;  // DesktopHub::Config

  World(OpenSslCrypto* p, uint8_t fill) : provider(p), scalar(32, fill) {}
  DesktopHub::Config Config(MemoryStore* dev, MemoryStore* jr) {
    DesktopHub::Config config;
    config.crypto = provider->table();
    config.device_store = dev->table();
    config.hub_store = jr->table();
    config.blobs = &files;
    config.now = Now;
    config.hands_over = hands_over;
    config.events = DesktopHub::TextEvents(
        [this](const std::string& kind, const std::string& json) {
          if (kind == "pairing") prompt = ParseJson(json);
          if (kind == "move") move_events.push_back(json);
        },
        nullptr);
    return config;
  }
  Json Open() {
    hub = std::make_unique<DesktopHub>(Config(device.get(), journal.get()));
    return hub->Open(scalar);
  }
  void Found() {
    Must(Open(), "the Hub is founded");
    Must(Call("confirmKit"), "its Recovery Kit is saved");
  }
  void Restart() { hub.reset(); Must(Open(), "the Hub opens again"); }
  Json Call(const std::string& action, const Json& args = Json::MakeObject()) { return hub->Call(action, args); }
  PersistentHub* store() { return hub->hub(); }
  Hub& state() { return hub->hub()->hub(); }
  std::string id() { return hub->core()->device_id(); }
  std::string Dump() { return Everything(journal.get()); }
};

// ---- a phone ----
struct Phone {
  Crypto crypto;
  MemoryStore store;
  std::unique_ptr<DeviceCore> core;
  std::unique_ptr<HubClient> client;
  World* target = nullptr;
  KeyPair key;
  explicit Phone(OpenSslCrypto* p) : crypto(p->table()) {
    core = std::make_unique<DeviceCore>(p->table(), store.table());
    key = crypto.Generate();
    core->SetDeviceKey(key.handle, key.public_key);
    client = std::make_unique<HubClient>(&crypto, core.get(), [this](const HttpRequest& r) {
      if (!target || !target->hub || !target->hub->opened()) return HttpResponse{.status = 0, .headers = {}, .body = {}};
      HttpRequest received = r;
      received.headers = Lower(r.headers);
      return target->hub->Handle(received, false);
    }, Now);
  }
  void Pair(World* hub) {
    target = hub;
    const Json code = Must(hub->Call("pairingCode", Object({{"routes", List({Object({{"k", Json("ip")}, {"host", Json("127.0.0.1")}, {"port", Json(1)}})})}})), "a pairing code");
    Must(client->PairStart(S(code, "url"), "Phone", "ios"), "the phone asks");
    Must(hub->Call("approve", Object({{"pairingId", Json(S(hub->prompt, "pairingId"))}})), "the phone is approved");
    Check(S(client->PairPoll(), "state") == "approved", "the phone is a member");
  }
  std::string id() { return core->device_id(); }
  std::string Hash() { return S(core->StateHash(false), "hash"); }
  // The move routes, as the computer that wants to be the Hub calls them.
  Json Move(const std::string& action, const std::string& move_id) {
    Json body = Object({{"v", Json(2)}, {"moveId", Json(move_id)}, {"installation", Json(std::string(64, 'a'))}, {"name", Json("Other")}, {"routes", Json::MakeArray()}});
    return action == "status" ? client->Call("GET", "/v2/hub/move/status?id=" + move_id, nullptr) : client->Call("POST", "/v2/hub/move/" + action, &body);
  }
};
int64_t Status(const Json& answer) { return IntOf(answer, "status"); }
const Json& Body(const Json& answer) { return At(answer, "body"); }
void MoveRefused(const Json& answer, const std::string& code, const std::string& reason, const std::string& what) {
  Check(Status(answer) >= 400 && S(Body(answer), "error") == code && S(Body(answer), "reason") == reason, what + ": " + code + "/" + reason + " expected, got " + CanonicalJson(answer).substr(0, 300));
}

// ---- Crescent Cloud ----
struct Cloud {
  OpenSslCrypto* provider;
  Crypto crypto;
  KeyPair key;
  std::unique_ptr<MemoryStore> store;
  std::unique_ptr<MemoryBlobStore> files;
  std::unique_ptr<PersistentHub> hub;
  std::vector<Json> receipts;
  bool paused = false;
  // A plan that ended (packages/cloud/cloud.mjs): reads go on, and of the writes only the checkpoint at the head from `booked`, the member of a booked move home.
  bool lapsed = false;
  std::string booked;
  explicit Cloud(OpenSslCrypto* p) : provider(p), crypto(p->table()), key(crypto.Generate()) {}
  std::string Key() const { return Base64(key.public_key); }
  HostingPosition Position() const {
    HostingPosition p;
    if (!receipts.empty()) { p.index = IntOf(At(receipts.back(), "payload"), "index"); p.hash = HostingTransferHash(crypto, receipts.back()); }
    return p;
  }
  Hub& vault() { return hub->hub(); }
  // Nothing there yet: the founding computer sends its vault.
  void Create() {
    store = std::make_unique<MemoryStore>();
    files = std::make_unique<MemoryBlobStore>();
    hub = std::make_unique<PersistentHub>(&crypto, store->table(), files.get());
  }
  Json Records() { return ArrayOf(vault().records()); }
  // The vault as Crescent Cloud holds it: a Hub seeded with the records and the checkpoint, and the files.
  void Install(const Json& membership, const Json& checkpoint, BlobStore* from) {
    store = std::make_unique<MemoryStore>();
    files = std::make_unique<MemoryBlobStore>();
    hub = std::make_unique<PersistentHub>(&crypto, store->table(), files.get());
    Must(hub->Call("seed", List({Object({{"membership", membership}, {"snapshot", checkpoint}})}), Now()), "Crescent Cloud installs the copy");
    for (const auto& [hash, bytes] : from->List()) files->Put(hash, *from->Get(hash));
  }
  // An upload: the offer and the copy are verified, the copy becomes the vault, and Crescent Cloud signs last.
  Json Take(const Json& offer, const Json& membership, const Json& checkpoint, BlobStore* from, const Bytes& computer) {
    HostingExpected expected;
    expected.source = computer;
    expected.destination = key.public_key;
    expected.previous = Position();
    VerifyHostingOffer(crypto, offer, membership, expected);
    VerifyHostingCopy(crypto, offer, membership, checkpoint, FilesOf(from));
    Install(membership, checkpoint, from);
    const Json receipt = AcceptHostingTransfer(crypto, offer, key, membership, expected);
    receipts.push_back(receipt);
    return receipt;
  }
  // A move home: the member's intent for the vault as Crescent Cloud holds it (its checkpoint is at the head).
  Json Intent(const std::string& move_id, const KeyPair& computer) {
    HostingIntentFields f;
    f.source = key.public_key;
    f.destination = computer.public_key;
    f.member = DeviceIdOf(crypto, computer.public_key);
    f.move_id = move_id;
    f.member_key = computer;
    f.previous = Position();
    f.membership = Records();
    f.checkpoint = *vault().snapshot();
    f.files = FilesOf(files.get());
    return AuthorizeHostingTransfer(crypto, f);
  }
  Json Switch(const Json& ready, const Bytes& computer) {
    HostingExpected expected;
    expected.destination = computer;
    expected.previous = Position();
    const Json receipt = SwitchHostingTransfer(crypto, ready, key, Records(), expected);
    receipts.push_back(receipt);
    return receipt;
  }
  Json Refusal(const std::string& vault_id, const std::string& move_id, const std::string& direction) { return RefuseHostingTransfer(crypto, vault_id, move_id, direction, key); }
  // The hosted service, for a replica that follows it: signed answers from its copy of the vault.
  Transport Service() {
    return [this](const HttpRequest& request) {
      const std::string route = request.target.substr(request.target.find("/v2/", 1));
      const std::string device = request.headers.at("Crescent-Device");
      auto signed_answer = [this, &request](int status, const std::string& payload) {
        return HttpResponse{.status = status,
                            .headers = {{"Crescent-Hub-Signature", SignResponse(crypto, key.handle, {request.headers.at("Crescent-Signature"), status, ToBytes(payload)})}},
                            .body = payload};
      };
      const bool founding = route == "/v2/vault" && request.method == "POST";
      if (!founding && !vault().MemberOf(device)) return HttpResponse{.status = 401, .headers = {}, .body = "{}"};
      const bool exporting = lapsed && route == "/v2/snapshot" && request.method == "PUT" && device == booked && IntOf(ParseJson(request.body), "upTo") == vault().head();
      Json body;
      if (route.starts_with("/v2/ops?after=")) body = hub->Call("pull", List({Json(device), Json(static_cast<int64_t>(std::stoll(route.substr(14)))), Json(100)}), Now());
      else if (route.starts_with("/v2/blobs?after=")) {
        const size_t limit = route.find("&limit=");
        body = hub->Call("listBlobs", List({Json(device), Json(route.substr(16, limit - 16)), Json(static_cast<int64_t>(std::stoll(route.substr(limit + 7))))}), Now());
      } else if (route.starts_with("/v2/blob/") && request.method == "GET") {
        const std::optional<Bytes> file = files->Get(route.substr(9));
        if (file) return signed_answer(200, ToString(*file));
        body = Object({{"ok", Json(false)}, {"error", Json("NOT_FOUND")}});
      } else if (route == "/v2/snapshot" && request.method == "GET") {  // the stored checkpoint of the head, as it is
        body = vault().snapshot().value_or(Object({{"error", Json("NOT_FOUND")}}));
        body.Set("ok", vault().snapshot().has_value());
      } else if (paused && request.method != "GET") body = Object({{"ok", Json(false)}, {"error", Json("MOVE_IN_PROGRESS")}});
      else if (lapsed && request.method != "GET" && !exporting) body = Object({{"ok", Json(false)}, {"error", Json("ENTITLEMENT_INACTIVE")}});
      else if (founding) body = hub->Call("createVault", List({ParseJson(request.body)}), Now());
      else if (route == "/v2/members") body = hub->Call("appendMember", List({ParseJson(request.body)}), Now());
      else if (route == "/v2/ops") body = hub->Call("append", List({ParseJson(request.body)}), Now());
      else if (route == "/v2/ack") body = hub->Call("ack", List({Json(device), *ParseJson(request.body).Get("seq")}), Now());
      else if (route == "/v2/bootstrap") body = hub->Call("bootstrap", List({Json(device)}), Now());
      else if (route == "/v2/snapshot" && request.method == "PUT") body = hub->Call("putSnapshot", List({ParseJson(request.body)}), Now());
      else body = Object({{"ok", Json(false)}, {"error", Json("NOT_FOUND")}});
      int status = 200;
      if (!Ok(body)) { const ErrorInfo* error = LookupError(S(body, "error")); status = error ? error->status : 400; }
      body.Erase("ok");
      return signed_answer(status, CanonicalJson(body));
    };
  }
};

// ---- the computer's driver, step by step ----
struct Upload {
  std::string move_id;
  Json intent, membership, checkpoint, offer, receipt;
};
Json Destination(const Cloud& cloud, std::initializer_list<std::pair<const char*, Json>> more = {}) {
  Json args = Object({{"destination", Json(cloud.Key())}});
  for (const auto& f : more) args.Set(f.first, f.second);
  return args;
}
Json Intend(World& a, Cloud& cloud, Upload* u) {
  if (u->move_id.empty()) u->move_id = Uuid();
  const Json r = a.Call("hostingUploadIntent", Destination(cloud, {{"moveId", Json(u->move_id)}}));
  if (Ok(r)) { u->intent = At(r, "intent"); u->membership = At(r, "membership"); u->checkpoint = At(r, "checkpoint"); }
  return r;
}
Json Freeze(World& a, Cloud& cloud, Upload* u) {
  const Json r = a.Call("hostingFreeze", Destination(cloud, {{"intent", u->intent}}));
  if (Ok(r)) u->offer = At(r, "offer");
  return r;
}
Json Complete(World& a, Cloud& cloud, Upload* u) {
  if (u->receipt.is_null()) u->receipt = cloud.Take(u->offer, u->membership, u->checkpoint, &a.files, a.hub->core()->public_key());
  return a.Call("hostingComplete", Destination(cloud, {{"receipt", u->receipt}}));
}
Upload Uploaded(World& a, Cloud& cloud) {
  Upload u;
  Must(Intend(a, cloud, &u), "the intent");
  Must(Freeze(a, cloud, &u), "the freeze");
  Must(Complete(a, cloud, &u), "the upload completes");
  return u;
}

struct Home {
  std::string move_id;
  KeyPair computer;
  std::string device;
  Json intent, ready, receipt;
};
HostingReceiveArgs Receiving(const Cloud& cloud, const Home& h) {
  return HostingReceiveArgs{.move_id = h.move_id, .device = h.device, .authority = h.computer.public_key, .source = cloud.key.public_key, .previous = {},
                            .receipts = Json(), .membership = Json(), .known_membership = Json::MakeArray(), .head = 0, .hub_move_attempt = false};
}
Home NewHome(OpenSslCrypto* provider, const Bytes& scalar) {
  Crypto crypto(provider->table());
  Home h;
  h.move_id = Uuid();
  h.computer = crypto.ImportScalar(scalar);
  h.device = DeviceIdOf(crypto, h.computer.public_key);
  return h;
}
Json Receive(PersistentHub* hub, const HostingReceiveArgs& args) { return hub->Hosting([&](Hub& x) { return x.HostingReceive(args, Now()); }); }
Json StageFiles(PersistentHub* hub, Cloud& cloud, const Home& h) {
  Json last = Object({{"ok", Json(true)}});
  for (const auto& entry : cloud.files->List()) {
    last = hub->Hosting([&](Hub& x) { return x.HostingStage(h.move_id, h.device, entry.first, *cloud.files->Get(entry.first)); });
    if (!Ok(last)) return last;
  }
  return last;
}
Json ReadyStep(PersistentHub* hub, Cloud& cloud, Home* h) {
  const Json r = hub->Hosting([&](Hub& x) { return x.HostingReady(h->intent, h->device, h->computer, cloud.Records(), *cloud.vault().snapshot(), Json::MakeArray(), 0, Now()); });
  if (Ok(r)) h->ready = At(r, "ready");
  return r;
}
Json OpenStep(PersistentHub* hub, const Home& h) { return hub->Hosting([&](Hub& x) { return x.HostingOpen(h.receipt, h.device, h.computer); }); }
Json Discard(PersistentHub* hub, const Home& h, const Json& refusal, const std::string& vault, const Json& later = Json(), const Json& membership = Json()) {
  return hub->Hosting([&](Hub& x) { return x.HostingDiscard(h.move_id, refusal, h.device, vault, later, membership, h.computer); });
}
// Up to the installed, closed copy.
Home Installed(World& a, Cloud& cloud, PersistentHub* hub) {
  Home h = NewHome(a.provider, a.scalar);
  Must(Receive(hub, Receiving(cloud, h)), "receive");
  cloud.paused = true;
  h.intent = cloud.Intent(h.move_id, h.computer);
  Must(StageFiles(hub, cloud, h), "stage");
  Must(ReadyStep(hub, cloud, &h), "ready");
  return h;
}
void SwitchAndOpen(Cloud& cloud, PersistentHub* hub, Home* h) {
  h->receipt = cloud.Switch(h->ready, h->computer.public_key);
  Must(OpenStep(hub, *h), "open");
}

// ---- a vault on a computer, with a phone ----
struct Rig {
  OpenSslCrypto provider;
  Crypto crypto;
  World a;
  Phone phone, other;
  Cloud cloud;
  std::string file_hash;
  Bytes file;
  Rig() : crypto(provider.table()), a(&provider, 7), phone(&provider), other(&provider), cloud(&provider) {
    a.Found();
    Must(a.Call("command", Object({{"command", SpaceCommand()}})), "a Space");
    Must(a.Call("command", Object({{"command", PinCommand("pin1", "sa")}})), "a pin");
    phone.Pair(&a);
    other.Pair(&a);
    Must(phone.client->Sync(), "the phone syncs");
    file = ToBytes("a sealed saved page");
    file_hash = Hex(crypto.Sha256(file));
    Must(phone.client->PutFile(file_hash, file), "a file on the Hub");
  }
  std::string vault() { return a.hub->core()->vault(); }
  Json Profiles() { return a.Call("tree", Json::MakeObject()); }
};

// Every write is refused with `code` and changes nothing; every read still works. The writes are ones the Hub would take if it were not fenced.
struct Writes {
  Json envelope, record, snapshot;
  explicit Writes(Rig& r) {
    Must(r.phone.core->Command(PinCommand("phonepin", "sa")), "the phone edits");
    envelope = At(r.phone.core->OutboxNext(1), "envelopes").items().front();
    const Json revoke = r.phone.core->RevokeDevice(r.other.id());
    Check(Ok(revoke), "the phone signs a record: " + CanonicalJson(revoke));
    record = At(revoke, "record");
    snapshot = At(r.a.state().Bootstrap(r.a.id(), Now()), "snapshot");
  }
  void Fenced(Rig& r, const std::string& code) {
    PersistentHub* hub = r.a.store();
    const int64_t head = r.a.state().head();
    const size_t files = r.a.files.List().size();
    Refused(hub->Call("append", List({envelope}), Now()), code, "append");
    Refused(hub->Call("appendMember", List({record}), Now()), code, "appendMember");
    if (!snapshot.is_null()) Refused(hub->Call("putSnapshot", List({snapshot}), Now()), code, "putSnapshot");
    Refused(hub->Call("compact", Json::MakeArray(), Now()), code, "compact");
    Refused(hub->Call("ack", List({Json(r.phone.id()), Json(0)}), Now()), code, "ack");
    const Bytes more = ToBytes("another sealed page");
    Refused(hub->PutBlob(r.phone.id(), Hex(r.crypto.Sha256(more)), more, Now()), code, "a file put");
    Refused(hub->Call("deleteBlob", List({Json(r.phone.id()), Json(r.file_hash)}), Now()), code, "a file delete");
    Refused(hub->SweepBlobs({}, Now(), 0), code, "the Hub's sweep");
    Refused(hub->Call("createVault", List({record}), Now()), code, "createVault");
    Refused(hub->Call("seed", List({Object({})}), Now()), code, "seed");
    // The same through the transport, and pairing.
    Check(S(r.phone.client->PutFile(Hex(r.crypto.Sha256(more)), more), "error") == code, "a file put over the network");
    const HttpResponse pair = r.a.hub->Handle(HttpRequest{.method = "POST", .target = "/v2/pair/request", .headers = {}, .body = "{}", .peer = ""}, false);
    Check(pair.body.find("\"error\":\"" + code + "\"") != std::string::npos, "a pairing request: " + pair.body);
    // This computer's own actions.
    for (const char* action : {"pairingCode", "approve", "revoke", "recoveryKit", "command", "purge", "compact", "sweepFiles"}) {
      Refused(r.a.Call(action, Object({{"routes", Json::MakeArray()}, {"command", PinCommand("late", "sa")}})), code, action);
    }
    // A phone that syncs meanwhile is refused and keeps its edit, to send again.
    r.phone.client->Sync();
    Check(IntOf(r.phone.core->Status(), "pending") == 1, "the phone's edit still waits: " + CanonicalJson(r.phone.core->Status()));
    Check(r.a.state().head() == head && r.a.files.List().size() == files, "nothing was written");
    Check(IntOf(r.a.hub->core()->Status(), "outbox") == 0, "nothing waits in this computer's outbox");
    Must(hub->Call("pull", List({Json(r.phone.id()), Json(r.a.state().compacted_through()), Json(10)}), Now()), "a pull");
    Must(hub->Call("bootstrap", List({Json(r.phone.id())}), Now()), "a bootstrap");
    Must(hub->Call("listBlobs", List({Json(r.phone.id()), Json(""), Json(10)}), Now()), "a list of files");
    Must(hub->Call("handover", List({Json(r.phone.id())}), Now()), "a handover");
    Bytes read;
    Must(hub->GetBlob(r.phone.id(), r.file_hash, Now(), &read), "a file read");
  }
};

// One step of the authority state with the store failing after n operations, for every n until it goes through: a failure answers UNAVAILABLE and leaves the store
// (so the receipt, the flag and the authority change alike) exactly as it was.
Json EveryCrash(MemoryStore* store, const std::function<Json()>& step, const std::string& what) {
  for (int n = 0; n < 500; ++n) {
    const std::string before = Everything(store);
    store->FailAfter(n);
    const Json r = step();
    store->FailAfter(-1);
    if (Ok(r)) {
      Check(n > 0, what + ": the step writes");
      Check(Everything(store) != before, what + ": and is stored");
      return r;
    }
    Refused(r, "UNAVAILABLE", what + " with a failing store");
    Check(Everything(store) == before, what + ": nothing of it was stored");
  }
  Check(false, what + " never went through");
  return Json();
}
// What a Hub rebuilt from the store says about the authority state.
Json Reread(Rig& r, MemoryStore* store) {
  Hub hub = Hub::FromStore(&r.crypto, Store(store->table()));
  return hub.HostingStatus();
}
std::string Phase(const Json& status) { return S(At(status, "state"), "phase"); }
bool Flag(MemoryStore* store) { return Store(store->table()).Get("hub.hosting", "history").has_value(); }

// ---- an upload: the source ----
void UploadFencesAndRefusals() {
  g_scenario = "upload source";
  Rig r;
  Writes writes(r);
  Upload u;
  u.move_id = "not-a-move";
  Refused(Intend(r.a, r.cloud, &u), "BAD_REQUEST", "a move id that is none");
  u.move_id.clear();
  Must(Intend(r.a, r.cloud, &u), "the intent");
  Check(Phase(r.a.Call("hostingStatus")).empty() && At(r.a.Call("moveStatus"), "hosting").as_string().empty(), "an intent fences nothing");
  Refused(r.a.Call("hostingUploadCopy"), "NOT_FOUND", "there is no copy before the freeze");

  // An intent another computer made, one for another destination, and one that was altered.
  Upload wrong = u;
  wrong.intent = u.intent;
  Json payload = At(u.intent, "payload");
  payload.Set("member", Json(r.phone.id()));
  wrong.intent.Set("payload", payload);
  Refused(Freeze(r.a, r.cloud, &wrong), "UNAUTHORIZED", "another member's intent");
  Cloud elsewhere(&r.provider);
  Refused(r.a.Call("hostingFreeze", Destination(elsewhere, {{"intent", u.intent}})), "BAD_HOSTING_TRANSFER", "an intent for another destination");
  payload = At(u.intent, "payload");
  payload.Set("index", Json(2));
  wrong.intent.Set("payload", payload);
  Refused(Freeze(r.a, r.cloud, &wrong), "BAD_HOSTING_TRANSFER", "an altered intent");
  Check(Phase(r.a.Call("hostingStatus")).empty(), "a refused freeze fences nothing");

  // An edit of this computer that the journal has not taken: it goes first.
  r.a.journal->FailAfter(0);
  const Json edit = r.a.Call("command", Object({{"command", PinCommand("unsent", "sa")}}));
  r.a.journal->FailAfter(-1);
  Check(Ok(edit) && IntOf(r.a.hub->core()->Status(), "outbox") == 1, "an edit waits: " + CanonicalJson(edit));
  Refused(Freeze(r.a, r.cloud, &u), "NOT_READY", "a freeze with an edit waiting");
  Must(r.a.Call("sync"), "the edit is sent");
  // The journal moved on since the intent.
  Refused(Freeze(r.a, r.cloud, &u), "NOT_READY", "an intent from before the journal moved on");
  Must(Intend(r.a, r.cloud, &u), "the intent again");

  // A code that is showing ends with the freeze.
  const Json code = Must(r.a.Call("pairingCode", Object({{"routes", List({Object({{"k", Json("ip")}, {"host", Json("127.0.0.1")}, {"port", Json(1)}})})}})), "a code");
  const Json frozen = Must(EveryCrash(r.a.journal.get(), [&] { return Freeze(r.a, r.cloud, &u); }, "freeze"), "frozen");
  Check(Phase(Reread(r, r.a.journal.get())) == "frozen" && !Flag(r.a.journal.get()), "frozen is kept, and an offer is not hosted history");
  Phone late(&r.provider);
  late.target = &r.a;
  Check(!Ok(late.client->PairStart(S(code, "url"), "Late", "ios")), "the code is gone");
  writes.snapshot = At(Must(r.a.store()->Call("bootstrap", List({Json(r.phone.id())}), Now()), "boot"), "snapshot");
  writes.Fenced(r, "MOVE_IN_PROGRESS");
  Check(S(r.a.Call("moveStatus"), "hosting") == "MOVE_IN_PROGRESS", "the host is told of the fence");
  Refused(r.a.state().HostingUploadIntent(Uuid(), r.a.id(), r.crypto.ImportScalar(r.a.scalar), r.cloud.key.public_key, Now()), "MOVE_IN_PROGRESS",
          "the Hub itself makes no intent while fenced");
  // A step that fails after it has changed something changes nothing, in memory as in the store.
  const std::string frozen_rows = r.a.Dump();
  Refused(r.a.store()->Hosting([&](Hub& x) -> Json {
            Must(x.HostingAbort(r.cloud.Refusal(r.vault(), u.move_id, "to-cloud"), r.a.id(), r.cloud.key.public_key), "the change");
            throw ProtocolError("BAD_HOSTING_TRANSFER", "after the change");
          }), "BAD_HOSTING_TRANSFER", "a step that fails late");
  Check(Phase(r.a.Call("hostingStatus")) == "frozen" && r.a.Dump() == frozen_rows, "is forgotten whole");

  // The same call is answered the same, another intent is refused, after a restart too.
  const Json offer = u.offer;
  Must(Freeze(r.a, r.cloud, &u), "freeze again");
  Check(u.offer == offer && At(frozen, "offer") == offer, "the same offer");
  r.a.Restart();
  Check(Phase(r.a.Call("hostingStatus")) == "frozen", "still frozen");
  Must(Freeze(r.a, r.cloud, &u), "freeze after a restart");
  Check(u.offer == offer, "the same offer after a restart");
  const Json copy = Must(r.a.Call("hostingUploadCopy"), "the frozen copy, again");
  Check(At(copy, "offer") == offer && At(copy, "membership") == u.membership && At(copy, "checkpoint") == u.checkpoint && At(copy, "files").items().size() == 1,
        "all a driver needs to go on after a crash: " + CanonicalJson(At(copy, "files")));
  Upload second;
  Refused(Intend(r.a, r.cloud, &second), "MOVE_IN_PROGRESS", "a second upload");
  second.intent = u.intent;
  Json other_move = At(u.intent, "payload");
  other_move.Set("moveId", Json(Uuid()));
  second.intent.Set("payload", other_move);
  Refused(Freeze(r.a, r.cloud, &second), "MOVE_IN_PROGRESS", "another move's freeze");

  // Only Crescent Cloud's signed refusal of exactly this move resumes the Hub.
  auto abort = [&](const Json& refusal) { return r.a.Call("hostingAbort", Destination(r.cloud, {{"refusal", refusal}})); };
  Refused(abort(elsewhere.Refusal(r.vault(), u.move_id, "to-cloud")), "BAD_HOSTING_TRANSFER", "another authority's refusal");
  Refused(abort(r.cloud.Refusal(r.vault(), u.move_id, "to-personal")), "BAD_HOSTING_TRANSFER", "the other direction's refusal");
  Refused(abort(r.cloud.Refusal(std::string(22, 'A'), u.move_id, "to-cloud")), "BAD_HOSTING_TRANSFER", "another vault's refusal");
  Refused(abort(r.cloud.Refusal(r.vault(), Uuid(), "to-cloud")), "MOVE_IN_PROGRESS", "another move's refusal");
  Json altered = r.cloud.Refusal(r.vault(), u.move_id, "to-cloud");
  altered.Set("signature", At(r.cloud.Refusal(r.vault(), Uuid(), "to-cloud"), "signature"));
  Refused(abort(altered), "BAD_HOSTING_TRANSFER", "a refusal under another's signature");
  Refused(r.a.store()->Hosting([&](Hub& x) { return x.HostingAbort(r.cloud.Refusal(r.vault(), u.move_id, "to-cloud"), r.phone.id(), r.cloud.key.public_key); }),
          "UNAUTHORIZED", "another member's abort");
  Check(Phase(r.a.Call("hostingStatus")) == "frozen", "still frozen after every refused abort");
  const Json refusal = r.cloud.Refusal(r.vault(), u.move_id, "to-cloud");
  Must(EveryCrash(r.a.journal.get(), [&] { return abort(refusal); }, "abort"), "aborted");
  Check(Phase(Reread(r, r.a.journal.get())) == "active", "serving again");
  Must(abort(refusal), "the same abort again");
  Refused(abort(r.cloud.Refusal(r.vault(), u.move_id, "to-cloud")), "MOVE_CANCELLED", "another refusal of an ended move");
  Refused(Freeze(r.a, r.cloud, &u), "MOVE_CANCELLED", "a late freeze of an ended move");
  Refused(Intend(r.a, r.cloud, &u), "MOVE_CANCELLED", "an intent for an ended move");
  r.a.Restart();
  Refused(Freeze(r.a, r.cloud, &u), "MOVE_CANCELLED", "a late freeze after a restart");
  Must(r.a.Call("command", Object({{"command", PinCommand("after", "sa")}})), "writes work");
  Must(r.phone.client->Sync(), "the phone's queued edit goes through");
  Check(IntOf(r.phone.core->Status(), "outbox") == 0 && IntOf(r.phone.core->Status(), "pending") == 0, "and nothing was lost");
}

void RefusalBeforeFreeze() {
  g_scenario = "refused before the freeze";
  Rig r;
  Upload u;
  Must(Intend(r.a, r.cloud, &u), "the intent");
  const Json refusal = r.cloud.Refusal(r.vault(), u.move_id, "to-cloud");
  auto abort = [&] { return r.a.Call("hostingAbort", Destination(r.cloud, {{"refusal", refusal}})); };
  Must(EveryCrash(r.a.journal.get(), abort, "a refusal at a serving Hub"), "recorded");
  Check(Phase(r.a.Call("hostingStatus")).empty(), "the Hub serves as before");
  Refused(Freeze(r.a, r.cloud, &u), "MOVE_CANCELLED", "the delayed freeze");
  Upload next;
  Must(Intend(r.a, r.cloud, &next), "another upload");
  Must(Freeze(r.a, r.cloud, &next), "goes on");
  Must(abort(), "the same refusal is still answered");
  Check(Phase(r.a.Call("hostingStatus")) == "frozen", "and the other upload stays frozen");
}

// A pairing code that is showing ends with the freeze: it does not come back when the Hub serves again.
void CodeEndsAtTheFreeze() {
  for (const bool frozen : {false, true}) {
    g_scenario = frozen ? "a code at a freeze" : "a code without a freeze";
    Rig r;
    Upload u;
    Must(Intend(r.a, r.cloud, &u), "the intent");
    const Json code = Must(r.a.Call("pairingCode", Object({{"routes", List({Object({{"k", Json("ip")}, {"host", Json("127.0.0.1")}, {"port", Json(1)}})})}})), "a code");
    if (frozen) {
      Must(Freeze(r.a, r.cloud, &u), "freeze");
      Must(r.a.Call("hostingAbort", Destination(r.cloud, {{"refusal", r.cloud.Refusal(r.vault(), u.move_id, "to-cloud")}})), "resumed");
    }
    Phone later(&r.provider);
    later.target = &r.a;
    Check(Ok(later.client->PairStart(S(code, "url"), "Later", "ios")) != frozen, "the code is good only where nothing froze");
  }
}

void UploadCompletes() {
  g_scenario = "upload completes";
  Rig r;
  Writes writes(r);
  Upload u;
  Must(Intend(r.a, r.cloud, &u), "the intent");
  Must(Freeze(r.a, r.cloud, &u), "freeze");
  r.a.Restart();  // (a driver that kept nothing but its move id goes on with what the Hub gives it)
  const Json copy = Must(r.a.Call("hostingUploadCopy"), "the frozen copy");
  const Json receipt = r.cloud.Take(At(copy, "offer"), At(copy, "membership"), At(copy, "checkpoint"), &r.a.files, r.a.hub->core()->public_key());
  auto complete = [&](const Json& value) { return r.a.Call("hostingComplete", Destination(r.cloud, {{"receipt", value}})); };

  Json bad = receipt;
  bad.Set("destinationSignature", At(receipt, "memberSignature"));
  Refused(complete(bad), "BAD_HOSTING_TRANSFER", "a receipt Crescent Cloud did not sign");
  Json payload = At(receipt, "payload");
  payload.Set("member", Json(r.phone.id()));
  bad = receipt;
  bad.Set("payload", payload);
  Refused(complete(bad), "UNAUTHORIZED", "another member's receipt");
  payload = At(receipt, "payload");
  payload.Set("head", Json(IntOf(payload, "head") + 1));
  bad.Set("payload", payload);
  Refused(complete(bad), "MOVE_IN_PROGRESS", "a receipt for another offer");
  const KeyPair stranger = r.crypto.Generate();
  Refused(r.a.store()->Hosting([&](Hub& x) { return x.HostingComplete(receipt, r.a.id(), stranger, r.cloud.key.public_key); }),
          "BAD_HOSTING_TRANSFER", "a receipt that leaves another computer");
  Check(Phase(r.a.Call("hostingStatus")) == "frozen" && !Flag(r.a.journal.get()), "still frozen, with no history");

  Must(EveryCrash(r.a.journal.get(), [&] { return complete(receipt); }, "complete"), "completed");
  const Json kept = Reread(r, r.a.journal.get());
  Check(Phase(kept) == "moved" && At(At(kept, "state"), "receipt") == receipt && True(kept, "hostedHistory") && Flag(r.a.journal.get()), "the receipt, the flag and the authority together");
  writes.Fenced(r, "HUB_MOVED");
  Check(S(r.a.Call("moveStatus"), "hosting") == "HUB_MOVED", "the host is told the vault left");
  Refused(r.a.state().HostingUploadIntent(Uuid(), r.a.id(), r.crypto.ImportScalar(r.a.scalar), r.cloud.key.public_key, Now()), "HUB_MOVED", "no intent from it");
  Refused(r.a.Call("hostingUploadCopy"), "NOT_FOUND", "and no frozen copy");
  Must(complete(receipt), "the same receipt again");
  Refused(complete(bad), "MOVE_IN_PROGRESS", "another receipt for a completed move");
  Refused(r.a.Call("hostingAbort", Destination(r.cloud, {{"refusal", r.cloud.Refusal(r.vault(), u.move_id, "to-cloud")}})), "MOVE_IN_PROGRESS", "an abort after the commit");
  const Json offer = u.offer;
  Must(Freeze(r.a, r.cloud, &u), "the committed move's freeze is answered");
  Check(u.offer == offer, "with its offer");
  Upload again;
  Refused(Intend(r.a, r.cloud, &again), "HUB_MOVED", "a second upload of a vault that left");
  again.intent = u.intent;
  Json intent_payload = At(u.intent, "payload");
  intent_payload.Set("moveId", Json(Uuid()));
  again.intent.Set("payload", intent_payload);
  Refused(Freeze(r.a, r.cloud, &again), "MOVE_IN_PROGRESS", "another freeze after the move");
  r.a.Restart();
  Check(Phase(r.a.Call("hostingStatus")) == "moved", "a restart keeps it");
  writes.Fenced(r, "HUB_MOVED");
  Check(IntOf(r.phone.core->Status(), "pending") == 1, "the phone's edit still waits, for Crescent Cloud");
}

// ---- a move home: the destination ----
void MoveHome() {
  g_scenario = "move home";
  Rig r;
  const Upload u = Uploaded(r.a, r.cloud);
  PersistentHub* hub = r.a.store();
  Writes writes(r);
  writes.snapshot = At(Must(hub->Call("bootstrap", List({Json(r.phone.id())}), Now()), "boot"), "snapshot");
  Home h = NewHome(&r.provider, r.a.scalar);

  HostingReceiveArgs args = Receiving(r.cloud, h);
  args.move_id = "nonsense";
  Refused(Receive(hub, args), "BAD_REQUEST", "a move id that is none");
  args = Receiving(r.cloud, h);
  Cloud elsewhere(&r.provider);
  args.source = elsewhere.key.public_key;
  Refused(Receive(hub, args), "UNAUTHORIZED", "another source than the receipt's destination");
  args = Receiving(r.cloud, h);
  args.authority = elsewhere.key.public_key;
  Refused(Receive(hub, args), "UNAUTHORIZED", "another computer than the one that uploaded, with nothing followed");
  args = Receiving(r.cloud, h);
  args.hub_move_attempt = true;
  Refused(Receive(hub, args), "MOVE_IN_PROGRESS", "while this computer takes over from another");
  args = Receiving(r.cloud, h);
  args.move_id = u.move_id;
  Refused(Receive(hub, args), "MOVE_IN_PROGRESS", "a committed move's id");
  Check(Phase(r.a.Call("hostingStatus")) == "moved", "every refusal left the Hub as it was");

  Must(EveryCrash(r.a.journal.get(), [&] { return Receive(hub, Receiving(r.cloud, h)); }, "receive"), "receiving");
  Check(Phase(Reread(r, r.a.journal.get())) == "receiving", "kept");
  Must(Receive(hub, Receiving(r.cloud, h)), "the same receive again");
  args = Receiving(r.cloud, h);
  args.move_id = Uuid();
  Refused(Receive(hub, args), "MOVE_IN_PROGRESS", "another move while receiving");
  writes.Fenced(r, "MOVE_IN_PROGRESS");

  // Crescent Cloud holds a second file this computer does not have, and one it has.
  const Bytes added = ToBytes("a page saved while the vault was hosted");
  const std::string added_hash = Hex(r.crypto.Sha256(added));
  r.cloud.files->Put(added_hash, added);
  h.intent = r.cloud.Intent(h.move_id, h.computer);
  auto stage = [&](const std::string& hash, const Bytes& bytes, const std::string& move, const std::string& device) {
    return hub->Hosting([&](Hub& x) { return x.HostingStage(move, device, hash, bytes); });
  };
  Refused(ReadyStep(hub, r.cloud, &h), "BAD_HOSTING_TRANSFER", "ready with a file missing");
  Refused(stage(added_hash, ToBytes("not those bytes"), h.move_id, h.device), "BLOB_MISMATCH", "a file that is not its hash");
  Refused(stage(added_hash, added, Uuid(), h.device), "NOT_FOUND", "a file of another move");
  Refused(stage(added_hash, added, h.move_id, r.phone.id()), "UNAUTHORIZED", "another member's file");
  Check(!r.a.files.Has(added_hash), "none of them was kept");
  r.a.journal->FailAfter(0);
  Refused(stage(added_hash, added, h.move_id, h.device), "UNAVAILABLE", "a file whose note cannot be kept");
  r.a.journal->FailAfter(-1);
  Check(!r.a.files.Has(added_hash), "is taken out again");
  Check(True(Must(stage(added_hash, added, h.move_id, h.device), "staged"), "stored"), "stored");
  Check(!True(Must(stage(added_hash, added, h.move_id, h.device), "staged again"), "stored"), "once");
  Check(!True(Must(stage(r.file_hash, r.file, h.move_id, h.device), "a file the Hub had"), "stored"), "as it was");
  Check(True(Must(hub->Hosting([&](Hub& x) { return x.HostingUnstage(h.move_id, h.device, r.file_hash); }), "unstage"), "deleted"), "unstaged");
  Check(r.a.files.Has(r.file_hash), "a file the Hub had before is not deleted");
  Must(hub->Hosting([&](Hub& x) { return x.HostingUnstage(h.move_id, h.device, added_hash); }), "unstage what was added");
  Check(!r.a.files.Has(added_hash), "it goes");
  Must(StageFiles(hub, r.cloud, h), "stage all");

  auto ready_with = [&](const Json& intent, const Json& membership, const Json& checkpoint, const Json& known, int64_t head, const std::string& device) {
    return hub->Hosting([&](Hub& x) { return x.HostingReady(intent, device, h.computer, membership, checkpoint, known, head, Now()); });
  };
  const Json records = r.cloud.Records(), checkpoint = *r.cloud.vault().snapshot();
  Refused(ready_with(h.intent, records, checkpoint, Json::MakeArray(), 0, r.phone.id()), "UNAUTHORIZED", "another member's ready");
  Json theirs = h.intent;
  Json their_payload = At(h.intent, "payload");
  their_payload.Set("member", Json(r.phone.id()));
  theirs.Set("payload", their_payload);
  Refused(ready_with(theirs, records, checkpoint, Json::MakeArray(), 0, h.device), "UNAUTHORIZED", "another member's intent");
  Refused(ready_with(theirs, records, checkpoint, Json::MakeArray(), 0, r.phone.id()), "UNAUTHORIZED", "a move another member is receiving");
  // A file the Hub still has that the vault no longer does (deleted while it was hosted).
  const Bytes let_go = ToBytes("a page the vault let go of");
  const std::string let_go_hash = Hex(r.crypto.Sha256(let_go));
  r.a.files.Put(let_go_hash, let_go);
  Json longer = records;
  longer.Push(records.items().back());
  Refused(ready_with(h.intent, records, checkpoint, longer, 0, h.device), "BAD_HOSTING_TRANSFER", "a chain behind what this computer's replica holds");
  Refused(ready_with(h.intent, records, checkpoint, Json::MakeArray(), IntOf(checkpoint, "upTo") + 1, h.device), "BAD_HOSTING_TRANSFER", "a head behind what this computer has seen");
  Json forked = records;
  forked.items().back().Set("ts", Json(1));
  Refused(ready_with(h.intent, forked, checkpoint, Json::MakeArray(), 0, h.device), "BAD_MEMBERSHIP", "a forged chain");
  Json swapped = checkpoint;
  swapped.Set("upTo", Json(IntOf(checkpoint, "upTo") - 1));
  Check(!Ok(ready_with(h.intent, records, swapped, Json::MakeArray(), 0, h.device)), "an altered checkpoint");
  // A replay: the intent of the upload itself (the other direction), and one made against an older position of the chain.
  Json replay = u.intent;
  Json replayed = At(u.intent, "payload");
  replayed.Set("moveId", Json(h.move_id));
  replay.Set("payload", replayed);
  Refused(ready_with(replay, records, checkpoint, Json::MakeArray(), 0, h.device), "BAD_HOSTING_TRANSFER", "the upload's intent, replayed");
  std::vector<Json> history;
  history.swap(r.cloud.receipts);
  const Json stale = r.cloud.Intent(h.move_id, h.computer);
  history.swap(r.cloud.receipts);
  Refused(ready_with(stale, records, checkpoint, Json::MakeArray(), 0, h.device), "BAD_HOSTING_TRANSFER", "an intent that forks the receipt chain");
  Check(Phase(r.a.Call("hostingStatus")) == "receiving" && !r.a.state().records().empty() && r.a.files.Has(added_hash) && r.a.files.Has(let_go_hash),
        "a refused ready installs nothing and drops nothing");

  Must(EveryCrash(r.a.journal.get(), [&] { return ReadyStep(hub, r.cloud, &h); }, "ready"), "ready");
  const Json installed = Reread(r, r.a.journal.get());
  Check(Phase(installed) == "ready" && IntOf(installed, "head") == IntOf(checkpoint, "upTo") && True(installed, "hostedHistory"), "installed, closed");
  Check(r.a.files.Has(added_hash) && r.a.files.Has(r.file_hash) && !r.a.files.Has(let_go_hash), "with the files of the move and no others");
  const Json signed_ready = h.ready;
  Must(ReadyStep(hub, r.cloud, &h), "ready again");
  Check(h.ready == signed_ready, "the same ready");
  Refused(ready_with(replay, records, checkpoint, Json::MakeArray(), 0, h.device), "MOVE_IN_PROGRESS", "another intent once ready");
  writes.snapshot = checkpoint;
  writes.Fenced(r, "MOVE_IN_PROGRESS");

  // Only the switch's receipt for this very ready opens it.
  h.receipt = r.cloud.Switch(h.ready, h.computer.public_key);
  Home wrong = h;
  wrong.receipt.Set("destinationSignature", At(h.receipt, "sourceSignature"));
  Refused(OpenStep(hub, wrong), "MOVE_IN_PROGRESS", "a receipt for another ready");
  wrong.receipt = h.receipt;
  wrong.receipt.Set("sourceSignature", At(h.receipt, "destinationSignature"));
  Refused(OpenStep(hub, wrong), "BAD_HOSTING_TRANSFER", "a receipt Crescent Cloud did not sign");
  wrong = h;
  wrong.device = r.phone.id();
  Refused(OpenStep(hub, wrong), "UNAUTHORIZED", "another member's open");
  wrong = h;
  Json opened_payload = At(h.receipt, "payload");
  opened_payload.Set("moveId", Json(Uuid()));
  wrong.receipt.Set("payload", opened_payload);
  Refused(OpenStep(hub, wrong), "NOT_FOUND", "a receipt of another move");
  Refused(Receive(hub, [&] { HostingReceiveArgs x = Receiving(r.cloud, h); x.move_id = Uuid(); return x; }()), "MOVE_IN_PROGRESS", "another move once ready");
  Must(EveryCrash(r.a.journal.get(), [&] { return OpenStep(hub, h); }, "open"), "open");
  Check(Phase(Reread(r, r.a.journal.get())) == "active" && Flag(r.a.journal.get()), "open, with its history");
  Must(OpenStep(hub, h), "the same receipt again");
  wrong = h;
  wrong.receipt.Set("sourceSignature", At(h.receipt, "destinationSignature"));
  Refused(OpenStep(hub, wrong), "MOVE_IN_PROGRESS", "another receipt for an opened move");
  Refused(Receive(hub, Receiving(r.cloud, h)), "MOVE_IN_PROGRESS", "the opened move's id");
  Must(ReadyStep(hub, r.cloud, &h), "a late ready is answered");
  Refused(Receive(hub, [&] { HostingReceiveArgs x = Receiving(r.cloud, h); x.move_id = Uuid(); return x; }()), "MOVE_IN_PROGRESS", "a serving Hub receives nothing");
  r.a.Restart();
  Must(r.phone.client->Sync(), "the phone's edit arrives");
  Check(IntOf(r.phone.core->Status(), "pending") == 0 && IntOf(r.phone.core->Status(), "outbox") == 0, "once");

  // The index of the chain goes on, and only this computer's key can have signed for it.
  Check(IntOf(At(h.receipt, "payload"), "index") == 2, "the second receipt of the chain");
  Upload next;
  Must(Intend(r.a, r.cloud, &next), "a second upload");
  Check(IntOf(At(next.intent, "payload"), "index") == 3, "continues it");
}

// A copy that is being received or installed goes only the ways it may.
void DiscardTheCopy() {
  g_scenario = "discard";
  Rig r;
  Uploaded(r.a, r.cloud);
  PersistentHub* hub = r.a.store();
  const Json moved = At(r.a.Call("hostingStatus"), "state");

  // While files are arriving, on request.
  Home early = NewHome(&r.provider, r.a.scalar);
  Must(Receive(hub, Receiving(r.cloud, early)), "receive");
  const Bytes added = ToBytes("a file of the move");
  r.cloud.files->Put(Hex(r.crypto.Sha256(added)), added);
  Must(StageFiles(hub, r.cloud, early), "stage");
  Home stranger_home = early;
  stranger_home.device = r.phone.id();
  Refused(Discard(hub, stranger_home, Json(), r.vault()), "UNAUTHORIZED", "another member's discard");
  Must(EveryCrash(r.a.journal.get(), [&] { return Discard(hub, early, Json(), r.vault()); }, "discard while receiving"), "dropped");
  Check(At(r.a.Call("hostingStatus"), "state") == moved, "the Hub is as it was");
  Check(!r.a.files.Has(Hex(r.crypto.Sha256(added))) && r.a.files.Has(r.file_hash), "only what the move added is gone");
  Refused(Discard(hub, early, Json(), r.vault()), "NOT_FOUND", "there is nothing left to drop");
  Must(Receive(hub, Receiving(r.cloud, early)), "a move that was only dropped may be received again");
  Refused(Discard(hub, early, r.cloud.Refusal(r.vault(), early.move_id, "to-cloud"), r.vault()), "BAD_HOSTING_TRANSFER", "a refusal of the other direction");
  Must(Discard(hub, early, r.cloud.Refusal(r.vault(), early.move_id, "to-personal"), r.vault()), "with the refusal it ends");
  Refused(Receive(hub, Receiving(r.cloud, early)), "MOVE_CANCELLED", "for good");

  // An installed copy: only proof that the move can never commit.
  Home h = Installed(r.a, r.cloud, hub);
  const std::string vault = r.vault();
  Cloud elsewhere(&r.provider);
  Refused(Discard(hub, h, Json(), vault), "BAD_HOSTING_TRANSFER", "no proof");
  Refused(Discard(hub, h, r.cloud.Refusal(vault, h.move_id, "to-cloud"), vault), "BAD_HOSTING_TRANSFER", "the other direction");
  Refused(Discard(hub, h, elsewhere.Refusal(vault, h.move_id, "to-personal"), vault), "BAD_HOSTING_TRANSFER", "another authority");
  Refused(Discard(hub, h, r.cloud.Refusal(std::string(22, 'B'), h.move_id, "to-personal"), std::string(22, 'B')), "BAD_HOSTING_TRANSFER", "another vault, whatever the caller says");
  Refused(Discard(hub, h, r.cloud.Refusal(vault, Uuid(), "to-personal"), vault), "BAD_HOSTING_TRANSFER", "another move");
  Check(Phase(r.a.Call("hostingStatus")) == "ready" && r.a.state().has_vault() && r.a.files.Has(r.file_hash), "the copy stays");
  const Json refusal = r.cloud.Refusal(vault, h.move_id, "to-personal");
  Must(EveryCrash(r.a.journal.get(), [&] { return Discard(hub, h, refusal, vault); }, "discard an installed copy"), "discarded");
  const Json after = Reread(r, r.a.journal.get());
  Check(At(after, "state") == moved && True(after, "hostedHistory") && Flag(r.a.journal.get()), "back to where it was, with its history and position");
  Check(!r.a.state().has_vault() && r.a.files.List().empty(), "nothing of the copy is left");
  Must(Discard(hub, h, refusal, vault), "the same discard again");
  Refused(ReadyStep(hub, r.cloud, &h), "MOVE_CANCELLED", "a late ready");
  Refused(Receive(hub, Receiving(r.cloud, h)), "MOVE_CANCELLED", "and a late receive");

  // A receipt chain that goes on without this move proves the same.
  Home again = Installed(r.a, r.cloud, hub);
  const Json records = r.cloud.Records();
  auto receipt = [&](const KeyPair& to, const std::string& move_id, const KeyPair& from) {
    HostingIntentFields f;
    f.source = from.public_key; f.destination = to.public_key; f.member = again.device; f.move_id = move_id; f.member_key = again.computer;
    f.previous = r.cloud.Position(); f.membership = records; f.checkpoint = *r.cloud.vault().snapshot(); f.files = Json::MakeArray();
    HostingExpected expected;
    expected.source = from.public_key; expected.destination = to.public_key; expected.previous = f.previous;
    const Json offer = OfferHostingTransfer(r.crypto, AuthorizeHostingTransfer(r.crypto, f), from, records, expected);
    return AcceptHostingTransfer(r.crypto, offer, to, records, expected);
  };
  const KeyPair x = r.crypto.Generate();
  auto later = [&](const Json& list) { return Discard(hub, again, Json(), vault, list, records); };
  Refused(later(Json::MakeArray()), "BAD_HOSTING_TRANSFER", "no receipt at all");
  Refused(later(List({receipt(x, Uuid(), r.crypto.Generate())})), "BAD_HOSTING_TRANSFER", "a receipt that does not leave this move's source");
  Refused(later(List({receipt(x, again.move_id, r.cloud.key)})), "MOVE_IN_PROGRESS", "this very move");
  Refused(later(List({receipt(again.computer, Uuid(), r.cloud.key)})), "MOVE_IN_PROGRESS", "a chain that ends here");
  Check(Phase(r.a.Call("hostingStatus")) == "ready", "the copy stays");
  Must(EveryCrash(r.a.journal.get(), [&] { return later(List({receipt(x, Uuid(), r.cloud.key)})); }, "discard on a later receipt"), "discarded");
  Check(At(r.a.Call("hostingStatus"), "state") == moved && !r.a.state().has_vault(), "back to where it was");
}

// A Hub the vault left, which other computers hosted since, catches up with the receipts.
void FollowReceipts() {
  g_scenario = "follow";
  Rig r;
  const Upload u = Uploaded(r.a, r.cloud);
  PersistentHub* hub = r.a.store();
  const Json records = r.cloud.Records(), checkpoint = *r.cloud.vault().snapshot();
  const KeyPair member = r.crypto.ImportScalar(r.a.scalar);
  // The upload's receipt, then moves of the vault between other Hubs: keys[i] holds it after receipt i.
  std::vector<Json> chain = {u.receipt};
  std::vector<KeyPair> keys = {r.cloud.key};
  auto position = [&](const Json& receipt) {
    HostingPosition p;
    p.index = IntOf(At(receipt, "payload"), "index");
    p.hash = HostingTransferHash(r.crypto, receipt);
    return p;
  };
  auto next = [&](const KeyPair& from, const Json& previous) {
    const KeyPair to = r.crypto.Generate();
    HostingIntentFields f;
    f.source = from.public_key; f.destination = to.public_key; f.member = r.a.id(); f.move_id = Uuid(); f.member_key = member;
    f.previous = position(previous); f.membership = records; f.checkpoint = checkpoint; f.files = Json::MakeArray();
    HostingExpected expected;
    expected.source = from.public_key; expected.destination = to.public_key; expected.previous = f.previous;
    const Json offer = OfferHostingTransfer(r.crypto, AuthorizeHostingTransfer(r.crypto, f), from, records, expected);
    keys.push_back(to);
    return AcceptHostingTransfer(r.crypto, offer, to, records, expected);
  };
  while (chain.size() < 70) chain.push_back(next(keys.back(), chain.back()));
  auto slice = [&](size_t from, size_t to) { return ArrayOf({chain.begin() + static_cast<std::ptrdiff_t>(from), chain.begin() + static_cast<std::ptrdiff_t>(to)}); };
  auto follow = [&](const Json& receipts, const Json& membership, const Json& known, int64_t head) {
    return hub->Hosting([&](Hub& x) { return x.HostingFollow(receipts, membership, known, head, Now()); });
  };
  const Json none = Json::MakeArray();
  Refused(follow(Json("receipts"), records, none, 0), "BAD_HOSTING_TRANSFER", "no list");
  Refused(follow(slice(2, 5), records, none, 0), "BAD_HOSTING_TRANSFER", "a gap");
  Refused(follow(slice(1, 66), records, none, 0), "BAD_HOSTING_TRANSFER", "more than one call takes");
  const std::vector<KeyPair> kept_keys = keys;
  Json fork = next(r.crypto.Generate(), u.receipt);
  keys = kept_keys;
  Json forked = slice(0, 3);
  Json other_first = chain[0];
  other_first.Set("sourceSignature", At(chain[0], "destinationSignature"));
  forked.items()[0] = other_first;
  Refused(follow(forked, records, none, 0), "BAD_HOSTING_TRANSFER", "a list that forks from the receipt held");
  Refused(follow(List({fork}), records, none, 0), "BAD_HOSTING_TRANSFER", "a receipt that leaves another Hub");
  Refused(follow(slice(1, 3), records, none, IntOf(checkpoint, "upTo") + 1), "BAD_HOSTING_TRANSFER", "a chain behind what this computer has seen");
  Json longer = records;
  longer.Push(records.items().back());
  Refused(follow(slice(1, 3), records, longer, 0), "BAD_HOSTING_TRANSFER", "a chain without what the replica holds");
  Json another = records;
  another.items().back().Set("ts", Json(1));
  Refused(follow(slice(1, 3), records, another, 0), "BAD_HOSTING_TRANSFER", "a replica whose chain is another one");
  Json short_chain = records;
  short_chain.items().pop_back();
  Refused(follow(slice(1, 3), short_chain, none, 0), "BAD_HOSTING_TRANSFER", "membership without the held tip");
  Check(IntOf(At(At(r.a.Call("hostingStatus"), "state"), "receipt"), "index") == 0 || IntOf(At(At(At(r.a.Call("hostingStatus"), "state"), "receipt"), "payload"), "index") == 1,
        "no refusal moved the position");

  // (The history is written with every receipt a Hub stores, should the row ever be gone.)
  SetRow(r.a.journal.get(), "history", std::nullopt);
  r.a.Restart();
  hub = r.a.store();
  Check(True(r.a.Call("hostingStatus"), "hostedHistory"), "the receipt it holds shows the history without the flag");
  const Json first = Must(EveryCrash(r.a.journal.get(), [&] { return follow(slice(0, 3), records, none, 0); }, "follow"), "followed");
  Check(Flag(r.a.journal.get()), "a follow writes the history with its receipt");
  Check(IntOf(first, "index") == 3 && S(first, "hub") == Base64(keys[2].public_key) && S(first, "hash") == HostingTransferHash(r.crypto, chain[2]), "to the third");
  r.a.Restart();
  hub = r.a.store();
  Check(IntOf(At(At(At(r.a.Call("hostingStatus"), "state"), "receipt"), "payload"), "index") == 3, "the position survives a restart");
  Check(IntOf(Must(follow(slice(0, 3), records, none, 0), "the same batch again"), "index") == 3, "and moves nothing");
  Check(IntOf(Must(follow(slice(1, 67), records, none, 0), "an overlapping batch of 64 new receipts"), "index") == 67, "to the 67th");

  // Receiving follows what is left, then takes the copy only from the Hub the last receipt names.
  Home h = NewHome(&r.provider, r.a.scalar);
  Cloud& last = r.cloud;
  auto args = [&](const KeyPair& source) {
    HostingReceiveArgs a = Receiving(last, h);
    a.source = source.public_key;
    a.receipts = slice(66, 70);
    a.membership = records;
    return a;
  };
  Refused(Receive(hub, args(keys[10])), "UNAUTHORIZED", "another Hub than the last receipt names");
  Check(IntOf(At(At(At(r.a.Call("hostingStatus"), "state"), "receipt"), "payload"), "index") == 67, "a refused receive keeps nothing");
  SetRow(r.a.journal.get(), "history", std::nullopt);
  r.a.Restart();
  hub = r.a.store();
  Must(Receive(hub, args(keys[69])), "from the last Hub named");
  Check(Flag(r.a.journal.get()), "and so does a receive that follows");
  Must(Discard(hub, h, Json(), ""), "dropped");
  Check(IntOf(At(At(At(r.a.Call("hostingStatus"), "state"), "receipt"), "payload"), "index") == 70, "the position outlives the copy");

  Rig serving;
  Refused(serving.a.store()->Hosting([&](Hub& x) { return x.HostingFollow(slice(0, 3), records, none, 0, Now()); }), "MOVE_IN_PROGRESS", "a Hub that serves the vault");
  MemoryStore empty;
  PersistentHub blank(&r.crypto, empty.table());
  Refused(blank.Hosting([&](Hub& x) { return x.HostingFollow(slice(0, 3), records, none, 0, Now()); }), "BAD_REQUEST", "a Hub with no receipt to follow from");
}

void TakeOverRow(Rig& r, const std::string& id, bool sign, bool offered);

// The tip of the receipt a Hub holds must be in the chain the next receipts are made over, also where the Hub's own records end before it.
void FollowOverAnotherChain() {
  g_scenario = "follow over another chain";
  Rig r;
  const Upload u = Uploaded(r.a, r.cloud);
  const KeyPair member = r.crypto.ImportScalar(r.a.scalar);
  auto longer = [&] {  // the vault's records and one more, a different one each time
    Json out = r.cloud.Records();
    out.Push(At(Must(r.phone.core->RevokeDevice(r.other.id()), "a record"), "record"));
    Must(r.phone.core->CancelMembership(), "not sent");
    return out;
  };
  // A receipt as two other authorities and the member would sign it over `records`; all but the move and the chain is the receipt before it.
  auto over = [&](const Json& previous, const KeyPair& from, const KeyPair& to, const Json& records) {
    const Chain chain = VerifyChain(r.crypto, records.items());
    Json payload = At(previous, "payload");
    payload.Set("index", IntOf(payload, "index") + 1);
    payload.Set("prev", HostingTransferHash(r.crypto, previous));
    payload.Set("moveId", Json(Uuid()));
    payload.Set("source", Json(Base64(from.public_key)));
    payload.Set("destination", Json(Base64(to.public_key)));
    payload.Set("membershipIndex", chain.index);
    payload.Set("membershipHead", chain.head);
    payload.Set("epoch", chain.epoch);
    auto sign = [&](const char* role, const KeyPair& key) {
      Bytes bytes = ToBytes(std::string("crescent/v2/hosting-transfer/") + role);
      bytes.push_back(0);
      Append(&bytes, CanonicalJson(payload));
      return Json(Base64(r.crypto.Sign(key.handle, bytes)));
    };
    return Object({{"payload", payload}, {"memberSignature", sign("member", member)}, {"sourceSignature", sign("source", from)},
                   {"destinationSignature", sign("destination", to)}});
  };
  auto follow = [&](const Json& receipt, const Json& records) {
    return r.a.store()->Hosting([&](Hub& x) { return x.HostingFollow(List({receipt}), records, Json::MakeArray(), 0, Now()); });
  };
  const KeyPair second = r.crypto.Generate(), third = r.crypto.Generate();
  const Json chain = longer(), fork = longer();
  const Json held = over(u.receipt, r.cloud.key, second, chain);
  Must(follow(held, chain), "a receipt over a longer chain");
  Refused(follow(over(held, second, third, fork), fork), "BAD_HOSTING_TRANSFER", "the next over a chain without its tip");
  Must(follow(over(held, second, third, chain), chain), "the next over the chain it was made on");
}

// A vault that began at Crescent Cloud: its first transfer is the move home, and only the open has a receipt to write the history with.
void FoundedThere() {
  g_scenario = "founded at Crescent Cloud";
  Rig r;  // (only to have a vault with this computer as its member: no transfer of it ever happens here)
  Upload u;
  Must(Intend(r.a, r.cloud, &u), "the vault's records and checkpoint");
  r.cloud.Install(u.membership, u.checkpoint, &r.a.files);
  auto store = std::make_unique<MemoryStore>();
  MemoryBlobStore files;
  PersistentHub hub(&r.crypto, store->table(), &files);
  Home h = Installed(r.a, r.cloud, &hub);
  Check(IntOf(At(h.intent, "payload"), "index") == 1 && !Flag(store.get()), "its first transfer");
  SwitchAndOpen(r.cloud, &hub, &h);
  Check(Flag(store.get()) && hub.hub().HostedHistory(), "the open writes the history with the receipt");
}

// What holds a fenced Hub even in states no crash leaves (a record that waits, no Recovery Kit, a frozen move beside the fence).
void FencedWhateverWaits() {
  {
    g_scenario = "membership work waiting";
    Rig r;
    Upload u;
    Must(Intend(r.a, r.cloud, &u), "the intent");
    std::string kit;
    const Json members = At(r.a.Call("status"), "members");
    for (const Json& m : members.items()) if (S(m, "role") == "recovery") kit = S(m, "device");
    Must(r.a.Call("revoke", Object({{"device", Json(kit)}})), "the Kit is removed");
    Must(r.a.Call("recoveryKit"), "a new one, not saved yet");
    Upload again;
    const Json intent = Intend(r.a, r.cloud, &again);
    Refused(intent, "NOT_READY", "no intent");
    Check(S(intent, "reason") == "membership", "and why");
    const Json freeze = Freeze(r.a, r.cloud, &u);
    Refused(freeze, "NOT_READY", "no freeze");
    Check(S(freeze, "reason") == "membership" && Phase(r.a.Call("hostingStatus")).empty(), "and why, before anything about the journal");
  }
  {
    g_scenario = "a record that waits at a fenced Hub";
    Rig r;
    r.a.hub.reset();
    {
      DeviceCore core(r.provider.table(), r.a.device->table());
      const KeyPair key = r.crypto.ImportScalar(r.a.scalar);
      Must(core.SetDeviceKey(key.handle, key.public_key), "key");
      Must(core.Command(PinCommand("own", "sa")), "an edit of this computer");
      Must(core.RevokeDevice(r.other.id()), "signed, and the computer stops before the Hub has it");
    }
    SetRow(r.a.journal.get(), "state", std::string(kInjectedFrozen));
    const int64_t head = Hub::FromStore(&r.crypto, Store(r.a.journal->table())).head();
    r.a.Restart();
    Check(True(r.a.hub->core()->Status(), "memberInFlight"), "a fenced Hub opens and keeps the record");
    r.a.Call("sync");
    Check(r.a.state().head() == head && IntOf(r.a.hub->core()->Status(), "outbox") == 1,
          "this computer's own outbox is not written to a fenced Hub, and keeps the edit: " + CanonicalJson(r.a.hub->core()->Status()));
    Upload u;
    Refused(Intend(r.a, r.cloud, &u), "MOVE_IN_PROGRESS", "the fence is said before anything else");
  }
  {
    g_scenario = "a fenced Hub without a Kit";
    Rig r;
    std::string kit;
    const Json members = At(r.a.Call("status"), "members");
    for (const Json& m : members.items()) if (S(m, "role") == "recovery") kit = S(m, "device");
    Must(r.a.Call("revoke", Object({{"device", Json(kit)}})), "the Kit is removed");
    r.a.hub.reset();
    SetRow(r.a.journal.get(), "state", std::string(kInjectedFrozen));
    const Json opened = r.a.Open();
    Check(Ok(opened) && !opened.Has("kit"), "it opens and makes none: " + CanonicalJson(opened));
  }
  {
    g_scenario = "a frozen move beside the fence";
    Rig r;
    const std::string id = Uuid();
    TakeOverRow(r, id, true, false);
    r.a.hub.reset();
    SetRow(r.a.journal.get(), "state", std::string(kInjectedFrozen));
    r.a.Restart();
    const std::optional<Json> row = r.a.state().move();
    Refused(r.a.Call("moveFreeze"), "MOVE_IN_PROGRESS", "nothing is signed while the vault moves");
    Check(r.a.state().move() == row, "the record is the one there was");
  }
}

// A computer that never held the vault's Hub receives it.
void NewComputer() {
  g_scenario = "a new computer receives";
  Rig r;
  Uploaded(r.a, r.cloud);
  auto store = std::make_unique<MemoryStore>();
  MemoryBlobStore files;
  auto hub = std::make_unique<PersistentHub>(&r.crypto, store->table(), &files);
  Home h;
  h.move_id = Uuid();
  h.computer = r.other.key;
  h.device = r.other.id();
  HostingReceiveArgs args = Receiving(r.cloud, h);
  args.previous = r.cloud.Position();
  Must(Receive(hub.get(), args), "receive");
  Refused(hub->Call("createVault", List({r.a.state().records().front()}), Now()), "MOVE_IN_PROGRESS", "no vault of its own beside the move");
  {
    World blank(&r.provider, 9);
    blank.journal->Load(store->Dump());
    Refused(blank.Open(), "STORES_INCONSISTENT", "no founding over a move");
  }
  // The store is rebuilt without a vault.
  hub = std::make_unique<PersistentHub>(&r.crypto, store->table(), &files);
  Check(Phase(hub->hub().HostingStatus()) == "receiving" && !hub->hub().has_vault(), "a restart keeps the move");
  Check(hub->hub().HostedHistory() && !Flag(store.get()), "a position beyond the start is hosted history before any receipt is stored here");
  h.intent = r.cloud.Intent(h.move_id, h.computer);
  Must(StageFiles(hub.get(), r.cloud, h), "stage");
  Must(ReadyStep(hub.get(), r.cloud, &h), "ready");
  hub = std::make_unique<PersistentHub>(&r.crypto, store->table(), &files);
  Check(hub->hub().HostingFence() == "MOVE_IN_PROGRESS" && hub->hub().HostedHistory(), "closed, and a move that continues a chain is hosted history");
  auto before = std::make_unique<MemoryStore>();
  before->Load(store->Dump());
  SwitchAndOpen(r.cloud, hub.get(), &h);
  Check(hub->hub().HostingFence().empty() && files.List().size() == 1, "open");

  // Had it been refused instead, the flag stays and no vault is founded over it.
  PersistentHub discarded(&r.crypto, before->table(), &files);
  Must(Discard(&discarded, h, r.cloud.Refusal(r.vault(), h.move_id, "to-personal"), r.vault()), "discard");
  Hub reread = Hub::FromStore(&r.crypto, Store(before->table()));
  Check(!reread.hosting() && !reread.has_vault() && reread.HostedHistory(), "no state, no vault, the flag");
  World blank(&r.provider, 9);
  blank.journal->Load(before->Dump());
  Refused(blank.Open(), "STORES_INCONSISTENT", "no founding over hosted history");
}

// ---- the two kinds of move (SPEC 8.9): the contract's test vectors, as far as the core covers them ----
void TakeOverRow(Rig& r, const std::string& id, bool sign, bool offered) {
  Must(Status(r.phone.Move("begin", id)) == 200 ? Object({{"ok", Json(true)}}) : Object({{"ok", Json(false)}}), "begin");
  Check(Status(r.phone.Move("freeze", id)) == 200, "freeze");
  if (sign) Must(r.a.Call("moveFreeze"), "the record is signed");
  if (offered) Must(r.a.Call("moveOffered", Object({{"moveId", Json(id)}})), "offered");
}
bool Serving(Rig& r, const std::string& pin) { return Ok(r.a.Call("command", Object({{"command", PinCommand(pin, "sa")}}))); }
bool NoRow(World& a) { return At(a.Call("moveStatus"), "move").is_null() && !Store(a.journal->table()).Get("hub.move", "state"); }
void HostedEverywhere(Rig& r, const std::string& old_id, const std::string& what) {
  MoveRefused(r.phone.Move("freeze", old_id), "NOT_READY", "hosted", what + ": freeze");
  MoveRefused(r.phone.Move("abort", old_id), "NOT_READY", "hosted", what + ": abort, with no row");
  const Json status = r.phone.Move("status", old_id);
  Check(Status(status) == 200 && S(Body(status), "state") == "aborted" && S(Body(status), "reason") == "hosted", what + ": status " + CanonicalJson(status));
  MoveRefused(r.phone.Move("begin", old_id), "NOT_READY", "hosted", what + ": the old begin");
  MoveRefused(r.phone.Move("begin", Uuid()), "NOT_READY", "hosted", what + ": a new begin");
}

void VectorsOneAndTwo() {
  g_scenario = "vectors 1 and 2";
  Rig r;
  const std::string old_id = Uuid();
  Check(Status(r.phone.Move("begin", old_id)) == 200, "begin: prepared");
  r.a.move_events.clear();
  Upload u;
  Must(Intend(r.a, r.cloud, &u), "the intent: a preparation does not stop it");
  Check(!NoRow(r.a), "and it is still there");
  Must(Freeze(r.a, r.cloud, &u), "the upload's freeze");
  Check(NoRow(r.a) && r.a.move_events == std::vector<std::string>{"null"}, "drops the preparation and says so");
  MoveRefused(r.phone.Move("freeze", old_id), "MOVE_IN_PROGRESS", "", "while the upload is open: freeze");
  MoveRefused(r.phone.Move("begin", Uuid()), "MOVE_IN_PROGRESS", "", "while the upload is open: begin");
  const Json status = r.phone.Move("status", old_id);
  Check(S(Body(status), "state") == "aborted" && !Body(status).Has("reason"), "status, without history");
  Refused(r.a.store()->Call("append", List({Json::MakeObject()}), Now()), "MOVE_IN_PROGRESS", "the fence holds");
  Must(Complete(r.a, r.cloud, &u), "the vault moves to Crescent Cloud");
  HostedEverywhere(r, old_id, "moved");

  // Home again, to this computer.
  PersistentHub* hub = r.a.store();
  Home h = Installed(r.a, r.cloud, hub);
  MoveRefused(r.phone.Move("begin", Uuid()), "NOT_READY", "hosted", "while receiving: hosted comes first");
  SwitchAndOpen(r.cloud, hub, &h);
  HostedEverywhere(r, old_id, "home again");
  Check(Serving(r, "home"), "serving");
  r.a.Restart();
  HostedEverywhere(r, old_id, "after a restart");
  Check(Serving(r, "restarted"), "serving");

  // A second upload: hosted history and an open transfer at once.
  Upload second;
  Must(Intend(r.a, r.cloud, &second), "a second upload");
  Must(Freeze(r.a, r.cloud, &second), "freeze");
  MoveRefused(r.phone.Move("begin", Uuid()), "NOT_READY", "hosted", "hosted takes precedence");
  Refused(r.a.store()->Call("append", List({Json::MakeObject()}), Now()), "MOVE_IN_PROGRESS", "and lifts no fence");
  Must(r.a.Call("hostingAbort", Destination(r.cloud, {{"refusal", r.cloud.Refusal(r.vault(), second.move_id, "to-cloud")}})), "resumed");

  // Vector 2: with no Recovery Kit the Kit check would answer; history answers first.
  std::string kit;
  const Json members = At(r.a.Call("status"), "members");
  for (const Json& m : members.items()) if (S(m, "role") == "recovery") kit = S(m, "device");
  Must(r.a.Call("revoke", Object({{"device", Json(kit)}})), "the Kit is removed");
  r.a.move_events.clear();
  const std::string id = Uuid();
  const std::string before = r.a.Dump();
  MoveRefused(r.phone.Move("begin", id), "NOT_READY", "hosted", "not kit");
  MoveRefused(r.phone.Move("begin", id), "NOT_READY", "hosted", "the same begin again");
  Check(NoRow(r.a) && r.a.move_events.empty(), "no row, no event");
  Check(!Store(r.a.journal->table()).Get("hub.move", "state") && r.a.Dump().size() >= before.size(), "nothing of a move is written");
}

void InjectHistory(World& a) {
  Store store(a.journal->table());
  store.Begin();
  store.Put("hub.hosting", "history", "true");
  store.Commit();
  a.Restart();
}

void VectorThree() {
  for (const bool cached : {false, true}) {
    g_scenario = cached ? "vector 3b" : "vector 3";
    Rig r;
    const std::string id = Uuid();
    TakeOverRow(r, id, cached, false);
    InjectHistory(r.a);
    const std::optional<Json> row = r.a.state().move();
    Check(True(r.a.Call("moveStatus"), "hostedHistory") && True(r.a.Call("moveStatus"), "offerMayHaveBeenSent") == cached, "what the host is told");
    const std::string before = r.a.Dump();
    const Json answer = r.a.Call("moveFreeze");
    Refused(answer, "NOT_READY", "no record is signed");
    Check(S(answer, "reason") == "hosted" && r.a.state().move() == row && r.a.Dump() == before, "nothing is signed, kept or dropped");
    Check(!Serving(r, "frozen"), "still frozen: a hosted refusal resumes nothing");
    // The host's own cleanup (for 3b, once the account service confirmed its cancel).
    Must(r.a.Call("moveAbort", Object({{"moveId", Json(id)}})), "the cleanup is not blocked");
    Check(NoRow(r.a) && Serving(r, "after"), "serving");
  }
  // A prepared row goes with the refusal.
  g_scenario = "a hosted refusal drops a preparation";
  Rig r;
  const std::string id = Uuid();
  Check(Status(r.phone.Move("begin", id)) == 200, "begin");
  InjectHistory(r.a);
  r.a.move_events.clear();
  MoveRefused(r.phone.Move("freeze", id), "NOT_READY", "hosted", "freeze");
  Check(NoRow(r.a) && r.a.move_events == std::vector<std::string>{"null"} && Serving(r, "after"), "dropped, said, serving");
}

void VectorFour() {
  for (const bool offered : {true, false}) {
    g_scenario = offered ? "vector 4" : "vector 4b";
    Rig r;
    const std::string id = Uuid();
    TakeOverRow(r, id, true, offered);
    const std::string before = r.a.Dump();
    Upload u;
    Refused(Intend(r.a, r.cloud, &u), "MOVE_IN_PROGRESS", "no upload, before any preflight");
    Refused(r.a.state().HostingUploadIntent(Uuid(), r.a.id(), r.crypto.ImportScalar(r.a.scalar), r.cloud.key.public_key, Now()), "MOVE_IN_PROGRESS",
            "nor does the Hub itself make an intent");
    Check(r.a.Dump() == before, "and nothing written");
    r.a.Restart();
    Check(True(r.a.Call("moveStatus"), "offerMayHaveBeenSent") && True(r.a.Call("moveStatus"), "frozen"), "an offer may have been sent, whatever the host noted");
    Refused(Intend(r.a, r.cloud, &u), "MOVE_IN_PROGRESS", "still no upload after a restart");
    Must(r.a.Call("moveAbort", Object({{"moveId", Json(id)}})), "the confirmed cancel");
    Check(NoRow(r.a) && Serving(r, "after"), "serving");
    u = Upload();
    Must(Intend(r.a, r.cloud, &u), "the upload goes on");
    Must(Freeze(r.a, r.cloud, &u), "and freezes");
  }
  // An intent made before the other computer froze the Hub: the freeze itself refuses.
  g_scenario = "a freeze that finds a frozen row";
  Rig r;
  Upload u;
  Must(Intend(r.a, r.cloud, &u), "the intent");
  const std::string id = Uuid();
  TakeOverRow(r, id, false, false);
  Refused(Freeze(r.a, r.cloud, &u), "MOVE_IN_PROGRESS", "the freeze");
  Check(Phase(r.a.Call("hostingStatus")).empty() && !NoRow(r.a), "neither move changed");
  // The accepted variant: the other computer is the Hub, and no upload starts here.
  Must(r.a.Call("moveFreeze"), "signed");
  Must(r.a.Call("moveOffered", Object({{"moveId", Json(id)}})), "offered");
  Must(r.a.Call("moveDone", Object({{"moveId", Json(id)}})), "accepted");
  Upload after;
  Refused(Intend(r.a, r.cloud, &after), "MOVE_IN_PROGRESS", "no upload from a Hub that was handed over");
}

void VectorsEightAndNine() {
  g_scenario = "vector 8";
  Rig r;
  const std::string id = Uuid();
  const Json first = r.phone.Move("begin", id);
  Check(Status(first) == 200, "begin");
  r.a.move_events.clear();
  r.a.Restart();
  Check(!NoRow(r.a) && r.a.move_events.empty(), "a restart of the core keeps the row and says nothing");
  const Json again = r.phone.Move("begin", id);
  Check(Status(again) == 200 && S(Body(again), "moveId") == id && IntOf(Body(again), "head") == IntOf(Body(first), "head"), "the same answer");
  Check(Status(r.phone.Move("freeze", id)) == 200, "freeze");
  Must(r.a.Call("moveFreeze"), "the handover goes on");

  g_scenario = "vector 9";
  Rig s;
  const std::string removed = Uuid();
  Check(Status(s.phone.Move("begin", removed)) == 200, "begin");
  Check(Status(s.phone.Move("abort", removed)) == 200, "abort");
  s.a.Restart();
  Check(NoRow(s.a), "no row");
  const Json fresh = s.phone.Move("begin", Uuid());
  Check(Status(fresh) == 200 && !NoRow(s.a), "a new begin prepares");
}

void ExpiredPreparation() {
  g_scenario = "an expired preparation";
  Rig r;
  const std::string id = Uuid();
  Check(Status(r.phone.Move("begin", id)) == 200, "begin");
  g_now += kPreparedKeepMs + 1000;
  const std::string row = *Store(r.a.journal->table()).Get("hub.move", "state");
  r.a.move_events.clear();
  Check(S(Body(r.phone.Move("status", id)), "state") == "aborted", "status answers as for no row");
  Check(At(r.a.Call("moveStatus"), "move").is_null(), "so does the host's status");
  Upload u;
  Must(Intend(r.a, r.cloud, &u), "so does an upload's intent");
  Check(Store(r.a.journal->table()).Get("hub.move", "state") == std::optional<std::string>(row) && r.a.move_events.empty(), "no read drops it");
  MoveRefused(r.phone.Move("freeze", id), "NOT_FOUND", "", "freeze finds no move");
  Check(NoRow(r.a) && r.a.move_events == std::vector<std::string>{"null"}, "and a call that writes drops it");

  Check(Status(r.phone.Move("begin", id)) == 200, "begin");
  g_now += kPreparedKeepMs + 1000;
  Must(r.a.Call("sweepFiles"), "an expired preparation does not stop the sweep of files");
  Check(NoRow(r.a), "which drops it");

  Check(Status(r.phone.Move("begin", id)) == 200, "begin");
  g_now += kPreparedKeepMs + 1000;
  Must(Intend(r.a, r.cloud, &u), "the intent");
  Must(Freeze(r.a, r.cloud, &u), "the freeze drops it too");
  Check(NoRow(r.a), "gone");
}

// A Hub whose host signs no move (a Windows PC): none is prepared or frozen, so no device can freeze it for good.
void NotHandedOver() {
  g_scenario = "a Hub that is not handed over";
  Rig r;
  r.a.hands_over = false;
  r.a.Restart();
  r.a.move_events.clear();
  const std::string id = Uuid();
  MoveRefused(r.phone.Move("begin", id), "NOT_READY", "unsupported", "begin");
  MoveRefused(r.phone.Move("freeze", id), "NOT_READY", "unsupported", "freeze");
  Check(NoRow(r.a) && r.a.move_events.empty(), "nothing is prepared, and nothing is said");
  Check(S(Body(r.phone.Move("status", id)), "state") == "aborted", "status answers as for no move");
}

// ---- staging, both ways, with the computer as Crescent Cloud's member in between ----
// A move home with the computer's replica doing its own half: it says what it holds, and consents over a checkpoint it stores at the head.
void MoveHomeByTheReplica() {
  g_scenario = "move home by the replica";
  Rig r;
  const Upload u = Uploaded(r.a, r.cloud);
  r.a.hub.reset();
  auto replica = std::make_unique<MemoryStore>();
  Must(DesktopReplica::StageFromUpload(r.provider.table(), r.a.device->table(), r.a.journal->table(), replica->table(), r.a.scalar, "production", {{"Default", "pa"}}), "staged");
  auto config = [&](MemoryStore* store) {
    return DesktopReplica::Config{.crypto = r.provider.table(), .store = store->table(), .transport = {}, .now = Now, .allow_loopback = false,
                                  .hosted_transport = r.cloud.Service(), .hosted_realm = "production"};
  };
  auto member = std::make_unique<DesktopReplica>(config(replica.get()));
  Refused(member->Hosted("held", Json::MakeObject()), "NOT_READY", "before it opens");
  Must(member->Open(), "open");
  Must(member->Sync(), "sync");
  // The vault goes on at Crescent Cloud, past what a second copy of this replica has pulled.
  auto behind = std::make_unique<MemoryStore>();
  behind->Load(replica->Dump());
  Must(ParseJson(member->CallText("command", CanonicalJson(Object({{"command", PinCommand("later", "sa")}})))), "an edit");
  Must(member->Sync(), "sent");
  member = std::make_unique<DesktopReplica>(config(behind.get()));
  Must(member->Open(), "open the one behind");

  auto kept = std::make_unique<PersistentHub>(&r.crypto, r.a.journal->table(), &r.a.files);
  Home h = NewHome(r.a.provider, r.a.scalar);
  const Json held = Must(member->Hosted("held", Json::MakeObject()), "held");
  Check(At(held, "membership") == r.cloud.Records() && IntOf(held, "head") == r.cloud.vault().head() - 1, "the chain and the position it holds: " + CanonicalJson(held).substr(0, 200));
  HostingReceiveArgs args = Receiving(r.cloud, h);
  args.known_membership = At(held, "membership");
  args.head = IntOf(held, "head");
  Must(Receive(kept.get(), args), "receive");
  Must(StageFiles(kept.get(), r.cloud, h), "stage while Crescent Cloud serves");

  const Json previous = Object({{"index", Json(r.cloud.Position().index)}, {"hash", Json(r.cloud.Position().hash)}});
  const Json consent = Object({{"moveId", Json(h.move_id)}, {"previous", previous}, {"files", FilesOf(r.cloud.files.get())}});
  Refused(member->Hosted("homeIntent", Object({{"moveId", Json(h.move_id)}, {"files", Json::MakeArray()}})), "BAD_REQUEST", "no previous receipt");
  Refused(member->Hosted("homeIntent", Object({{"moveId", Json(h.move_id)}, {"previous", previous}})), "BAD_REQUEST", "no file list");
  const std::string zero(64, '0'), hash = r.cloud.Position().hash;
  std::string upper = hash;
  for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  auto at = [](const Json& index, const std::string& h) { return Object({{"index", index}, {"hash", Json(h)}}); };
  const std::pair<const char*, Json> none[] = {
      {"a receipt's index with the zero hash", at(Json(1), zero)}, {"index 0 with a hash", at(Json(0), hash)}, {"a negative index", at(Json(-1), hash)},
      {"an index that is text", at(Json("1"), hash)}, {"no index", Object({{"hash", Json(hash)}})}, {"no hash", Object({{"index", Json(1)}})},
      {"a short hash", at(Json(1), hash.substr(1))}, {"an upper-case hash", at(Json(1), upper)}, {"a hash that is not hex", at(Json(1), "x" + hash.substr(1))},
      {"a position that is no object", Json("none")}};
  for (const auto& [what, position] : none) {
    Json asked = consent;
    asked.Set("previous", position);
    Refused(member->Hosted("homeIntent", asked), "BAD_REQUEST", what);
  }
  r.cloud.paused = true;
  Refused(member->Hosted("homeIntent", consent), "MOVE_IN_PROGRESS", "the checkpoint cannot be stored at a paused service");
  r.cloud.paused = false;
  const Json made = Must(member->Hosted("homeIntent", consent), "consent");
  Check(At(made, "checkpoint") == *r.cloud.vault().snapshot() && IntOf(At(made, "checkpoint"), "upTo") == r.cloud.vault().head() && At(made, "membership") == r.cloud.Records(),
        "over a checkpoint at the head, stored at Crescent Cloud");
  r.cloud.paused = true;
  h.intent = At(made, "intent");
  Must(ReadyStep(kept.get(), r.cloud, &h), "ready");
  SwitchAndOpen(r.cloud, kept.get(), &h);
  kept.reset();
  member.reset();
  auto device = std::make_unique<MemoryStore>();
  Must(DesktopHub::StageFromHosted(r.provider.table(), behind->table(), device->table(), r.a.journal->table()), "staged: the replica is level after its consent");
  r.a.device = std::move(device);
  Check(Ok(r.a.Open()) && CanonicalJson(r.a.Call("tree")).find("\"later\"") != std::string::npos, "the computer is the Hub again");

  // Membership work that waits: this computer consents to nothing until it is done.
  Rig w;
  const Upload moved = Uploaded(w.a, w.cloud);
  w.a.hub.reset();
  auto waiting = std::make_unique<MemoryStore>();
  Must(DesktopReplica::StageFromUpload(w.provider.table(), w.a.device->table(), w.a.journal->table(), waiting->table(), w.a.scalar, "production", {{"Default", "pa"}}), "staged");
  {
    DeviceCore core(w.provider.table(), waiting->table());
    const KeyPair key = w.crypto.ImportScalar(w.a.scalar);
    Must(core.SetDeviceKey(key.handle, key.public_key), "key");
    Must(core.RevokeDevice(w.other.id()), "signed, and not sent yet");
  }
  DesktopReplica waits(DesktopReplica::Config{.crypto = w.provider.table(), .store = waiting->table(), .transport = {}, .now = Now, .allow_loopback = false,
                                              .hosted_transport = w.cloud.Service(), .hosted_realm = "production"});
  Must(waits.Open(), "open");
  Refused(waits.Hosted("homeIntent", Object({{"moveId", Json(Uuid())}, {"previous", Object({{"index", Json(w.cloud.Position().index)}, {"hash", Json(w.cloud.Position().hash)}})},
                                            {"files", FilesOf(w.cloud.files.get())}})),
          "NOT_READY", "membership work is waiting");
}

// ---- vaults made at Crescent Cloud, which no computer ever hosted ----
std::unique_ptr<DesktopReplica> HostedComputer(OpenSslCrypto* provider, Cloud& cloud, MemoryStore* store) {
  auto computer = std::make_unique<DesktopReplica>(DesktopReplica::Config{.crypto = provider->table(), .store = store->table(), .transport = {}, .now = Now,
                                                                          .allow_loopback = false, .hosted_transport = cloud.Service(), .hosted_realm = "production"});
  Must(computer->Open(), "the computer opens");
  return computer;
}
Json Run(DesktopReplica& computer, const Json& command) { return ParseJson(computer.CallText("command", CanonicalJson(Object({{"command", command}})))); }
size_t Times(const std::string& text, const std::string& part) {
  size_t n = 0;
  for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) ++n;
  return n;
}

// Founded by one computer the way a host does it, with a Space, a pin and a saved page's file; a second computer can join by the founder's approval.
struct Born {
  OpenSslCrypto provider;
  Crypto crypto;
  Cloud cloud;
  MemoryStore founder_store, second_store;
  std::unique_ptr<DesktopReplica> founder, second;
  std::string file_hash;
  Json grant;
  Born() : crypto(provider.table()), cloud(&provider) {
    cloud.Create();
    founder = HostedComputer(&provider, cloud, &founder_store);
    const Json identity = Must(founder->Hosted("prepare", Object({{"founder", Json(true)}})), "prepare");
    Must(founder->Hosted("proof", Object({{"account", Json("account")}, {"installation", Json("installation")}})), "proof");
    grant = Object({{"vault", At(identity, "vault")}, {"hubPublicKey", Json(cloud.Key())}});
    Must(founder->Hosted("bind", grant), "bind");
    const Json profile = Object({{"local", Json("Default")}, {"profile", Json("pa")}, {"name", Json("Default")}});
    Must(founder->Hosted("setup", profile), "setup");
    Check(Must(founder->Hosted("recoveryKit", Json::MakeObject()), "the Kit").Has("kit"), "a Recovery Kit to save");
    Must(founder->Hosted("confirmKit", profile), "it is saved");
    const Json space = Object({{"op", Json("node.create")}, {"id", Json("sa")}, {"type", Json("space")}, {"parent", Json("pa")}, {"pos", Json("a")},
                               {"meta", Object({{"name", Json("Home")}})}});
    Must(Run(*founder, Object({{"id", Json("cmd-space")}, {"actor", Object({{"type", Json("user")}})}, {"ops", List({space})}})), "a Space");
    Must(Run(*founder, PinCommand("pin1", "sa")), "a pin");
    Must(founder->Sync(), "sent");
    const Bytes page = ToBytes("a sealed saved page");
    file_hash = Hex(crypto.Sha256(page));
    Must(cloud.hub->PutBlob(S(identity, "device"), file_hash, page, Now()), "a saved page's file");
    Check(cloud.receipts.empty() && cloud.vault().records().size() == 2, "made at Crescent Cloud, and never moved");
  }
  void Join() {
    second = HostedComputer(&provider, cloud, &second_store);
    const Json identity = Must(second->Hosted("prepare", Json::MakeObject()), "the second computer");
    Must(second->Hosted("bind", grant), "bind");
    Must(second->Hosted("accept", Must(founder->Hosted("approve", identity), "approved")), "it joins");
    Must(second->LinkProfile("Default", "pa"), "its Profile");
  }
};

// The plan ends with edits of this computer unsent: the service takes none of them.
void Lapse(Cloud& cloud, DesktopReplica& computer, const std::string& first, const std::string& then) {
  cloud.lapsed = true;
  Must(Run(computer, PinCommand(first, "sa")), "an edit after the plan ended");
  Must(Run(computer, PinCommand(then, "sa")), "and another");
  computer.Sync();
  const Json status = computer.Status();
  Check(IntOf(status, "pending") == 2 && S(status, "stopped") == "ENTITLEMENT_INACTIVE", "both wait: " + CanonicalJson(status));
}

// The whole move home as a host makes it, from the replica's own actions, into `home`'s Hub store: what it holds, the files it downloads, its consent once the move
// is booked, and then the computer's new Hub from its replica's store. Returns the journal head the move was made at.
int64_t BringHome(OpenSslCrypto* provider, Cloud& cloud, std::unique_ptr<DesktopReplica>& mover, MemoryStore* replica_store, World* home) {
  Crypto crypto(provider->table());
  const Bytes scalar = DecodeBase64(S(*Store(replica_store->table()).GetJson("desktop.client", "relationship"), "scalar"), 32, 32);
  const HostingPosition position = cloud.Position();
  const Json held = Must(mover->Hosted("held", Json::MakeObject()), "what it holds");
  auto kept = std::make_unique<PersistentHub>(&crypto, home->journal->table(), &home->files);
  Home h = NewHome(provider, scalar);
  HostingReceiveArgs args = Receiving(cloud, h);
  args.previous = position;
  args.known_membership = At(held, "membership");
  args.head = IntOf(held, "head");
  Must(Receive(kept.get(), args), "receive");

  MemoryBlobStore downloaded;
  Check(True(Must(mover->CopyHubFiles(&downloaded, 100), "download"), "complete"), "every file is downloaded");
  for (const auto& entry : downloaded.List())
    Must(kept->Hosting([&](Hub& x) { return x.HostingStage(h.move_id, h.device, entry.first, *downloaded.Get(entry.first)); }), "stage");
  const Json consent = Object({{"moveId", Json(h.move_id)}, {"previous", Object({{"index", Json(position.index)}, {"hash", Json(position.hash)}})},
                               {"files", FilesOf(&downloaded)}});
  if (cloud.lapsed) Refused(mover->Hosted("homeIntent", consent), "ENTITLEMENT_INACTIVE", "a lapsed plan stores no checkpoint before the move is booked");
  cloud.booked = h.device;
  const Json made = Must(mover->Hosted("homeIntent", consent), "consent");
  Check(IntOf(At(At(made, "intent"), "payload"), "index") == position.index + 1 && S(At(At(made, "intent"), "payload"), "prev") == position.hash,
        "the next of the chain");
  cloud.paused = true;
  h.intent = At(made, "intent");
  const Json ready = Must(kept->Hosting([&](Hub& x) {
                            return x.HostingReady(h.intent, h.device, h.computer, At(made, "membership"), At(made, "checkpoint"), At(held, "membership"),
                                                  IntOf(held, "head"), Now());
                          }),
                          "ready");
  if (ready.Has("ready")) h.ready = At(ready, "ready");
  SwitchAndOpen(cloud, kept.get(), &h);
  kept.reset();
  mover.reset();
  auto device = std::make_unique<MemoryStore>();
  const Json staged = Must(DesktopHub::StageFromHosted(provider->table(), replica_store->table(), device->table(), home->journal->table()), "staged");
  Check(S(staged, "scalar") == Base64(scalar) && S(staged, "device") == h.device, "the same device, now the Hub's");
  home->device = std::move(device);
  home->scalar = scalar;
  return IntOf(At(cloud.receipts.back(), "payload"), "head");
}

// The computer serves: what waited is in the journal once, the file is there, and it takes writes and a phone.
void Serves(OpenSslCrypto* provider, Born& born, World* home, int64_t moved_at, const std::vector<std::string>& waited) {
  const Json opened = home->Open();
  Check(Ok(opened) && S(opened, "state") == "opened" && !opened.Has("kit"), "it is the Hub: " + CanonicalJson(opened));
  const int64_t head = moved_at + static_cast<int64_t>(waited.size());
  Check(home->state().head() == head, "each edit that waited is one entry: head " + std::to_string(home->state().head()) + " of " + std::to_string(head));
  Must(home->Call("sync"), "sync");
  home->Restart();
  Check(home->state().head() == head && IntOf(home->hub->core()->Status(), "outbox") == 0, "and is never sent again");
  const std::string tree = CanonicalJson(home->Call("tree"));
  for (const std::string& pin : waited) Check(Times(tree, "\"id\":\"" + pin + "\"") == 1, "the tree has " + pin + " once");
  Check(home->files.Has(born.file_hash), "the saved page's file came along");
  Check(True(Must(home->Call("moveStatus"), "status"), "hostedHistory"), "it knows the vault has been on Crescent Cloud");
  Must(home->Call("command", Object({{"command", PinCommand("athome" + std::to_string(head), "sa")}})), "it takes a write");
  Phone phone(provider);
  phone.Pair(home);
  Must(phone.client->Sync(), "a phone syncs with it");
  Check(phone.Hash() == S(home->hub->core()->StateHash(false), "hash"), "and agrees");
}

// The founding computer takes its own vault home, at the end of a plan; later it uploads the vault again and brings it home again.
void FounderComesHome() {
  g_scenario = "the founder comes home";
  Born born;
  Lapse(born.cloud, *born.founder, "late1", "late2");
  World home(&born.provider, 0);
  const int64_t moved_at = BringHome(&born.provider, born.cloud, born.founder, &born.founder_store, &home);
  Check(IntOf(At(born.cloud.receipts.back(), "payload"), "index") == 1, "the first receipt of the vault");
  Serves(&born.provider, born, &home, moved_at, {"late1", "late2"});

  g_scenario = "up and home again";
  born.cloud.paused = false;
  born.cloud.lapsed = false;
  born.cloud.booked.clear();
  Upload u;
  Must(Intend(home, born.cloud, &u), "the intent of an upload");
  Must(Freeze(home, born.cloud, &u), "freeze");
  Must(Complete(home, born.cloud, &u), "uploaded again");
  Check(IntOf(At(u.receipt, "payload"), "index") == 2, "receipt 2");
  MemoryStore again;
  Must(DesktopReplica::StageFromUpload(born.provider.table(), home.device->table(), home.journal->table(), again.table(), home.scalar, "production", {{"Default", "pa"}}),
       "a member of the hosted vault again");
  home.hub.reset();
  auto member = HostedComputer(&born.provider, born.cloud, &again);
  Must(member->Sync(), "sync");
  Lapse(born.cloud, *member, "later1", "later2");
  const int64_t second_move = BringHome(&born.provider, born.cloud, member, &again, &home);
  Check(IntOf(At(born.cloud.receipts.back(), "payload"), "index") == 3, "receipt 3");
  Serves(&born.provider, born, &home, second_move, {"later1", "later2"});
}

// A computer that joined by approval takes the vault home to itself: it becomes the Hub, though it never founded anything. None of its edits was ever taken.
void SecondComputerTakesItHome() {
  g_scenario = "a second computer takes it home";
  Born born;
  born.Join();
  Lapse(born.cloud, *born.second, "mine1", "mine2");
  World home(&born.provider, 0);
  const int64_t moved_at = BringHome(&born.provider, born.cloud, born.second, &born.second_store, &home);
  Serves(&born.provider, born, &home, moved_at, {"mine1", "mine2"});
  Check(Ok(born.founder->Hosted("held", Json::MakeObject())) && home.state().MemberOf(Must(born.founder->Status(), "the founder").Get("device")->as_string()).has_value(),
        "the founder is still a member of the Hub's vault");
}

void StagingBothWays() {
  g_scenario = "staging";
  Rig r;
  const Upload u = Uploaded(r.a, r.cloud);
  r.a.hub.reset();
  const Crypto& crypto = r.crypto;
  auto sign = [&](DeviceCore& core) {  // (a core releases the handle it is given when it goes)
    const KeyPair key = crypto.ImportScalar(r.a.scalar);
    Must(core.SetDeviceKey(key.handle, key.public_key), "key");
  };
  // Edits of this computer that no Hub has: they must arrive once. The second is outside every link a replica may have (a new Profile), which no rule of a Hub forbids.
  {
    DeviceCore core(r.provider.table(), r.a.device->table());
    sign(core);
    Must(core.Command(PinCommand("queued", "sa")), "an edit waits");
    const Json profile = Object({{"op", Json("node.create")}, {"id", Json("pb")}, {"type", Json("profile")}, {"parent", Json("root")}, {"pos", Json("b")},
                                 {"meta", Object({{"name", Json("Second")}})}});
    Must(core.Command(Object({{"id", Json("cmd-second")}, {"actor", Object({{"type", Json("user")}})}, {"ops", List({profile})}})), "another");
  }
  const std::vector<std::pair<std::string, std::string>> links = {{"Default", "pa"}};
  auto replica = std::make_unique<MemoryStore>();
  auto up = [&](MemoryStore* into, const Bytes& scalar, MemoryStore* hub_store) {
    return DesktopReplica::StageFromUpload(r.provider.table(), r.a.device->table(), hub_store->table(), into->table(), scalar, "production", links);
  };
  MemoryStore unmoved;
  Refused(up(replica.get(), r.a.scalar, &unmoved), "NOT_READY", "a Hub with no receipt");
  Refused(up(replica.get(), Bytes(32, 8), r.a.journal.get()), "KEY_MISMATCH", "another key");
  replica->FailAfter(3);
  Check(!Ok(up(replica.get(), r.a.scalar, r.a.journal.get())), "a failing store");
  replica->FailAfter(-1);
  Check(replica->Count("core.meta") == 0 && replica->Count("core.state") == 0 && replica->Count("desktop.client") == 0, "leaves it empty");
  Must(up(replica.get(), r.a.scalar, r.a.journal.get()), "staged as a hosted replica");
  Refused(up(replica.get(), r.a.scalar, r.a.journal.get()), "STORES_NOT_EMPTY", "not twice");
  const std::optional<Json> noted = Store(replica->table()).GetJson("desktop.client", "hosting");
  Check(noted && True(*noted, "history") && At(*noted, "receipt") == u.receipt, "the replica keeps the receipt it was made by");
  auto history = [&](MemoryStore* store) { return True(Must(DesktopHub::HostedHistoryOf(r.provider.table(), store->table()), "history"), "hosted"); };
  MemoryStore nothing;
  Check(history(replica.get()) && history(r.a.journal.get()) && !history(&nothing) && !history(&unmoved), "both stores show the history");
  auto about = [&](MemoryStore* store) { return Must(DesktopHub::HostedHistoryOf(r.provider.table(), store->table()), "about the store"); };
  Check(S(about(r.a.journal.get()), "vault") == S(about(replica.get()), "vault") && !S(about(replica.get()), "vault").empty(), "both stores name the same vault");
  Check(True(about(r.a.journal.get()), "hubVault") && True(about(r.a.journal.get()), "hosting") && !True(about(replica.get()), "hubVault") && !True(about(replica.get()), "hosting"),
        "only a Hub store holds a vault as a Hub, with the state of its move");
  Check(S(about(&nothing), "vault").empty() && !True(about(&nothing), "hubVault") && !True(about(&nothing), "hosting"), "an empty store holds nothing");

  auto config = [&](MemoryStore* store) {
    return DesktopReplica::Config{.crypto = r.provider.table(), .store = store->table(), .transport = {}, .now = Now, .allow_loopback = false,
                                  .hosted_transport = r.cloud.Service(), .hosted_realm = "production"};
  };
  auto member = std::make_unique<DesktopReplica>(config(replica.get()));
  const Json opened = member->Open();
  Check(Ok(opened) && S(opened, "phase") == "ready" && True(opened, "hostedFounder"), "it opens as the hosted founder: " + CanonicalJson(opened));
  const int64_t head = r.cloud.vault().head();
  Must(member->Sync(), "sync");
  Check(r.cloud.vault().head() == head + 2 && IntOf(member->Status(), "pending") == 0, "the waiting edits arrive, once: " + CanonicalJson(member->Status()));
  Must(member->Sync(), "sync again");
  Check(r.cloud.vault().head() == head + 2, "and only once");
  // The vault goes on at Crescent Cloud.
  auto older = std::make_unique<MemoryStore>();
  older->Load(replica->Dump());
  auto edit = [&](const std::string& pin) { return ParseJson(member->CallText("command", CanonicalJson(Object({{"command", PinCommand(pin, "sa")}})))); };
  Must(edit("athome"), "an edit");
  Must(member->Sync(), "sent");
  member.reset();
  {
    DeviceCore core(r.provider.table(), replica->table());
    sign(core);
    const Json snapshot = core.Snapshot();
    Must(snapshot, "a checkpoint at the head");
    Must(r.cloud.hub->Call("putSnapshot", List({At(snapshot, "snapshot")}), Now()), "stored at Crescent Cloud");
  }
  member = std::make_unique<DesktopReplica>(config(replica.get()));
  Must(member->Open(), "open");

  // The move home, into the Hub stores this computer kept.
  auto device = std::make_unique<MemoryStore>();
  auto down = [&](MemoryStore* from, MemoryStore* into) {
    return DesktopHub::StageFromHosted(r.provider.table(), from->table(), into->table(), r.a.journal->table());
  };
  Refused(down(replica.get(), device.get()), "NOT_READY", "nothing is installed yet");
  auto kept = std::make_unique<PersistentHub>(&r.crypto, r.a.journal->table(), &r.a.files);
  Home h = Installed(r.a, r.cloud, kept.get());
  Must(edit("paused"), "an edit while the vault is paused");
  member->Sync();
  Check(IntOf(member->Status(), "pending") == 1, "it waits");
  Refused(down(older.get(), device.get()), "NOT_LEVEL", "a replica that is behind");
  Refused(down(replica.get(), r.a.device.get()), "STORES_NOT_EMPTY", "a store that is in use");
  Check(device->Count("core.meta") == 0, "nothing was staged by a refusal");
  SwitchAndOpen(r.cloud, kept.get(), &h);
  kept.reset();
  member.reset();
  MemoryStore late_replica;
  Refused(up(&late_replica, r.a.scalar, r.a.journal.get()), "NOT_READY", "a Hub that has the vault back");
  // Only the replica the move was made for: its key and the service it follows.
  auto altered = [&](const char* field, const Json& value) {
    auto copy = std::make_unique<MemoryStore>();
    copy->Load(replica->Dump());
    Store store(copy->table());
    Json relationship = *store.GetJson("desktop.client", "relationship");
    relationship.Set(field, value);
    store.Begin();
    store.PutJson("desktop.client", "relationship", relationship);
    store.Commit();
    return copy;
  };
  MemoryStore unused;
  // At the same head with the same chain, a tree that is not the checkpoint's is not level either.
  {
    auto copy = std::make_unique<MemoryStore>();
    copy->Load(replica->Dump());
    Store store(copy->table());
    int altered_rows = 0;
    for (const auto& [key, value] : store.Scan("core.state")) {
      std::string changed = value;
      const size_t at = changed.find("\"title\":\"athome\"");
      if (at == std::string::npos) continue;
      changed.replace(at, 16, "\"title\":\"atHome\"");
      store.Begin();
      store.Put("core.state", key, changed);
      store.Commit();
      ++altered_rows;
    }
    Check(altered_rows == 1, "one row of the tree is altered");
    Refused(down(copy.get(), &unused), "NOT_LEVEL", "a replica whose tree is another");
  }
  // The same tree is not enough: a replica that has not taken the whole journal is behind, even when what it lacks changes no node.
  {
    auto copy = std::make_unique<MemoryStore>();
    copy->Load(replica->Dump());
    Store store(copy->table());
    Json meta = *store.GetJson("core.meta", "state");
    meta.Set("cursor", IntOf(meta, "cursor") - 1);
    store.Begin();
    store.PutJson("core.meta", "state", meta);
    store.Commit();
    Refused(down(copy.get(), &unused), "NOT_LEVEL", "a replica one entry behind with the same tree");
  }
  Cloud elsewhere(&r.provider);
  Refused(down(altered("hubKey", Json(elsewhere.Key())).get(), &unused), "NOT_READY", "a replica of another service");
  Refused(down(altered("scalar", Json(Base64(Bytes(32, 8)))).get(), &unused), "NOT_READY", "another computer's replica");
  Check(unused.Count("core.meta") == 0, "nothing staged");
  device->FailAfter(2);
  Check(!Ok(down(replica.get(), device.get())), "a failing store");
  device->FailAfter(-1);
  Check(device->Count("core.meta") == 0 && device->Count("core.state") == 0, "leaves it empty");
  const Json staged = Must(down(replica.get(), device.get()), "staged as the Hub's device");
  Check(S(staged, "scalar") == Base64(r.a.scalar) && S(staged, "device") == S(opened, "device"), "the same device");
  const std::optional<Json> keep = Store(device->table()).GetJson("desktop.history", "keepFiles");
  Check(keep && keep->is_bool() && keep->as_bool(), "the new Hub keeps the files it cannot account for");

  r.a.device = std::move(device);
  const Json reopened = r.a.Open();
  Check(Ok(reopened) && S(reopened, "state") == "opened" && !reopened.Has("kit"), "the computer is the Hub again: " + CanonicalJson(reopened));
  const std::string tree = CanonicalJson(r.a.Call("tree"));
  for (const char* pin : {"pin1", "queued", "athome", "paused"}) Check(tree.find("\"" + std::string(pin) + "\"") != std::string::npos, std::string("the tree has ") + pin);
  Must(r.phone.client->Sync(), "the phone follows the computer again");
  Check(r.phone.Hash() == S(r.a.hub->core()->StateHash(false), "hash"), "and agrees with it");
  Check(Serving(r, "back"), "serving");

  // A computer that knows the vault's history does not take it over from another one.
  MemoryStore joined;
  {
    Store store(joined.table());
    store.Begin();
    store.PutJson("desktop.client", "relationship", Object({{"scalar", Json("x")}, {"enrolled", Json(true)}}));
    store.PutJson("desktop.client", "hosting", Object({{"history", Json(true)}}));
    store.Commit();
  }
  Check(history(&joined), "a joined computer that was told of the history");
  for (MemoryStore* source : {&joined, replica.get()}) {
    MemoryStore new_device, new_journal;
    const Json refused = DesktopHub::StageFromReplica(r.provider.table(), source->table(), new_device.table(), new_journal.table(), Json::MakeObject(), {}, Now());
    Refused(refused, "NOT_READY", "no take-over of a vault that has been hosted");
    Check(S(refused, "reason") == "hosted" && new_journal.Count("hub.records") == 0, "says why, writes nothing");
  }
}

}  // namespace

int main() {
  UploadFencesAndRefusals();
  RefusalBeforeFreeze();
  CodeEndsAtTheFreeze();
  UploadCompletes();
  MoveHome();
  MoveHomeByTheReplica();
  FounderComesHome();
  SecondComputerTakesItHome();
  DiscardTheCopy();
  FollowReceipts();
  FollowOverAnotherChain();
  FoundedThere();
  FencedWhateverWaits();
  NewComputer();
  VectorsOneAndTwo();
  VectorThree();
  VectorFour();
  VectorsEightAndNine();
  ExpiredPreparation();
  NotHandedOver();
  StagingBothWays();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
