// Copyright 2026 Crescent Authors. MIT License.
// (The model browser, its apply and publish rounds and the Hub as oracle are those of two_desktop_test.cc.)
// Moving the Hub from one computer to another (docs/design/hub-switch.md, issue #274), with the Hub as oracle: a Hub computer A with a model browser, a joined computer B, and a
// fake phone P; the move through the real calls (begin, freeze, the checkpoint, the status, the staging, the swap, the demote), then what must hold: one Hub, nothing lost or
// doubled, nothing re-paired, the promoted Hub's first publish and the demoted Hub's first round send nothing. Previously: two desktops and a phone around one Hub (docs/design/mac-to-mac-sync.md, A3). The Hub Mac is a DesktopHub with a model browser that publishes and applies through the Hub's own
// facade, as PhoneSync does. The joined Mac is a DesktopReplica (a member of the Hub's vault, over the Hub's request handler, no sockets) with a second model browser that does the
// round MacSync does: pull; apply what the Hub has; publish what is the browser's, only after a pull that reached the Hub; through the replica's HubCall. A phone's commands are made
// on the Hub. Random edits on all three, offline spells, failed calls, restarts, apply actions that fail; then the three settle and the oracle is: the Hub's live tree, the Hub Mac's
// browser and the joined Mac's browser are the same (every node, its parent, its text, the order of every list), nothing was refused by the joined Mac's guard, and a round where only
// one side changed things sends nothing back. Seeds: CRESCENT_TWO_DESKTOP_SEEDS=N for more.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "native/core/sync/apply.h"
#include "native/core/sync/desktop.h"
#include "native/core/sync/desktop_replica.h"
#include "native/core/sync/entry_rows.h"
#include "native/core/sync/hub_client.h"
#include "native/core/sync/pos.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/publisher.h"
#include "native/core/sync/store.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;

namespace {
int g_failures = 0, g_checks = 0;
std::string g_scenario;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures < 40) std::fprintf(stderr, "FAIL [%s] %s\n", g_scenario.c_str(), what.c_str());
  }
}
std::string S(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_string() ? v->as_string() : std::string(); }
bool Ok(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
int64_t IntOf(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_int() ? v->as_int() : 0; }
int64_t Int(const Json& o, const char* k) { return IntOf(o, k); }
constexpr int64_t kLater = 1'950'000'000'000;

int64_t g_now = 1'800'000'000'000;
int64_t Now() { return ++g_now; }

// Both desktops follow a Space another device deleted (docs/design/mac-to-mac-sync.md, B1): set by CRESCENT_TWO_DESKTOP_NO_SPACE_DELETE=1 to see what the same runs do without it.
ApplyOptions g_apply;
size_t g_space_deletes = 0, g_space_removals = 0;  // Delete Space gestures made by the person on either Mac, and Spaces the planner removed on a Mac because another device deleted them

uint64_t g_rng = 0x2545f4914f6cdd1dull;
uint64_t Rand() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }
size_t Pick(size_t n) { return static_cast<size_t>(Rand() % n); }
template <typename T>
const T& OneOf(const std::vector<T>& v) { return v[Pick(v.size())]; }

// ---- The model browser ----
PublishNode Group(const std::string& id, const std::string& type, const std::string& parent, const std::string& name) {
  PublishNode n;
  n.id = id; n.type = type; n.parent = parent; n.name = name;
  return n;
}
PublishNode Pin(const std::string& id, const std::string& parent, const std::string& url, const std::string& title) {
  PublishNode n;
  n.id = id; n.type = "pin"; n.parent = parent; n.url = url; n.title = title;
  return n;
}
bool IsFav(const std::string& key) { return key.rfind("fav:", 0) == 0; }
std::string Strip(const std::string& key) { return IsFav(key) ? key.substr(4) : key; }

bool IsBelow(const PublishSnapshot& snap, const std::string& id, const std::string& ancestor) {
  std::string at = id;
  for (int step = 0; step < 300; ++step) {
    if (at == ancestor) return true;
    const auto it = std::find_if(snap.nodes.begin(), snap.nodes.end(), [&at](const PublishNode& n) { return n.id == at; });
    if (it == snap.nodes.end()) return false;
    at = Strip(it->parent);
  }
  return false;
}
// What the browser makes of an address and a name it is given, as the real one does.
std::string BrowserUrl(const std::string& url) {
  const size_t scheme = url.find("://");
  return scheme != std::string::npos && url.find('/', scheme + 3) == std::string::npos ? url + "/" : url;
}
std::string BrowserTitle(const std::string& title) { return title.substr(0, 256); }
bool BrowserIcon(const std::string& icon) { return !icon.empty() && static_cast<unsigned char>(icon[0]) >= 0x80; }

PublishNode* Find(PublishSnapshot* snap, const std::string& id) {
  for (PublishNode& n : snap->nodes) if (n.id == id) return &n;
  return nullptr;
}

bool Execute(PublishSnapshot* snap, const ApplyAction& a) {
  auto parent_there = [&]() { return Find(snap, Strip(a.parent)) != nullptr; };
  switch (a.kind) {
    case ApplyAction::Kind::kCreate: {
      if (Find(snap, a.id) || !parent_there()) return false;
      PublishNode n = a.type == "pin" ? Pin(a.id, a.parent, BrowserUrl(a.url), BrowserTitle(a.title)) : Group(a.id, a.type, a.parent, a.name);
      if (a.type == "pin") n.snooze = a.snooze;
      n.icon = a.type == "space" && BrowserIcon(a.icon) ? a.icon : std::string();
      snap->nodes.push_back(std::move(n));
      return true;
    }
    case ApplyAction::Kind::kMove: {
      PublishNode* n = Find(snap, a.id);
      if (!n || !parent_there() || IsBelow(*snap, Strip(a.parent), a.id)) return false;
      n->parent = a.parent;
      if (n->type == "pin" && IsFav(a.parent)) n->snooze = 0;
      return true;
    }
    case ApplyAction::Kind::kSetMeta: {
      PublishNode* n = Find(snap, a.id);
      if (!n) return false;
      n->name = a.name;
      if (n->type == "space" && (a.icon.empty() || BrowserIcon(a.icon))) n->icon = a.icon;
      return true;
    }
    case ApplyAction::Kind::kSetContent: {
      PublishNode* n = Find(snap, a.id);
      if (!n) return false;
      if (a.url_changed) n->url = BrowserUrl(a.url);
      if (a.title_changed) n->title = BrowserTitle(a.title);
      if (a.snooze_changed) {
        if (a.snooze && IsFav(n->parent)) return false;
        n->snooze = a.snooze;
      }
      return true;
    }
    case ApplyAction::Kind::kRemoveEmpty:  // only for a host that has opted in (ApplyOptions::evidence): none of these scenarios does
      return false;
    case ApplyAction::Kind::kUnpin:  // only for a pin another computer holds as an open tab: no scenario here has one (apply_test.cc plays it)
      return false;
    case ApplyAction::Kind::kRemove: {
      if (!Find(snap, a.id)) return false;
      const PublishSnapshot before = *snap;
      snap->nodes.erase(std::remove_if(snap->nodes.begin(), snap->nodes.end(), [&](const PublishNode& n) { return IsBelow(before, n.id, a.id); }), snap->nodes.end());
      return true;
    }
    case ApplyAction::Kind::kOrder: {
      std::vector<size_t> slots;
      std::vector<std::string> old;
      for (size_t i = 0; i < snap->nodes.size(); ++i) if (snap->nodes[i].parent == a.parent) { slots.push_back(i); old.push_back(snap->nodes[i].id); }
      std::set<std::string> members(old.begin(), old.end()), named(a.order.begin(), a.order.end());
      for (const std::string& id : a.order) if (!members.count(id)) return false;
      if (named.size() != a.order.size()) return false;
      std::vector<std::string> next = a.order;
      std::string before;
      for (const std::string& id : old) {
        if (named.count(id)) { before = id; continue; }
        const auto at = before.empty() ? next.begin() : std::find(next.begin(), next.end(), before) + 1;
        before = *next.insert(at, id);
      }
      std::vector<PublishNode> placed;
      for (const std::string& id : next) placed.push_back(*Find(snap, id));
      for (size_t k = 0; k < slots.size(); ++k) snap->nodes[slots[k]] = placed[k];
      return true;
    }
  }
  return false;
}
// ---- The computers ----
// One computer: the stores of its Hub (device + hub + files), or of its joined replica, whichever it is now. The members `hub` and `join` are what the model rounds below call.
struct World {
  OpenSslCrypto* provider;
  std::string name;
  Bytes scalar;                          // this computer's device key (the same through every move: the device keeps its id)
  std::unique_ptr<MemoryStore> device, journal, replica_store;
  MemoryBlobStore files;
  std::unique_ptr<DesktopHub> hub;
  std::unique_ptr<DesktopReplica> join;
  Json prompt;
  World* target = nullptr;               // the computer this one's replica talks to (its Hub)
  bool up = true;                        // the Hub answers it
  int fail_every = 0;
  size_t requests = 0, refused = 0;
  std::string last_refusal;

