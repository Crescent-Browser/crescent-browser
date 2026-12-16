// Copyright 2026 Crescent Authors. MIT License.
// The desktop Hub and fake phones over real sockets on 127.0.0.1: pairing, an offline queue that drains, concurrent moves, revocation, restore from the
// Recovery Kit, and what the transport refuses (replays, tampering, unsigned answers). This is the test the joint run with the iOS app mirrors.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#include "native/core/sync/core.h"
#include "native/core/sync/hub.h"
#include "native/core/sync/hub_client.h"
#include "native/core/sync/hub_server.h"
#include "native/core/sync/publisher.h"
#include "native/core/sync/bytes.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/transport.h"
#include "native/core/sync/tools/http.h"

// The stores and the server the desktop is built on (E2eStore, E2eServer). The CMake build uses the in-memory store and the POSIX server of tools/http.h
// (e2e_host.h); the browser build compiles this same file against its own parts, SQLite and Chromium's network stack, by naming a header in CRESCENT_E2E_HOST:
// the same scenarios and the same fake phones, a different desktop.
#ifdef CRESCENT_E2E_HOST
#include CRESCENT_E2E_HOST
#else
#include "native/core/sync/test/e2e_host.h"
#endif

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;
using crescent::sync::tools::HttpCall;

namespace {
int g_failures = 0, g_checks = 0;
std::string g_scenario;
void Check(bool ok, const std::string& what) { ++g_checks; if (!ok) { ++g_failures; std::fprintf(stderr, "FAIL [%s] %s\n", g_scenario.c_str(), what.c_str()); } }
std::string S(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_string() ? v->as_string() : std::string(); }
int64_t I(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_int() ? v->as_int() : -1; }
bool Ok(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
void Expect(const Json& r, const std::string& what) { Check(Ok(r), what + ": " + CanonicalJson(r)); }

int64_t Now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
Json Arr(std::initializer_list<Json> items) { Json a = Json::MakeArray(); for (const Json& i : items) a.Push(i); return a; }
Json Op(const char* kind, std::initializer_list<std::pair<const char*, Json>> fields) { Json o = Json::MakeObject(); o.Set("op", kind); for (const auto& f : fields) o.Set(f.first, f.second); return o; }
Json Meta(const char* name) { Json m = Json::MakeObject(); m.Set("name", name); return m; }
Json Content(const char* url, const char* title) { Json c = Json::MakeObject(); c.Set("url", url); c.Set("title", title); return c; }
Json Cmd(Json ops, const char* id) { Json c = Json::MakeObject(); c.Set("id", id); Json a = Json::MakeObject(); a.Set("type", "user"); c.Set("actor", a); c.Set("ops", std::move(ops)); return c; }
Json Create(const char* id, const char* type, const char* parent, const char* pos, const char* field, Json group) { return Op("node.create", {{"id", Json(id)}, {"type", Json(type)}, {"parent", Json(parent)}, {"pos", Json(pos)}, {field, std::move(group)}}); }
HttpResponse Down() { HttpResponse r; r.status = 0; return r; }  // the network failed: what a transport answers when nothing came back
Json Move(const char* id, const char* parent, const char* pos) { return Op("node.move", {{"id", Json(id)}, {"parent", Json(parent)}, {"pos", Json(pos)}}); }

// The desktop: a device core that is also the Hub, served over HTTP. Every entry point takes the lock (the server thread and the "UI" thread share it).
struct Desktop {
  OpenSslCrypto* provider;
  Crypto crypto;
  E2eStore device_store, hub_store;
  std::unique_ptr<DeviceCore> core;
  std::unique_ptr<PersistentHub> hub;
  std::unique_ptr<HubServer> server;
  E2eServer http;
  std::mutex mu;
  std::vector<Json> requests;  // what the "UI" was shown
  int label_only_events = 0, node_events = 0;  // `state_changed` events: with no node changed (a device's label did), and with some
  int port = 0;

  explicit Desktop(OpenSslCrypto* p) : provider(p), crypto(p->table()) {
    core = std::make_unique<DeviceCore>(p->table(), device_store.table());
    const KeyPair k = crypto.Generate();
    core->SetDeviceKey(k.handle, k.public_key);
    hub = std::make_unique<PersistentHub>(&crypto, hub_store.table());
    HubServerEvents events;
    events.pairing_request = [this](const Json& info) { requests.push_back(info); };
    events.state_changed = [this](const std::vector<std::string>& changed, const Json&) { ++(changed.empty() ? label_only_events : node_events); };  // under `mu`, from Handle or Sync
    server = std::make_unique<HubServer>(&crypto, hub.get(), core.get(), "Crescent Browser test", events);
    port = http.Start("127.0.0.1", 0, [this](const HttpRequest& r, bool continuation) { std::lock_guard<std::mutex> lock(mu); return server->Handle(r, Now(), continuation); });
  }
  void Found() {
    std::lock_guard<std::mutex> lock(mu);
    const Json v = core->CreateVault();
    Expect(v, "create the vault");
    Expect(hub->Call("createVault", Arr({*v.Get("record")}), Now()), "journal it");
    Expect(server->Sync(Now()), "sync");
    Expect(server->CreateRecoveryKit(Now()), "the Recovery Kit");
  }
  Json Pairing() {
    std::lock_guard<std::mutex> lock(mu);
    Json routes = Json::MakeArray(); Json ip = Json::MakeObject(); ip.Set("k", "ip"); ip.Set("host", "127.0.0.1"); ip.Set("port", port); routes.Push(ip);
    return server->NewPairingCode(routes, Now());
  }
  Json Approve(const std::string& id) { std::lock_guard<std::mutex> lock(mu); return server->Approve(id, Now()); }
  Json Command(Json cmd) { std::lock_guard<std::mutex> lock(mu); const Json r = core->Command(cmd); server->Sync(Now()); return r; }
  std::string Hash(bool view = true) { std::lock_guard<std::mutex> lock(mu); return S(core->StateHash(view), "hash"); }
  Json Revoke(const std::string& device) { std::lock_guard<std::mutex> lock(mu); return server->Revoke(device, Now()); }
  Json Children(const char* parent) { std::lock_guard<std::mutex> lock(mu); return core->ChildrenJson(parent); }
};

struct Phone {
  OpenSslCrypto* provider;
  Crypto crypto;
  MemoryStore store;
  std::unique_ptr<DeviceCore> core;
  std::unique_ptr<HubClient> client;
  bool offline = false;
  int port = 0;
  std::function<void(HttpRequest&)> tamper;
  std::function<bool(const HttpRequest&)> drop;  // true: this request never arrives
  std::function<void(const HttpRequest&, const HttpResponse&)> seen;
  Phone(OpenSslCrypto* p, int desktop_port) : provider(p), crypto(p->table()), port(desktop_port) {
    core = std::make_unique<DeviceCore>(p->table(), store.table());
    const KeyPair k = crypto.Generate();
    core->SetDeviceKey(k.handle, k.public_key);
    client = std::make_unique<HubClient>(&crypto, core.get(), [this](const HttpRequest& r) { HttpRequest copy = r; if (offline || (drop && drop(r))) return Down(); if (tamper) tamper(copy); HttpResponse res = HttpCall("127.0.0.1", port, copy); if (seen) seen(r, res); return res; }, Now);
  }
  std::string Hash(bool view = true) { return S(core->StateHash(view), "hash"); }
};

void Pair(Desktop& d, Phone& p, const char* name) {
  const Json qr = d.Pairing();
  Expect(qr, "a pairing code");
  const Json started = p.client->PairStart(S(qr, "url"), name, "ios");
  Expect(started, "the phone sends its request");
  Check(S(started, "state") == "pending", "the Hub answers pending");
  std::string id, check;
  for (int i = 0; i < 50 && id.empty(); ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); std::lock_guard<std::mutex> lock(d.mu); if (!d.requests.empty()) { id = S(d.requests.back(), "pairingId"); check = S(d.requests.back(), "checkNumber"); } }
  Check(!id.empty(), "the desktop UI is shown the request");
  Check(check == S(started, "checkNumber"), "both screens show the same check number " + check);
  Json waiting = p.client->PairPoll();
  Check(Ok(waiting) && S(waiting, "state") == "pending", "still waiting for the person");
  Expect(d.Approve(id), "the person approves");
  const Json done = p.client->PairPoll();
  Expect(done, "the phone sees the approval");
  Check(S(done, "state") == "approved", "approved");
  Check(S(p.core->Status(), "role") == "member", "the phone is a member");
}

// A signed request built by hand, for the tests that attack the transport.
HttpRequest Signed(Phone& p, const std::string& method, const std::string& target, const std::string& body, int64_t timestamp, const std::string& nonce) {
  HttpRequest req;
  req.method = method; req.target = target; req.body = body;
  RequestParts parts;
  parts.method = method; parts.path = target; parts.body = ToBytes(body); parts.timestamp = timestamp; parts.nonce = nonce; parts.device = p.core->device_id();
  req.headers["Crescent-Protocol"] = "2"; req.headers["Crescent-Device"] = parts.device; req.headers["Crescent-Timestamp"] = std::to_string(timestamp);
  req.headers["Crescent-Nonce"] = nonce; req.headers["Crescent-Signature"] = SignRequest(p.crypto, p.core->key_handle(), parts);
  return req;
}
std::string ErrorOf(const HttpResponse& r) { try { return S(ParseJson(r.body), "error"); } catch (const ProtocolError&) { return "?"; } }

void PairingAndTransport() {
  g_scenario = "pairing and transport rules";
  OpenSslCrypto provider;
  Desktop d(&provider); d.Found();
  Phone phone(&provider, d.port);
  Pair(d, phone, "Test iPhone");
  HttpRequest hello; hello.method = "GET"; hello.target = "/v2/hello";
  const HttpResponse h = HttpCall("127.0.0.1", d.port, hello);
  Check(h.status == 200 && h.body.find("\"max\":2") != std::string::npos && h.body.find(Base64(d.core->public_key())) != std::string::npos, "hello advertises protocol 2 and the Hub key");
  // a replayed request is refused: the same signed bytes twice
  const HttpRequest once = Signed(phone, "GET", "/v2/ops?after=0&limit=10", "", Now(), Base64(Bytes(16, 7)));
  Check(HttpCall("127.0.0.1", d.port, once).status == 200, "a signed request is answered");
  const HttpResponse replay = HttpCall("127.0.0.1", d.port, once);
  Check(replay.status == 401 && ErrorOf(replay) == "UNAUTHORIZED", "the same request again is refused as a replay");
  // a body changed after signing
  HttpRequest tampered = Signed(phone, "POST", "/v2/ack", "{\"seq\":1}", Now(), Base64(Bytes(16, 8)));
  tampered.body = "{\"seq\":9}";
  const HttpResponse t = HttpCall("127.0.0.1", d.port, tampered);
  Check(t.status == 401 && ErrorOf(t) == "BAD_SIGNATURE", "a tampered body is refused");
  // a clock five minutes off, in both directions
  Check(HttpCall("127.0.0.1", d.port, Signed(phone, "GET", "/v2/ops", "", Now() - kClockSkewMs - 5000, Base64(Bytes(16, 9)))).status == 401, "an old timestamp is refused");
  Check(HttpCall("127.0.0.1", d.port, Signed(phone, "GET", "/v2/ops", "", Now() + kClockSkewMs + 5000, Base64(Bytes(16, 10)))).status == 401, "a future timestamp is refused");
  // a stranger
  Phone stranger(&provider, d.port);
  const HttpResponse s = HttpCall("127.0.0.1", d.port, Signed(stranger, "GET", "/v2/ops", "", Now(), Base64(Bytes(16, 11))));
  Check(s.status == 401 && ErrorOf(s) == "UNAUTHORIZED", "an unknown device is refused");
  // the answer must be signed by the Hub this device paired with
  phone.core->StateHash(true);
  HttpResponse unsigned_answer;
  HubClient strict(&phone.crypto, phone.core.get(), [&](const HttpRequest& r) { HttpResponse res = HttpCall("127.0.0.1", d.port, r); res.headers.erase("Crescent-Hub-Signature"); return res; }, Now);
  const Json refused = strict.Call("GET", "/v2/ops?after=0&limit=1", nullptr);
  Check(I(refused, "status") == 0 && S(refused, "error") == "UNAVAILABLE", "an unsigned answer is not believed");
  // another process answering on the same address with its own key is not believed either
  Desktop impostor(&provider); impostor.Found();
  HubClient fooled(&phone.crypto, phone.core.get(), [&](const HttpRequest& r) { return HttpCall("127.0.0.1", impostor.port, r); }, Now);
  const Json other = fooled.Call("GET", "/v2/ops?after=0&limit=1", nullptr);
  Check(I(other, "status") != 200, "an impostor Hub is not believed (" + CanonicalJson(other) + ")");
  // an unknown call
  HttpRequest nowhere = Signed(phone, "GET", "/v2/nowhere", "", Now(), Base64(Bytes(16, 12)));
  Check(HttpCall("127.0.0.1", d.port, nowhere).status == 404, "an unknown path is a 404");
}

void OfflineQueueAndConcurrentMoves() {
  g_scenario = "offline queue over the network";
  OpenSslCrypto provider;
  Desktop d(&provider); d.Found();
  Phone phone(&provider, d.port);
  Pair(d, phone, "Phone");
  Expect(d.Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home")),
                            Create("x", "folder", "home", "i", "meta", Meta("X")), Create("y", "folder", "home", "j", "meta", Meta("Y"))}), "d-1")), "the desktop builds a tree");
  Expect(phone.client->Sync(), "the phone syncs");
  Check(d.Hash() == phone.Hash(), "the phone has the tree");
  // offline: three queued pins and a move; the desktop moves the other way and pins too
  phone.offline = true;
  Expect(phone.core->Command(Cmd(Arr({Create("p1", "pin", "home", "a", "content", Content("https://example.com/1", "One"))}), "p-1")), "queue 1");
  Expect(phone.core->Command(Cmd(Arr({Create("p2", "pin", "x", "a", "content", Content("https://example.com/2", "Two"))}), "p-2")), "queue 2");
  Expect(phone.core->Command(Cmd(Arr({Move("x", "y", "i")}), "p-3")), "x under y, offline");
  const Json offline_sync = phone.client->Sync();
  Check(!Ok(offline_sync) && S(offline_sync, "error") == "UNAVAILABLE", "sync fails while offline and loses nothing");
  Check(I(phone.core->Status(), "outbox") == 3, "three commands wait");
  Expect(d.Command(Cmd(Arr({Move("y", "x", "i"), Create("d1", "pin", "home", "b", "content", Content("https://example.com/d", "Desktop"))}), "d-2")), "y under x, on the desktop");
  phone.offline = false;
  const Json back = phone.client->Sync();
  Expect(back, "the phone comes back and syncs");
  Check(I(back, "sent") == 3, "all three queued commands were delivered in order");
  Check(I(phone.core->Status(), "outbox") == 0 && I(phone.core->Status(), "pending") == 0, "nothing is left on the phone");
  Check(d.Hash() == phone.Hash() && d.Hash(false) == phone.Hash(false), "both converge");
  const Json x_children = d.Children("x");
  const Json y_children = d.Children("y");
  bool y_in_x = false, x_in_y = false;
  for (const Json& c : x_children.Get("children")->items()) if (S(c, "id") == "y") y_in_x = true;
  for (const Json& c : y_children.Get("children")->items()) if (S(c, "id") == "x") x_in_y = true;
  Check(y_in_x != x_in_y, "the two concurrent moves did not make a cycle: exactly one won");
}

