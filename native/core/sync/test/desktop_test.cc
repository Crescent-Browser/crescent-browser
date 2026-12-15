// Copyright 2026 Crescent Authors. MIT License.
// DesktopHub: founding and reopening a vault, a key the stores were not made with, a founding a crash interrupted, the actions the person's surfaces use, and a fake
// phone pairing and syncing through Handle (no sockets: the host's listener is tested apart), then revoked.
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "native/core/sync/bytes.h"
#include "native/core/sync/desktop.h"
#include "native/core/sync/envelope.h"
#include "native/core/sync/hub_client.h"
#include "native/core/sync/model.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/store.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;

namespace {
int g_failures = 0, g_checks = 0;
std::string g_scenario;
void Check(bool ok, const std::string& what) { ++g_checks; if (!ok) { ++g_failures; std::fprintf(stderr, "FAIL [%s] %s\n", g_scenario.c_str(), what.c_str()); } }
std::string S(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_string() ? v->as_string() : std::string(); }
bool Ok(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
int64_t I(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_int() ? v->as_int() : -1; }
int64_t Status(const Json& call) { const Json* v = call.Get("status"); return v && v->is_int() ? v->as_int() : -1; }
void Expect(const Json& r, const std::string& what) { Check(Ok(r), what + ": " + CanonicalJson(r)); }

int64_t g_now = 1'800'000'000'000;  // a clock the tests move; it also ticks, so no two requests carry the same instant
int64_t Now() { return ++g_now; }

Json Obj(std::initializer_list<std::pair<const char*, Json>> fields) { Json o = Json::MakeObject(); for (const auto& f : fields) o.Set(f.first, f.second); return o; }
Json Arr(std::initializer_list<Json> items) { Json a = Json::MakeArray(); for (const Json& i : items) a.Push(i); return a; }
Json Create(const char* id, const char* type, const char* parent, const char* pos, const char* field, Json group) {
  return Obj({{"op", Json("node.create")}, {"id", Json(id)}, {"type", Json(type)}, {"parent", Json(parent)}, {"pos", Json(pos)}, {field, std::move(group)}});
}
Json Command(const char* id, Json ops) { return Obj({{"id", Json(id)}, {"actor", Obj({{"type", Json("user")}})}, {"ops", std::move(ops)}}); }
Json Content(const char* url, const char* title) { return Obj({{"url", Json(url)}, {"title", Json(title)}}); }
Json Named(const char* name) { return Obj({{"name", Json(name)}}); }

Bytes Scalar(uint8_t fill) { return Bytes(32, fill); }  // any non-zero scalar below the curve order

// What a host keeps between runs: the two stores, and the device's scalar.
struct Persisted {
  MemoryStore device, hub, other_hub;  // other_hub: what a host has if hub.sqlite was lost and a new one made
  Bytes scalar = Scalar(0x42);
};

struct Host {
  OpenSslCrypto* provider;
  Persisted* state;
  std::vector<Json> prompts;
  std::vector<std::string> log;
  std::unique_ptr<DesktopHub> hub;
  Host(OpenSslCrypto* p, Persisted* s, bool replaced_hub = false, BlobStore* files = nullptr) : provider(p), state(s) {
    DesktopHub::Config config;
    config.crypto = p->table();
    config.device_store = s->device.table();
    config.hub_store = replaced_hub ? s->other_hub.table() : s->hub.table();
    config.blobs = files;
    config.now = Now;
    config.events.pairing_request = [this](const Json& info) { prompts.push_back(info); };
    config.events.log = [this](const std::string& line) { log.push_back(line); };
    hub = std::make_unique<DesktopHub>(std::move(config));
  }
  Json Call(const char* action, Json args = Json::MakeObject()) { return hub->Call(action, args); }
};

HttpResponse Down() { HttpResponse r; r.status = 0; return r; }

struct Phone {
  OpenSslCrypto* provider;
  Crypto crypto;
  MemoryStore store;
  std::unique_ptr<DeviceCore> core;
  std::unique_ptr<HubClient> client;
  KeyPair key;  // the device key, for requests and entries a test makes by hand
  Phone(OpenSslCrypto* p, Host* desktop) : provider(p), crypto(p->table()) {
    core = std::make_unique<DeviceCore>(p->table(), store.table());
    key = crypto.Generate();
    const KeyPair& k = key;
    core->SetDeviceKey(k.handle, k.public_key);
    Connect(desktop);
  }
  // The phone's transport is a function call into the desktop's Handle: the same bytes as over a socket, without one.
  void Connect(Host* desktop) {
    client = std::make_unique<HubClient>(&crypto, core.get(), [desktop](const HttpRequest& r) {
      if (!desktop) return Down();
      HttpRequest received = r;  // a listener hands the handler header names in lower case (hub_server.h)
      received.headers.clear();
      for (const auto& h : r.headers) {
        std::string name = h.first;
        for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        received.headers[name] = h.second;
      }
      return desktop->hub->Handle(received, false);
    }, Now);
  }
};

void Pair(Host& desktop, Phone& phone, const char* name) {
  const Json code = desktop.Call("pairingCode", Obj({{"routes", Arr({Obj({{"k", Json("ip")}, {"host", Json("127.0.0.1")}, {"port", Json(1)}})})}}));
  Expect(code, "a pairing code");
  desktop.prompts.clear();
  const Json started = phone.client->PairStart(S(code, "url"), name, "ios");
  Expect(started, "the phone sends its request");
  Check(S(started, "state") == "pending", "pending");
  Check(desktop.prompts.size() == 1 && S(desktop.prompts[0], "checkNumber") == S(started, "checkNumber"), "the desktop's prompt shows the check number the phone shows");
  Expect(desktop.Call("approve", Obj({{"pairingId", Json(S(desktop.prompts[0], "pairingId"))}})), "the person approves");
  const Json done = phone.client->PairPoll();
  Expect(done, "the phone sees the approval");
  Check(S(phone.core->Status(), "role") == "member", "the phone is a member");
}

void FoundAndReopen() {
  g_scenario = "found and reopen";
  OpenSslCrypto provider;
  Persisted state;
  std::string vault, device, kit;
  {
    Host h(&provider, &state);
    Check(!h.hub->opened(), "not open before Open");
    const Json before = h.Call("status");
    Check(!Ok(before) && S(before, "error") == "NOT_READY", "an action before Open is refused");
    HttpRequest hello; hello.method = "GET"; hello.target = "/v2/hello";
    Check(h.hub->Handle(hello, false).status == 503, "a request before Open is answered 503");

    const Json opened = h.hub->Open(state.scalar);
    Expect(opened, "a new vault is founded");
    Check(S(opened, "state") == "founded" && !S(opened, "kit").empty(), "founded, with a Recovery Kit to show once");
    Check(opened.Get("recoveryKitSaved") && !opened.Get("recoveryKitSaved")->as_bool(), "first start reports that the Kit is not yet saved");
    kit = S(opened, "kit");
    Check(h.hub->opened(), "open");
    Check(S(h.hub->Open(state.scalar), "error") == "ALREADY_OPEN", "Open twice is refused");
    const Json status = h.Call("status");
    Expect(status, "status");
    vault = S(status, "vault");
    device = S(status, "device");
    Check(!vault.empty() && !device.empty(), "a vault and a device id");
    const auto& members = status.Get("members")->items();
    Check(members.size() == 2 && S(members[0], "role") == "founder" && S(members[1], "role") == "recovery", "the members are the desktop (founder) and the Recovery Kit's key: " + CanonicalJson(*status.Get("members")));
    Check(status.Get("pendingMembership")->Get("kit") && status.Get("pendingMembership")->Get("kit")->is_object(), "the Kit is still pending until the person confirms it saved it");
    hello.target = "/v2/hello";
    const HttpResponse answered = h.hub->Handle(hello, false);
    Check(answered.status == 200 && answered.body.find("Crescent Browser") != std::string::npos, "hello after Open names the software");
    Expect(h.Call("confirmKit"), "the person saved the Kit");
    const Json after = h.Call("status");
    Check(!after.Get("pendingMembership")->Get("kit") || !after.Get("pendingMembership")->Get("kit")->is_object(), "and it is no longer pending");
  }
  {
    Host h(&provider, &state);
    const Json opened = h.hub->Open(state.scalar);
    Expect(opened, "the same stores and key reopen");
    Check(S(opened, "state") == "opened" && S(opened, "kit").empty(), "opened, not founded, and no Kit again once it was confirmed");
    Check(opened.Get("recoveryKitSaved") && opened.Get("recoveryKitSaved")->as_bool(), "restart reports that the confirmed Kit was saved");
    const Json status = h.Call("status");
    Check(S(status, "vault") == vault && S(status, "device") == device, "the same vault and the same device");
  }
  g_scenario = "a key the stores were not made with";
  {
    Host h(&provider, &state);
    const Json wrong = h.hub->Open(Scalar(0x77));
    Check(!Ok(wrong) && S(wrong, "error") == "KEY_MISMATCH" && !h.hub->opened(), "another key is refused, not adopted: " + CanonicalJson(wrong));
    Check(S(h.Call("status"), "error") == "NOT_READY", "and nothing works");
    Expect(h.hub->Open(state.scalar), "the right key still opens afterwards");
  }
  {
    Host h(&provider, &state);
    Check(S(h.hub->Open(Bytes(31, 1)), "error") == "BAD_KEY", "a scalar of 31 bytes");
    const Json zero = h.hub->Open(Bytes(32, 0));
    Check(S(zero, "error") == "BAD_KEY", "a zero scalar: " + CanonicalJson(zero));
    const Json high = h.hub->Open(Bytes(32, 0xff));
    Check(S(high, "error") == "BAD_KEY", "a scalar above the curve order: " + CanonicalJson(high));
    Check(S(h.hub->Open(Bytes()), "error") == "BAD_KEY" && !h.hub->opened(), "no scalar");
  }
  {
    DesktopHub::Config none;
    DesktopHub bad(std::move(none));
    Check(S(bad.Open(Scalar(1)), "error") == "BAD_CONFIG", "a missing crypto table or store is a refusal");
  }
}

void FoundingInterruptedByACrash() {
  g_scenario = "founding interrupted";
  OpenSslCrypto provider;
  Persisted state;
  {
    Host h(&provider, &state);
    state.hub.FailAfter(0);  // the Hub's store refuses the founding record
    const Json opened = h.hub->Open(state.scalar);
    Check(!Ok(opened) && !h.hub->opened(), "a founding the Hub's store refuses is a failure: " + CanonicalJson(opened));
    state.hub.FailAfter(-1);
  }
  Host h(&provider, &state);
  const Json opened = h.hub->Open(state.scalar);
  Expect(opened, "the next start finishes it");
  Check(S(opened, "state") == "opened" && !S(opened, "kit").empty(), "the vault was made before the failure, so it is opened and resumed, and the Kit it never got is made and shown");
  const Json status = h.Call("status");
  Check(status.Get("pendingMembership") && status.Get("pendingMembership")->is_object(), "the pending membership is reported");
  HttpRequest hello; hello.method = "GET"; hello.target = "/v2/hello";
  Check(h.hub->Handle(hello, false).status == 200, "and the Hub serves");
  Pair(h, *std::make_unique<Phone>(&provider, &h), "after a crash");  // the Hub the crash left works: a phone can pair with it
}

void HubJournalLost() {
  g_scenario = "the Hub's journal was lost";
  OpenSslCrypto provider;
  Persisted state;
  {
    Host h(&provider, &state);
    Expect(h.hub->Open(state.scalar), "found");
    Expect(h.Call("confirmKit"), "confirm the Kit");
  }
  {
    Host h(&provider, &state, /*replaced_hub=*/true);  // device.sqlite survived, hub.sqlite did not
    const Json opened = h.hub->Open(state.scalar);
    Check(!Ok(opened) && S(opened, "error") == "HUB_MISMATCH" && !h.hub->opened(), "a vault the Hub's journal does not hold is refused, not served: " + CanonicalJson(opened));
    Check(S(h.Call("status"), "error") == "NOT_READY", "nothing works while it is refused");
    HttpRequest hello; hello.method = "GET"; hello.target = "/v2/hello";
    Check(h.hub->Handle(hello, false).status == 503, "and the listener is told not ready");
    Check(S(h.hub->Open(state.scalar), "error") == "HUB_MISMATCH", "(and asking again does not change the answer)");
  }
  Host h(&provider, &state);
  Expect(h.hub->Open(state.scalar), "the original journal still opens it: refusing changed nothing");
}

// The Recovery Kit a crash left pending in the device store (not yet shown), by its code: the only copy of the only recovery route.
std::string PendingKitCode(MemoryStore& device) {
  const crescent_store* t = device.table();
  crescent_buffer out = {};
  if (t->get(t->user, "core.meta", reinterpret_cast<const uint8_t*>("state"), 5, &out) != 0 || !out.data) return std::string();
  const std::string text(reinterpret_cast<const char*>(out.data), out.size);
  std::free(out.data);
  const Json meta = ParseJson(text);
  const Json* kit = meta.Get("pendingKit");
  return kit && kit->is_object() ? S(*kit, "code") : std::string();
}

// A state a crash leaves: the Recovery Kit was made and saved (pending in the device store, never shown) and the process died before the Hub took the membership
// record. A failed Hub call is cancelled cleanly, so the death is simulated by a Hub store that refuses the record and a device store that refuses the cancellation
// that follows (the save fails, so what the earlier save wrote stays). Found by letting the two stores fail after more and more writes.
std::unique_ptr<Persisted> MakeInterruptedKit(OpenSslCrypto* provider, std::string* code) {
  for (int hub_writes = 1; hub_writes < 60; ++hub_writes) {
    for (int device_writes = 1; device_writes < 60; ++device_writes) {
      auto state = std::make_unique<Persisted>();
      state->hub.FailAfter(hub_writes);
      state->device.FailAfter(device_writes);
      bool failed = false;
      {
        Host h(provider, state.get());
        failed = !Ok(h.hub->Open(state->scalar));
      }
      state->hub.FailAfter(-1);
      state->device.FailAfter(-1);
      if (!failed) break;  // the device store lasted through this Open: more writes on it will not fail it
      *code = PendingKitCode(state->device);
      if (!code->empty()) return state;
    }
  }
  return nullptr;
}

void RecoveryKitSurvivesWhatGoesWrongBeforeItIsShown() {
  g_scenario = "a pending Kit under a lost or failing Hub";
  OpenSslCrypto provider;
  {
    std::string code;
    std::unique_ptr<Persisted> owned = MakeInterruptedKit(&provider, &code);
    Check(owned != nullptr, "a crash that leaves a Recovery Kit pending is reproduced");
    if (!owned) return;
    Persisted& state = *owned;
    {
      Host h(&provider, &state, /*replaced_hub=*/true);  // hub.sqlite replaced by an empty file before the next start
      const Json opened = h.hub->Open(state.scalar);
      Check(!Ok(opened) && S(opened, "error") == "HUB_MISMATCH", "an empty Hub is refused before anything is resumed against it: " + CanonicalJson(opened));
    }
    Check(PendingKitCode(state.device) == code, "and the pending Kit is still there (nothing was cancelled)");
    Host h(&provider, &state);
    const Json opened = h.hub->Open(state.scalar);
    Expect(opened, "with the original journal back it opens");
    Check(S(opened, "kit") == code, "and shows the very Kit that was pending, not a new one: " + S(opened, "kit"));
    Expect(h.Call("confirmKit"), "confirm");
  }
  {
    std::string code;
    std::unique_ptr<Persisted> owned = MakeInterruptedKit(&provider, &code);
    Check(owned != nullptr, "the same state again");
    if (!owned) return;
    Persisted& state = *owned;
    {
      Host h(&provider, &state);
      state.hub.FailAfter(0);  // the Hub's store refuses everything at the next start
      const Json opened = h.hub->Open(state.scalar);
      Check(!Ok(opened) && !h.hub->opened(), "a start in which the Hub's store refuses the pending record fails: " + CanonicalJson(opened));
      state.hub.FailAfter(-1);
    }
    Check(PendingKitCode(state.device) == code, "and keeps the pending Kit (it is not dropped as 'not active yet')");
    Host h(&provider, &state);
    const Json opened = h.hub->Open(state.scalar);
    Expect(opened, "the next start finishes the work");
    Check(S(opened, "kit") == code, "and shows the same Kit");
    int recovery = 0;
    const Json status = h.Call("status");
    for (const Json& m : status.Get("members")->items()) if (S(m, "role") == "recovery") ++recovery;
    Check(recovery == 1, "with exactly one recovery member: " + CanonicalJson(*status.Get("members")));
  }
}

void HubAheadOrBehindTheDevice() {
  g_scenario = "a Hub ahead of the device, and one behind it";
  OpenSslCrypto provider;
  Persisted state;
  Json device_before_revoke;
  std::string phone_id;
  {
    Host h(&provider, &state);
    Expect(h.hub->Open(state.scalar), "found");
    Expect(h.Call("confirmKit"), "confirm");
    Phone phone(&provider, &h);
    Pair(h, phone, "Soon revoked");
    phone_id = phone.core->device_id();
    device_before_revoke = state.device.Dump();
    Expect(h.Call("revoke", Obj({{"device", Json(phone_id)}})), "the person revokes the phone");
  }
  // The revocation reached the Hub; the desktop's own store is from before it (a crash before it was written).
  state.device.Load(device_before_revoke);
  {
    Host h(&provider, &state);
    state.hub.FailAfter(0);  // the Hub's store refuses writes while the device catches up
    const Json refused = h.hub->Open(state.scalar);
    state.hub.FailAfter(-1);
    Check(!Ok(refused) && !h.hub->opened(), "a reopen whose journal replay fails is a failure, not a stale tree served as current: " + CanonicalJson(refused));
  }
  {
    Host h(&provider, &state);
    const Json opened = h.hub->Open(state.scalar);
    Check(Ok(opened), "a Hub that is ahead of the device (a revocation not applied yet) is not a mismatch: " + CanonicalJson(opened));
    const Json status = h.Call("status");
    Check(CanonicalJson(*status.Get("members")).find(phone_id) == std::string::npos, "and the revocation is replayed: the phone is no longer a member");
  }

  // The Hub restored from an older backup while the device store is current: behind the device.
  Persisted second;
  Json hub_old;
  {
    Host h(&provider, &second);
    Expect(h.hub->Open(second.scalar), "found");
    Expect(h.Call("confirmKit"), "confirm");
    hub_old = second.hub.Dump();
    Expect(h.Call("command", Obj({{"command", Command("c-1", Arr({Create("prof", "profile", "root", "i", "meta", Named("Personal"))}))}})), "a command after the backup");
  }
  second.hub.Load(hub_old);
  {
    Host h(&provider, &second);
    const Json opened = h.hub->Open(second.scalar);
    Check(!Ok(opened) && S(opened, "error") == "HUB_MISMATCH" && !h.hub->opened(), "a Hub journal older than the device's is refused: " + CanonicalJson(opened));
  }
}

void StoresThatDisagree() {
  g_scenario = "stores that disagree";
  OpenSslCrypto provider;
  {
    Persisted state;
    {
      Host h(&provider, &state);
      Expect(h.hub->Open(state.scalar), "found");
      Expect(h.Call("confirmKit"), "confirm");
    }
    Json dump = state.device.Dump();
    dump.Erase("core.meta");  // the metadata is gone, the keys, the chain and the state are not
    state.device.Load(dump);
    const std::string device_before = CanonicalJson(state.device.Dump()), hub_before = CanonicalJson(state.hub.Dump());
    Host h(&provider, &state);
    const Json opened = h.hub->Open(state.scalar);
    Check(!Ok(opened) && S(opened, "error") == "STORES_INCONSISTENT" && !h.hub->opened(), "a device store that lost only its metadata is not treated as a new device: " + CanonicalJson(opened));
    Check(CanonicalJson(state.device.Dump()) == device_before && CanonicalJson(state.hub.Dump()) == hub_before, "and neither store was written");
  }
  {
    Persisted state;
    {
      Host h(&provider, &state);
      Expect(h.hub->Open(state.scalar), "found");
    }
    state.device.Load(Json::MakeObject());  // the device store is new, the Hub has the vault
    const std::string hub_before = CanonicalJson(state.hub.Dump());
    Host h(&provider, &state);
    const Json opened = h.hub->Open(state.scalar);
    Check(!Ok(opened) && S(opened, "error") == "STORES_INCONSISTENT", "a new device store with a Hub that has a vault is refused: " + CanonicalJson(opened));
    Check(CanonicalJson(state.hub.Dump()) == hub_before && CanonicalJson(state.device.Dump()) == "{}", "and nothing was written");
  }
}

void RecoveryKitRevokedBeforeItWasConfirmed() {
  g_scenario = "a revoked Recovery Kit";
  OpenSslCrypto provider;
  Persisted state;
  std::string first_kit, recovery_device;
  {
    Host h(&provider, &state);
    const Json opened = h.hub->Open(state.scalar);
    first_kit = S(opened, "kit");
    Check(!first_kit.empty(), "founded, with a Kit shown but not confirmed");
    const Json members = *h.Call("status").Get("members");
    for (const Json& m : members.items()) if (S(m, "role") == "recovery") recovery_device = S(m, "device");
    Check(!recovery_device.empty(), "the Kit's key is a member");
    Expect(h.Call("revoke", Obj({{"device", Json(recovery_device)}})), "the person revokes it before confirming the Kit");
  }
  Host h(&provider, &state);
  const Json opened = h.hub->Open(state.scalar);
  Expect(opened, "reopen");
  Check(S(opened, "state") == "opened" && !S(opened, "kit").empty() && S(opened, "kit") != first_kit, "the revoked Kit is not shown again: a new one is made");
  const Json status = h.Call("status");
  int recovery_members = 0;
  for (const Json& m : status.Get("members")->items()) if (S(m, "role") == "recovery" && S(m, "device") != recovery_device) ++recovery_members;
  Check(recovery_members == 1, "there is one active recovery member again, and it is a different key");
  Phone phone(&provider, &h);
  Pair(h, phone, "After the Kit was replaced");
  // and an unconfirmed Kit that is still good is shown again after a restart
  Persisted again;
  std::string kit;
  { Host g(&provider, &again); kit = S(g.hub->Open(again.scalar), "kit"); }
  Host g(&provider, &again);
  Check(S(g.hub->Open(again.scalar), "kit") == kit, "an unconfirmed Kit whose key is still a member is shown again");
}

void ActionsAndRefusals() {
  g_scenario = "actions";
  OpenSslCrypto provider;
  Persisted state;
  Host h(&provider, &state);
  Expect(h.hub->Open(state.scalar), "open");
  Expect(h.Call("command", Obj({{"command", Command("c-1", Arr({Create("prof", "profile", "root", "i", "meta", Named("Personal")),
                                                                  Create("home", "space", "prof", "i", "meta", Named("Home")),
                                                                  Create("pin1", "pin", "home", "i", "content", Content("https://example.com/", "Example"))}))}})),
         "a command changes the tree");
  const Json again = h.Call("command", Obj({{"command", Command("c-1", Arr({Create("pin2", "pin", "home", "j", "content", Content("https://example.org/", "Org"))}))}}));
  Check(Ok(again) && again.Has("existing"), "the same command id again is recognized, not applied twice: " + CanonicalJson(again));
  const Json view = h.Call("tree");
  Expect(view, "the whole view");
  const Json children = h.Call("tree", Obj({{"parent", Json("home")}}));
  Expect(children, "the children of a node");
  Check(CanonicalJson(children).find("pin1") != std::string::npos, "the pin is among them");
  Check(!Ok(h.Call("command", Obj({{"command", Command("c-2", Arr({Create("bad", "pin", "nowhere", "i", "content", Content("https://x.example/", "X"))}))}}))) ||
            CanonicalJson(h.Call("tree", Obj({{"parent", Json("nowhere")}}))).find("bad") == std::string::npos,
        "a command that cannot apply does not put a node under a parent that is not there");
  // The Hub's store refuses writes: the change is still durable and reported, with the reason it was not delivered, and a later sync delivers it.
  state.hub.FailAfter(0);
  const Json offline = h.Call("command", Obj({{"command", Command("c-offline", Arr({Create("pin3", "pin", "home", "k", "content", Content("https://example.net/", "Offline"))}))}}));
  state.hub.FailAfter(-1);
  Check(Ok(offline) && !S(offline, "commandId").empty() && !S(offline, "syncError").empty(), "a command whose sync fails keeps its result and says why: " + CanonicalJson(offline));
  Check(CanonicalJson(h.Call("tree", Obj({{"parent", Json("home")}}))).find("Offline") != std::string::npos, "the change is in the desktop's tree");
  Expect(h.Call("sync"), "a later sync");
  const Json retried = h.Call("command", Obj({{"command", Command("c-offline", Arr({Create("pin3", "pin", "home", "k", "content", Content("https://example.net/", "Offline"))}))}}));
  Check(Ok(retried) && retried.Has("existing"), "and retrying the same command id is recognized, not applied twice: " + CanonicalJson(retried));
  Check(S(h.Call("command"), "error") == "BAD_ARGS", "a command action without a command");
  // The vault pin (docs/plans/v0.2/sync-phase-1.md 4.4): a command planned for another vault is refused before anything is queued; the right vault, or none, is as before.
  {
    const std::string vault = S(h.Call("status"), "vault");
    Check(!vault.empty(), "the Hub knows its vault");
    const std::string pending_before = CanonicalJson(h.Call("tree", Obj({{"parent", Json("home")}})));
    const Json wrong = h.Call("command", Obj({{"command", Command("c-pin", Arr({Create("pinned", "pin", "home", "m", "content", Content("https://example.com/pinned", "Pinned"))}))}, {"vault", Json("not-" + vault)}}));
    Check(S(wrong, "error") == "WRONG_VAULT", "a command for another vault: " + CanonicalJson(wrong));
    Check(CanonicalJson(h.Call("tree", Obj({{"parent", Json("home")}}))) == pending_before, "and nothing was changed");
    const Json bad = h.Call("command", Obj({{"command", Command("c-pin", Arr({Create("pinned", "pin", "home", "m", "content", Content("https://example.com/pinned", "Pinned"))}))}, {"vault", Json(3)}}));
    Check(S(bad, "error") == "BAD_ARGS", "a vault that is not text: " + CanonicalJson(bad));
    Expect(h.Call("command", Obj({{"command", Command("c-pin", Arr({Create("pinned", "pin", "home", "m", "content", Content("https://example.com/pinned", "Pinned"))}))}, {"vault", Json(vault)}})),
           "a command for this vault");
    Check(CanonicalJson(h.Call("tree", Obj({{"parent", Json("home")}}))).find("Pinned") != std::string::npos, "is applied (the wrong one did not use up its id)");
    Check(S(h.Call("themeRecords", Obj({{"vault", Json("not-" + vault)}})), "error") == "WRONG_VAULT", "the records of another vault are not answered");
  }
  Check(S(h.Call("pairingCode"), "error") == "BAD_ARGS", "a pairing code without routes");
  Check(S(h.Call("approve"), "error") == "BAD_ARGS" && S(h.Call("deny"), "error") == "BAD_ARGS", "approve and deny without an id");
  Check(S(h.Call("approve", Obj({{"pairingId", Json("nope")}})), "error") != "", "approving a pairing that does not exist is refused");
  Check(S(h.Call("revoke"), "error") == "BAD_ARGS", "revoke without a device");
  // Revoke takes a prefix of a device id. Ids are random base64url, which never has a "!" ("zz" could start one).
  Check(S(h.Call("revoke", Obj({{"device", Json("!!")}})), "error") == "NO_SUCH_DEVICE", "revoke of a device that is not a member");
  Check(S(h.Call("revoke", Obj({{"device", Json(S(h.Call("status"), "device"))}})), "error") == "NO_SUCH_DEVICE", "the desktop cannot revoke itself");
  const Json bonjour = h.Call("bonjour");
  Expect(bonjour, "the Bonjour record");
  const Json* txt = bonjour.Get("txt");
  Check(txt && S(*txt, "h") == S(h.Call("status"), "device") && S(*txt, "vh").size() == 16 && CanonicalJson(*txt).find(S(h.Call("status"), "vault")) == std::string::npos,
        "names the Hub's device and carries a hint, not the vault id: " + (txt ? CanonicalJson(*txt) : std::string("none")));
  Check(S(h.Call("frobnicate"), "error") == "UNKNOWN_ACTION", "an unknown action");
  Check(S(h.hub->Call("status", Json("not an object")), "device") != "", "args that are not an object are treated as empty");
  Expect(h.Call("checkpoint"), "a checkpoint");
  Expect(h.Call("sync"), "a sync");
  const Json again_kit = h.Call("recoveryKit");
  Check(!Ok(again_kit) && S(again_kit, "error") == "BAD_REQUEST", "a second Recovery Kit is refused while one exists: " + CanonicalJson(again_kit));

  g_scenario = "hostile requests";
  const std::vector<std::pair<std::string, std::string>> shapes = {
      {"GET", ""}, {"GET", "/"}, {"GET", "/v2/ops?after=-1"}, {"POST", "/v2/ops"}, {"PUT", "/v2/snapshot"}, {"DELETE", "/v2/hello"},
      {"GET", "/v2/pair/status?id=" + std::string(5000, 'a')}, {"POST", "/v2/pair/request"}, {"GET", "/v2/bootstrap"}, {"GET", "/%00"}};
  for (const auto& shape : shapes) {
    HttpRequest r;
    r.method = shape.first;
    r.target = shape.second;
    r.body = std::string(300, '\x01');
    const HttpResponse res = h.hub->Handle(r, false);
    Check(res.status >= 200 && res.status < 600, "a hostile request (" + shape.first + " " + shape.second.substr(0, 20) + ") is answered, not thrown: " + std::to_string(res.status));
  }
}

void PhoneSessionsAndRestart() {
  g_scenario = "phone sessions";
  OpenSslCrypto provider;
  Persisted state;
  auto host = std::make_unique<Host>(&provider, &state);
  Expect(host->hub->Open(state.scalar), "open");
  Phone phone(&provider, host.get());
  Pair(*host, phone, "Test phone");

  Expect(host->Call("command", Obj({{"command", Command("d-1", Arr({Create("prof", "profile", "root", "i", "meta", Named("Personal")),
                                                                      Create("home", "space", "prof", "i", "meta", Named("Home")),
                                                                      Create("p1", "pin", "home", "i", "content", Content("https://example.com/desk", "From the desktop"))}))}})),
         "the desktop pins a page");
  Expect(phone.client->Sync(), "the phone syncs");
  Check(CanonicalJson(phone.core->ChildrenJson("home")).find("From the desktop") != std::string::npos, "the phone has the desktop's pin");
  Expect(phone.core->Command(Command("ph-1", Arr({Create("p2", "pin", "home", "j", "content", Content("https://example.org/phone", "From the phone"))}))), "the phone pins a page offline");
  Expect(phone.client->Sync(), "and syncs it");
  const Json tree = host->Call("tree", Obj({{"parent", Json("home")}}));
  Check(CanonicalJson(tree).find("From the phone") != std::string::npos, "the desktop's tree has the phone's pin (applied by the journal)");
  Check(S(phone.core->StateHash(true), "hash") == S(host->hub->core()->StateHash(true), "hash"), "both hold the same state");

  g_scenario = "restart";
  host.reset();  // the browser quits: nothing but the stores and the scalar remain
  host = std::make_unique<Host>(&provider, &state);
  Check(S(host->hub->Open(state.scalar), "state") == "opened", "the vault reopens");
  phone.Connect(host.get());
  Expect(phone.core->Command(Command("ph-2", Arr({Create("p3", "pin", "home", "k", "content", Content("https://example.net/after", "After the restart"))}))), "the phone pins another page");
  Expect(phone.client->Sync(), "the phone syncs with the restarted desktop without pairing again");
  Check(CanonicalJson(host->Call("tree", Obj({{"parent", Json("home")}}))).find("After the restart") != std::string::npos, "and the restarted desktop has it");
  Expect(host->Call("command", Obj({{"command", Command("d-2", Arr({Create("p4", "pin", "home", "l", "content", Content("https://example.com/again", "Desktop again"))}))}})), "the restarted desktop pins a page");
  Expect(phone.client->Sync(), "and the phone gets it");
  Check(S(phone.core->StateHash(true), "hash") == S(host->hub->core()->StateHash(true), "hash"), "same state after the restart");

  g_scenario = "revocation";
  const std::string phone_id = phone.core->device_id();
  Expect(host->Call("revoke", Obj({{"device", Json(phone_id.substr(0, 12))}})), "the person revokes the phone by a prefix of its id");
  Check(host->Call("status").Get("members")->items().size() == 2 && CanonicalJson(*host->Call("status").Get("members")).find(phone_id) == std::string::npos,
        "the phone is no longer a member: the desktop and the Kit's key are left");
  const Json refused = phone.client->Sync();
  Check(!Ok(refused), "the revoked phone is refused: " + CanonicalJson(refused));
  host->prompts.clear();
}

// A request is good once (SPEC 10.1: a repeated (device, nonce) inside the five-minute window is refused), and that holds across a restart of the Hub: whoever saw a request
// on the route cannot play it again to a browser that was just restarted.
void ARequestCannotBeReplayedAfterARestart() {
  g_scenario = "replay across a restart";
  OpenSslCrypto provider;
  Persisted state;
  MemoryBlobStore files;
  auto h = std::make_unique<Host>(&provider, &state, false, &files);
  Expect(h->hub->Open(state.scalar), "open");
  Expect(h->Call("confirmKit"), "confirm");
  Phone phone(&provider, h.get());
  Pair(*h, phone, "Phone");
  // the phone's transport, keeping the last request as it went over the route
  HttpRequest seen;
  auto recording = std::make_unique<HubClient>(&phone.crypto, phone.core.get(), [&h, &seen](const HttpRequest& r) {
    HttpRequest received = r;
    received.headers.clear();
    for (const auto& kv : r.headers) {
      std::string name = kv.first;
      for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      received.headers[name] = kv.second;
    }
    seen = received;
    return h->hub->Handle(received, false);
  }, Now);
  const SealedFile file = SealFile(phone.crypto, phone.core->vault(), ToBytes("a saved page"));
  Expect(recording->PutFile(file.hash, file.sealed), "the phone puts a file");
  Expect(recording->DeleteFile(file.hash), "and deletes it");
  const HttpRequest deletion = seen;
  Expect(recording->PutFile(file.hash, file.sealed), "and puts it back");
  const auto refused = [](const HttpResponse& r) { return r.status == 401 && r.body.find("nonce already used") != std::string::npos; };
  Check(refused(h->hub->Handle(deletion, false)) && files.Has(file.hash), "the deletion played again at once is refused");
  h.reset();
  h = std::make_unique<Host>(&provider, &state, false, &files);
  Expect(h->hub->Open(state.scalar), "the browser restarts");
  const HttpResponse replayed = h->hub->Handle(deletion, false);
  Check(refused(replayed), "the same request after the restart is refused: " + std::to_string(replayed.status) + " " + replayed.body);
  Check(files.Has(file.hash), "and the file the phone put back is still there");
  Expect(recording->DeleteFile(file.hash), "a fresh request is served");

  // A request is not acted on when it cannot be recorded as used.
  Expect(recording->PutFile(file.hash, file.sealed), "put");
  state.hub.FailAfter(0);
  const Json failed = recording->DeleteFile(file.hash);
  const HttpRequest unrecorded = seen;
  state.hub.FailAfter(-1);
  Check(S(failed, "error") == "UNAVAILABLE" && files.Has(file.hash), "with the Hub's store failing, nothing is done: " + CanonicalJson(failed));
  Check(refused(h->hub->Handle(unrecorded, false)), "and that request is not good a second time either");
  Expect(recording->DeleteFile(file.hash), "the client's retry, a new request, is");

  // What is kept is bounded by the window: after it, a request is refused for its age and its nonce is forgotten.
  Check(state.hub.Count("hub.nonces") >= 5, "the used nonces are kept: " + std::to_string(state.hub.Count("hub.nonces")));
  g_now += 11 * 60 * 1000;
  const HttpResponse old = h->hub->Handle(deletion, false);
  Check(old.status == 401 && old.body.find("timestamp") != std::string::npos, "an old request is refused for its age");
  Expect(recording->ListFiles(), "a new one");
  Check(state.hub.Count("hub.nonces") == 1, "and only it is kept: " + std::to_string(state.hub.Count("hub.nonces")));
}

void CancellingACode() {
  g_scenario = "cancelling a pairing code";
  OpenSslCrypto provider;
  Persisted state;
  Host h(&provider, &state);
  Expect(h.hub->Open(state.scalar), "open");
  Expect(h.Call("confirmKit"), "confirm");
  Expect(h.Call("cancelPairing"), "cancelling with no code showing does nothing");
  const Json routes = Obj({{"routes", Arr({Obj({{"k", Json("ip")}, {"host", Json("127.0.0.1")}, {"port", Json(1)}})})}});
  const Json code = h.Call("pairingCode", routes);
  Expect(code, "a code");
  Phone early(&provider, &h);
  h.prompts.clear();
  Expect(early.client->PairStart(S(code, "url"), "Asked before the cancel", "ios"), "a phone asks to join with the code");
  Check(h.prompts.size() == 1, "the person is asked");
  Expect(h.Call("cancelPairing"), "the person cancels the code");
  const std::string id = S(h.prompts.at(0), "pairingId");
  const Json late = h.Call("approve", Obj({{"pairingId", Json(id)}}));
  Check(!Ok(late), "the undecided request went with the code: it cannot be approved now: " + CanonicalJson(late));
  Phone later(&provider, &h);
  const Json refused = later.client->PairStart(S(code, "url"), "Scanned a copy of the code", "ios");
  Check(!Ok(refused), "a phone that has the cancelled code is refused: " + CanonicalJson(refused));
  Check(h.prompts.size() == 1, "and the person is not asked again");
  Expect(h.Call("pairingCode", routes), "a new code can be made");
  Check(S(h.Call("status"), "device") != "", "the desktop is fine");
}

void WhileTheClockRuns() {
  g_scenario = "pairing code expiry";
  OpenSslCrypto provider;
  Persisted state;
  Host h(&provider, &state);
  Expect(h.hub->Open(state.scalar), "open");
  Phone phone(&provider, &h);
  const Json code = h.Call("pairingCode", Obj({{"routes", Arr({Obj({{"k", Json("ip")}, {"host", Json("127.0.0.1")}, {"port", Json(1)}})})}}));
  Expect(code, "a code");
  const Json started = phone.client->PairStart(S(code, "url"), "Late phone", "ios");
  Expect(started, "the request is made in time");
  g_now += 11 * 60 * 1000;  // the code is good for ten minutes
  const Json late = h.Call("approve", Obj({{"pairingId", Json(S(h.prompts.at(0), "pairingId"))}}));
  Check(!Ok(late), "an approval after the code's deadline is refused: " + CanonicalJson(late));
}

// The next entry of `phone`, sealed and signed by it, that the desktop cannot read: `future` needs a newer reader (what a newer app sends), otherwise it is sealed under a
// key that is not the vault's. The Hub cannot tell either from any other entry: it never opens one.
Json Unreadable(Phone& phone, bool future, int64_t device_seq, const Bytes* vault_key = nullptr, int64_t key_epoch = 1) {
  const crescent_store* t = phone.store.table();
  const std::string epoch = NumberKey(key_epoch);
  crescent_buffer out = {};
  Bytes key;
  if (t->get(t->user, "core.keys", reinterpret_cast<const uint8_t*>(epoch.data()), epoch.size(), &out) == 0 && out.data) {
    key = DecodeBase64(std::string(reinterpret_cast<const char*>(out.data), out.size), 32, 32);
    std::free(out.data);
  }
  Check(key.size() == 32, "the phone holds the vault key");
  SealParams p;
  p.vault_key = vault_key ? *vault_key : key;
  p.vault = phone.core->vault();
  p.device = phone.core->device_id();
  p.key = phone.key;
  p.device_seq = device_seq;
  p.key_epoch = key_epoch;
  p.base_seq = phone.core->cursor();
  p.min_reader_version = future ? kReaderVersion + 1 : 2;
  p.command = Obj({{"v", Json(2)}, {"id", Json("unreadable-" + std::to_string(device_seq))}, {"actor", Obj({{"type", Json("user")}})}, {"cause", Json("unreadable-" + std::to_string(device_seq))},
                   {"ops", Arr({Create("later", "pin", "home", "z", "content", Content("https://example.com/later", "Later"))})}});
  return SealCommand(phone.crypto, p);
}

int64_t CoreInt(Host& h, const char* key) {
  const Json status = h.Call("status");
  const Json* core = status.Get("core");
  const Json* v = core ? core->Get(key) : nullptr;
  return v && v->is_int() ? v->as_int() : -1;
}
std::string BlockedCode(Host& h) {
  const Json status = h.Call("status");
  const Json* core = status.Get("core");
  const Json* blocked = core ? core->Get("blocked") : nullptr;
  return blocked && blocked->is_object() ? S(*blocked, "code") : std::string();
}
bool IsListed(Host& h, const std::string& device) {
  const Json status = h.Call("status");
  return CanonicalJson(*status.Get("members")).find(device) != std::string::npos;
}
std::string RecoveryKey(Host& h) {
  const Json status = h.Call("status");
  for (const Json& m : status.Get("members")->items()) {
    if (S(m, "role") == "recovery") return S(m, "device");
  }
  return std::string();
}

// A state that is still to be bootstrapped is not a whole one: no theme records are read from it.
void NoThemeRecordsBeforeTheBootstrap() {
  g_scenario = "theme records before a bootstrap";
  OpenSslCrypto provider;
  Persisted state;
  {
    Host h(&provider, &state);
    Expect(h.hub->Open(state.scalar), "open");
    Expect(h.Call("themeRecords"), "a whole state");
  }
  const crescent_store* t = state.device.table();
  crescent_buffer out = {};
  Check(t->get(t->user, "core.meta", reinterpret_cast<const uint8_t*>("state"), 5, &out) == 0 && out.data, "the core's own row");
  if (!out.data) return;
  Json meta = ParseJson(std::string(reinterpret_cast<const char*>(out.data), out.size));
  std::free(out.data);
  meta.Set("needsBootstrap", true);
  const std::string text = CanonicalJson(meta);
  Check(t->begin(t->user) == 0 && t->put(t->user, "core.meta", reinterpret_cast<const uint8_t*>("state"), 5, reinterpret_cast<const uint8_t*>(text.data()), text.size()) == 0 &&
            t->commit(t->user) == 0,
        "marked as still to bootstrap");
  Host h(&provider, &state);
  Expect(h.hub->Open(state.scalar), "it opens");
  Check(h.Call("status").Get("core")->Get("needsBootstrap")->as_bool(), "still to bootstrap");
  Check(S(h.Call("themeRecords"), "error") == "NOT_READY", "no theme records");
}

// An entry the desktop cannot read stops its replica there (SPEC 7.2), but must not keep the person from removing a device, the one that sent it included: who has access
// is settled by the membership chain, which the desktop verifies on its own.
void AnUnreadableEntryDoesNotKeepADeviceFromBeingRemoved() {
  for (const bool future : {true, false}) {
    g_scenario = future ? "remove a device behind an entry from a newer app" : "remove a device behind an entry that cannot be decrypted";
    OpenSslCrypto provider;
    Persisted state;
    auto h = std::make_unique<Host>(&provider, &state);
    Expect(h->hub->Open(state.scalar), "open");
    Expect(h->Call("confirmKit"), "confirm");
    Phone lost(&provider, h.get()), kept(&provider, h.get());
    Pair(*h, lost, "Lost phone");
    Pair(*h, kept, "Kept phone");
    Expect(h->Call("command", Obj({{"command", Command("d-1", Arr({Create("prof", "profile", "root", "i", "meta", Named("Personal")), Create("home", "space", "prof", "i", "meta", Named("Home"))}))}})), "a Space");
    Expect(lost.client->Sync(), "the phone syncs");
    const std::string lost_id = lost.core->device_id(), kept_id = kept.core->device_id();
    Expect(h->Call("themeRecords"), "the theme records, while the journal can be read");

    const Json envelope = Unreadable(lost, future, 1, future ? nullptr : &state.scalar);
    const Json taken = lost.client->Call("POST", "/v2/ops", &envelope);
    Check(Status(taken) == 200, "a member can make such an entry: the Hub takes it: " + CanonicalJson(taken));
    const int64_t unreadable_seq = taken.Get("body")->Get("seq")->as_int();
    Expect(h->Call("sync"), "the desktop syncs");
    Check(BlockedCode(*h) == (future ? "UPDATE_REQUIRED" : "BAD_CIPHERTEXT") && CoreInt(*h, "cursor") == unreadable_seq - 1, "and its replica stops below the entry: " + BlockedCode(*h));
    Check(S(h->Call("themeRecords"), "error") == "NOT_READY", "no theme records from a replica that is stopped: records would be missing");

    const Json removed = h->Call("revoke", Obj({{"device", Json(lost_id)}}));
    Expect(removed, "the person removes the phone that sent it");
    Check(!IsListed(*h, lost_id) && IsListed(*h, kept_id), "it is no longer listed, the other phone is");
    const auto on_hub = h->hub->hub()->hub().MemberOf(lost_id);
    Check(on_hub && !on_hub->active, "the Hub refuses it from now on");
    Check(!Ok(lost.client->Sync()), "its next sync is refused");
    Check(CoreInt(*h, "cursor") == unreadable_seq - 1 && !BlockedCode(*h).empty(), "content replay stays stopped: nothing at or after the entry is applied");
    Check(CoreInt(*h, "epoch") == 2, "the desktop knows the new key epoch");
    Check(!h->Call("status").Get("pendingMembership")->Get("record")->is_object(), "and no membership change is left waiting");

    const Json after = h->Call("command", Obj({{"command", Command("d-2", Arr({Create("prof2", "profile", "root", "j", "meta", Named("Work"))}))}}));
    Check(Ok(after) && S(after, "syncError").empty() && CoreInt(*h, "outbox") == 0, "a desktop change made afterwards reaches the Hub under the new key: " + CanonicalJson(after));

    // adding access still waits for the whole journal
    const Json code = h->Call("pairingCode", Obj({{"routes", Arr({Obj({{"k", Json("ip")}, {"host", Json("127.0.0.1")}, {"port", Json(1)}})})}}));
    Phone joiner(&provider, h.get());
    h->prompts.clear();
    Expect(joiner.client->PairStart(S(code, "url"), "A new phone", "ios"), "a new phone asks");
    const Json approve = h->Call("approve", Obj({{"pairingId", Json(S(h->prompts.at(0), "pairingId"))}}));
    Check(!Ok(approve) && S(approve, "error") == (future ? "UPDATE_REQUIRED" : "BAD_CIPHERTEXT"), "adding a device is still refused until the desktop can read the journal: " + CanonicalJson(approve));
    Expect(h->Call("cancelPairing"), "cancel");

    Expect(h->Call("revoke", Obj({{"device", Json(kept_id)}})), "a second removal while still stopped");
    Check(!IsListed(*h, kept_id) && CoreInt(*h, "epoch") == 3, "that one is removed too");

    h.reset();  // a restart keeps all of it
    h = std::make_unique<Host>(&provider, &state);
    const Json opened = h->hub->Open(state.scalar);
    Expect(opened, "the desktop reopens");
    Check(S(opened, "kit").empty() && !IsListed(*h, lost_id) && !IsListed(*h, kept_id) && h->Call("status").Get("members")->items().size() == 2, "with the desktop and the Kit's key as the members");
    Check(!h->Call("status").Get("pendingMembership")->Get("record")->is_object() && !BlockedCode(*h).empty(), "nothing waiting, still stopped at the entry");

    // The desktop can read the entry (updated): here the Hub's copy is replaced by a readable one in the same slot. The replay goes on through the records learned ahead of it.
    h.reset();
    const Json readable = Unreadable(lost, false, 1);
    Json dump = state.hub.Dump();
    Json journal = *dump.Get("hub.journal");
    journal.Set(Hex(ToBytes(NumberKey(unreadable_seq))), Json(CanonicalJson(Obj({{"body", readable}, {"kind", Json("op")}}))));
    dump.Set("hub.journal", journal);
    state.hub.Load(dump);
    h = std::make_unique<Host>(&provider, &state);
    Expect(h->hub->Open(state.scalar), "reopens");
    Check(BlockedCode(*h).empty() && CoreInt(*h, "cursor") == h->hub->hub()->hub().head() && CoreInt(*h, "epoch") == 3 && CoreInt(*h, "membershipIndex") == CoreInt(*h, "known") && CoreInt(*h, "pending") == 0,
          "the whole journal is applied, the learned records in their turn: " + CanonicalJson(*h->Call("status").Get("core")));
    const std::string tree = CanonicalJson(h->Call("tree"));
    Check(tree.find("Later") != std::string::npos && tree.find("Work") != std::string::npos, "the entry's pin and the desktop's later change are both there");
    Expect(h->Call("checkpoint"), "and a checkpoint can be made again");
  }

  // The same entry, and the process dies after the Hub took the revocation and before the desktop recorded that: the next start finishes it.
  g_scenario = "a removal behind an unreadable entry, interrupted";
  OpenSslCrypto provider;
  bool reproduced = false;
  for (int writes = 1; writes < 80 && !reproduced; ++writes) {
    Persisted state;
    auto h = std::make_unique<Host>(&provider, &state);
    Expect(h->hub->Open(state.scalar), "open");
    Expect(h->Call("confirmKit"), "confirm");
    Phone lost(&provider, h.get());
    Pair(*h, lost, "Lost phone");
    const std::string lost_id = lost.core->device_id();
    const Json envelope = Unreadable(lost, true, 1);
    Check(Status(lost.client->Call("POST", "/v2/ops", &envelope)) == 200, "the entry");
    Expect(h->Call("sync"), "the desktop stops at it");
    state.device.FailAfter(writes);
    h->Call("revoke", Obj({{"device", Json(lost_id)}}));
    state.device.FailAfter(-1);
    const auto on_hub = h->hub->hub()->hub().MemberOf(lost_id);
    if (!on_hub || on_hub->active || !h->Call("status").Get("pendingMembership")->Get("record")->is_object()) continue;
    reproduced = true;
    h.reset();
    h = std::make_unique<Host>(&provider, &state);
    Expect(h->hub->Open(state.scalar), "the next start");
    Check(!IsListed(*h, lost_id) && !h->Call("status").Get("pendingMembership")->Get("record")->is_object() && CoreInt(*h, "epoch") == 2, "the revocation the Hub took is known, and nothing waits");
    const Json after = h->Call("command", Obj({{"command", Command("d-1", Arr({Create("prof", "profile", "root", "i", "meta", Named("Personal"))}))}}));
    Check(Ok(after) && S(after, "syncError").empty() && CoreInt(*h, "outbox") == 0, "and the desktop writes under the new key: " + CanonicalJson(after));
  }
  Check(reproduced, "the interrupted removal is reproduced");

  // The Recovery Kit's key stays while stopped: its replacement needs the whole journal.
  g_scenario = "the Kit's key behind an unreadable entry";
  {
    Persisted state;
    auto h = std::make_unique<Host>(&provider, &state);
    Expect(h->hub->Open(state.scalar), "open");
    Expect(h->Call("confirmKit"), "confirm");
    Phone phone(&provider, h.get());
    Pair(*h, phone, "Phone");
    const std::string recovery = RecoveryKey(*h);
    const Json envelope = Unreadable(phone, true, 1);
    Check(Status(phone.client->Call("POST", "/v2/ops", &envelope)) == 200, "the entry");
    Expect(h->Call("sync"), "stopped");
    const Json refused = h->Call("revoke", Obj({{"device", Json(recovery)}}));
    Check(!Ok(refused) && S(refused, "error") == "NOT_READY" && IsListed(*h, recovery), "the Kit's key is kept: " + CanonicalJson(refused));
    h.reset();
    h = std::make_unique<Host>(&provider, &state);
    Check(Ok(h->hub->Open(state.scalar)) && RecoveryKey(*h) == recovery, "and after a restart it is still the vault's Kit");
  }

  // The Kit's key removed first and an unreadable entry after it: the Hub still opens, and makes the new Kit once it can.
  g_scenario = "no Kit and an unreadable entry";
  Persisted state;
  auto h = std::make_unique<Host>(&provider, &state);
  Expect(h->hub->Open(state.scalar), "open");
  Expect(h->Call("confirmKit"), "confirm");
  Phone phone(&provider, h.get());
  Pair(*h, phone, "Phone");
  Expect(h->Call("revoke", Obj({{"device", Json(RecoveryKey(*h))}})), "the Kit's key is removed while nothing is in the way");
  Expect(phone.client->Sync(), "the phone learns the new key");
  const Json envelope = Unreadable(phone, true, 1, nullptr, 2);
  Check(Status(phone.client->Call("POST", "/v2/ops", &envelope)) == 200, "the entry");
  h.reset();
  h = std::make_unique<Host>(&provider, &state);
  const Json opened = h->hub->Open(state.scalar);
  Check(Ok(opened) && S(opened, "kit").empty() && h->hub->opened() && RecoveryKey(*h).empty(), "the Hub still opens, without a new Kit for now: " + CanonicalJson(opened));
}

}  // namespace

// The Hub's files (SPEC 8.8) through the transport: raw bytes both ways, signed answers, the same refusals as the vectors, and a capture command sealed for
// reader version 3 (SPEC 6.9).
void FilesThroughTheTransport() {
  g_scenario = "files";
  OpenSslCrypto provider;
  Persisted state;
  MemoryBlobStore files;
  Host h(&provider, &state, false, &files);
  Expect(h.hub->Open(state.scalar), "open");
  Expect(h.Call("confirmKit"), "the Kit is saved");
  Expect(h.Call("command", Obj({{"command", Command("c-1", Arr({Create("prof", "profile", "root", "i", "meta", Named("Personal")), Create("home", "space", "prof", "i", "meta", Named("Home"))}))}})), "a Space");
  Phone phone(&provider, &h);
  Pair(h, phone, "Phone");
  Expect(phone.client->Sync(), "the phone syncs");
  const std::string vault = phone.core->vault();
  const SealedFile sealed = SealFile(phone.crypto, vault, ToBytes("<!doctype html><title>Saved</title><p>A saved page.</p>"));
  const Json put = phone.client->PutFile(sealed.hash, sealed.sealed);
  Check(Ok(put) && put.Get("stored")->as_bool(), "a file is stored: " + CanonicalJson(put));
  const Json again = phone.client->PutFile(sealed.hash, sealed.sealed);
  Check(Ok(again) && !again.Get("stored")->as_bool(), "and acknowledged the second time");
  Bytes changed = sealed.sealed; changed[0] ^= 1;
  Check(S(phone.client->PutFile(sealed.hash, changed), "error") == "BLOB_MISMATCH", "bytes that are not the hash");
  Check(S(phone.client->PutFile("NOT-A-HASH", sealed.sealed), "error") == "BAD_REQUEST", "a name that is not a hash");
  Check(S(phone.client->PutFile(sealed.hash, Bytes()), "error") == "BAD_REQUEST", "no bytes");
  {
    const std::string big(12 * 1024 * 1024 + 1, 'x');
    const Json over = phone.client->PutFile(std::string(64, 'a'), ToBytes(big));
    Check(S(over, "error") == "UNAVAILABLE" || S(over, "error") == "TOO_LARGE", "a body over 12 MiB is refused before it is read (413, unsigned): " + CanonicalJson(over));
    HttpRequest raw;
    raw.method = "PUT"; raw.target = "/v2/blob/" + std::string(64, 'a'); raw.body = big;
    Check(h.hub->Handle(raw, false).status == 413, "413 at the handler");
  }
  Bytes fetched;
  Check(Ok(phone.client->GetFile(sealed.hash, &fetched)) && fetched == sealed.sealed, "the same bytes come back");
  Json capture = Obj({{"hash", Json(sealed.hash)}, {"bytes", Json(sealed.bytes)}, {"key", Json(sealed.key)}, {"capturedAt", Json(g_now)}, {"mode", Json("reader")}});
  Check(OpenFile(phone.crypto, vault, capture, fetched) == ToBytes("<!doctype html><title>Saved</title><p>A saved page.</p>"), "and open with the capture's key");
  files.set_quota(sealed.bytes + 10);
  const SealedFile second = SealFile(phone.crypto, vault, ToBytes("a second page, which does not fit"));
  const Json full = phone.client->PutFile(second.hash, second.sealed);
  Check(S(full, "error") == "STORAGE_FULL", "past the host's room: STORAGE_FULL: " + CanonicalJson(full));
  files.set_quota(-1);
  Expect(phone.client->PutFile(second.hash, second.sealed), "with room again");
  const Json listed = phone.client->ListFiles();
  Check(Ok(listed) && listed.Get("blobs")->items().size() == 2, "two files are listed: " + CanonicalJson(listed));
  const Json paged = phone.client->ListFiles(1);
  Check(Ok(paged) && CanonicalJson(*paged.Get("blobs")) == CanonicalJson(*listed.Get("blobs")), "a page at a time lists the same files: " + CanonicalJson(paged));
  {
    const Json first = phone.client->Call("GET", "/v2/blobs?limit=1", nullptr);
    const Json* body = first.Get("body");
    Check(Status(first) == 200 && body && body->Get("blobs")->items().size() == 1 && body->Get("more")->as_bool(), "a page of one says more remain: " + CanonicalJson(first));
    const std::string last = S(listed.Get("blobs")->items().back(), "hash");
    const Json end = phone.client->Call("GET", "/v2/blobs?after=" + last, nullptr);
    Check(Status(end) == 200 && end.Get("body")->Get("blobs")->items().empty() && !end.Get("body")->Get("more")->as_bool(), "nothing after the last file: " + CanonicalJson(end));
    for (const char* bad : {"/v2/blobs?limit=0", "/v2/blobs?limit=1001", "/v2/blobs?after=zz"}) {
      const Json refused = phone.client->Call("GET", bad, nullptr);
      Check(Status(refused) == 400 && S(*refused.Get("body"), "error") == "BAD_REQUEST", std::string(bad) + " is BAD_REQUEST: " + CanonicalJson(refused));
    }
  }
  // a capture command is sealed for reader version 3; an ordinary one stays at 2
  Json create = Create("snap", "pin", "home", "k", "content", Content("https://example.com/saved", "Saved"));
  create.Set("capture", capture);
  Expect(phone.core->Command(Command("p-snap", Arr({create}))), "the phone pins the snapshot");
  Expect(phone.core->Command(Command("p-plain", Arr({Create("plain", "pin", "home", "m", "content", Content("https://example.com/plain", "Plain"))}))), "and an ordinary pin");
  const Json outbox = phone.core->OutboxNext(10);
  std::map<std::string, int64_t> readers;
  for (const Json& e : outbox.Get("envelopes")->items()) readers[S(e, "commandId")] = e.Get("minReaderVersion")->as_int();
  Check(readers["p-snap"] == 3 && readers["p-plain"] == 2, "minReaderVersion 3 for the capture command, 2 for the other: " + CanonicalJson(outbox));
  Expect(phone.client->Sync(), "the phone sends them");
  Expect(h.Call("sync"), "the desktop reads them");
  const Json tree = h.Call("tree", Obj({{"parent", Json("home")}}));
  Check(CanonicalJson(tree).find(sealed.hash) != std::string::npos, "the desktop's tree holds the capture: " + CanonicalJson(tree));
  // The desktop's own command with the file's key waits in its queue while the Hub's store refuses it. The key is kept only in the spaces a host is told to protect.
  state.hub.FailAfter(0);
  Expect(h.Call("command", Obj({{"command", Command("d-snap", Arr({Obj({{"op", Json("node.setCapture")}, {"id", Json("snap")}, {"capture", capture}})}))}})), "the desktop's own capture, not yet delivered");
  state.hub.FailAfter(-1);
  {
    std::map<std::string, int> holding;
    const Json dump = state.device.Dump();
    for (const auto& space : dump.members()) for (const auto& row : space.second.members()) if (row.second.as_string().find(sealed.key) != std::string::npos) ++holding[space.first];
    Check(holding["core.state"] > 0 && holding["core.pending"] > 0, "the tree and the queued command hold the file's key");
    for (const auto& [space, rows] : holding) {
      bool secret = false;
      for (const char* name : kSecretSpaces) secret = secret || space == name;
      Check(!rows || secret, "the file's key is only in spaces listed as secret, not in " + space);
    }
  }
  Expect(h.Call("sync"), "the queued command is delivered");
  const Json removed = Obj({{"op", Json("node.setCapture")}, {"id", Json("snap")}, {"capture", Json()}});
  Expect(phone.core->Command(Command("p-unsnap", Arr({removed}))), "the phone removes the capture");
  Expect(phone.client->Sync(), "and sends it");
  Expect(h.Call("sync"), "the desktop reads it");
  Check(CanonicalJson(h.Call("tree", Obj({{"parent", Json("home")}}))).find(sealed.hash) == std::string::npos, "the pin is a plain pin again");
  const Json deleted = phone.client->DeleteFile(sealed.hash);
  Check(Ok(deleted) && deleted.Get("deleted")->as_bool(), "the file nothing names is deleted");
  Check(!phone.client->DeleteFile(sealed.hash).Get("deleted")->as_bool(), "deleting it again deletes nothing");
  Check(S(phone.client->GetFile(sealed.hash, &fetched), "error") == "NOT_FOUND", "and it is gone");
  // a file damaged where it is kept: missing to a reader, and putting it back replaces it
  files.Put(second.hash, ToBytes("not the file"));
  Check(S(phone.client->GetFile(second.hash, &fetched), "error") == "NOT_FOUND", "a damaged file is missing");
  const Json repaired = phone.client->PutFile(second.hash, second.sealed);
  Check(Ok(repaired) && repaired.Get("stored")->as_bool(), "and the phone puts it back: " + CanonicalJson(repaired));
  Check(Ok(phone.client->GetFile(second.hash, &fetched)) && fetched == second.sealed, "the real file comes back");
  // the answer's Content-Type is not signed: a changed one doesn't change what the client takes the answer for
  {
    HubClient tampered(&phone.crypto, phone.core.get(), [&h](const HttpRequest& r) {
      HttpRequest received = r;
      received.headers.clear();
      for (const auto& kv : r.headers) {
        std::string name = kv.first;
        for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        received.headers[name] = kv.second;
      }
      HttpResponse res = h.hub->Handle(received, false);
      res.headers["Content-Type"] = "application/json";
      return res;
    }, Now);
    Bytes again;
    Check(Ok(tampered.GetFile(second.hash, &again)) && again == second.sealed, "a file answer is the file whatever its Content-Type says");
  }
  // an answer larger than any file is refused before it is read, its signature included
  {
    HubClient flooded(&phone.crypto, phone.core.get(), [](const HttpRequest&) {
      HttpResponse res;
      res.status = 200;
      res.body.assign(12 * 1024 * 1024 + 1, 'x');
      res.headers["Crescent-Hub-Signature"] = "AAAA";
      return res;
    }, Now);
    Bytes none;
    Check(S(flooded.GetFile(second.hash, &none), "error") == "TOO_LARGE" && none.empty(), "an answer over 12 MiB is TOO_LARGE");
  }
  // the Hub's store refuses the call: the file it wrote is taken back out, as the rest of the call is
  {
    const SealedFile third = SealFile(phone.crypto, vault, ToBytes("a third page, put while the store fails"));
    state.hub.FailAfter(2);  // the request is recorded as used (a put and a commit); the call's own writes fail
    const Json failed = phone.client->PutFile(third.hash, third.sealed);
    state.hub.FailAfter(-1);
    Check(S(failed, "error") == "UNAVAILABLE" && !files.Has(third.hash), "a put whose store commit fails leaves no file: " + CanonicalJson(failed));
  }
  // the person revokes the phone: it may not read the files any more
  Expect(h.Call("revoke", Obj({{"device", Json(phone.core->device_id())}})), "the phone is revoked");
  Check(S(phone.client->GetFile(second.hash, &fetched), "error") == "DEVICE_REVOKED", "a revoked device reads no file");
  // a Hub whose host keeps no files says so
  Persisted bare;
  Host plain(&provider, &bare);
  Expect(plain.hub->Open(bare.scalar), "a Hub without files");
  Expect(plain.Call("confirmKit"), "its Kit is saved");
  Phone other(&provider, &plain);
  Pair(plain, other, "Other phone");
  Check(S(other.client->PutFile(second.hash, second.sealed), "error") == "UNAVAILABLE", "answers UNAVAILABLE");
}

// The host's own cadence (docs/desktop-open-tabs-handoff.md task 7) compacts the journal without naming a Profile: the same snapshot, history and compaction as a purge's,
// with the purge's Profile left out. A purge still names one.
void CompactionWithoutAProfile() {
  g_scenario = "compact";
  OpenSslCrypto provider;
  Persisted state;
  Host h(&provider, &state);
  Expect(h.hub->Open(state.scalar), "open");
  Expect(h.Call("command", Obj({{"command", Command("c-1", Arr({Create("prof", "profile", "root", "i", "meta", Named("Personal")),
                                                                  Create("home", "space", "prof", "i", "meta", Named("Home")),
                                                                  Create("pin1", "pin", "home", "i", "content", Content("https://example.com/", "Example"))}))}})),
         "a command changes the tree");
  Expect(h.Call("sync"), "synced");
  const int64_t head = I(h.Call("devices"), "head");
  Check(head > 0, "the journal has entries");
  Check(S(h.Call("compact", Obj({{"through", Json(head)}})), "error") == "", "compact without a Profile is not refused");
  Check(S(h.Call("compact"), "error") == "BAD_ARGS", "compact still needs how far");
  Check(S(h.Call("purge", Obj({{"head", Json(head)}})), "error") == "BAD_ARGS", "a purge still names its commands");
  const Json first = h.Call("compact", Obj({{"through", Json(head)}}));
  Expect(first, "compact again");
  Check(I(first, "pending") == 0, "no Profile, no noted files of one: " + CanonicalJson(first));
  Check(I(first, "compactedThrough") > 0 && I(first, "compactedThrough") <= head, "the journal is compacted, and never past the head: " + CanonicalJson(first));
  // The tree reads on, and what comes after is journalled and compacted in its turn.
  Expect(h.Call("command", Obj({{"command", Command("c-2", Arr({Create("pin2", "pin", "home", "j", "content", Content("https://example.org/", "Org"))}))}})), "a later change");
  Check(CanonicalJson(h.Call("tree", Obj({{"parent", Json("home")}}))).find("pin2") != std::string::npos, "the new node is in the tree");
  const int64_t later = I(h.Call("devices"), "head");
  Check(later > head, "the head moved on");
  const Json second = h.Call("compact", Obj({{"through", Json(later)}}));
  Expect(second, "compact after more entries");
  Check(I(second, "compactedThrough") >= I(first, "compactedThrough"), "the compaction never goes back: " + CanonicalJson(second));
  Check(CanonicalJson(h.Call("tree", Obj({{"parent", Json("home")}}))).find("pin1") != std::string::npos, "the first node is still there");
}

int main() {
  FoundAndReopen();
  FoundingInterruptedByACrash();
  HubJournalLost();
  RecoveryKitSurvivesWhatGoesWrongBeforeItIsShown();
  HubAheadOrBehindTheDevice();
  StoresThatDisagree();
  RecoveryKitRevokedBeforeItWasConfirmed();
  ActionsAndRefusals();
  PhoneSessionsAndRestart();
  ARequestCannotBeReplayedAfterARestart();
  CancellingACode();
  WhileTheClockRuns();
  AnUnreadableEntryDoesNotKeepADeviceFromBeingRemoved();
  NoThemeRecordsBeforeTheBootstrap();
  FilesThroughTheTransport();
  CompactionWithoutAProfile();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