  World(OpenSslCrypto* p, std::string n, uint8_t fill) : provider(p), name(std::move(n)), scalar(32, fill) {
    device = std::make_unique<MemoryStore>(); journal = std::make_unique<MemoryStore>(); replica_store = std::make_unique<MemoryStore>();
  }
  DesktopHub::Config HubConfig(MemoryStore* dev, MemoryStore* jr) {
    DesktopHub::Config config;
    config.crypto = provider->table();
    config.device_store = dev->table();
    config.hub_store = jr->table();
    config.blobs = &files;
    config.now = Now;
    config.events = DesktopHub::TextEvents([this](const std::string& kind, const std::string& json) { if (kind == "pairing") prompt = ParseJson(json); }, nullptr);
    return config;
  }
  void FoundHub() {
    hub = std::make_unique<DesktopHub>(HubConfig(device.get(), journal.get()));
    Check(Ok(hub->Open(scalar)), name + " founds the Hub");
    Check(Ok(hub->Call("confirmKit", Json::MakeObject())), "its Recovery Kit is saved");
  }
  DesktopReplica::Config ReplicaConfig(MemoryStore* store) {
    return DesktopReplica::Config{
        .crypto = provider->table(), .store = store->table(),
        .transport = [this](const DesktopHubRoute&, const HttpRequest& request) {
          ++requests;
          if (!up || !target || !target->hub || !target->hub->opened() || (fail_every && requests % static_cast<size_t>(fail_every) == 0)) return HttpResponse{.status = 0, .headers = {}, .body = {}};
          HttpRequest wire = request;
          wire.headers.clear();
          for (const auto& [k, v] : request.headers) { std::string lower = k; for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); wire.headers[lower] = v; }
          HttpResponse answer = target->hub->Handle(wire, false);
          std::map<std::string, std::string> lowered;
          for (const auto& [k, v] : answer.headers) { std::string lower = k; for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); lowered[lower] = v; }
          answer.headers = lowered;
          return answer;
        },
        .now = Now, .allow_loopback = true};
  }
  Json Call(const std::string& action, const Json& args = Json::MakeObject()) { return hub->Call(action, args); }
  // Joins `hub_world`'s Hub (the pairing a joined Mac does).
  void Join(World* hub_world) {
    target = hub_world;
    join = std::make_unique<DesktopReplica>(ReplicaConfig(replica_store.get()));
    Check(Ok(join->Open()), name + " opens");
    Json route = Json::MakeObject();
    route.Set("k", "ip"); route.Set("host", "127.0.0.1"); route.Set("port", 4242);
    Json routes = Json::MakeArray();
    routes.Push(route);
    Json args = Json::MakeObject();
    args.Set("routes", routes);
    const Json code = hub_world->Call("pairingCode", args);
    Check(Ok(code), "a pairing code");
    const Json pending = join->PairStart(S(code, "url"), name);
    Check(S(pending, "state") == "pending", "pairing waits");
    Json approve = Json::MakeObject();
    approve.Set("pairingId", S(hub_world->prompt, "pairingId"));
    Check(Ok(hub_world->Call("approve", approve)), "the Hub computer approves");
    Check(S(join->PairPoll(), "state") == "approved", name + " is a member");
    Json synced;
    for (int i = 0; i < 20; ++i) { synced = join->Sync(); if (Ok(synced)) break; }
    Check(Ok(synced), "the first pull: " + CanonicalJson(synced));
  }
  std::map<std::string, HubNode> HubTree() { return HubNodes(Call("tree")); }
};

struct Phone {
  OpenSslCrypto* provider;
  Crypto crypto;
  MemoryStore store;
  std::unique_ptr<DeviceCore> core;
  std::unique_ptr<HubClient> client;
  World* target = nullptr;
  bool drop_answers = false;   // the Hub takes what it is sent and the answer never arrives
  size_t sent = 0;
  explicit Phone(OpenSslCrypto* p) : provider(p), crypto(p->table()) {
    core = std::make_unique<DeviceCore>(p->table(), store.table());
    const KeyPair key = crypto.Generate();
    core->SetDeviceKey(key.handle, key.public_key);
    client = std::make_unique<HubClient>(&crypto, core.get(), [this](const HttpRequest& r) {
      if (!target || !target->hub || !target->hub->opened()) return HttpResponse{.status = 0, .headers = {}, .body = {}};
      HttpRequest received = r;
      received.headers.clear();
      for (const auto& h : r.headers) { std::string name = h.first; for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); received.headers[name] = h.second; }
      if (r.method == "POST" && r.target == "/v2/ops") ++sent;
      HttpResponse answer = target->hub->Handle(received, false);
      if (drop_answers && r.method == "POST") return HttpResponse{.status = 0, .headers = {}, .body = {}};
      return answer;
    }, Now);
  }
  void Pair(World* hub_world) {
    target = hub_world;
    Json route = Json::MakeObject();
    route.Set("k", "ip"); route.Set("host", "127.0.0.1"); route.Set("port", 1);
    Json routes = Json::MakeArray();
    routes.Push(route);
    Json args = Json::MakeObject();
    args.Set("routes", routes);
    const Json code = hub_world->Call("pairingCode", args);
    Check(Ok(code), "a pairing code for the phone");
    const Json started = client->PairStart(S(code, "url"), "Phone", "ios");
    Check(Ok(started), "the phone sends its request");
    Json approve = Json::MakeObject();
    approve.Set("pairingId", S(hub_world->prompt, "pairingId"));
    Check(Ok(hub_world->Call("approve", approve)), "the person approves the phone");
    Check(S(client->PairPoll(), "state") == "approved", "the phone is a member");
  }
  // A pin the phone makes (a command of its own, through the core).
  Json MakePin(const std::string& id, const std::string& parent) {
    Json op = Json::MakeObject();
    op.Set("op", "node.create"); op.Set("id", id); op.Set("type", "pin"); op.Set("parent", parent); op.Set("pos", "n" + id.substr(id.size() - 1));
    Json content = Json::MakeObject();
    content.Set("url", "https://phone.example.com/" + id); content.Set("title", "Phone " + id);
    op.Set("content", content);
    Json ops = Json::MakeArray();
    ops.Push(op);
    Json cmd = Json::MakeObject();
    Json actor = Json::MakeObject();
    actor.Set("type", "user");
    cmd.Set("id", "cmd-" + id); cmd.Set("actor", actor); cmd.Set("ops", ops);
    return core->Command(cmd);
  }
  std::string Hash() { return S(core->StateHash(false), "hash"); }
};

int g_moves = 0;
std::string UuidFor(int n) { char buf[64]; std::snprintf(buf, sizeof(buf), "00000000-0000-4000-8000-%012d", n); return buf; }
Json Obj1(const char* k, Json v) { Json o = Json::MakeObject(); o.Set(k, std::move(v)); return o; }


// One move of the Hub, in the steps of docs/design/hub-switch.md 4.3, so a test can stop between any two and restart a side. The calls that are the account service's are the
// test's (a fake account row: `owner`).
bool Accepting(World* w) { return w->hub && w->hub->opened() && !w->hub->hub()->hub().frozen(); }

struct MoveRun {
  World *from, *to;
  Phone* phone = nullptr;
  std::string move_id;
  Json record, bootstrap, error_body;
  std::vector<Json> moves;
  std::string error;
  std::unique_ptr<MemoryStore> new_device, new_journal;
  Bytes scalar;
  MoveRun(World* f, World* t, Phone* p = nullptr) : from(f), to(t), phone(p), move_id(UuidFor(++g_moves)) {}

