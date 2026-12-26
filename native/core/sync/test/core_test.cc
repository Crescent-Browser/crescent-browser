// Copyright 2026 Crescent Authors. MIT License.
// The device core against a Hub, in one process and without a network: pairing, commands, an offline queue, concurrent edits, revocation, the Recovery
// Kit, restarts and failing storage. The same scenarios run over real sockets in e2e_test.cc.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <functional>
#include <iostream>
#include <sstream>

#include "native/core/sync/core.h"
#include "native/core/sync/hub.h"
#include "native/core/sync/model.h"
#include "native/core/sync/pairing.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/removals.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;

namespace {
int g_failures = 0, g_checks = 0;
std::string g_scenario;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) { ++g_failures; std::fprintf(stderr, "FAIL [%s] %s\n", g_scenario.c_str(), what.c_str()); }
}
std::string S(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_string() ? v->as_string() : std::string(); }
int64_t I(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_int() ? v->as_int() : -1; }
bool Ok(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
void Expect(const Json& r, const std::string& what) { Check(Ok(r), what + ": " + CanonicalJson(r)); }
void ExpectError(const Json& r, const std::string& code, const std::string& what) { Check(!Ok(r) && S(r, "error") == code, what + ": expected " + code + ", got " + CanonicalJson(r)); }

Json Arr(std::initializer_list<Json> items) { Json a = Json::MakeArray(); for (const Json& i : items) a.Push(i); return a; }
Json Op(const char* kind, std::initializer_list<std::pair<const char*, Json>> fields) { Json o = Json::MakeObject(); o.Set("op", kind); for (const auto& f : fields) o.Set(f.first, f.second); return o; }
Json Meta(const char* name) { Json m = Json::MakeObject(); m.Set("name", name); return m; }
Json Content(const char* url, const char* title) { Json c = Json::MakeObject(); c.Set("url", url); c.Set("title", title); return c; }
Json Cmd(Json ops, const char* id = nullptr) {
  Json c = Json::MakeObject();
  if (id) c.Set("id", id);
  Json actor = Json::MakeObject(); actor.Set("type", "user");
  c.Set("actor", actor); c.Set("ops", std::move(ops));
  return c;
}
Json Create(const char* id, const char* type, const char* parent, const char* pos, const char* field, Json group) { return Op("node.create", {{"id", Json(id)}, {"type", Json(type)}, {"parent", Json(parent)}, {"pos", Json(pos)}, {field, std::move(group)}}); }

// One device: a core over its own store, with a key from the OpenSSL provider.
struct Device {
  OpenSslCrypto* provider;
  MemoryStore store;
  std::unique_ptr<DeviceCore> core;
  Device(OpenSslCrypto* p) : provider(p) {
    core = std::make_unique<DeviceCore>(p->table(), store.table());
    Crypto c(p->table());
    const KeyPair k = c.Generate();
    Expect(core->SetDeviceKey(k.handle, k.public_key), "set the device key");
  }
  std::string id() const { return core->device_id(); }
};

// The Hub as the desktop hosts it: persistent, over its own store.
struct HubHost {
  MemoryStore store;
  std::unique_ptr<PersistentHub> hub;
  Crypto crypto;
  int64_t now = 1000;
  explicit HubHost(OpenSslCrypto* p) : crypto(p->table()) { hub = std::make_unique<PersistentHub>(&crypto, store.table()); }
  Json Call(const char* call, std::initializer_list<Json> args) { Json a = Json::MakeArray(); for (const Json& x : args) a.Push(x); now += 10; return hub->Call(call, a, now); }
  void Reopen() { hub = std::make_unique<PersistentHub>(&crypto, store.table()); }
};

// Catches a device up with the Hub: pull, apply, acknowledge.
Json Pull(HubHost& h, Device& d, int64_t after = -1) {
  const Json st = d.core->Status();
  Json r = h.Call("pull", {Json(d.id()), Json(after < 0 ? I(st, "cursor") : after), Json(1000)});
  return r;
}
Json Catch(HubHost& h, Device& d) {
  Json last;
  for (int i = 0; i < 20; ++i) {
    const Json page = Pull(h, d);
    if (!Ok(page)) return page;
    Json in = Json::MakeObject(); in.Set("entries", *page.Get("entries"));
    last = d.core->ApplyJournal(in);
    if (!Ok(last)) return last;
    h.Call("ack", {Json(d.id()), Json(I(last, "cursor"))});
    if (I(last, "cursor") >= I(page, "head") || !Ok(last) || last.Get("blocked")->is_null() == false) break;  // a short page is not the head
  }
  return last;
}
// Sends the outbox and applies the journal until both are quiet; returns the number of envelopes the Hub took.
int Sync(HubHost& h, Device& d) {
  int sent = 0;
  for (int round = 0; round < 8; ++round) {
    const Json out = d.core->OutboxNext(50);
    bool any = false;
    for (const Json& e : out.Get("envelopes")->items()) {
      any = true;
      const Json receipt = h.Call("append", {e});
      const Json result = d.core->OutboxResult(S(e, "commandId"), receipt);
      ++sent;
      if (S(result, "action") != "done") return sent;
    }
    Catch(h, d);
    if (!any) break;
  }
  return sent;
}
std::string Hash(const Device& d, bool view = true) { return S(d.core->StateHash(view), "hash"); }

struct World {
  OpenSslCrypto provider;
  Crypto crypto{provider.table()};
  HubHost hub{&provider};
  Device desktop{&provider};
  std::string kit_code;
  Json kit_file;
};

// The desktop makes the vault and its Recovery Kit and journals both records.
void Found(World& w) {
  const Json v = w.desktop.core->CreateVault();
  Expect(v, "create the vault");
  Expect(w.hub.Call("createVault", {*v.Get("record")}), "journal the founding record");
  Expect(Catch(w.hub, w.desktop), "the desktop consumes its own founding record");
  const Json kit = w.desktop.core->CreateRecoveryKit();
  Expect(kit, "create the Recovery Kit");
  w.kit_code = S(kit, "code"); w.kit_file = *kit.Get("file");
  Expect(w.hub.Call("appendMember", {*kit.Get("record")}), "journal the recovery member");
  Expect(Catch(w.hub, w.desktop), "the desktop consumes the recovery record");
}
// Pairs a phone: QR, request, check numbers, approval, bootstrap.
void Pair(World& w, Device& phone, const char* name, bool catch_up = true) {
  Json options = Json::MakeObject();
  Json routes = Json::MakeArray(); Json bonjour = Json::MakeObject(); bonjour.Set("k", "bonjour"); routes.Push(bonjour);
  options.Set("routes", routes); options.Set("now", 1000);
  const Json qr = w.desktop.core->PairingBegin(options);
  Expect(qr, "show the pairing code");
  const Json request = phone.core->PairingMakeRequest(S(qr, "url"), name, "ios");
  Expect(request, "the phone makes its request");
  const Json pending = w.desktop.core->PairingRequest(*request.Get("request"), 2000);
  Expect(pending, "the desktop takes the request");
  Check(S(pending, "checkNumber") == S(request, "checkNumber") && !S(pending, "checkNumber").empty(), "both screens show the same check number");
  Expect(phone.core->PairingAccept(*pending.Get("response")), "the phone accepts the pending answer");
  Check(!S(pending, "device").empty(), "the prompt says which device asks, not only what it calls itself");
  const Json decided = w.desktop.core->PairingDecide(S(pending, "pairingId"), true, 2100);
  Expect(decided, "the person approves");
  // the approved record must be journaled before the phone is served: after a rotation the Hub needs a snapshot of the current epoch first
  Json add = w.hub.Call("appendMember", {*decided.Get("record")});
  if (S(add, "error") == "SNAPSHOT_REQUIRED") {
    Expect(Catch(w.hub, w.desktop), "the desktop is caught up before checkpointing");
    const Json snap = w.desktop.core->Snapshot();
    Expect(snap, "the desktop makes a snapshot");
    Expect(w.hub.Call("putSnapshot", {*snap.Get("snapshot")}), "the Hub takes the snapshot");
    add = w.hub.Call("appendMember", {*decided.Get("record")});
  }
  Expect(add, "journal the new device");
  Expect(w.desktop.core->PairingPublish(S(pending, "pairingId")), "publish the approval once the Hub has it");
  Expect(Catch(w.hub, w.desktop), "the desktop consumes the new device's record");
  const Json accepted = phone.core->PairingAccept(*decided.Get("response"));
  Expect(accepted, "the phone accepts the approval");
  const Json boot = w.hub.Call("bootstrap", {Json(phone.id())});
  Expect(boot, "the Hub bootstraps the phone");
  Expect(phone.core->Bootstrap(boot), "the phone verifies and installs the bootstrap");
  if (catch_up) Expect(Catch(w.hub, phone), "the phone catches up");
}

void Pairing() {
  g_scenario = "pairing";
  World w; Found(w);
  Device phone(&w.provider);
  Pair(w, phone, "Test iPhone");
  const Json status = phone.core->Status();
  Check(S(status, "role") == "member" && S(status, "vault") == w.desktop.core->vault(), "the phone is a member of the vault");
  // the code is one-time: a second phone with the same QR is refused
  Json options = Json::MakeObject(); Json routes = Json::MakeArray(); Json b = Json::MakeObject(); b.Set("k", "bonjour"); routes.Push(b); options.Set("routes", routes); options.Set("now", 1000);
  const Json qr = w.desktop.core->PairingBegin(options);
  Device first(&w.provider), second(&w.provider);
  const Json r1 = first.core->PairingMakeRequest(S(qr, "url"), "One", "ios");
  const Json r2 = second.core->PairingMakeRequest(S(qr, "url"), "Two", "ios");
  Expect(w.desktop.core->PairingRequest(*r1.Get("request"), 1500), "the first request is taken");
  ExpectError(w.desktop.core->PairingRequest(*r2.Get("request"), 1600), "UNAUTHORIZED", "a second device on the same code is refused");
  // an expired code is refused
  const Json qr2 = w.desktop.core->PairingBegin(options);
  Device late(&w.provider);
  const Json r3 = late.core->PairingMakeRequest(S(qr2, "url"), "Late", "ios");
  ExpectError(w.desktop.core->PairingRequest(*r3.Get("request"), 1000 + kPairTtlMs + 1), "UNAUTHORIZED", "an expired code is refused");
  // a request with the wrong secret fails its MAC
  const Json qr3 = w.desktop.core->PairingBegin(options);
  Device forger(&w.provider);
  Json forged = *forger.core->PairingMakeRequest(S(qr3, "url"), "Forger", "ios").Get("request");
  forged.Set("name", "Changed after the MAC");
  ExpectError(w.desktop.core->PairingRequest(forged, 1500), "UNAUTHORIZED", "a request changed after its MAC is refused");
  // denial
  const Json qr4 = w.desktop.core->PairingBegin(options);
  Device denied(&w.provider);
  const Json r4 = denied.core->PairingMakeRequest(S(qr4, "url"), "Denied", "ios");
  const Json p4 = w.desktop.core->PairingRequest(*r4.Get("request"), 1500);
  const Json d4 = w.desktop.core->PairingDecide(S(p4, "pairingId"), false, 2100);
  Expect(d4, "the person refuses");
  const Json a4 = denied.core->PairingAccept(*d4.Get("response"));
  Check(S(a4, "state") == "denied", "the phone learns it was refused");
}

void OfflineQueueAndConvergence() {
  g_scenario = "offline queue and convergence";
  World w; Found(w);
  Device phone(&w.provider);
  Pair(w, phone, "Phone");
  // the desktop builds a small tree
  Expect(w.desktop.core->Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home")),
                                          Create("x", "folder", "home", "i", "meta", Meta("X")), Create("y", "folder", "home", "j", "meta", Meta("Y"))}), "d-1")), "desktop command");
  Sync(w.hub, w.desktop); Sync(w.hub, phone);
  Check(Hash(w.desktop) == Hash(phone), "the phone has the desktop's tree");
  // the phone goes offline and queues three pins; meanwhile the desktop moves things and pins too
  Expect(phone.core->Command(Cmd(Arr({Create("p1", "pin", "home", "a", "content", Content("https://example.com/1", "One"))}), "p-1")), "queue 1");
  Expect(phone.core->Command(Cmd(Arr({Create("p2", "pin", "x", "a", "content", Content("https://example.com/2", "Two"))}), "p-2")), "queue 2");
  Expect(phone.core->Command(Cmd(Arr({Op("node.move", {{"id", Json("x")}, {"parent", Json("y")}, {"pos", Json("i")}})}), "p-3")), "queue 3");
  Check(I(phone.core->Status(), "outbox") == 3 && I(phone.core->Status(), "pending") == 3, "three commands wait on the phone");
  Expect(w.desktop.core->Command(Cmd(Arr({Op("node.move", {{"id", Json("y")}, {"parent", Json("x")}, {"pos", Json("i")}}), Create("d1", "pin", "home", "b", "content", Content("https://example.com/d", "Desktop"))}), "d-2")), "desktop edits while the phone is away");
  Sync(w.hub, w.desktop);
  Check(Hash(w.desktop) != Hash(phone), "they differ while the phone is offline");
  // the phone comes back: the same bytes after a lost response, then everything drains in order
  const Json first = phone.core->OutboxNext(1);
  const Json receipt = w.hub.Call("append", {first.Get("envelopes")->items()[0]});
  const Json lost = w.hub.Call("append", {first.Get("envelopes")->items()[0]});
  Check(Ok(lost) && lost.Get("duplicate")->as_bool() && I(lost, "seq") == I(receipt, "seq"), "a retry of the same bytes gets the same receipt");
  Expect(phone.core->OutboxResult(S(first.Get("envelopes")->items()[0], "commandId"), lost), "the phone takes the receipt");
  Sync(w.hub, phone); Sync(w.hub, w.desktop); Sync(w.hub, phone);
  Check(I(phone.core->Status(), "outbox") == 0 && I(phone.core->Status(), "pending") == 0, "the queue drained and nothing is pending");
  Check(Hash(w.desktop) == Hash(phone) && Hash(w.desktop, false) == Hash(phone, false), "both converge to the same state");
  // the concurrent moves (x under y, y under x) never made a cycle: the second was a no-op
  const Json children_of_y = phone.core->ChildrenJson("y");
  const Json children_of_x = phone.core->ChildrenJson("x");
  const bool x_in_y = children_of_y.Get("children")->items().size() && S(children_of_y.Get("children")->items()[0], "id") == "x";
  bool y_in_x = false;
  for (const Json& c : children_of_x.Get("children")->items()) if (S(c, "id") == "y") y_in_x = true;
  Check(!(x_in_y && y_in_x), "no cycle");
  Check(x_in_y != y_in_x, "exactly one of the two concurrent moves won");
}