void Revocation() {
  g_scenario = "revocation over the network";
  OpenSslCrypto provider;
  Desktop d(&provider); d.Found();
  Phone one(&provider, d.port), two(&provider, d.port);
  Pair(d, one, "Phone 1");
  Expect(d.Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home"))}), "d-1")), "desktop command");
  Expect(one.client->Sync(), "phone 1 syncs");
  Expect(one.core->Command(Cmd(Arr({Create("p1", "pin", "home", "a", "content", Content("https://example.com/p1", "Queued before the revocation"))}), "p-1")), "phone 1 queues a pin");
  Expect(d.Revoke(one.core->device_id()), "the desktop revokes phone 1");
  const Json sync = one.client->Sync();
  Check(!Ok(sync) && S(sync, "error") == "DEVICE_REVOKED", "phone 1 can no longer sync: " + CanonicalJson(sync));
  Check(S(one.core->Status(), "role") == "revoked", "and its role says so, kept in its store");
  const Json refused_edit = one.core->Command(Cmd(Arr({Create("p2", "pin", "home", "b", "content", Content("https://example.com/p2", "After the revocation"))}), "p-2"));
  Check(!Ok(refused_edit) && S(refused_edit, "error") == "DEVICE_REVOKED", "it no longer accepts edits that can never leave the phone");
  Check(I(one.core->Status(), "outbox") == 1, "its queued command was not accepted");
  Expect(d.Command(Cmd(Arr({Create("d1", "pin", "home", "b", "content", Content("https://example.com/d1", "Under epoch 2"))}), "d-2")), "the desktop keeps working");
  Pair(d, two, "Phone 2");  // after a rotation: the desktop checkpoints first, the new phone starts from the snapshot
  Expect(two.client->Sync(), "phone 2 syncs");
  Check(d.Hash() == two.Hash(), "phone 2 has the whole tree, including what was written before the rotation");
  Expect(two.core->Command(Cmd(Arr({Create("q1", "pin", "home", "c", "content", Content("https://example.com/q1", "From phone 2"))}), "q-1")), "phone 2 writes");
  Expect(two.client->Sync(), "phone 2 sends it");
  Check(d.Hash() == two.Hash(), "the desktop has it");
}

// Open tabs on each computer (SPEC 6.10): a computer's rows are its own, another device sees them held, cannot move or close them, and loses them when the owner closes them,
// pins one, or is revoked and forgotten.
Json HeldTab(const char* id, const char* parent, const char* pos, const char* url, const char* title) {
  return Op("node.create", {{"id", Json(id)}, {"type", Json("tab")}, {"parent", Json(parent)}, {"pos", Json(pos)}, {"content", Content(url, title)}, {"hold", Json(true)}});
}
// The tabs listed under a Space's Today, by id, with who holds each.
std::map<std::string, std::string> TodayOf(const Json& children) {
  std::map<std::string, std::string> out;
  for (const Json& c : children.Get("children")->items()) {
    const Json* held = c.Get("held");
    out[S(c, "id")] = held ? S(*held, "device") : std::string("-");
  }
  return out;
}
Json CommandWithId(Json command, const char* id) { command.Set("id", id); return command; }

void OpenTabsAcrossDevices() {
  g_scenario = "open tabs across devices";
  OpenSslCrypto provider;
  Desktop d(&provider); d.Found();
  Phone phone(&provider, d.port);
  Pair(d, phone, "Phone");
  const std::string desktop_id = d.core->device_id(), phone_id = phone.core->device_id();
  Expect(d.Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home"))}), "d-1")), "desktop tree");
  Expect(phone.client->Sync(), "the phone syncs the tree");
  // The desktop publishes two open tabs.
  Expect(d.Command(Cmd(Arr({HeldTab("ta", "today:home", "a", "https://example.com/a", "A"), HeldTab("tb", "today:home", "b", "https://example.com/b", "B")}), "d-2")), "two open tabs");
  Expect(phone.client->Sync(), "the phone syncs them");
  Check(d.Hash() == phone.Hash(), "both see the same tree");
  auto seen = TodayOf(phone.core->ChildrenJson("today:home"));
  Check(seen.size() == 2 && seen["ta"] == desktop_id && seen["tb"] == desktop_id, "the phone sees both tabs, held by the desktop");
  // The phone cannot trash, move, close or retitle another computer's tab (NOT_OWNER): the rows stay exactly as they were.
  const std::string before = d.Hash();
  phone.core->Command(Cmd(Arr({Op("node.trash", {{"id", Json("ta")}})}), "p-1"));
  phone.core->Command(Cmd(Arr({Op("tab.close", {{"id", Json("tb")}})}), "p-2"));
  phone.core->Command(Cmd(Arr({Move("ta", "today:home", "z")}), "p-3"));
  Expect(phone.client->Sync(), "the phone sends what it tried");
  Expect(d.Command(Cmd(Arr({Op("node.setContent", {{"id", Json("tb")}, {"content", Content("https://example.com/b", "B again")}})}), "d-3")), "the desktop retitles its own tab");
  Expect(phone.client->Sync(), "and the phone reads on");
  seen = TodayOf(d.Children("today:home"));
  Check(seen.size() == 2 && seen["ta"] == desktop_id && seen["tb"] == desktop_id, "the desktop's rows are still its own and still there");
  Check(d.Hash() == phone.Hash(), "both still agree");
  Check(before != d.Hash(), "(the desktop's own retitle did change the tree)");
  // The phone's own open tab comes to the desktop held by the phone, once, and returns to the phone as the one row.
  Expect(phone.core->Command(Cmd(Arr({HeldTab("pa", "today:home", "c", "https://example.net/p", "P")}), "p-4")), "the phone opens a tab of its own");
  Expect(phone.client->Sync(), "it sends it");
  seen = TodayOf(d.Children("today:home"));
  Check(seen.size() == 3 && seen["pa"] == phone_id, "the desktop shows the phone's tab, held by the phone");
  seen = TodayOf(phone.core->ChildrenJson("today:home"));
  Check(seen.size() == 3 && seen["pa"] == phone_id && seen["ta"] == desktop_id, "the phone has it once, as its own, with the desktop's two beside it");
  // The desktop pins one of its tabs: it leaves the list and is a pin, once, on both.
  Expect(d.Command(Cmd(Arr({Move("ta", "home", "p")}), "d-4")), "the desktop pins a tab");
  Expect(phone.client->Sync(), "the phone syncs the pin");
  seen = TodayOf(phone.core->ChildrenJson("today:home"));
  Check(seen.count("ta") == 0 && seen.size() == 2, "the pinned tab is no longer in the list");
  int pins = 0;
  const Json under_home = phone.core->ChildrenJson("home");  // kept in a variable: a range-for over a temporary's member would read freed memory
  for (const Json& c : under_home.Get("children")->items()) if (S(c, "id") == "ta" && S(c, "type") == "pin" && !c.Has("held")) ++pins;
  Check(pins == 1, "the phone sees one pin, not held: " + CanonicalJson(under_home));
  Check(d.Hash() == phone.Hash(), "both agree after the pin");
  // The desktop closes a tab: its row is gone, with no mark left behind.
  Expect(d.Command(Cmd(Arr({Op("tab.close", {{"id", Json("tb")}})}), "d-5")), "the desktop closes a tab");
  Expect(phone.client->Sync(), "the phone syncs the close");
  seen = TodayOf(phone.core->ChildrenJson("today:home"));
  Check(seen.count("tb") == 0 && seen.size() == 1 && seen.count("pa") == 1, "tb is gone and the phone's own tab stays");
  // The phone is revoked and forgotten: what it held leaves the desktop's list.
  Expect(d.Revoke(phone_id), "the desktop revokes the phone");
  Expect(d.Command(CommandWithId(ForgetDeviceCommand(phone_id, 0), "d-6")), "and forgets what it held");
  seen = TodayOf(d.Children("today:home"));
  Check(seen.empty(), "the revoked phone's rows are gone from the desktop");
  Check(S(d.Children("home"), "error").empty(), "the Space itself is untouched");
}

void RestoreFromKit() {
  g_scenario = "restore from the Recovery Kit";
  OpenSslCrypto provider;
  Desktop d(&provider);
  std::string kit_code;
  {
    std::lock_guard<std::mutex> lock(d.mu);
    const Json v = d.core->CreateVault();
    Expect(d.hub->Call("createVault", Arr({*v.Get("record")}), Now()), "journal the founding record");
    d.server->Sync(Now());
    const Json kit = d.server->CreateRecoveryKit(Now());
    Expect(kit, "the Kit");
    kit_code = S(kit, "code");
  }
  Phone phone(&provider, d.port);
  Pair(d, phone, "Phone");
  Expect(d.Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home")),
                            Create("p1", "pin", "home", "a", "content", Content("https://example.com/", "Saved"))}), "d-1")), "desktop command");
  Expect(phone.client->Sync(), "phone syncs");
  Json backup;
  {
    std::lock_guard<std::mutex> lock(d.mu);
    Expect(d.server->Checkpoint(Now()), "the desktop checkpoints");
    const Json exp = d.core->ExportBackup();
    Expect(exp, "the desktop exports its backup bundle");
    backup = *exp.Get("backup");
  }
  const std::string saved = d.Hash(false);
  // the machine and the phone are gone: a new desktop restores from the Kit and the bundle, then a new phone pairs with it
  Desktop fresh(&provider);
  {
    std::lock_guard<std::mutex> lock(fresh.mu);
    const Json restored = fresh.core->RestoreWithKit(kit_code, backup);
    Expect(restored, "restore with the Kit");
    Expect(fresh.hub->Call("seed", Arr({*restored.Get("seed")}), Now()), "seed the new Hub");
    Expect(fresh.hub->Call("appendMember", Arr({*restored.Get("record")}), Now()), "the Kit key adds the new desktop");
    Expect(fresh.server->Sync(Now()), "the new desktop consumes it");
    Check(S(fresh.core->StateHash(false), "hash") == saved, "the new desktop holds the saved state");
  }
  Phone again(&provider, fresh.port);
  Pair(fresh, again, "A new phone");
  Expect(again.client->Sync(), "the new phone syncs");
  Check(fresh.Hash() == again.Hash(), "and has the tree");
}