  // 2: B asks A to get ready; the same call again is answered the same.
  bool Begin() {
    Json begin = Json::MakeObject();
    begin.Set("v", 2); begin.Set("moveId", move_id); begin.Set("installation", std::string(64, 'a')); begin.Set("name", to->name); begin.Set("routes", Json::MakeArray());
    const Json r = to->join->HubCall("POST", "/v2/hub/move/begin", CanonicalJson(begin));
    error_body = r.Get("body") ? *r.Get("body") : Json();
    if (!r.Get("status") || r.Get("status")->as_int() != 200) { error = S(error_body, "error"); return false; }
    return true;
  }
  bool Freeze() {
    const Json r = to->join->HubCall("POST", "/v2/hub/move/freeze", CanonicalJson(Obj1("moveId", Json(move_id))));
    return r.Get("status") && r.Get("status")->as_int() == 200;
  }
  // 6, 7: A makes its checkpoint and the record, and (the account service took the offer) says so.
  bool Offer() {
    const Json made = from->Call("moveFreeze");
    if (!Ok(made)) { error = S(made, "error"); return false; }
    record = *made.Get("record");
    Json args = Json::MakeObject();
    args.Set("moveId", move_id);
    Json host = Json::MakeObject();
    host.Set("devices", Json::MakeObject()); host.Set("deletedProfiles", Json::MakeArray());
    args.Set("host", host);
    return Ok(from->Call("moveOffered", args));
  }
  // 8: B reads the status, pulls to the head and reads the checkpoint.
  bool Read(bool pull = true) {
    const Json status = to->join->HubCall("GET", "/v2/hub/move/status?id=" + move_id, std::string());
    const Json* body = status.Get("body");
    if (!body || S(*body, "state") != "offered") { error = body ? S(*body, "state") : "NO_ANSWER"; return false; }
    moves.clear();
    for (const Json& m : body->Get("moves")->items()) moves.push_back(m);
    if (pull) for (int i = 0; i < 30; ++i) { const Json pulled = to->join->SyncPull(); if (Ok(pulled) && pulled.Get("complete") && pulled.Get("complete")->as_bool()) break; }
    const Json boot = to->join->HubCall("GET", "/v2/bootstrap", std::string());
    if (!boot.Get("status") || boot.Get("status")->as_int() != 200) { error = "BOOTSTRAP"; return false; }
    bootstrap = *boot.Get("body");
    return true;
  }
  // 9: the staged stores (nothing is served from them).
  bool Stage() {
    new_device = std::make_unique<MemoryStore>();
    new_journal = std::make_unique<MemoryStore>();
    const Json staged = DesktopHub::StageFromReplica(to->provider->table(), to->replica_store->table(), new_device->table(), new_journal->table(), bootstrap, moves, Now());
    if (!Ok(staged)) { error = S(staged, "error"); return false; }
    scalar = DecodeBase64(S(staged, "scalar"), 32, 32);
    Check(S(staged, "device") == S(to->join->Status(), "device"), "the staged Hub is the same device as the joined computer");
    return true;
  }
  // 11, 12: B's replica closes and the staged stores open as the Hub.
  bool Swap() {
    to->scalar = scalar;  // the joined computer made its own key at pairing: it is the Hub's key now
    to->join.reset();
    to->device = std::move(new_device);
    to->journal = std::move(new_journal);
    to->hub = std::make_unique<DesktopHub>(to->HubConfig(to->device.get(), to->journal.get()));
    const Json opened = to->hub->Open(to->scalar);
    Check(Ok(opened) && S(opened, "state") == "opened", "the promoted stores open as a Hub: " + CanonicalJson(opened));
    Check(opened.Get("recoveryKitSaved") && opened.Get("recoveryKitSaved")->as_bool() && !opened.Has("kit"), "the Recovery Kit is saved and no new one is made");
    return Ok(opened);
  }
  // 13, 14: A is told, and becomes a joined computer.
  bool Demote(const std::vector<std::pair<std::string, std::string>>& links = {{"Default", "pa"}}) {
    Json args = Json::MakeObject();
    args.Set("moveId", move_id);
    Check(Ok(from->Call("moveDone", args)), "the old Hub is told");
    from->hub.reset();
    auto replica = std::make_unique<MemoryStore>();
    const auto route = DesktopHubRoute::Parse("127.0.0.1", 4242, true);
    const Json demoted = DesktopReplica::StageFromHub(from->provider->table(), from->device->table(), replica->table(), from->scalar, record, *route, links, Now());
    if (!Ok(demoted)) { error = S(demoted, "error"); return false; }
    from->replica_store = std::move(replica);
    from->journal = std::make_unique<MemoryStore>();
    from->target = to;
    from->join = std::make_unique<DesktopReplica>(from->ReplicaConfig(from->replica_store.get()));
    const Json reopened = from->join->Open();
    Check(Ok(reopened) && S(reopened, "phase") == "ready", "the old Hub opens as a joined computer: " + CanonicalJson(reopened));
    return Ok(reopened) && S(reopened, "phase") == "ready";
  }
  // The phone asks the new Hub for the records and follows.
  bool PhoneFollows() {
    if (!phone) return true;
    Json a = Json::MakeArray();
    a.Push(phone->core->device_id());
    const Json handover = to->hub->hub()->Call("handover", a, Now());
    Check(Ok(handover), "the handover");
    std::vector<Json> mv, ms;
    for (const Json& m : handover.Get("moves")->items()) mv.push_back(m);
    for (const Json& m : handover.Get("membership")->items()) ms.push_back(m);
    const Json followed = phone->core->AcceptHubMoves(mv, ms);
    Check(Ok(followed), "the phone follows the Hub: " + CanonicalJson(followed));
    phone->target = to;
    return Ok(followed);
  }
  bool All() {
    if (!Begin() || !Freeze() || !Offer() || !Read() || !Stage() || !Swap() || !Demote()) return false;
    return PhoneFollows();
  }
};
struct Mac {
  std::string tag;
  std::string profile;                 // the Profile it shares with the Hub
  PublishSnapshot snap;                // the linked Profile's nodes as the collector reads them (its own name for the Profile)
  std::string record;                  // published.json
  std::set<std::string> linked;
  bool joined = false;
  bool snoozes = false;
  int next = 0;
  size_t sent = 0, applied = 0, kept = 0, spaces_deleted = 0;
  bool send_held = false;                   // a send that would trash a large part of a Profile waits for the person (publisher.h: CountDropped)
  ApprovedRemovals send_confirmed;          // what the person agreed to remove ("Remove them")

  PublishSnapshot View(const std::map<std::string, HubNode>* hub) const {
    PublishSnapshot out = snap;
    out.covered = linked;
    if (joined && hub) {
      const Published rec = Published::Parse(record);
      MatchProfileText(&out, *hub, linked, g_apply.profile_names ? &rec : nullptr);
    }
    out.keep_profile_places = joined;  // as the browser's send does (a joined Mac never writes a Profile)
    return out;
  }
  std::string NewId(const char* kind) { return tag + "_" + kind + std::to_string(++next); }
  // The nodes with this parent, in the order shown.
  std::vector<size_t> Kids(const std::string& parent) const {
    std::vector<size_t> out;
    for (size_t i = 0; i < snap.nodes.size(); ++i) if (snap.nodes[i].parent == parent) out.push_back(i);
    return out;
  }
  void InsertAt(PublishNode node, const std::string& parent) {
    const std::vector<size_t> kids = Kids(parent);
    const size_t at = Pick(kids.size() + 1);
    const size_t index = at < kids.size() ? kids[at] : (kids.empty() ? snap.nodes.size() : kids.back() + 1);
    snap.nodes.insert(snap.nodes.begin() + static_cast<long>(index), std::move(node));
  }
  // Only the shared Profile's nodes are edited (the Hub Mac's other Profile stays as it is).
  std::vector<std::string> Holders() const {
    std::vector<std::string> out;
    for (const PublishNode& n : snap.nodes) if ((n.type == "space" || n.type == "folder") && IsBelow(snap, n.id, profile)) out.push_back(n.id);
    return out;
  }
  std::vector<std::string> Of(const char* type) const {
    std::vector<std::string> out;
    for (const PublishNode& n : snap.nodes) if (n.type == type && IsBelow(snap, n.id, profile)) out.push_back(n.id);
    return out;
  }
  std::string SpaceOf(std::string id) const {
    for (int step = 0; step < 300; ++step) {
      const PublishNode* n = nullptr;
      for (const PublishNode& x : snap.nodes) if (x.id == id) n = &x;
      if (!n) return std::string();
      if (n->type == "space") return id;
      id = n->parent;
    }
    return std::string();
  }
  // One edit by the person.
  void Edit() {
    const std::string n = std::to_string(++next);
    if (g_apply.profile_names && Pick(14) == 0) {  // the person renames the Profile (docs/design/mac-to-mac-sync.md section 5)
      if (PublishNode* node = Find(&snap, profile)) node->name = "Profile " + tag + n;
      return;
    }
    const std::vector<std::string> holders = Holders(), pins = Of("pin"), folders = Of("folder"), spaces = Of("space");
    switch (Pick(snoozes ? 15 : 13)) {
      case 0:
        InsertAt(Group(NewId("sp"), "space", profile, "Space " + tag + n), profile);
        break;
      case 1:
        if (!holders.empty()) { const std::string parent = OneOf(holders); InsertAt(Group(NewId("fo"), "folder", parent, "Folder " + tag + n), parent); }
        break;
      case 2: case 3:
        if (!holders.empty()) {
          const std::string parent = Pick(6) == 0 ? "fav:" + profile : OneOf(holders);
          InsertAt(Pin(NewId("pi"), parent, "https://" + tag + n + ".example.com/", "Page " + tag + n), parent);
        }
        break;
      case 4: case 5:
        if (!pins.empty()) {
          const std::string id = OneOf(pins);
          PublishNode moved = *Find(&snap, id);
          snap.nodes.erase(std::find_if(snap.nodes.begin(), snap.nodes.end(), [&](const PublishNode& x) { return x.id == id; }));
          moved.parent = Pick(3) == 0 && !holders.empty() ? moved.parent : Pick(6) == 0 || holders.empty() ? "fav:" + profile : OneOf(holders);
          if (IsFav(moved.parent)) moved.snooze = 0;
          const std::vector<size_t> kids = Kids(moved.parent);
          const size_t at = Pick(kids.size() + 1);
          snap.nodes.insert(snap.nodes.begin() + static_cast<long>(at < kids.size() ? kids[at] : (kids.empty() ? snap.nodes.size() : kids.back() + 1)), moved);
        }
        break;
      case 6:
        if (!folders.empty()) {
          const std::string id = OneOf(folders);
          std::vector<std::string> places;
          for (const std::string& h : holders) if (SpaceOf(h) == SpaceOf(id) && !IsBelow(snap, h, id)) places.push_back(h);
          if (places.empty()) break;
          PublishNode moved = *Find(&snap, id);
          snap.nodes.erase(std::find_if(snap.nodes.begin(), snap.nodes.end(), [&](const PublishNode& x) { return x.id == id; }));
          moved.parent = OneOf(places);
          InsertAt(moved, moved.parent);
        }
        break;
      case 7: {
        std::vector<std::string> all = pins;
        all.insert(all.end(), holders.begin(), holders.end());
        if (all.empty()) break;
        PublishNode* node = Find(&snap, OneOf(all));
        if (node->type == "pin") { if (Pick(2)) node->url = BrowserUrl("https://edited" + tag + n + ".example.com"); else node->title = "Title " + tag + n; }
        else node->name = "Name " + tag + n;
        break;
      }
      case 8: case 9:
        if (!pins.empty()) {
          const std::string id = OneOf(pins);
          snap.nodes.erase(std::find_if(snap.nodes.begin(), snap.nodes.end(), [&](const PublishNode& x) { return x.id == id; }));
        }
        break;
      case 10:
        if (!folders.empty()) {
          const std::string id = OneOf(folders);
          const PublishSnapshot before = snap;
          snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [&](const PublishNode& x) { return IsBelow(before, x.id, id); }), snap.nodes.end());
        }
        break;
      case 11: {  // reorder: one node to another place in its own list
        if (snap.nodes.size() < 3) break;
        const PublishNode& pick = snap.nodes[Pick(snap.nodes.size())];
        if (pick.type == "profile" || !IsBelow(snap, pick.id, profile)) break;
        const std::string id = pick.id, parent = pick.parent;
        PublishNode moved = pick;
        snap.nodes.erase(std::find_if(snap.nodes.begin(), snap.nodes.end(), [&](const PublishNode& x) { return x.id == id; }));
        const std::vector<size_t> kids = Kids(parent);
        const size_t at = Pick(kids.size() + 1);
        snap.nodes.insert(snap.nodes.begin() + static_cast<long>(at < kids.size() ? kids[at] : (kids.empty() ? snap.nodes.size() : kids.back() + 1)), moved);
        break;
      }
      case 12:  // Delete Space: the Space with everything it holds, never the Profile's last one
        if (spaces.size() > 1) {
          const std::string id = OneOf(spaces);
          const PublishSnapshot before = snap;
          snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [&](const PublishNode& x) { return IsBelow(before, x.id, id); }), snap.nodes.end());
          ++spaces_deleted;
          ++g_space_deletes;
        }
        break;
      default:
        if (!pins.empty()) {
          PublishNode* pin = Find(&snap, OneOf(pins));
          if (!IsFav(pin->parent)) pin->snooze = Pick(3) ? kLater + static_cast<int64_t>(Pick(1000)) : 0;
        }
        break;
    }
  }
};