void PersistenceAndFailures() {
  g_scenario = "persistence and failing storage";
  World w; Found(w);
  Expect(w.desktop.core->Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home"))}), "c-1")), "a command");
  Expect(w.desktop.core->Command(Cmd(Arr({Create("p1", "pin", "home", "a", "content", Content("https://example.com/", "Example"))}), "c-2")), "another");
  const std::string before = Hash(w.desktop);
  // a restart: a new core over the same store keeps the state, the queue and the retry rule
  DeviceCore reopened(w.provider.table(), w.desktop.store.table());
  Expect(reopened.SetDeviceKey(w.desktop.core->key_handle(), w.desktop.core->public_key()), "the key comes back");
  Check(S(reopened.StateHash(true), "hash") == before, "the state survives a restart");
  Check(I(reopened.Status(), "outbox") == 2, "the queue survives a restart");
  const Json retry = reopened.Command(Cmd(Arr({Create("p1", "pin", "home", "a", "content", Content("https://example.com/", "Example"))}), "c-2"));
  Check(Ok(retry) && retry.Get("existing") && retry.Get("existing")->as_bool(), "a retried command id is not made twice, even after a restart");
  Check(I(reopened.Status(), "outbox") == 2, "the retry queued nothing");
  // failing storage: the call reports the failure and changes nothing
  w.desktop.store.FailAfter(1);
  bool threw = false;
  try { w.desktop.core->Command(Cmd(Arr({Create("p9", "pin", "home", "c", "content", Content("https://example.com/9", "Nine"))}), "c-9")); } catch (const ProtocolError& e) { threw = std::string(e.code()) == "STORAGE"; }
  w.desktop.store.FailAfter(-1);
  Check(threw, "a storage failure is reported");
  Check(Hash(w.desktop) == before && I(w.desktop.core->Status(), "outbox") == 2, "and nothing changed");
  Expect(w.desktop.core->Command(Cmd(Arr({Create("p9", "pin", "home", "c", "content", Content("https://example.com/9", "Nine"))}), "c-9")), "the same command works once storage does");
  // the Hub survives a restart too
  Sync(w.hub, w.desktop);
  const Json head = w.hub.Call("pull", {Json(w.desktop.id()), Json(0), Json(1000)});
  w.hub.Reopen();
  const Json after = w.hub.Call("pull", {Json(w.desktop.id()), Json(0), Json(1000)});
  Check(head == after, "a reopened Hub answers the same journal");
}

void Revocation() {
  g_scenario = "revocation and rotation";
  World w; Found(w);
  Device phone1(&w.provider), phone2(&w.provider);
  Pair(w, phone1, "Phone 1");
  Expect(w.desktop.core->Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home"))}), "d-1")), "desktop command");
  Sync(w.hub, w.desktop); Sync(w.hub, phone1);
  Check(Hash(w.desktop) == Hash(phone1), "phone 1 is in step");
  // the phone queues a change, then the desktop revokes it
  Expect(phone1.core->Command(Cmd(Arr({Create("p1", "pin", "home", "a", "content", Content("https://example.com/p1", "Phone 1 pin"))}), "p-1")), "phone 1 queues a pin");
  const Json revoke = w.desktop.core->RevokeDevice(phone1.id());
  Expect(revoke, "the desktop makes the revocation");
  Expect(w.hub.Call("appendMember", {*revoke.Get("record")}), "journal the revocation");
  Expect(Catch(w.hub, w.desktop), "the desktop consumes it and rotates to epoch 2");
  Check(I(w.desktop.core->Status(), "epoch") == 2, "the desktop is on epoch 2");
  // the revoked phone can neither write nor read
  const Json envelope = phone1.core->OutboxNext(1).Get("envelopes")->items()[0];
  ExpectError(w.hub.Call("append", {envelope}), "DEVICE_REVOKED", "the revoked phone's append is refused");
  ExpectError(w.hub.Call("pull", {Json(phone1.id()), Json(0), Json(10)}), "DEVICE_REVOKED", "and so is its pull");
  const Json outcome = phone1.core->OutboxResult(S(envelope, "commandId"), w.hub.Call("append", {envelope}));
  Check(S(outcome, "action") == "stop", "the phone stops sending");
  // the desktop keeps working under epoch 2
  Expect(w.desktop.core->Command(Cmd(Arr({Create("d1", "pin", "home", "b", "content", Content("https://example.com/d1", "After the revocation"))}), "d-2")), "desktop edits under epoch 2");
  Sync(w.hub, w.desktop);
  // a new phone after the rotation starts from a snapshot of epoch 2 (the helper makes one when the Hub asks)
  Pair(w, phone2, "Phone 2");
  Sync(w.hub, phone2);
  Check(Hash(w.desktop) == Hash(phone2), "the new phone has the whole tree, including what was sealed before the rotation");
  Expect(phone2.core->Command(Cmd(Arr({Create("q1", "pin", "home", "c", "content", Content("https://example.com/q1", "From phone 2"))}), "q-1")), "phone 2 writes under epoch 2");
  Sync(w.hub, phone2); Sync(w.hub, w.desktop);
  Check(Hash(w.desktop) == Hash(phone2), "and the desktop sees it");
}

void RobustnessOfTheDeviceLayer() {
  g_scenario = "robustness of the device layer";
  World w; Found(w);
  // the founder's own commands stop being pending once the journal confirms them (no reopening needed)
  Expect(w.desktop.core->Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home"))}), "f-1")), "a founder command");
  Check(I(w.desktop.core->Status(), "pending") == 1, "pending until the journal confirms it");
  Sync(w.hub, w.desktop);
  Check(I(w.desktop.core->Status(), "pending") == 0 && I(w.desktop.core->Status(), "outbox") == 0, "confirmed: nothing pending on the founder");
  // a phone whose command is already inside a snapshot does not keep it pending after a bootstrap
  Device phone(&w.provider);
  Pair(w, phone, "Phone");
  Expect(phone.core->Command(Cmd(Arr({Create("p1", "pin", "home", "a", "content", Content("https://example.com/1", "One"))}), "p-1")), "the phone queues a pin");
  const Json env = phone.core->OutboxNext(1).Get("envelopes")->items()[0];
  const Json receipt = w.hub.Call("append", {env});
  Expect(phone.core->OutboxResult(S(env, "commandId"), receipt), "the phone takes the receipt");
  Check(I(phone.core->Status(), "pending") == 1, "the pin is still pending: its entry has not come back");
  Expect(Catch(w.hub, w.desktop), "the desktop applies the phone's pin");
  const Json snap = w.desktop.core->Snapshot();
  Expect(w.hub.Call("putSnapshot", {*snap.Get("snapshot")}), "a snapshot that already contains it");
  const Json boot = w.hub.Call("bootstrap", {Json(phone.id())});
  Expect(phone.core->Bootstrap(boot), "the phone bootstraps from it");
  Check(I(phone.core->Status(), "pending") == 0, "the covered command is no longer pending");
  Check(Hash(phone) == Hash(w.desktop), "and the phone shows the same tree");
  // an interrupted membership change can be resumed: the Kit code is not lost with a crash before it was shown
  Device second_desktop(&w.provider);
  (void)second_desktop;
  World v;
  const Json created = v.desktop.core->CreateVault();
  Expect(v.hub.Call("createVault", {*created.Get("record")}), "journal the founding record");
  Expect(Catch(v.hub, v.desktop), "consume it");
  const Json kit = v.desktop.core->CreateRecoveryKit();
  Expect(kit, "make a Kit");
  DeviceCore reopened(v.provider.table(), v.desktop.store.table());
  Expect(reopened.SetDeviceKey(v.desktop.core->key_handle(), v.desktop.core->public_key()), "the process restarted");
  const Json pending = reopened.PendingMembership();
  Check(!pending.Get("record")->is_null() && !pending.Get("kit")->is_null() && S(*pending.Get("kit"), "code") == S(kit, "code"), "the record and the Kit code are still there after the restart");
  ExpectError(reopened.CreateRecoveryKit(), "BUSY", "another membership change waits until this one is resolved");
  Expect(v.hub.Call("appendMember", {*pending.Get("record")}), "the record is resubmitted to the Hub");
  Json in = Json::MakeObject(); in.Set("entries", *v.hub.Call("pull", {Json(reopened.device_id()), Json(0), Json(10)}).Get("entries"));
  Expect(reopened.ApplyJournal(in), "and consumed");
  Check(reopened.PendingMembership().Get("record")->is_null() && !reopened.PendingMembership().Get("kit")->is_null(), "the journal delivered the record; the Kit stays until the person confirms");
  Expect(reopened.ConfirmKitSaved(), "the person saved the Kit");
  Check(reopened.PendingMembership().Get("kit")->is_null(), "and it is gone");
  // a refused approval is never served to the phone
  World x; Found(x);
  Device late(&x.provider);
  Json options = Json::MakeObject(); Json routes = Json::MakeArray(); Json b = Json::MakeObject(); b.Set("k", "bonjour"); routes.Push(b); options.Set("routes", routes); options.Set("now", 1000);
  const Json qr = x.desktop.core->PairingBegin(options);
  const Json req = late.core->PairingMakeRequest(S(qr, "url"), "Late", "ios");
  const Json pend = x.desktop.core->PairingRequest(*req.Get("request"), 2000);
  const Json decided = x.desktop.core->PairingDecide(S(pend, "pairingId"), true, 2100);
  Expect(decided, "the person approves");
  Check(S(x.desktop.core->PairingStatus(S(pend, "pairingId")), "state") == "pending", "the phone still reads pending: the Hub has not accepted the record");
  Expect(x.desktop.core->CancelMembership(), "the approval failed and is cancelled");
  Check(S(x.desktop.core->PairingStatus(S(pend, "pairingId")), "state") == "pending", "and the phone still reads pending");
  Expect(x.desktop.core->PairingDecide(S(pend, "pairingId"), true, 2100), "the person can approve again");
}

Json NestedFolders(int depth, bool cycle) {
  Json nodes = Json::MakeArray();
  auto node = [](const std::string& id, const char* type, const std::string& parent, const std::string& pos, const char* group_name, Json group) {
    Json n = Json::MakeObject();
    n.Set("id", id); n.Set("type", type); n.Set("parent", parent); n.Set("pos", pos); n.Set(group_name, std::move(group));
    return n;
  };
  nodes.Push(node("prof", "profile", "root", "i", "meta", Meta("P")));
  nodes.Push(node("home", "space", "prof", "i", "meta", Meta("S")));
  std::vector<std::string> ids;
  for (int i = 0; i < depth; ++i) {
    char name[16]; std::snprintf(name, sizeof name, "f%05d", i);
    ids.push_back(name);
  }
  std::sort(ids.begin(), ids.end());
  Json out = Json::MakeObject();
  std::map<std::string, Json> by_id;
  for (int i = 0; i < depth; ++i) by_id[ids[i]] = node(ids[i], "folder", i == 0 ? (cycle ? ids[depth - 1] : "home") : ids[i - 1], "i", "meta", Meta("F"));
  for (auto& kv : by_id) nodes.Push(kv.second);
  out.Set("v", 2); out.Set("nodes", std::move(nodes)); out.Set("collections", Json::MakeObject()); out.Set("tombstones", Json::MakeArray());
  return out;
}

// What the sixth review found: each is a state or a call the earlier tests did not reach.
void RoundSixCore() {
  g_scenario = "round six";
  // ops that no reducer would accept are not sealed and sent
  {
    World w; Found(w);
    Json bad = Create("c1", "folder", "root", "i", "meta", Meta("Folder"));
    // (a folder cannot sit under the root, but the field is what matters here: site data in an op)
    Json cookies = Op("node.create", {{"id", Json("c1")}, {"type", Json("pin")}, {"parent", Json("home")}, {"pos", Json("i")}, {"content", Content("https://example.com/", "T")}, {"cookies", Json("a=b")}});
    ExpectError(w.desktop.core->Command(Cmd(Arr({cookies}), "x-1")), "BAD_COMMAND", "an op with a field that is not syncable is refused locally");
    ExpectError(w.desktop.core->Command(Cmd(Arr({Op("site.storage", {{"origin", Json("https://example.com")}})}), "x-2")), "BAD_COMMAND", "so is an op of an unknown kind");
    Check(I(w.desktop.core->Status(), "outbox") == 0, "and nothing was queued");
    (void)bad;
  }
  // a device key must be a point on the curve and its handle must sign for it
  {
    OpenSslCrypto provider;
    MemoryStore store;
    DeviceCore core(provider.table(), store.table());
    Crypto c(provider.table());
    const KeyPair a = c.Generate(), b = c.Generate();
    Bytes off_curve(65, 0x11); off_curve[0] = 0x04;
    ExpectError(core.SetDeviceKey(a.handle, off_curve), "BAD_REQUEST", "a public key that is not a point is refused");
    ExpectError(core.SetDeviceKey(a.handle, b.public_key), "KEY_MISMATCH", "a handle that does not sign for the key is refused");
    Check(core.device_id().empty(), "nothing was stored by either");
    Expect(core.SetDeviceKey(a.handle, a.public_key), "the right pair works afterwards");
  }
  // creating the vault survives a crash before the Hub has the record
  {
    World w;
    const Json created = w.desktop.core->CreateVault();
    Expect(created, "create the vault");
    DeviceCore reopened(w.provider.table(), w.desktop.store.table());
    Expect(reopened.SetDeviceKey(w.desktop.core->key_handle(), w.desktop.core->public_key()), "restart before the Hub got the record");
    const Json pending = reopened.PendingMembership();
    Check(S(*pending.Get("record"), "type") == "vault.create", "the founding record is still pending");
    const Json again = reopened.CreateVault();
    Check(Ok(again) && again.Has("existing") && CanonicalJson(*again.Get("record")) == CanonicalJson(*created.Get("record")), "creating again returns the same record");
    Expect(w.hub.Call("createVault", {*again.Get("record")}), "the Hub takes it");
    Json in = Json::MakeObject(); in.Set("entries", *w.hub.Call("pull", {Json(reopened.device_id()), Json(0), Json(10)}).Get("entries"));
    Expect(reopened.ApplyJournal(in), "the journal delivers it");
    Check(reopened.PendingMembership().Get("record")->is_null(), "nothing is pending any more");
    ExpectError(reopened.CreateVault(), "BAD_REQUEST", "and a second vault is refused");
  }
  // a checkpoint is signed only where this device's own membership is in the chain it was applied to
  {
    World w; Found(w);
    const Json early = w.desktop.core->Snapshot();
    Expect(w.hub.Call("putSnapshot", {*early.Get("snapshot")}), "a snapshot before the phone exists");
    Device phone(&w.provider);
    Pair(w, phone, "Phone", false);
    Check(S(phone.core->Status(), "role") == "member", "the phone is a member");
    ExpectError(phone.core->Snapshot(), "NOT_READY", "but its installed state predates its own enrolment: no checkpoint yet");
    Check(Ok(phone.core->ExportBackup()), "the backup bundle it holds is still the snapshot it installed, not one that replaced it");
    Expect(Catch(w.hub, phone), "the phone applies the journal");
    Expect(phone.core->Snapshot(), "now it can checkpoint");
  }
  // an approval is not signed after the code expired, and one the phone has not read survives a restart
  {
    World w; Found(w);
    Device late(&w.provider);
    Json options = Json::MakeObject(); Json routes = Json::MakeArray(); Json b = Json::MakeObject(); b.Set("k", "bonjour"); routes.Push(b); options.Set("routes", routes); options.Set("now", 1000);
    const Json qr = w.desktop.core->PairingBegin(options);
    const Json req = late.core->PairingMakeRequest(S(qr, "url"), "Late", "ios");
    const Json pend = w.desktop.core->PairingRequest(*req.Get("request"), 2000);
    ExpectError(w.desktop.core->PairingDecide(S(pend, "pairingId"), true, 1000 + kPairTtlMs + 1), "UNAUTHORIZED", "an approval after the deadline is refused");
    Expect(late.core->PairingAccept(*pend.Get("response")), "the phone reads pending");
    Check(late.core->PairingIdInProgress() == S(pend, "pairingId"), "and keeps the pairing id it was given");
    const Json decided = w.desktop.core->PairingDecide(S(pend, "pairingId"), true, 2100);
    Expect(decided, "approved in time");
    Expect(w.hub.Call("appendMember", {*decided.Get("record")}), "the Hub journals it");
    // the desktop restarts before it published the approval
    DeviceCore reopened(w.provider.table(), w.desktop.store.table());
    Expect(reopened.SetDeviceKey(w.desktop.core->key_handle(), w.desktop.core->public_key()), "restart");
    const Json waiting = reopened.PendingMembership();
    Check(S(waiting, "pairingId") == S(pend, "pairingId") && !waiting.Get("record")->is_null(), "the approval waiting on the record is known after the restart");
    Check(S(reopened.PairingStatus(S(pend, "pairingId")), "state") == "pending", "the phone still reads pending until the record is journaled");
    Check(reopened.PairingPublishJournaled().Get("published")->items().empty(), "nothing is published before the journal delivered the record");
    Json in = Json::MakeObject(); in.Set("entries", *w.hub.Call("pull", {Json(reopened.device_id()), Json(0), Json(10)}).Get("entries"));
    Expect(reopened.ApplyJournal(in), "the desktop consumes the journal");
    Check(reopened.PairingPublishJournaled().Get("published")->items().size() == 1, "now the approval is published");
    DeviceCore again(w.provider.table(), w.desktop.store.table());
    Expect(again.SetDeviceKey(w.desktop.core->key_handle(), w.desktop.core->public_key()), "another restart");
    Check(S(again.PairingStatus(S(pend, "pairingId")), "state") == "approved", "the approval is still there for the phone");
    Expect(late.core->PairingAccept(*again.PairingStatus(S(pend, "pairingId")).Get("response")), "and the phone installs it");
    // a restart of the phone before its bootstrap keeps the need
    Check(late.core->Status().Get("needsBootstrap")->as_bool(), "the phone knows its bootstrap is still to do");
    DeviceCore phone_again(w.provider.table(), late.store.table());
    Expect(phone_again.SetDeviceKey(late.core->key_handle(), late.core->public_key()), "the phone restarts");
    Check(phone_again.Status().Get("needsBootstrap")->as_bool(), "and still knows it");
    Expect(phone_again.Bootstrap(w.hub.Call("bootstrap", {Json(late.id())})), "the bootstrap");
    Check(!phone_again.Status().Get("needsBootstrap")->as_bool(), "done");
  }
  // a refused pull that says the device was revoked is kept, with or without a command to attach it to
  {
    World w; Found(w);
    Device phone(&w.provider);
    Pair(w, phone, "Phone");
    Json receipt = Json::MakeObject(); receipt.Set("ok", false); receipt.Set("error", "DEVICE_REVOKED");
    const Json result = phone.core->OutboxResult("", receipt);
    Check(S(result, "action") == "stop" && S(phone.core->Status(), "role") == "revoked", "the role is revoked");
    DeviceCore again(w.provider.table(), phone.store.table());
    Expect(again.SetDeviceKey(phone.core->key_handle(), phone.core->public_key()), "restart");
    Check(S(again.Status(), "role") == "revoked", "and stays revoked");
  }
  // the tree can be as deep as it likes, but it cannot loop
  {
    OpenSslCrypto provider;
    Check(LoadState(NestedFolders(1500, false), 1).nodes.size() == 1502, "a folder tree 1500 deep loads");
    bool refused = false;
    try { LoadState(NestedFolders(40, true), 1); } catch (const ProtocolError&) { refused = true; }
    Check(refused, "a loop of folders is refused");
  }
  // a state is valid up to the budget plus the normalization slack
  {
    Json nodes = Json::MakeArray();
    auto pin = [](const std::string& id, size_t bytes) {
      Json n = Json::MakeObject();
      n.Set("id", id); n.Set("type", "pin"); n.Set("parent", "home"); n.Set("pos", "i");
      Json c = Json::MakeObject(); c.Set("url", "https://example.com/" + std::string(bytes, 'a')); c.Set("title", "T");
      n.Set("content", std::move(c));
      return n;
    };
    Json prof = Json::MakeObject(); prof.Set("id", "prof"); prof.Set("type", "profile"); prof.Set("parent", "root"); prof.Set("pos", "i"); prof.Set("meta", Meta("P"));
    Json home = Json::MakeObject(); home.Set("id", "home"); home.Set("type", "space"); home.Set("parent", "prof"); home.Set("pos", "i"); home.Set("meta", Meta("S"));
    nodes.Push(prof); nodes.Push(home);
    int64_t total = 0;
    int i = 0;
    while (total < kStateBudget + kStateSlack / 2) { char id[16]; std::snprintf(id, sizeof id, "p%06d", i++); nodes.Push(pin(id, 8000)); total += 8000 + 20 + 7 + 3 + 1 + 64 + 40; }
    Json state = Json::MakeObject();
    state.Set("v", 2); state.Set("nodes", nodes); state.Set("collections", Json::MakeObject()); state.Set("tombstones", Json::MakeArray());
    Check(LoadState(state, 1).nodes.size() > 2000, "a state a little over the budget (what normalization can leave) loads");
    while (total < kStateBudget + kStateSlack + 100000) { char id[16]; std::snprintf(id, sizeof id, "p%06d", i++); nodes.Push(pin(id, 8000)); total += 8000 + 20 + 7 + 3 + 1 + 64 + 40; }
    state.Set("nodes", nodes);
    bool refused = false;
    try { LoadState(state, 1); } catch (const ProtocolError&) { refused = true; }
    Check(refused, "one well past the slack does not");
  }
}

void BigJournalPagesByBytes() {
  g_scenario = "pages bounded by bytes";
  World w; Found(w);
  Device phone(&w.provider);
  Pair(w, phone, "Phone");
  Expect(w.desktop.core->Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal"))}), "d-0")), "a first command");
  const std::string filler(640, 'x');
  for (int n = 1; n <= 12; ++n) {  // about 120 KiB each: more than one 1 MiB page in all
    Json ops = Json::MakeArray();
    for (int i = 0; i < 170; ++i) {
      Json put = Json::MakeObject();
      put.Set("op", "collection.put"); put.Set("collection", "history"); put.Set("key", "k" + std::to_string(n) + "-" + std::to_string(i)); put.Set("value", filler);
      ops.Push(std::move(put));
    }
    Expect(w.desktop.core->Command(Cmd(ops, ("big-" + std::to_string(n)).c_str())), "a big command");
  }
  Sync(w.hub, w.desktop);
  const Json first = w.hub.Call("pull", {Json(phone.id()), Json(0), Json(1000)});
  Check(Ok(first) && first.Get("entries")->items().size() < static_cast<size_t>(I(first, "head")) && first.Get("entries")->items().size() >= 4, "a page is cut by bytes: " + std::to_string(first.Get("entries")->items().size()) + " of " + std::to_string(I(first, "head")));
  Expect(Catch(w.hub, phone), "the phone pulls to the head");
  Check(I(phone.core->Status(), "cursor") == I(first, "head"), "and reached it");
  Check(Hash(w.desktop) == Hash(phone), "with the same state");
}

void RestoreFromKit() {
  g_scenario = "restore from the Recovery Kit";
  World w; Found(w);
  Device phone(&w.provider);
  Pair(w, phone, "Phone");
  Expect(w.desktop.core->Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home")),
                                          Create("p1", "pin", "home", "a", "content", Content("https://example.com/", "Saved"))}), "d-1")), "desktop command");
  Sync(w.hub, w.desktop); Sync(w.hub, phone);
  const Json snap = w.desktop.core->Snapshot();
  Expect(snap, "the desktop checkpoints");
  Expect(w.hub.Call("putSnapshot", {*snap.Get("snapshot")}), "the Hub takes the checkpoint");
  const Json backup = w.desktop.core->ExportBackup();
  Expect(backup, "the desktop exports its backup bundle");
  const std::string expected = Hash(w.desktop, false);
  // every device is lost: a new machine, a new Hub, the Kit and the bundle
  Device fresh(&w.provider);
  HubHost fresh_hub(&w.provider);
  const Json restored = fresh.core->RestoreWithKit(w.kit_code, *backup.Get("backup"));
  Expect(restored, "restore with the Kit");
  Expect(fresh_hub.Call("seed", {*restored.Get("seed")}), "seed the new Hub from the checkpoint");
  Expect(fresh_hub.Call("appendMember", {*restored.Get("record")}), "the Kit key adds the new device");
  Expect(Catch(fresh_hub, fresh), "the new device consumes its record");
  Check(Hash(fresh, false) == expected, "the new device holds the saved state");
  Check(S(fresh.core->Status(), "role") == "member", "and is a member");
  // the file form of the Kit works too, and a wrong Kit is refused
  Device again(&w.provider);
  HubHost again_hub(&w.provider);
  const Json from_file = again.core->RestoreWithKit(CanonicalJson(w.kit_file), *backup.Get("backup"));
  Expect(from_file, "restore with the Kit file");
  Device wrong(&w.provider);
  ExpectError(wrong.core->RestoreWithKit("CRKIT2-0000-0000-0000", *backup.Get("backup")), "BAD_REQUEST", "a malformed Kit is refused");
  // the restored device can write
  Expect(fresh.core->Command(Cmd(Arr({Create("p2", "pin", "home", "b", "content", Content("https://example.com/2", "After the restore"))}), "r-1")), "write after the restore");
  Sync(fresh_hub, fresh);
  Check(I(fresh.core->Status(), "outbox") == 0, "and it reached the new Hub");
}

}  // namespace