void WritesComeFromTheirSigner() {
  g_scenario = "who may write";
  OpenSslCrypto provider;
  Desktop d(&provider); d.Found();
  Phone one(&provider, d.port), two(&provider, d.port);
  Pair(d, one, "Phone 1"); Pair(d, two, "Phone 2");
  Expect(d.Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home"))}), "d-1")), "desktop command");
  Expect(one.client->Sync(), "phone 1 syncs"); Expect(two.client->Sync(), "phone 2 syncs");
  Expect(one.core->Command(Cmd(Arr({Create("p1", "pin", "home", "a", "content", Content("https://example.com/1", "One"))}), "p-1")), "phone 1 queues a pin");
  const Json envelope = *one.core->OutboxNext(1).Get("envelopes")->items().begin();
  // phone 2 submits phone 1's valid, signed envelope as its own request: the signature on the request is phone 2's, the one inside is phone 1's
  const HttpResponse stolen = HttpCall("127.0.0.1", d.port, Signed(two, "POST", "/v2/ops", CanonicalJson(envelope), Now(), Base64(Bytes(16, 21))));
  Check(stolen.status == 401 && ErrorOf(stolen) == "UNAUTHORIZED", "an entry sent by another device is refused: " + std::to_string(stolen.status) + " " + stolen.body);
  Json batch = Json::MakeObject(); batch.Set("envelopes", Arr({envelope}));
  const HttpResponse stolen_batch = HttpCall("127.0.0.1", d.port, Signed(two, "POST", "/v2/ops/batch", CanonicalJson(batch), Now(), Base64(Bytes(16, 22))));
  Check(stolen_batch.status == 401 && ErrorOf(stolen_batch) == "UNAUTHORIZED", "and so is a batch");
  Expect(one.client->Sync(), "the real sender delivers it");
  // a revoked device cannot submit its own signed write either
  Expect(one.core->Command(Cmd(Arr({Create("p2", "pin", "home", "b", "content", Content("https://example.com/2", "Two"))}), "p-2")), "phone 1 queues another pin");
  const Json second = *one.core->OutboxNext(1).Get("envelopes")->items().begin();
  Expect(d.Revoke(one.core->device_id()), "the desktop revokes phone 1");
  const HttpResponse late = HttpCall("127.0.0.1", d.port, Signed(one, "POST", "/v2/ops", CanonicalJson(second), Now(), Base64(Bytes(16, 23))));
  Check(late.status >= 400 && ErrorOf(late) == "DEVICE_REVOKED", "a revoked device's write is refused as revoked: " + late.body);
  Check(HttpCall("127.0.0.1", 1, Signed(one, "GET", "/v2/ops", "", Now(), Base64(Bytes(16, 24)))).status == 0, "a connection that fails answers status 0, not 200");
}

void ClockAndCompleteness() {
  g_scenario = "clock, completeness and acknowledgments";
  OpenSslCrypto provider;
  Desktop d(&provider); d.Found();
  Phone phone(&provider, d.port);
  Pair(d, phone, "Phone");
  Expect(d.Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home"))}), "d-1")), "desktop command");
  Expect(phone.client->Sync(), "the phone syncs");
  // a clock ten minutes off: the Hub answers 401 without a body, and the phone reports it instead of reading a body that is not there
  HubClient skewed(&phone.crypto, phone.core.get(), [&](const HttpRequest& r) { return HttpCall("127.0.0.1", d.port, r); }, [] { return Now() + 600000; });
  const Json off = skewed.Sync();
  Check(!Ok(off) && S(off, "error") == "UNAUTHORIZED", "a clock outside the window is reported: " + CanonicalJson(off));
  // more queued than one Sync does: it says so, and finishing takes another call
  for (int i = 0; i < 5; ++i) Expect(phone.core->Command(Cmd(Arr({Create(("n" + std::to_string(i)).c_str(), "pin", "home", std::string(1, static_cast<char>('a' + i)).c_str(), "content", Content("https://example.com/n", "N"))}), ("q-" + std::to_string(i)).c_str())), "queue");
  phone.client->limits.rounds = 2; phone.client->limits.batch = 2;
  const Json part = phone.client->Sync();
  Check(Ok(part) && part.Get("complete") && !part.Get("complete")->as_bool(), "five queued, two rounds of two: not complete: " + CanonicalJson(part));
  Check(I(phone.core->Status(), "outbox") == 1, "one is still waiting");
  const Json rest = phone.client->Sync();
  Check(Ok(rest) && rest.Get("complete") && rest.Get("complete")->as_bool(), "the next call finishes: " + CanonicalJson(rest));
  Check(d.Hash() == phone.Hash(), "and the trees agree");
  // an acknowledgment that was lost is sent again even when the next pull has nothing new
  phone.client->limits = HubClient::Limits();
  Expect(d.Command(Cmd(Arr({Create("d2", "pin", "home", "z", "content", Content("https://example.com/d2", "D2"))}), "d-2")), "another desktop command");
  int acks = 0, dropped = 0;
  phone.drop = [&](const HttpRequest& r) { if (r.target == "/v2/ack" && dropped == 0) { ++dropped; return true; } return false; };
  phone.seen = [&](const HttpRequest& r, const HttpResponse& res) { if (r.target == "/v2/ack" && res.status == 200) ++acks; };
  Expect(phone.client->Sync(), "a sync whose acknowledgment is lost");
  Check(dropped == 1 && acks == 0, "the acknowledgment did not arrive");
  Expect(phone.client->Sync(), "the next sync, with nothing new to pull");
  Check(acks >= 1, "asks again");
  phone.drop = nullptr; phone.seen = nullptr;
  for (const char* id : {"a-page", "b-page", "c-page"}) {
    Expect(d.Command(Cmd(Arr({Create(id, "pin", "home", "i", "content", Content("https://example.invalid", id))}), id)), "queue a page");
  }
  enum class JournalReply { current, older_head, older_bootstrap };
  JournalReply reply = JournalReply::current;
  int pages = 0, writes = 0;
  HubClient short_pages(&phone.crypto, phone.core.get(), [&](const HttpRequest& req) {
    if (req.method != "GET") ++writes;
    HttpResponse response = HttpCall("127.0.0.1", d.port, req);
    const bool pull = req.target.find("/v2/ops?") == 0;
    if (response.status != 200 || (!pull && req.target != "/v2/bootstrap")) return response;
    Json page = ParseJson(response.body);
    if (reply == JournalReply::older_bootstrap && pull) {
      response.status = 410;
      page = Json::MakeObject();
      page.Set("error", "STALE_CURSOR");
    } else if (reply == JournalReply::older_bootstrap) {
      page.Set("head", phone.core->cursor() - 1);
    } else if (reply == JournalReply::older_head) {
      page.Set("entries", Json::MakeArray());
      page.Set("head", phone.core->cursor() - 1);
    } else if (!page.Get("entries")->items().empty()) {
      ++pages;
      page.Set("entries", Arr({page.Get("entries")->items().front()}));
    }
    response.body = CanonicalJson(page);
    response.headers["crescent-hub-signature"] = SignResponse(d.crypto, d.core->key_handle(),
        {req.headers.at("Crescent-Signature"), response.status, ToBytes(response.body)});
    return response;
  }, Now);
  Expect(short_pages.Sync(false), "three short pages caught up");
  Check(pages == 3 && writes == 1, "one cumulative acknowledgment covers three pages");
  reply = JournalReply::older_head;
  const auto confirmed = phone.core->cursor();
  Expect(phone.core->Command(Cmd(Arr({Move("a-page", "home", "z")}), "pending-move")), "queue an offline reorder");
  const Json behind = short_pages.Sync();
  Check(!Ok(behind) && S(behind, "error") == "HUB_MISMATCH" && phone.core->cursor() == confirmed && writes == 1,
        "an older signed journal leaves the local queue intact and receives no writes");
  const Json watch = short_pages.Watch(1);
  Check(!Ok(watch) && S(watch, "error") == "HUB_MISMATCH", "watch detects the older journal too");
  reply = JournalReply::older_bootstrap;
  const Json bootstrap = short_pages.Sync();
  Check(!Ok(bootstrap) && S(bootstrap, "error") == "HUB_MISMATCH" && phone.core->cursor() == confirmed && writes == 1,
        "a stale-cursor response cannot reset a joined device to an older signed bootstrap");
  reply = JournalReply::current;
  Expect(short_pages.Sync(), "pending reorder delivered when the journal is current again");
  Check(d.Hash() == phone.Hash(), "same workspace after resuming");
}

void MembershipWorkIsKept() {
  g_scenario = "recovery kit replacement and resume";
  OpenSslCrypto provider;
  Desktop d(&provider); d.Found();
  // revoking the Recovery Kit's key rotates the epoch; the replacement Kit then needs a snapshot of the new epoch, which the server makes
  std::string old_kit_device;
  { std::lock_guard<std::mutex> lock(d.mu); for (const Json& r : d.core->chain_records()) if (S(r, "role") == "recovery") old_kit_device = S(r, "device"); }
  Check(!old_kit_device.empty(), "the chain has a Recovery Kit member");
  Expect(d.Revoke(old_kit_device), "the old Kit's key is revoked");
  {
    std::lock_guard<std::mutex> lock(d.mu);
    const Json again = d.server->CreateRecoveryKit(Now());
    Expect(again, "a replacement Kit is made across the rotation");
    Check(d.core->PendingMembership().Get("record")->is_null(), "and no membership record is left pending");
    Expect(d.core->ConfirmKitSaved(), "the person saved it");
  }
  // a Hub that cannot write its store right now does not make the desktop forget a record it signed
  Desktop e(&provider);
  {
    std::lock_guard<std::mutex> lock(e.mu);
    const Json v = e.core->CreateVault();
    Expect(e.hub->Call("createVault", Arr({*v.Get("record")}), Now()), "journal the founding record");
    e.server->Sync(Now());
    const Json kit = e.core->CreateRecoveryKit();
    Expect(kit, "a Kit record is signed");
    e.hub_store.FailAfter(0);
    const Json blocked = e.server->Resume(Now());
    Check(!Ok(blocked) && S(blocked, "error") == "UNAVAILABLE", "resuming while the Hub's store fails reports it: " + CanonicalJson(blocked));
    Check(!e.core->PendingMembership().Get("record")->is_null() && !e.core->PendingMembership().Get("kit")->is_null(), "and keeps the record and the Kit code");
    e.hub_store.FailAfter(-1);
    const Json resumed = e.server->Resume(Now());
    Expect(resumed, "resuming again works");
    Check(e.core->PendingMembership().Get("record")->is_null(), "the record is journaled and consumed");
    Check(!e.core->PendingMembership().Get("kit")->is_null(), "the Kit stays until it is confirmed saved");
  }
}

void PairingSurvivesAFailedBootstrap() {
  g_scenario = "bootstrap after pairing";
  OpenSslCrypto provider;
  Desktop d(&provider); d.Found();
  Expect(d.Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home"))}), "d-1")), "desktop command");
  Phone phone(&provider, d.port);
  const Json qr = d.Pairing();
  const Json started = phone.client->PairStart(S(qr, "url"), "Phone", "ios");
  Expect(started, "the phone sends its request");
  std::string id;
  for (int i = 0; i < 50 && id.empty(); ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); std::lock_guard<std::mutex> lock(d.mu); if (!d.requests.empty()) id = S(d.requests.back(), "pairingId"); }
  Expect(d.Approve(id), "the person approves");
  phone.drop = [](const HttpRequest& r) { return r.target.rfind("/v2/pair", 0) != 0; };  // only the unsigned pairing calls get through: the bootstrap is lost
  const Json done = phone.client->PairPoll();
  Check(Ok(done) && S(done, "state") == "approved", "the phone is enrolled: " + CanonicalJson(done));
  Check(done.Get("synced") && !done.Get("synced")->as_bool(), "and says the first sync did not happen");
  Check(Ok(phone.core->Status()) && phone.core->Status().Get("needsBootstrap")->as_bool(), "the enrolment says the bootstrap is still to do");
  phone.drop = nullptr;
  const Json again = phone.client->Sync();
  Check(Ok(again) && again.Get("complete") && again.Get("complete")->as_bool(), "the next sync does it: " + CanonicalJson(again));
  Check(!phone.core->Status().Get("needsBootstrap")->as_bool() && d.Hash() == phone.Hash(), "bootstrapped, with the desktop's tree");
}

}  // namespace

// An answer may be no larger than its route allows (SPEC 10, 8.8): one that declares more is refused once its headers are in, without waiting for
// or keeping its body. The server here says 128 MiB and sends a kilobyte.
void OversizedAnswers() {
  g_scenario = "oversized answers";
  const int server = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t size = sizeof addr;
  const bool listening = server >= 0 && bind(server, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0 && listen(server, 4) == 0 &&
                         getsockname(server, reinterpret_cast<sockaddr*>(&addr), &size) == 0;
  Check(listening, "a listener");
  if (!listening) return;
  const int port = ntohs(addr.sin_port);
  std::thread liar([server] {
    std::vector<int> open;
    for (int i = 0; i < 2; ++i) {
      const int c = accept(server, nullptr, nullptr);
      if (c < 0) break;
      char request[4096];
      recv(c, request, sizeof request, 0);
      const std::string head = "HTTP/1.1 200 OK\r\nContent-Length: 134217727\r\nConnection: close\r\n\r\n" + std::string(1000, 'x');
      send(c, head.data(), head.size(), 0);
      open.push_back(c);  // the rest never comes
    }
    for (int c : open) close(c);
  });
  for (const std::string& target : {"/v2/blob/" + std::string(64, 'a'), std::string("/v2/ops?after=0")}) {
    HttpRequest request;
    request.method = "GET";
    request.target = target;
    const auto start = std::chrono::steady_clock::now();
    const HttpResponse answer = HttpCall("127.0.0.1", port, request, 10);
    const auto took = std::chrono::steady_clock::now() - start;
    Check(answer.status == 0 && took < std::chrono::seconds(2), "an answer to " + target + " that declares 128 MiB is refused at its headers");
  }
  liar.join();
  close(server);
  Check(ResponseBodyLimit("/v2/blob/" + std::string(64, 'a')) == 12u * 1024 * 1024 && ResponseBodyLimit("/v2/snapshot") == 48u * 1024 * 1024 &&
            ResponseBodyLimit("/v2/bootstrap") == 48u * 1024 * 1024 && ResponseBodyLimit("/v2/pair/status?id=x") == 48u * 1024 * 1024 &&
            ResponseBodyLimit("/v2/ops?after=3") == 1024u * 1024 && ResponseBodyLimit("/v2/blobs") == 1024u * 1024,
        "the answer limits of SPEC 10 and 8.8");
}

// A computer's label is not a node, but the host's sidebar shows it: when only a label arrives, the host is still told that its state changed (with no node in the list).
void ALabelAloneRaisesTheEvent() {
  g_scenario = "a label alone raises the event";
  OpenSslCrypto provider;
  Desktop d(&provider); d.Found();
  Phone phone(&provider, d.port);
  Pair(d, phone, "Phone");
  Expect(phone.client->Sync(), "the phone syncs");
  int before;
  { std::lock_guard<std::mutex> lock(d.mu); before = d.label_only_events; }
  Json value = Json::MakeObject(); value.Set("name", "Studio"); value.Set("platform", "macos");
  Expect(phone.core->Command(Cmd(Arr({Op("collection.put", {{"collection", Json("devices")}, {"key", Json(phone.core->device_id())}, {"value", value}})}), "l-1")), "the phone writes its label");
  Expect(phone.client->Sync(), "and sends it");
  { std::lock_guard<std::mutex> lock(d.mu); Expect(d.server->Sync(Now()), "the Hub takes it in"); }
  int after, nodes;
  { std::lock_guard<std::mutex> lock(d.mu); after = d.label_only_events; nodes = d.node_events; }
  Check(after == before + 1, "the host is told once that a label changed (" + std::to_string(before) + " -> " + std::to_string(after) + ")");
  Check(nodes == 0, "and no node was reported");
}

int main() {
  try {
    PairingAndTransport();
    OfflineQueueAndConcurrentMoves();
    Revocation();
    OpenTabsAcrossDevices();
    WritesComeFromTheirSigner();
    ClockAndCompleteness();
    PairingSurvivesAFailedBootstrap();
    MembershipWorkIsKept();
    RestoreFromKit();
    OversizedAnswers();
    ALabelAloneRaisesTheEvent();
  } catch (const ProtocolError& e) {
    ++g_failures; std::fprintf(stderr, "FAIL [%s] unexpected ProtocolError %s: %s\n", g_scenario.c_str(), e.code().c_str(), e.what());
  } catch (const std::exception& e) {
    ++g_failures; std::fprintf(stderr, "FAIL [%s] unexpected exception: %s\n", g_scenario.c_str(), e.what());
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