// What the host does before a send (mac_sync.cc, phone_sync.cc): a send that would trash a mass of a Profile waits for the person, unless that Profile was confirmed.
bool SendMayGo(Mac* m, const PublishSnapshot& view) {
  m->send_held = false;
  if (!g_apply.hold_mass_removals) return true;
  for (const DroppedCount& count : CountDropped(view, Published::Parse(m->record))) {
    if (count.mass() && !RemovalApproved(m->send_confirmed, count.profile, count.ids)) m->send_held = true;
  }
  return !m->send_held;
}

// The Hub Mac's round, as PhoneSync does it: apply what the Hub has that the browser lacks, then publish.
struct Counts { size_t actions = 0, ops = 0; };
Counts HubRound(World* w, Mac* m, bool failing) {
  Counts c;
  for (int again = 0; again < 3; ++again) {
    const std::string tree = w->hub->CallText("tree", "{}");
    const std::map<std::string, HubNode> nodes = HubNodesOfAnswer(tree);
    PublishSnapshot snap = m->View(nullptr);
    const Published rec = Published::Parse(m->record);
    const ApplyPlan plan = PlanApply(snap, rec, nodes, g_apply);
    Check(plan.error.empty(), m->tag + ": the plan is made");
    std::vector<bool> done;
    for (size_t i = 0; i < plan.actions.size(); ++i) done.push_back(!(failing && Pick(3) == 0) && Execute(&m->snap, plan.actions[i]));
    c.actions += plan.actions.size();
    for (const ApplyAction& a : plan.actions) g_space_removals += a.kind == ApplyAction::Kind::kRemove && a.type == "space";
    for (const ApplySkip& s : plan.skipped) if (s.reason == "KEPT" || s.reason == "KEPT_PURGED") ++m->kept;
    m->record = RecordTextAfterApply(plan, m->record, done, m->View(nullptr));
    if (!SendMayGo(m, m->View(nullptr))) break;
    const PublishResult result = PublishNow(m->View(nullptr), m->record, std::string(), [w](const std::string& a, const std::string& b) { return w->hub->CallText(a, b); });
    if (result.error.rfind("COMMAND_REFUSED", 0) == 0) ++w->refused;
    m->record = result.record;
    c.ops += result.ops;
    if (!result.apply_owed && std::all_of(done.begin(), done.end(), [](bool d) { return d; })) break;
    failing = false;
  }
  return c;
}

// The joined Mac's round, as MacSync does it: a pull; if it reached the Hub, apply what it found and publish, through the replica. Nothing is sent after a pull that did not.
bool PullAll(World* w) {
  for (int i = 0; i < 12; ++i) {
    const Json pulled = w->join->SyncPull();
    if (!Ok(pulled)) { if (w->up && !w->fail_every && std::getenv("CRESCENT_TWO_DESKTOP_DEBUG")) std::fprintf(stderr, "pull failed: %s\n", CanonicalJson(pulled).c_str()); return false; }
    if (pulled.Get("complete") && pulled.Get("complete")->is_bool() && pulled.Get("complete")->as_bool()) return true;
  }
  return false;
}
Counts JoinedRound(World* w, Mac* m, bool failing) {
  Counts c;
  if (!PullAll(w)) return c;  // the Hub did not answer: nothing is queued
  if (m->linked.empty()) return c;  // no Profile is linked (it was let go of): there is nothing to read, apply or send (mac_sync.cc: LinkedFolders().empty())
  for (int again = 0; again < 3; ++again) {
    const std::string tree = w->join->CallText("tree", "{}");
    const std::map<std::string, HubNode> nodes = HubNodesOfAnswer(tree);
    PublishSnapshot snap = m->View(&nodes);
    const Published rec = Published::Parse(m->record);
    ApplyOptions options = g_apply;
    options.adopt_profile_names = g_apply.profile_names;  // a joined Mac first makes the Hub's name its own
    const ApplyPlan plan = PlanApply(snap, rec, nodes, options);
    Check(plan.error.empty(), m->tag + ": the plan is made");
    std::vector<bool> done;
    for (size_t i = 0; i < plan.actions.size(); ++i) done.push_back(!(failing && Pick(3) == 0) && Execute(&m->snap, plan.actions[i]));
    c.actions += plan.actions.size();
    for (const ApplyAction& a : plan.actions) g_space_removals += a.kind == ApplyAction::Kind::kRemove && a.type == "space";
    for (const ApplySkip& s : plan.skipped) if (s.reason == "KEPT" || s.reason == "KEPT_PURGED") ++m->kept;
    m->record = RecordTextAfterApply(plan, m->record, done, m->View(&nodes));
    // What an earlier failed send left in the outbox goes out with this one: it counts as sent, since the Hub Mac has not seen it yet.
    const Json waiting = w->join->Status();
    c.ops += static_cast<size_t>(std::max<int64_t>(0, waiting.Get("pending") && waiting.Get("pending")->is_int() ? waiting.Get("pending")->as_int() : 0));
    if (!SendMayGo(m, m->View(&nodes))) break;
    const PublishResult result = PublishNow(m->View(&nodes), m->record, std::string(), [w](const std::string& a, const std::string& b) {
      const std::string answer = w->join->CallText(a, b);
      if (a == "command" && answer.find("\"ok\":false") != std::string::npos) std::fprintf(stderr, "refused command: %s -> %s\n", b.c_str(), answer.c_str());
      return answer;
    });
    if (result.error.rfind("COMMAND_REFUSED", 0) == 0) { ++w->refused; std::fprintf(stderr, "refused: %s\n", result.error.c_str()); w->last_refusal = m->record; }
    if (!result.error.empty() && std::getenv("CRESCENT_TWO_DESKTOP_DEBUG")) std::fprintf(stderr, "joined send: %s (ops %zu)\n", result.error.c_str(), result.ops);
    m->record = result.record;
    c.ops += result.ops;
    if (!result.apply_owed && std::all_of(done.begin(), done.end(), [](bool d) { return d; })) break;
    failing = false;
  }
  return c;
}

// ---- The scenes ----
struct Cluster {
  OpenSslCrypto provider;
  World a{&provider, "A", 0x42}, b{&provider, "B", 0x43};
  Mac ma, mb;                 // the model browsers of A and of B
  std::unique_ptr<Phone> p;
  std::string scene;
  World* hub_world = &a;      // who is the Hub now, and the model of each
  World* client_world = &b;
  Mac* hub_mac = &ma;
  Mac* client_mac = &mb;