// A pin's snooze (SPEC 6.1) is accepted in content: an integer of milliseconds, after 1970 and before 2100; nothing else is.
void SnoozeInContent() {
  g_scenario = "snooze-in-content";
  auto op = [](Json snooze) {
    Json content = Json::MakeObject(); content.Set("url", "https://a.example/"); content.Set("title", "A"); content.Set("snooze", std::move(snooze));
    Json o = Json::MakeObject(); o.Set("op", "node.setContent"); o.Set("id", "pin-a"); o.Set("content", std::move(content));
    return o;
  };
  Check(CheckOpShape(op(Json(int64_t{1795600000000}))) == nullptr, "a snoozed pin's content is valid");
  Check(CheckOpShape(op(Json(int64_t{4102444799999}))) == nullptr, "a snooze just before 2100 is valid");
  Check(CheckOpShape(op(Json(int64_t{4102444800000}))) != nullptr, "a snooze in 2100 is not");
  Check(CheckOpShape(op(Json(int64_t{0}))) != nullptr, "a snooze of zero is not (a pin wakes by leaving it out)");
  Check(CheckOpShape(op(Json("1795600000000"))) != nullptr, "a snooze as a string is not");
}

// A device's label (the `devices` collection, SPEC 6.10) is not a node: when one arrives through the journal the answer says so, so that a host that shows the label can look again.
void DeviceLabelsAreTold() {
  g_scenario = "device labels are told";
  World w; Found(w);
  Device phone(&w.provider);
  Pair(w, phone, "Phone");
  const auto label = [&](const char* name, const char* id) {
    Json value = Json::MakeObject(); value.Set("name", name); value.Set("platform", "ios");
    return Cmd(Arr({Op("collection.put", {{"collection", Json("devices")}, {"key", Json(phone.id())}, {"value", value}})}), id);
  };
  const auto told = [&](const Json& command) {
    Expect(phone.core->Command(command), "the phone writes");
    Sync(w.hub, phone);
    const Json caught = Catch(w.hub, w.desktop);
    Expect(caught, "the desktop catches up");
    const Json* devices = caught.Get("devices");
    return std::make_pair(devices && devices->is_bool() && devices->as_bool(), caught.Get("changed")->items().size());
  };
  const auto first = told(label("Pocket", "l-1"));
  Check(first.first && first.second == 0, "a new label is told, and no node changed");
  const auto same = told(label("Pocket", "l-2"));
  Check(!same.first, "the same label again is not");
  const auto renamed = told(label("Pocket two", "l-3"));
  Check(renamed.first && renamed.second == 0, "a renamed one is");
  const auto node = told(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal"))}), "n-1"));
  Check(!node.first && node.second == 1, "a node is told as a node, and is no label");
}

// A device claiming a Today tab that was shared (SPEC 6.10: a node.move with `hold`, to the place it already has) changes no parent, position, type or content: only `held`. The answer still
// tells the node, so that a host that lists each device's open tabs looks again (the sidebar's "On your other computers").
void HeldAloneIsTold() {
  g_scenario = "held alone is told";
  World w; Found(w);
  Device phone(&w.provider);
  Pair(w, phone, "Phone");
  Expect(w.desktop.core->Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home")),
                                          Create("t", "tab", "today:home", "a", "content", Content("https://example.com/shared", "Shared"))}), "d-1")), "the desktop shares a Today tab");
  Sync(w.hub, w.desktop);
  Expect(Catch(w.hub, phone), "the phone catches up");
  const auto claim = [&](int64_t at, const char* id) {
    Json c = Cmd(Arr({Op("node.move", {{"id", Json("t")}, {"parent", Json("today:home")}, {"pos", Json("a")}, {"hold", Json(true)}})}), id);
    c.Set("at", at);
    return c;
  };
  const auto changed_by = [&](const Json& command) {
    Expect(phone.core->Command(command), "the phone claims the tab");
    Sync(w.hub, phone);
    const Json caught = Catch(w.hub, w.desktop);
    Expect(caught, "the desktop catches up");
    std::vector<std::string> ids;
    for (const Json& item : caught.Get("changed")->items()) ids.push_back(item.as_string());
    return ids;
  };
  const std::vector<std::string> first = changed_by(claim(1'800'000'000'000, "c-1"));
  Check(first == std::vector<std::string>{"t"}, "claimed at the same place: the tab is told, though only its holder changed");
  const std::vector<std::string> later = changed_by(claim(1'800'000'060'000, "c-2"));
  Check(later == std::vector<std::string>{"t"}, "the same holder at a later time: told (the age the sidebar shows changed)");
  const std::vector<std::string> same = changed_by(claim(1'800'000'060'000, "c-3"));
  Check(same.empty(), "the same holder at the same time: nothing changed, nothing told");
}