  // A founds the Hub with a Profile, B joins and links it, they settle; a phone pairs.
  void Build(bool phone = true, bool with_file = true) {
    g_scenario = scene;
    ma.tag = "h"; mb.tag = "j";
    ma.profile = mb.profile = "pa";
    ma.linked = {"pa"};
    ma.snap.nodes = {Group("pa", "profile", "root", "Work"), Group("pa_s1", "space", "pa", "Home"), Group("pa_s2", "space", "pa", "Reading"), Group("pa_f1", "folder", "pa_s1", "Docs"),
                     Pin("pa_a", "pa_s1", "https://example.com/a", "A"), Pin("pa_b", "pa_f1", "https://example.com/b", "B"), Pin("pa_fav", "fav:pa", "https://example.com/fav", "Fav")};
    a.FoundHub();
    HubRound(&a, &ma, false);
    b.Join(&a);
    const std::map<std::string, HubNode> before = a.HubTree();
    mb.linked = {"pa"};
    mb.joined = true;
    mb.snap.nodes = ma.snap.nodes;
    const LinkResult seeded = LinkBaseline("", "pa", mb.View(&before), before);
    Check(seeded.error.empty(), "the baseline is made");
    mb.record = seeded.record;
    Check(Ok(b.join->LinkProfile("Default", "pa")), "the Profile is linked");
    for (int i = 0; i < 4; ++i) { JoinedRound(&b, &mb, false); HubRound(&a, &ma, false); }
    if (with_file) {  // a saved page's file on the Hub
      const Bytes sealed = ToBytes("a sealed saved page, as the Hub keeps it");
      Check(a.files.Put(Hex(a.hub->hub()->hub().blobs() ? Crypto(provider.table()).Sha256(sealed) : Bytes()), sealed), "a file on the Hub");
    }
    if (phone) {
      p = std::make_unique<Phone>(&provider);
      p->Pair(&a);
      Check(Ok(p->client->Sync()), "the phone's first sync");
    }
  }
  // After a move: who is the Hub, and the models' roles.
  void Swapped() {
    std::swap(hub_world, client_world);
    std::swap(hub_mac, client_mac);
    hub_mac->joined = false;
    client_mac->joined = true;
  }
  std::string HubHash(World* w) { return S(w->hub->core()->StateHash(false), "hash"); }
  std::string ReplicaHash(World* w) { return CanonicalJson(ParseJson(w->join->CallText("tree", "{}"))); }
  void Settle(int rounds = 4) {
    for (int i = 0; i < rounds; ++i) { JoinedRound(client_world, client_mac, false); HubRound(hub_world, hub_mac, false); }
  }
  // The tree of the Hub and of the joined computer are the same, and so are the models' pins.
  void Same(const std::string& what) {
    for (int i = 0; i < 6; ++i) { PullAll(client_world); }
    Check(CanonicalJson(ParseJson(hub_world->hub->CallText("tree", "{}"))) == ReplicaHash(client_world), what + ": the joined computer's tree is the Hub's");
    std::set<std::string> hub_ids, client_ids;
    for (const PublishNode& n : hub_mac->snap.nodes) hub_ids.insert(n.id);
    for (const PublishNode& n : client_mac->snap.nodes) client_ids.insert(n.id);
    Check(hub_ids == client_ids, what + ": both browsers hold the same nodes");
  }
};

// The rows of entry sync, and what is kept beside the state of them (entry_rows.h), as `text` answers `entryRecords`.
EntryVault EntriesOf(const std::string& text) {
  EntryVault vault;
  Check(ReadEntryRecords(text, {}, &vault), "the entry rows: " + text);
  return vault;
}
// The arguments of `entryCommand` for a new value over the row of `key` as it is in `vault`.
std::string EntryArguments(World* w, const EntryVault& vault, const std::string& key, const std::string& value, int number) {
  EntryStep step;
  step.key = key;
  step.action = EntryStep::Action::kSend;
  step.value = value;
  step.here = EntryVersion(Crypto(w->provider->table()), value);
  if (const auto row = vault.records.find(key); row != vault.records.end()) {
    step.record = row->second.version;
    step.record_seq = row->second.seq;
  }
  std::string args;
  Check(EntryCommandArguments(step, vault.vault, std::string(32, 'a') + "." + std::to_string(number), &args), "the arguments for " + key);
  return args;
}
bool SameEntries(const EntryVault& a, const EntryVault& b, const std::string& key) {
  const auto one = a.records.find(key), two = b.records.find(key);
  return one != a.records.end() && two != b.records.end() && one->second.version == two->second.version && one->second.seq == two->second.seq && one->second.seq > 0 &&
         one->second.unseen == two->second.unseen && one->second.seen == two->second.seen;
}

void RoundTrip() {
  Cluster c; c.scene = "round trip"; c.Build();
  c.ma.Edit(); c.ma.Edit(); c.mb.Edit();
  c.Settle();
  Check(c.p->MakePin("pp1", "pa_s1").Get("ok") != nullptr, "the phone makes a pin");
  Check(Ok(c.p->client->Sync()), "and sends it");
  c.Settle();
  // An entry row, written over by the phone, which had not seen it, and then once more by A: what is known of that goes with the move.
  const std::string entry = "cfg.panel.notes";
  Check(ReadEntryCommandAnswer(c.a.hub->CallText("entryCommand", EntryArguments(&c.a, EntriesOf(c.a.hub->CallText("entryRecords", "{}")), entry, "{\"a\":1}", 1))).confirmed, "A sends an entry");
  Json put = Json::MakeObject();
  put.Set("op", "collection.put"); put.Set("collection", "settings"); put.Set("key", entry); put.Set("value", *EntryRow("{\"a\":2}")); put.Set("scope", "all");
  Json actor = Json::MakeObject(), late = Json::MakeObject(), ops = Json::MakeArray();
  actor.Set("type", "user"); ops.Push(put); late.Set("actor", actor); late.Set("ops", ops);
  Check(Ok(c.p->core->Command(late)) && Ok(c.p->client->Sync()), "the phone writes over it");
  c.Settle();
  Check(ReadEntryCommandAnswer(c.a.hub->CallText("entryCommand", EntryArguments(&c.a, EntriesOf(c.a.hub->CallText("entryRecords", "{}")), entry, "{\"a\":4}", 3))).confirmed, "A sends it again");
  c.Settle();
  const EntryVault rows = EntriesOf(c.a.hub->CallText("entryRecords", "{}"));
  Check(SameEntries(rows, EntriesOf(c.b.join->CallText("entryRecords", "{}")), entry) && !rows.records.at(entry).unseen && rows.records.at(entry).seen.size() == 1, "both know the row, and what was seen of it since");
  const std::string before = c.HubHash(&c.a);
  const size_t file_count = c.a.files.List().size();
  MoveRun run(&c.a, &c.b, c.p.get());
  Check(run.All(), "the move: " + run.error);
  c.Swapped();
  Check(Accepting(&c.b) && !Accepting(&c.a), "exactly one Hub accepts writes: B");
  Check(c.a.join && !c.a.hub, "A is a joined computer now");
  Check(Int(run.record, "index") == 1 && Int(run.record, "upTo") == c.b.hub->hub()->hub().head(), "the record is the first, at the head");
  Check(c.HubHash(&c.b) == before, "B's Hub is A's state, byte for byte");
  Check(SameEntries(rows, EntriesOf(c.b.hub->CallText("entryRecords", "{}")), entry), "B's Hub knows the entry rows as before");
  Check(SameEntries(rows, EntriesOf(c.a.join->CallText("entryRecords", "{}")), entry), "and so does A, as a joined computer");
  // The first rounds send nothing: B publishes as a Hub (its own record), A runs as a joined computer (the Hub's record).
  const Counts first_hub = HubRound(&c.b, c.hub_mac, false);
  Check(first_hub.actions == 0 && first_hub.ops == 0, "the promoted Hub's first publish and apply make nothing (" + std::to_string(first_hub.actions) + " actions, " + std::to_string(first_hub.ops) + " ops)");
  const Counts first_join = JoinedRound(&c.a, c.client_mac, false);
  Check(first_join.actions == 0 && first_join.ops == 0, "the demoted Hub's first round makes nothing (" + std::to_string(first_join.actions) + " actions, " + std::to_string(first_join.ops) + " ops)");
  c.Settle();
  c.Same("after the move");
  // Nothing was paired again: the same members, the same device ids, the same chain.
  Check(c.p->core->hub_public_key() == c.b.hub->core()->public_key(), "the phone pinned B's key");
  Check(Ok(c.p->client->Sync()), "the phone syncs with B: " + CanonicalJson(c.p->client->Sync()));
  Check(c.p->Hash() == c.HubHash(&c.b), "the phone's state is B's");
  Check(c.a.files.List().size() == file_count, "A's files are where they were");
  // Both go on editing and syncing through the new Hub.
  c.hub_mac->Edit(); c.client_mac->Edit();
  c.Settle(6);
  c.Same("after more edits");
  Check(ReadEntryCommandAnswer(c.a.join->CallText("entryCommand", EntryArguments(&c.a, rows, entry, "{\"a\":3}", 2))).confirmed, "A sends an entry through the new Hub, over the row as it knew it before the move");
  c.Settle();
  const EntryVault after = EntriesOf(c.b.hub->CallText("entryRecords", "{}"));
  Check(SameEntries(after, EntriesOf(c.a.join->CallText("entryRecords", "{}")), entry) && after.records.at(entry).seq > rows.records.at(entry).seq, "and both know it");
  Check(c.a.join->Status().Get("phase") && S(c.a.join->Status(), "phase") == "ready", "A is ready");
}