// What the confirmed state shows of removals (removals.h: RemovalEvidence): a node in the Trash, a purged id, and a tab another device closed (which leaves no trace in the tree: the core notes it
// as it applies the journal, and keeps the id across a restart). The view with this device's own waiting commands is not that evidence.
void RemovalsAreNoted() {
  g_scenario = "removals are noted";
  World w; Found(w);
  Device phone(&w.provider);
  Pair(w, phone, "Phone");
  const auto has = [](const Json& list, const char* id) {
    for (const Json& item : list.items()) if (item.is_string() && item.as_string() == id) return true;
    return false;
  };
  Expect(w.desktop.core->Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home")),
                                          Create("p1", "pin", "home", "a", "content", Content("https://example.com/1", "One")), Create("p2", "pin", "home", "b", "content", Content("https://example.com/2", "Two")),
                                          Create("p3", "pin", "home", "c", "content", Content("https://example.com/3", "Three"))}), "d-1")), "the desktop builds a tree");
  Sync(w.hub, w.desktop);
  Expect(Catch(w.hub, phone), "the phone catches up");
  // The phone opens a tab and closes it (tab.close: the tab is gone, with no tombstone); it trashes a pin; the desktop purges another.
  Json made = Op("node.create", {{"id", Json("t1")}, {"type", Json("tab")}, {"parent", Json("today:home")}, {"pos", Json("a")}, {"content", Content("https://example.com/t", "Tab")}, {"hold", Json(true)}});
  Expect(phone.core->Command(Cmd(Arr({made}), "t-1")), "the phone opens a tab");
  Expect(phone.core->Command(Cmd(Arr({Op("tab.close", {{"id", Json("t1")}}), Op("node.trash", {{"id", Json("p1")}})}), "t-2")), "the phone closes it and trashes p1");
  Sync(w.hub, phone);
  Expect(Catch(w.hub, w.desktop), "the desktop catches up");
  Expect(w.desktop.core->Command(Cmd(Arr({Op("node.trash", {{"id", Json("p2")}})}), "d-2")), "the desktop trashes p2, which is still waiting to be sent");
  const Json evidence = w.desktop.core->RemovalEvidenceJson();
  Check(has(*evidence.Get("closed"), "t1") && !has(*evidence.Get("closed"), "p1"), "the closed tab is noted, the trashed pin is not (it is in the tree)");
  const RemovalEvidence theirs = RemovalEvidenceOf([&] { Json tree = Json::MakeObject(); tree.Set("evidence", evidence); return tree; }());
  Check(theirs.closed.count("t1") && theirs.closed.at("t1") == phone.core->device_id() && theirs.device == w.desktop.core->device_id() && theirs.others == std::set<std::string>{phone.core->device_id()}, "and whose it was, and who is in the vault");
  Check(theirs.Unpinned("t1") && theirs.ClosedElsewhere("t1") && !theirs.Unpinned("p2") && theirs.Unpinned("x", phone.core->device_id()) && !theirs.Unpinned("x", w.desktop.core->device_id()), "another computer's own tab says that the pin is gone, this one's does not");
  Check(!theirs.LeftBehind("") && !theirs.LeftBehind(phone.core->device_id()) && !theirs.LeftBehind(w.desktop.core->device_id()) && theirs.LeftBehind("some-other-device"), "a row of a computer that is not in the vault is left behind");
  Check(has(*evidence.Get("hidden"), "p1") && !has(*evidence.Get("hidden"), "p2"), "the confirmed Trash has p1, and not p2, which only this computer's waiting command trashed");
  Sync(w.hub, w.desktop);
  Expect(w.desktop.core->Command(Cmd(Arr({Op("node.purge", {{"id", Json("p1")}})}), "d-3")), "the desktop purges p1");
  Sync(w.hub, w.desktop);
  Check(has(*w.desktop.core->RemovalEvidenceJson().Get("purged"), "p1") && has(*w.desktop.core->RemovalEvidenceJson().Get("hidden"), "p2"), "a purged id is evidence, and p2 is in the confirmed Trash now");
  // A restart keeps what was noted; the noted ids are local, not part of the state: the same state hash as the phone's.
  DeviceCore reopened(w.provider.table(), w.desktop.store.table());
  Expect(reopened.SetDeviceKey(w.desktop.core->key_handle(), w.desktop.core->public_key()), "the key comes back");
  Check(has(*reopened.RemovalEvidenceJson().Get("closed"), "t1") && *reopened.RemovalEvidenceJson().Get("closedBy") == *w.desktop.core->RemovalEvidenceJson().Get("closedBy"), "the closed tab is still noted after a restart, with whose it was");
  // This computer's own row that ended, and rows that were forgotten.
  const auto open = [](const char* id) { return Op("node.create", {{"id", Json(id)}, {"type", Json("tab")}, {"parent", Json("today:home")}, {"pos", Json("a")}, {"content", Content("https://example.com/own", "Own")}, {"hold", Json(true)}}); };
  Expect(w.desktop.core->Command(Cmd(Arr({open("own")}), "d-4")), "the desktop opens a tab");
  Expect(w.desktop.core->Command(Cmd(Arr({Op("tab.close", {{"id", Json("own")}})}), "d-5")), "and closes it");
  Expect(phone.core->Command(Cmd(Arr({open("shared")}), "t-2a")), "the phone opens a tab");
  Sync(w.hub, w.desktop);
  Sync(w.hub, phone);
  Expect(Catch(w.hub, w.desktop), "the desktop catches up");
  Expect(w.desktop.core->Command(Cmd(Arr({Op("tab.forget", {{"device", Json(phone.core->device_id())}})}), "d-6")), "the desktop forgets the phone's tabs");
  Sync(w.hub, w.desktop);
  const RemovalEvidence ended = RemovalEvidenceOf([&] { Json tree = Json::MakeObject(); tree.Set("evidence", w.desktop.core->RemovalEvidenceJson()); return tree; }());
  Check(ended.closed.count("own") && ended.closed.count("shared"), "both are noted");
  Check(!ended.Unpinned("own") && !ended.ClosedElsewhere("own") && !ended.Unpinned("shared") && ended.Unpinned("t1"), "a row of this computer's own that ended, or one that was forgotten, says nothing of a pin");
  Expect(Catch(w.hub, phone), "the phone catches up");
  Check(Hash(phone) == Hash(w.desktop), "nothing of it is in the replicated state");
  // Only the newest kRemovedNoted are kept.
  Json ops = Json::MakeArray();
  for (size_t i = 0; i < 40; ++i) ops.Push(Op("node.create", {{"id", Json("c" + std::to_string(i))}, {"type", Json("tab")}, {"parent", Json("today:home")}, {"pos", Json("a" + std::to_string(i % 10) + "z")}, {"content", Content("https://example.com/c", "C")}, {"hold", Json(true)}}));
  Expect(phone.core->Command(Cmd(ops, "t-3")), "the phone opens forty tabs");
  Json closes = Json::MakeArray();
  for (size_t i = 0; i < 40; ++i) closes.Push(Op("tab.close", {{"id", Json("c" + std::to_string(i))}}));
  Expect(phone.core->Command(Cmd(closes, "t-4")), "and closes them");
  Sync(w.hub, phone);
  Expect(Catch(w.hub, w.desktop), "the desktop catches up");
  const Json closed = *w.desktop.core->RemovalEvidenceJson().Get("closed");
  Check(closed.items().size() == 43 && has(closed, "c39") && has(closed, "t1"), "all of them are noted, the oldest first (the limit is " + std::to_string(kRemovedNoted) + ")");
  // An id that is made again is no longer one that was closed (a pin pinned again under the id of its closed tab); this computer's own closes are noted the same way and leave the same way.
  Expect(phone.core->Command(Cmd(Arr({Create("t1", "pin", "home", "d", "content", Content("https://example.com/again", "Again"))}), "t-5")), "the phone makes t1 again, as a pin");
  Sync(w.hub, phone);
  Expect(Catch(w.hub, w.desktop), "the desktop catches up");
  Check(!has(*w.desktop.core->RemovalEvidenceJson().Get("closed"), "t1") && has(*w.desktop.core->RemovalEvidenceJson().Get("closed"), "c39"), "t1 has left the list, the others have not");
}