void NoLossNoDouble() {
  Cluster c; c.scene = "no loss, no double"; c.Build();
  // e1: the Hub takes it and the answer never arrives.
  Check(Ok(c.p->MakePin("pe1", "pa_s1")), "e1 is made");
  c.p->drop_answers = true;
  c.p->client->Sync();
  c.p->drop_answers = false;
  Check(c.a.HubTree().count("pe1") == 1, "the Hub took e1");
  Check(IntOf(c.p->core->Status(), "outbox") == 1, "the phone still holds e1");
  MoveRun run(&c.a, &c.b, c.p.get());
  Check(run.Begin() && run.Freeze() && run.Offer(), "the Hub is frozen");
  // e2 while frozen: the Hub answers UNAVAILABLE, the phone keeps it.
  Check(Ok(c.p->MakePin("pe2", "pa_s1")), "e2 is made");
  const Json refused = c.p->client->Sync();
  Check(!(refused.Get("complete") && refused.Get("complete")->as_bool()), "the frozen Hub does not take it: " + CanonicalJson(refused));
  Check(c.a.HubTree().count("pe2") == 0, "and e2 is not on the old Hub");
  Check(run.Read() && run.Stage() && run.Swap() && run.Demote() && run.PhoneFollows(), "the move goes on: " + run.error);
  c.Swapped();
  const int64_t head = c.b.hub->hub()->hub().head();
  Json synced;
  for (int i = 0; i < 6; ++i) { synced = c.p->client->Sync(); if (Ok(synced) && synced.Get("complete") && synced.Get("complete")->as_bool()) break; }
  Check(Ok(synced) && synced.Get("complete")->as_bool(), "the phone's resend is answered: " + CanonicalJson(synced));
  const std::map<std::string, HubNode> tree = c.b.HubTree();
  int pe1 = 0, pe2 = 0;
  for (const auto& [id, n] : tree) { if (n.content.find("phone.example.com/pe1") != std::string::npos) ++pe1; if (n.content.find("phone.example.com/pe2") != std::string::npos) ++pe2; }
  Check(pe1 == 1, "e1 is on B once (" + std::to_string(pe1) + ")");
  Check(pe2 == 1, "e2 is on B once (" + std::to_string(pe2) + ")");
  Check(c.b.hub->hub()->hub().head() == head + 1, "only e2 took a place in B's journal (e1 was a duplicate with no seq)");
  Check(c.p->Hash() == c.HubHash(&c.b), "the phone's state is B's");
  Check(IntOf(c.p->core->Status(), "outbox") == 0, "the phone's outbox is empty");
}

void StalePhone() {
  Cluster c; c.scene = "stale phone"; c.Build();
  for (int i = 0; i < 3; ++i) c.ma.Edit();
  HubRound(&c.a, &c.ma, false);
  Check(Ok(c.p->MakePin("pq1", "pa_s1")), "the phone queues a pin while it is away");
  c.Settle();
  MoveRun run(&c.a, &c.b, c.p.get());
  Check(run.All(), "the move: " + run.error);
  c.Swapped();
  Json synced;
  for (int i = 0; i < 8; ++i) { synced = c.p->client->Sync(); if (Ok(synced) && synced.Get("complete") && synced.Get("complete")->as_bool()) break; }
  Check(Ok(synced) && synced.Get("complete")->as_bool(), "the phone catches up: " + CanonicalJson(synced));
  Check(c.b.HubTree().count("pq1") == 1, "its queued pin is on B");
  Check(c.p->Hash() == c.HubHash(&c.b), "and its state is B's");
}

void NotLevel() {
  Cluster c; c.scene = "not level"; c.Build(false, false);
  c.ma.Edit(); c.ma.Edit();
  HubRound(&c.a, &c.ma, false);          // the Hub has entries B has not pulled
  MoveRun run(&c.a, &c.b);
  Check(run.Begin() && run.Freeze() && run.Offer(), "the Hub is frozen");
  Check(run.Read(false), "B reads the checkpoint without pulling");
  Check(!run.Stage() && run.error == "NOT_LEVEL", "staging is NOT_LEVEL: " + run.error);
  Check(run.new_device->Count("core.meta") == 0 && run.new_device->Count("core.state") == 0 && run.new_journal->Count("hub.records") == 0 && run.new_journal->Count("hub.meta") == 0, "and wrote nothing");
  // B pulls and stages again: level now.
  Check(run.Read(true) && run.Stage(), "after a pull it stages: " + run.error);
}

void Refusals() {
  Cluster c; c.scene = "refusals"; c.Build();
  MoveRun run(&c.a, &c.b, c.p.get());
  Check(run.Begin(), "begin");
  Check(run.Begin(), "the same begin again is answered the same");
  // a second move of another id is refused
  MoveRun other(&c.a, &c.b);
  Check(!other.Begin() && other.error == "MOVE_IN_PROGRESS", "another move is MOVE_IN_PROGRESS: " + other.error);
  Check(Accepting(&c.a), "a prepared move does not freeze");
  Check(Ok(c.p->MakePin("pr1", "pa_s1")) && Ok(c.p->client->Sync()), "a prepared Hub takes a phone's write");
  Check(run.Freeze(), "freeze");
  Check(!Accepting(&c.a), "the Hub is frozen");
  Check(Ok(c.p->MakePin("pr2", "pa_s1")), "the phone makes another pin");
  const Json blocked = c.p->client->Sync();
  Check(!(blocked.Get("complete") && blocked.Get("complete")->as_bool()), "the frozen Hub takes no write");
  Check(c.a.HubTree().count("pr2") == 0, "pr2 is not in the journal");
  for (const char* action : {"pairingCode", "approve", "revoke", "recoveryKit", "command", "entryCommand", "purge", "compact"}) {
    Json args = Json::MakeObject();
    args.Set("device", "x"); args.Set("pairingId", "x"); args.Set("routes", Json::MakeArray()); args.Set("command", Json::MakeObject()); args.Set("profile", "p"); args.Set("through", 1); args.Set("head", 1); args.Set("commands", Json::MakeArray());
    const Json r = c.a.Call(action, args);
    Check(!Ok(r) && S(r, "error") == "MOVING", std::string("a frozen Hub refuses ") + action + ": " + CanonicalJson(r));
  }
  // reads go on
  Check(Ok(c.a.Call("status")) && Ok(c.a.Call("tree")), "the Hub's own reads go on");
  HttpRequest hello; hello.method = "GET"; hello.target = "/v2/hello";
  Check(c.a.hub->Handle(hello, false).status == 200, "and so does hello");
  // The freeze is the store's: a restart keeps it.
  c.a.hub.reset();
  c.a.hub = std::make_unique<DesktopHub>(c.a.HubConfig(c.a.device.get(), c.a.journal.get()));
  Check(Ok(c.a.hub->Open(c.a.scalar)), "A restarts");
  Check(!Accepting(&c.a) && Ok(c.a.Call("moveStatus")) && c.a.Call("moveStatus").Get("frozen")->as_bool(), "and is still frozen");
  c.p->client->Sync();
  Check(c.a.HubTree().count("pr2") == 0, "a restarted frozen Hub still takes no write");
  // A-abort: the cancel was confirmed: whole again.
  Json abort_args = Json::MakeObject();
  abort_args.Set("moveId", run.move_id);
  Check(Ok(c.a.Call("moveAbort", abort_args)) && Accepting(&c.a), "after the abort the Hub takes writes again");
  Check(Ok(c.p->client->Sync()) && c.a.HubTree().count("pr2") == 1, "and the phone's pin arrives, once");
  // A demote with changes waiting is refused, and a move for another device is not taken.
  MoveRun again(&c.a, &c.b);
  Check(again.Begin() && again.Freeze() && again.Offer() && again.Read() && again.Stage() && again.Swap(), "a second move goes as far as the swap");
  Json done = Json::MakeObject();
  done.Set("moveId", again.move_id);
  Check(Ok(c.a.Call("moveDone", done)), "moved");
  c.a.hub.reset();
  {
    DeviceCore core(c.provider.table(), c.a.device->table());
    Crypto crypto(c.provider.table());
    const KeyPair key = crypto.ImportScalar(c.a.scalar);
    core.SetDeviceKey(key.handle, key.public_key);
    Json cmd = Json::MakeObject();
    Json actor = Json::MakeObject();
    actor.Set("type", "user");
    Json op = Json::MakeObject();
    op.Set("op", "node.setMeta"); op.Set("id", "pa_s1"); Json meta = Json::MakeObject(); meta.Set("name", "Renamed"); op.Set("meta", meta);
    Json ops = Json::MakeArray(); ops.Push(op);
    cmd.Set("id", "late"); cmd.Set("actor", actor); cmd.Set("ops", ops);
    Check(Ok(core.Command(cmd)), "a command waits in the old Hub's outbox");
  }
  MemoryStore replica;
  const auto route = DesktopHubRoute::Parse("127.0.0.1", 4242, true);
  const Json refused_demote = DesktopReplica::StageFromHub(c.provider.table(), c.a.device->table(), replica.table(), c.a.scalar, again.record, *route, {{"Default", "pa"}}, Now());
  Check(!Ok(refused_demote) && S(refused_demote, "error") == "UNSENT_CHANGES", "the demote refuses an outbox that is not empty: " + CanonicalJson(refused_demote));
  Check(replica.Count("core.meta") == 0 && replica.Count("desktop.client") == 0, "and wrote nothing");
  // staging into stores that are not empty
  const Json first = DesktopHub::StageFromReplica(c.provider.table(), c.b.replica_store->table(), c.b.device->table(), c.b.journal->table(), again.bootstrap, again.moves, Now());
  Check(!Ok(first) && S(first, "error") == "STORES_NOT_EMPTY", "staging into stores that hold a Hub: " + CanonicalJson(first));
  {  // a Hub store that holds nothing but a note of a stored file (hub.blobs) is not empty either: the new Hub's notes are its own
    MemoryStore fresh_device, fresh_hub;
    Store notes(fresh_hub.table());
    notes.Begin();
    notes.PutJson("hub.blobs", std::string(64, 'a'), Json(static_cast<int64_t>(1)));
    notes.Commit();
    const Json refused = DesktopHub::StageFromReplica(c.provider.table(), c.b.replica_store->table(), fresh_device.table(), fresh_hub.table(), again.bootstrap, again.moves, Now());
    Check(!Ok(refused) && S(refused, "error") == "STORES_NOT_EMPTY", "staging into a Hub store that holds a file note: " + CanonicalJson(refused));
    Check(fresh_device.Count("core.meta") == 0, "and wrote nothing");
  }
}

// Every step of a move on both sides, with the restart a crash is, and the invariant that matters: at no point do two Hubs take writes, and the end is one of the two legal ones.
void CrashAtEveryStep() {
  const char* steps[] = {"begin", "freeze", "offered", "read", "staged", "swapped"};
  for (const char* crash : steps) {
    for (int side = 0; side < 2; ++side) {  // 0: A restarts, 1: B restarts
      Cluster c; c.scene = std::string("crash after ") + crash + (side == 0 ? " (A restarts)" : " (B restarts)"); c.Build(true, false);
      MoveRun run(&c.a, &c.b, c.p.get());
      auto restart = [&] {
        if (side == 0 && c.a.hub) {
          c.a.hub.reset();
          c.a.hub = std::make_unique<DesktopHub>(c.a.HubConfig(c.a.device.get(), c.a.journal.get()));
          Check(Ok(c.a.hub->Open(c.a.scalar)), "A reopens");
        } else if (side == 1 && c.b.join) {
          c.b.join = std::make_unique<DesktopReplica>(c.b.ReplicaConfig(c.b.replica_store.get()));
          Check(Ok(c.b.join->Open()), "B reopens");
        }
      };
      auto one_hub = [&](const std::string& when) { Check((Accepting(&c.a) ? 1 : 0) + (Accepting(&c.b) ? 1 : 0) <= 1, when + ": never two Hubs taking writes"); };
      Check(run.Begin(), "begin"); one_hub("begin"); restart();
      if (std::string(crash) != "begin") {
        Check(run.Begin(), "after a restart the same begin is answered the same");
        Check(run.Freeze(), "freeze"); one_hub("freeze"); restart();
        if (std::string(crash) != "freeze") {
          Check(run.Freeze(), "the same freeze again is answered the same");
          Check(run.Offer(), "offer: " + run.error); one_hub("offered"); restart();
          if (std::string(crash) != "offered") {
            Check(run.Read(), "read: " + run.error); one_hub("read"); restart();
            if (std::string(crash) != "read") {
              Check(run.Read() && run.Stage(), "stage: " + run.error); one_hub("staged"); restart();
              if (std::string(crash) != "staged") {
                Check(run.Read() && run.Stage(), "stage again after a restart: " + run.error);
                Check(run.Swap(), "swap"); one_hub("swapped");
              }
            }
          }
        }
      }
      // Whatever step it stopped at, the move can be finished from the state the stores are in (A: offered stays offered through a restart).
      if (!c.b.hub) {
        if (std::string(crash) == "begin" || std::string(crash) == "freeze") {
          // not offered yet: finish
          Check(run.Begin(), "begin again"); Check(run.Freeze(), "freeze again");
          if (!c.a.Call("moveStatus").Get("move")->Has("record")) Check(run.Offer(), "offer after the restart: " + run.error);
        }
        Check(run.Read() && run.Stage() && run.Swap(), "finish: " + run.error);
      }
      Check(run.Demote() && run.PhoneFollows(), "demote: " + run.error);
      c.Swapped();
      one_hub("end");
      Check(Accepting(&c.b) && !c.a.hub && c.a.join, "the end: B is the Hub, A a joined computer");
      c.Settle();
      c.Same("after the crash and the move");
      Check(Ok(c.p->client->Sync()) && c.p->Hash() == c.HubHash(&c.b), "the phone follows");
    }
  }
  // A-abort: cancelled after the offer (the account service confirmed the cancel): A whole, B never opens.
  Cluster c; c.scene = "cancel after the offer"; c.Build();
  MoveRun run(&c.a, &c.b, c.p.get());
  Check(run.Begin() && run.Freeze() && run.Offer() && run.Read() && run.Stage(), "to the staged stores");
  Check(!Accepting(&c.a), "A stays frozen until the cancel is confirmed");
  Json abort_args = Json::MakeObject();
  abort_args.Set("moveId", run.move_id);
  Check(Ok(c.a.Call("moveAbort", abort_args)) && Accepting(&c.a), "the cancel is confirmed: A is whole");
  Check(!c.b.hub && c.b.join, "B never opened its staged stores");
  c.b.join = std::make_unique<DesktopReplica>(c.b.ReplicaConfig(c.b.replica_store.get()));
  Check(Ok(c.b.join->Open()) && Ok(c.b.join->SyncPull()), "B reopens its replica and syncs");
  Check(Ok(c.p->MakePin("pc1", "pa_s1")) && Ok(c.p->client->Sync()) && c.a.HubTree().count("pc1") == 1, "A takes writes");
}

void ThereAndBackThreeTimes(uint64_t seed) {
  Cluster c; c.scene = "there and back"; c.Build();
  g_rng = seed;
  std::string last_key;
  for (int i = 1; i <= 6; ++i) {
    c.hub_mac->Edit(); c.client_mac->Edit(); c.hub_mac->Edit();
    if (i % 2) { Check(Ok(c.p->MakePin("pt" + std::to_string(i), "pa_s1")), "the phone makes a pin"); c.p->client->Sync(); }
    c.Settle(3);
    World* from = c.hub_world; World* to = c.client_world;
    MoveRun run(from, to, c.p.get());
    Check(run.All(), "move " + std::to_string(i) + ": " + run.error);
    c.Swapped();
    Check(Int(run.record, "index") == i, "the record's index is " + std::to_string(i));
    Check(c.p->core->hub_move_index() == i && c.p->core->hub_public_key() == to->hub->core()->public_key(), "the phone follows move " + std::to_string(i));
    Check(Accepting(to) && !from->hub, "one Hub: " + to->name);
    const Counts hub_round = HubRound(to, c.hub_mac, false);
    Check(hub_round.actions == 0 && hub_round.ops == 0, "move " + std::to_string(i) + ": the new Hub's first round makes nothing (" + std::to_string(hub_round.actions) + "/" + std::to_string(hub_round.ops) + ")");
    const Counts join_round = JoinedRound(from, c.client_mac, false);
    Check(join_round.actions == 0 && join_round.ops == 0, "move " + std::to_string(i) + ": the old Hub's first round makes nothing (" + std::to_string(join_round.actions) + "/" + std::to_string(join_round.ops) + ")");
    c.Settle(4);
    c.Same("after move " + std::to_string(i));
    for (int k = 0; k < 6; ++k) { const Json s = c.p->client->Sync(); if (Ok(s) && s.Get("complete") && s.Get("complete")->as_bool()) break; }
    Check(c.p->Hash() == c.HubHash(to), "the phone's state is the Hub's after move " + std::to_string(i));
  }
}