// The evidence is read in one pass over the tree: a chain of 2000 folders, one in the other, does not take the square of that.
void EvidenceOfALongChain() {
  g_scenario = "evidence of a long chain";
  World w; Found(w);
  Expect(w.desktop.core->Command(Cmd(Arr({Create("prof", "profile", "root", "i", "meta", Meta("Personal")), Create("home", "space", "prof", "i", "meta", Meta("Home"))}), "d-0")), "a Space");
  std::string parent = "home";
  for (int block = 0; block < 8; ++block) {
    Json ops = Json::MakeArray();
    for (int i = 0; i < 250; ++i) {
      const std::string id = "f" + std::to_string(block * 250 + i);
      ops.Push(Create(id.c_str(), "folder", parent.c_str(), "i", "meta", Meta("F")));
      parent = id;
    }
    Expect(w.desktop.core->Command(Cmd(ops, ("d-" + std::to_string(block + 1)).c_str())), "a block of folders");
  }
  Expect(w.desktop.core->Command(Cmd(Arr({Op("node.trash", {{"id", Json("f0")}})}), "d-trash")), "the chain goes to the Trash");
  Sync(w.hub, w.desktop);
  const auto began = std::chrono::steady_clock::now();
  const Json evidence = w.desktop.core->RemovalEvidenceJson();
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
  std::fprintf(stderr, "(evidence of 2000 folders in a chain: %.3f s)\n", seconds);
  Check(evidence.Get("hidden")->items().size() == 2000 && seconds < 0.5, "all 2000 are in the Trash, found in " + std::to_string(seconds) + " s");
}

int main() {
  try {
    RemovalsAreNoted();
    EvidenceOfALongChain();
    HeldAloneIsTold();
    DeviceLabelsAreTold();
    Pairing();
    OfflineQueueAndConvergence();
    PersistenceAndFailures();
    Revocation();
    RobustnessOfTheDeviceLayer();
    BigJournalPagesByBytes();
    RestoreFromKit();
    RoundSixCore();
    SnoozeInContent();
  } catch (const ProtocolError& e) {
    ++g_failures; std::fprintf(stderr, "FAIL [%s] unexpected ProtocolError %s: %s\n", g_scenario.c_str(), e.code().c_str(), e.what());
  } catch (const std::exception& e) {
    ++g_failures; std::fprintf(stderr, "FAIL [%s] unexpected exception: %s\n", g_scenario.c_str(), e.what());
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