// A Profile B lacks: the Hub computer's publisher treats a Profile it covers and that has nothing as emptied by the person. The browser adds every Hub Profile first.
void MissingProfile() {
  Cluster c; c.scene = "a Profile B lacks"; c.Build(false, false);
  // The Hub has a second Profile that B did not link.
  c.ma.linked = {"pa", "pb"};
  c.ma.snap.nodes.push_back(Group("pb", "profile", "root", "Private"));
  c.ma.snap.nodes.push_back(Group("pb_s1", "space", "pb", "Mine"));
  c.ma.snap.nodes.push_back(Pin("pb_x", "pb_s1", "https://private.example.com/", "Private page"));
  HubRound(&c.a, &c.ma, false);
  Check(c.a.HubTree().count("pb_x") == 1, "the Hub has the second Profile");
  // Without the Profile, the new Hub's publisher, as the collector sets it (it covers every Profile it read, and B read none of pb): pb is left alone.
  MoveRun run(&c.a, &c.b);
  Check(run.All(), "the move: " + run.error);
  c.Swapped();
  Check(c.b.HubTree().count("pb_x") == 1, "the second Profile is on B's Hub as the move left it");
  c.mb.joined = false; c.mb.linked = {"pa"};
  const Counts without = HubRound(&c.b, &c.mb, false);
  Check(without.ops == 0 && c.b.HubTree().count("pb_x") == 1, "a publisher that does not cover it leaves it alone (" + std::to_string(without.ops) + " ops)");
  // A publisher that covers it with nothing in it (its folder is gone) trashes it: the hazard the precondition (every Hub Profile is linked first) exists for.
  c.mb.linked = {"pa", "pb"};
  c.mb.snap.nodes.push_back(Group("pb", "profile", "root", "Private"));
  c.mb.record = c.ma.record;   // the record knows pb (it came from the Hub computer)
  const Counts hazard = HubRound(&c.b, &c.mb, false);
  Check(hazard.ops > 0, "covering a Profile that holds nothing sends removals: the hazard is real (" + std::to_string(hazard.ops) + " ops)");
}

// A Hub that was made by a move deletes no file in a purge, for good (SPEC 6.10): the old Hub's journal alone knew which files earlier open tabs (since closed) named, and nothing carries that
// over. The flag is written with the staged stores, before the new Hub serves anything, and outlives compactions and later moves; a Hub that was never moved deletes as ever.
Json PageOp(const char* kind, const std::string& id, const std::string& parent, const SealedFile& page, bool hold) {
  Json op = Json::MakeObject();
  op.Set("op", "node.create"); op.Set("id", id); op.Set("type", kind); op.Set("parent", parent); op.Set("pos", "z");
  Json content = Json::MakeObject();
  content.Set("url", "https://phone.example.com/" + id); content.Set("title", "Phone " + id);
  op.Set("content", content);
  Json capture = Json::MakeObject();
  capture.Set("hash", page.hash); capture.Set("bytes", page.bytes); capture.Set("key", page.key); capture.Set("capturedAt", g_now); capture.Set("mode", "reader");
  op.Set("capture", capture);
  if (hold) op.Set("hold", true);
  return op;
}
Json IdOp(const char* name, const std::string& id) { Json op = Json::MakeObject(); op.Set("op", name); op.Set("id", id); return op; }
bool PhoneCommand(Phone* phone, std::vector<Json> ops) {
  Json list = Json::MakeArray();
  for (Json& op : ops) list.Push(std::move(op));
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  Json cmd = Json::MakeObject();
  cmd.Set("actor", actor); cmd.Set("ops", std::move(list));
  const Json made = phone->core->Command(cmd);
  Check(Ok(made), "the phone makes its change: " + CanonicalJson(made));
  return Ok(made);
}
bool KeepsFilesOf(World* w) {
  const Json history = w->Call("history");
  Check(Ok(history), "the history: " + CanonicalJson(history));
  const Json* keep = history.Get("keepFiles");
  Check(keep && keep->is_bool(), "the history says whether the Hub keeps its files: " + CanonicalJson(history));
  return keep && keep->is_bool() && keep->as_bool();
}
// The phone trashes a pin on the Hub it follows, and `w` purges it with its file named.
void TrashAndPurge(Cluster* c, World* w, const std::string& id, const SealedFile& page) {
  PhoneCommand(c->p.get(), {IdOp("node.trash", id)});
  Check(Ok(c->p->client->Sync()), "the phone trashes " + id);
  Json purge = Json::MakeObject();
  purge.Set("profile", "pa");
  purge.Set("head", IntOf(w->Call("devices"), "head"));
  Json ops = Json::MakeArray(); ops.Push(IdOp("node.purge", id));
  Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "browser");
  Json command = Json::MakeObject(); command.Set("actor", actor); command.Set("ops", ops);
  Json commands = Json::MakeArray(); commands.Push(command);
  purge.Set("commands", commands);
  Json nodes = Json::MakeArray(); nodes.Push(id);
  Json files = Json::MakeArray(); files.Push(page.hash);
  purge.Set("nodes", nodes); purge.Set("files", files);
  const Json purged = w->Call("purge", purge);
  Check(Ok(purged), "the purge of " + id + ": " + CanonicalJson(purged));
  Check(w->HubTree().count(id) == 0, id + " is purged");
}
void AMovedHubDeletesNoFile() {
  Cluster c; c.scene = "files and a move"; c.Build();
  const auto page = [&c](const char* what) {
    const SealedFile f = SealFile(c.p->crypto, c.p->core->vault(), ToBytes(what));
    Check(Ok(c.p->client->PutFile(f.hash, f.sealed)), std::string("the page is on the Hub: ") + what);
    return f;
  };
  const SealedFile first = page("a page only a pin names, purged on a Hub that was never moved");
  const SealedFile shared = page("a page an open tab named and a pin names");
  const SealedFile lone = page("a page only a pin names, purged after the move");
  const SealedFile back = page("a page only a pin names, purged after the Hub came back");
  PhoneCommand(c.p.get(), {PageOp("pin", "ph-first", "pa_s1", first, false), PageOp("pin", "ph-shared", "pa_s1", shared, false), PageOp("tab", "ph-tab", "today:pa_s1", shared, true),
                           PageOp("pin", "ph-lone", "pa_s1", lone, false)});
  Check(Ok(c.p->client->Sync()), "sent");
  PhoneCommand(c.p.get(), {IdOp("tab.close", "ph-tab")});
  Check(Ok(c.p->client->Sync()), "the tab is closed");
  c.Settle();
  // Never moved: a purge deletes the file of a pin nothing else names, exactly as before.
  Check(c.a.files.Has(first.hash) && !KeepsFilesOf(&c.a), "the Hub that was never moved keeps no flag");
  TrashAndPurge(&c, &c.a, "ph-first", first);
  Check(!c.a.files.Has(first.hash), "a Hub that was never moved deletes a pin's file in a purge, as ever");
  // The move: the new Hub is marked before it serves anything, and carries nothing else of the files.
  MoveRun run(&c.a, &c.b, c.p.get());
  Check(run.Begin() && run.Freeze() && run.Offer() && run.Read() && run.Stage(), "the move is staged: " + run.error);
  const std::optional<Json> staged = Store(run.new_device->table()).GetJson("desktop.history", "keepFiles");
  Check(staged && staged->is_bool() && staged->as_bool(), "the staged stores already say that the Hub keeps its files");
  Check(!Store(run.new_device->table()).GetJson("desktop.history", "held"), "and carry no list of files (the move sends none)");
  Check(run.Swap() && run.Demote() && run.PhoneFollows(), "the move: " + run.error);
  c.Swapped();
  Check(KeepsFilesOf(&c.b), "the promoted Hub keeps its files");
  // A purge of a pin that only the pin names (no open tab ever did): the page stays. So does the page of the pin the closed open tab shared.
  Check(c.b.files.Put(lone.hash, lone.sealed) && c.b.files.Put(shared.hash, shared.sealed), "the pages are in the new Hub's files");
  TrashAndPurge(&c, &c.b, "ph-lone", lone);
  Check(c.b.files.Has(lone.hash), "a pin-only page is not deleted by a purge of the moved Hub");
  TrashAndPurge(&c, &c.b, "ph-shared", shared);
  Check(c.b.files.Has(shared.hash), "nor is the page a closed open tab shared");
  // It outlives a compaction.
  Json compact = Json::MakeObject();
  compact.Set("profile", "pa");
  compact.Set("through", IntOf(c.b.Call("devices"), "head"));
  Check(Ok(c.b.Call("compact", compact)), "a compaction");
  Check(KeepsFilesOf(&c.b), "and the flag stays after it");
  // Back again: the Hub that comes back is made by a move too.
  PhoneCommand(c.p.get(), {PageOp("pin", "ph-back", "pa_s1", back, false)});
  Check(Ok(c.p->client->Sync()), "a pin on the new Hub");
  c.Settle(3);
  MoveRun again(&c.b, &c.a, c.p.get());
  Check(again.All(), "the move back: " + again.error);
  c.Swapped();
  Check(KeepsFilesOf(&c.a), "the Hub that came back keeps its files as well");
  Check(c.a.files.Put(back.hash, back.sealed), "the page is in the Hub's files");
  TrashAndPurge(&c, &c.a, "ph-back", back);
  Check(c.a.files.Has(back.hash), "a purge on it deletes no file either");
}

}  // namespace

int main() {
  g_apply.spaces_follow_trash = true;
  g_apply.hold_mass_removals = true;
  RoundTrip();
  NoLossNoDouble();
  StalePhone();
  NotLevel();
  Refusals();
  CrashAtEveryStep();
  for (uint64_t seed : {0x2545f4914f6cdd1dull, 0x9e3779b97f4a7c15ull}) ThereAndBackThreeTimes(seed);
  MissingProfile();
  AMovedHubDeletesNoFile();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
