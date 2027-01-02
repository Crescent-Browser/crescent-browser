// Copyright 2026 Crescent Authors. MIT License.
// Two desktops and a phone around one Hub (docs/design/mac-to-mac-sync.md, A3). The Hub Mac is a DesktopHub with a model browser that publishes and applies through the Hub's own
// facade, as PhoneSync does. The joined Mac is a DesktopReplica (a member of the Hub's vault, over the Hub's request handler, no sockets) with a second model browser that does the
// round MacSync does: pull; apply what the Hub has; publish what is the browser's, only after a pull that reached the Hub; through the replica's HubCall. A phone's commands are made
// on the Hub. Random edits on all three, offline spells, failed calls, restarts, apply actions that fail; then the three settle and the oracle is: the Hub's live tree, the Hub Mac's
// browser and the joined Mac's browser are the same (every node, its parent, its text, the order of every list), nothing was refused by the joined Mac's guard, and a round where only
// one side changed things sends nothing back. Seeds: CRESCENT_TWO_DESKTOP_SEEDS=N for more.
// Theme sync (SPEC 6.11, theme_sync.h) runs between the same two computers in its own seeds (Themes, below): model theme folders, random edits, deletions, switch changes, offline
// spells, failed writes and restarts; at rest both sets of folders agree, nothing more is sent, and sync took nothing away without keeping a copy.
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
#include <utility>
#include <vector>

#include "crescent/phone_sync_strip.h"
#include "crescent/removal_markers.h"
#include "native/core/sync/apply.h"
#include "native/core/sync/desktop.h"
#include "native/core/sync/desktop_replica.h"
#include "native/core/sync/pos.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/publisher.h"
#include "native/core/sync/store.h"
#include "native/core/sync/theme_sync.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;

namespace {
int g_failures = 0, g_checks = 0;
std::string g_scenario;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures < 40 || std::getenv("CRESCENT_TWO_DESKTOP_KEEP_GOING")) std::fprintf(stderr, "FAIL [%s] %s\n", g_scenario.c_str(), what.c_str());
  }
}
std::string S(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_string() ? v->as_string() : std::string(); }
bool Ok(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
int64_t SnoozeOf(const Json& content) { const Json* v = content.Get("snooze"); return v && v->is_int() ? v->as_int() : 0; }
constexpr int64_t kWake = 1'900'000'000'000, kLater = 1'950'000'000'000;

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
      if (!parent_there()) return false;
      // The real browser does not refuse a thing it has in another Profile (phone_sync_apply.cc, Adopt: the Hub's id is given to the new one): it makes a second copy. So does this one, and that is a failure.
      if (Find(snap, a.id)) {
        Check(false, "the " + a.type + " " + a.id + ", which this browser has, is made a second time under " + a.parent);
        if (Find(snap, a.id)->parent == a.parent) return true;  // (the same list: "made already")
      }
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
    case ApplyAction::Kind::kUnpin: {  // the page stays open as this computer's own tab, in the same Space, under an id of its own
      PublishNode* n = Find(snap, a.id);
      if (!n) return false;
      std::string space = n->type == "tab" ? n->parent.substr(n->parent.find(':') + 1) : Strip(n->parent);
      for (const PublishNode* up = Find(snap, space); up && up->type == "folder"; up = Find(snap, space)) space = up->parent;
      n->id += "-own";
      n->type = "tab";
      n->parent = "today:" + space;
      return true;
    }
    case ApplyAction::Kind::kRemoveEmpty: {
      // The host looks: it removes the Space or folder only when nothing is in it any more.
      if (!Find(snap, a.id)) return false;
      for (const PublishNode& n : snap->nodes) if (n.id != a.id && IsBelow(*snap, n.id, a.id)) return false;
      snap->nodes.erase(std::remove_if(snap->nodes.begin(), snap->nodes.end(), [&](const PublishNode& n) { return n.id == a.id; }), snap->nodes.end());
      return true;
    }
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
      if (placed.size() != slots.size()) return false;  // (a thing that is here twice)
      for (size_t k = 0; k < slots.size(); ++k) snap->nodes[slots[k]] = placed[k];
      return true;
    }
  }
  return false;
}

// ---- The Hub, the joined Mac, and a phone ----
// The random bytes of the test's crypto come from the seed of the run (SeededBytes), so that the same seed is the same history: the same ids and the same position suffixes.
uint64_t g_world_seed = 0;  // the seed of the random run being made (0: none)
uint64_t g_crypto_state = 0x243f6a8885a308d3ull;
int SeededBytes(void*, uint8_t* out, size_t len) {
  for (size_t i = 0; i < len; ++i) {
    g_crypto_state ^= g_crypto_state << 13;
    g_crypto_state ^= g_crypto_state >> 7;
    g_crypto_state ^= g_crypto_state << 17;
    out[i] = static_cast<uint8_t>(g_crypto_state >> 24);
  }
  return 0;
}
size_t g_refused_ops = 0;
std::map<std::string, size_t> g_refused_codes;  // operations the Hub's reducer refused over the run (World::CheckRefusals)
struct World {
  OpenSslCrypto provider;
  crescent_crypto seeded = [this] { crescent_crypto t = *provider.table(); t.random_bytes = SeededBytes; return t; }();
  const crescent_crypto* Table() const { return &seeded; }
  MemoryStore hub_device, hub_journal, join_device;
  std::unique_ptr<DesktopHub> hub;
  std::unique_ptr<DesktopReplica> join;
  DesktopReplica::Config join_config;
  Json prompt;
  bool up = true;          // the Hub answers the joined Mac
  int fail_every = 0;      // not 0: one request in this many gets no answer
  bool held = false;       // the joined Mac is signing out (DesktopReplica::Config::publish_held)
  size_t requests = 0, posts = 0;
  std::string last_refusal;
  size_t refused = 0;      // commands the joined Mac's guard or the Hub refused
  bool block_posts = false;  // what the joined Mac sends does not reach the Hub (reading does): its commands wait in its outbox
  int lose_acks = 0;         // not 0: the Hub takes every this-many'th send of the joined Mac and its answer is lost on the way back
  // No operation the Hub's reducer refuses is planned again against a tree that has not changed: a command that this tree must refuse is a plan that is wrong. Commands are noted as they are sent
  // (their id and operations), and what the reducer refused is looked up by that id.
  struct Refusal { std::string command; int64_t op; std::string code; };
  std::vector<Refusal> refusals_seen;
  std::map<std::string, std::vector<std::string>> command_ops;
  std::map<std::string, std::string> command_view;  // what the sender's own confirmed view looked like when it sent (a computer whose view is behind repeats a send until it has read what the Hub did)
  std::set<std::string> refused_before;
  std::string Watched(bool on_hub, const std::string& action, const std::string& args) {
    // The sender's confirmed view when it sends: "behind" when it is not what the Hub has (a computer that has not read the Hub's latest cannot know what the Hub will refuse, and may send the same again).
    std::string view_before;
    if (action == "command") {
      const std::string mine = on_hub ? hub->CallText("confirmedTree", "{}") : join->CallText("confirmedTree", "{}");
      const std::string theirs = hub->CallText("confirmedTree", "{}");
      view_before = (mine == theirs ? "level " : "behind ") + std::to_string(std::hash<std::string>()(mine)) + " hub " + std::to_string(std::hash<std::string>()(theirs));
    }
    const std::string answer = (on_hub ? hub->CallText(action, args) : join->CallText(action, args));
    if (action == "command") {
      try {
        const Json given = ParseJson(args);
        const Json* command = given.Get("command");
        const Json* ops = command ? command->Get("ops") : nullptr;
        const Json reply = ParseJson(answer);
        if (ops && ops->is_array() && reply.Get("commandId") && reply.Get("commandId")->is_string()) {
          std::vector<std::string> texts;
          for (const Json& op : ops->items()) texts.push_back(CanonicalJson(op));
          if (std::getenv("CRESCENT_TWO_DESKTOP_PLAN")) for (const std::string& text : texts) std::fprintf(stderr, "SEND %s %s\n", on_hub ? "a" : "b/c", text.substr(0, 240).c_str());
          command_ops[reply.Get("commandId")->as_string()] = std::move(texts);
          command_view[reply.Get("commandId")->as_string()] = view_before;
        }
      } catch (...) {}
    }
    CheckRefusals();
    return answer;
  }
  void CheckRefusals() {
    if (refusals_seen.empty()) return;
    const std::string stamp = std::to_string(std::hash<std::string>()(hub->CallText("confirmedTree", "{}")));
    std::vector<Refusal> later;
    for (const Refusal& r : refusals_seen) {
      const auto ops = command_ops.find(r.command);
      if (ops == command_ops.end() || r.op < 0 || static_cast<size_t>(r.op) >= ops->second.size()) { later.push_back(r); continue; }
      ++g_refused_ops;
      ++g_refused_codes[r.code];
      if (r.code == "STATE_FULL") continue;  // (a full vault may take it later)
      if (command_view[r.command].rfind("behind", 0) == 0) continue;
      // A command that was queued while the Hub's tree changed (a purge, a deletion) before it was delivered was not planned against the tree that refused it.
      if (command_view[r.command].substr(command_view[r.command].find(" hub ") + 5) != stamp) continue;
      const std::string key = ops->second[static_cast<size_t>(r.op)] + "|" + r.code + "|" + stamp + "|" + command_view[r.command];
      Check(refused_before.insert(key).second, "a refused operation is planned again against a tree that has not changed: " + key.substr(0, 200) + " (command " + r.command + ", sender view " + command_view[r.command] + ")");
      if (std::getenv("CRESCENT_TWO_DESKTOP_PLAN")) std::fprintf(stderr, "REFUSED %s %s %s view %s\n", r.command.c_str(), r.code.c_str(), ops->second[static_cast<size_t>(r.op)].substr(0, 100).c_str(), command_view[r.command].c_str());
    }
    refusals_seen = std::move(later);
  }

  void StartHub() {
    DesktopHub::Config config;
    config.crypto = Table();
    config.device_store = hub_device.table();
    config.hub_store = hub_journal.table();
    config.now = Now;
    config.events = DesktopHub::TextEvents([this](const std::string& kind, const std::string& json) {
      if (kind == "pairing") prompt = ParseJson(json);
      if (kind == "changed") {  // the operations the Hub's reducer refused (CheckRefusals)
        const Json body = ParseJson(json);
        const Json* list = body.Get("conflicts");
        if (list && list->is_array()) for (const Json& c : list->items()) if (c.Get("command") && c.Get("op") && c.Get("code")) refusals_seen.push_back({S(c, "command"), c.Get("op")->as_int(), S(c, "code")});
      }
    }, nullptr);
    hub = std::make_unique<DesktopHub>(std::move(config));
    Check(Ok(hub->Open(Bytes(32, 0x42))), "the Hub opens");
  }
  World() {
    StartHub();
    Check(Ok(hub->Call("confirmKit", Json::MakeObject())), "its Recovery Kit is saved");
    join_config = DesktopReplica::Config{
        .crypto = Table(), .store = join_device.table(),
        .transport = [this](const DesktopHubRoute&, const HttpRequest& request) {
          ++requests;
          if (!up || (fail_every && requests % static_cast<size_t>(fail_every) == 0)) return HttpResponse{.status = 0, .headers = {}, .body = {}};
          if (request.method == "POST" && request.target == "/v2/ops") {
            ++posts;
            if (block_posts) return HttpResponse{.status = 0, .headers = {}, .body = {}};
          }
          // What a listener does: header names in lower case on the way in, and a client reads them lower-cased on the way out.
          HttpRequest wire = request;
          wire.headers.clear();
          for (const auto& [k, v] : request.headers) { std::string lower = k; for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); wire.headers[lower] = v; }
          HttpResponse answer = hub->Handle(wire, false);
          std::map<std::string, std::string> lowered;
          for (const auto& [k, v] : answer.headers) { std::string lower = k; for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); lowered[lower] = v; }
          answer.headers = lowered;
          if (lose_acks && request.method == "POST" && request.target == "/v2/ops" && posts % static_cast<size_t>(lose_acks) == 0) return HttpResponse{.status = 0, .headers = {}, .body = {}};  // the Hub took it
          return answer;
        },
        .now = Now, .allow_loopback = true, .publish_held = [this] { return held; }};
    join = std::make_unique<DesktopReplica>(join_config);
  }
  Json Call(const std::string& action, const Json& args = Json::MakeObject()) { return hub->Call(action, args); }
  void Join() {
    Check(Ok(join->Open()), "the joined Mac opens");
    Json route = Json::MakeObject();
    route.Set("k", "ip"); route.Set("host", "127.0.0.1"); route.Set("port", 4242);
    Json routes = Json::MakeArray();
    routes.Push(route);
    Json args = Json::MakeObject();
    args.Set("routes", routes);
    const Json code = Call("pairingCode", args);
    Check(Ok(code), "a pairing code");
    const Json pending = join->PairStart(S(code, "url"), "Joined Mac");
    Check(S(pending, "state") == "pending", "pairing waits");
    Json approve = Json::MakeObject();
    approve.Set("pairingId", S(prompt, "pairingId"));
    Check(Ok(Call("approve", approve)), "the Hub Mac approves");
    Check(S(join->PairPoll(), "state") == "approved", "the joined Mac is a member");
    Json synced;
    for (int i = 0; i < 20; ++i) { synced = join->Sync(); if (Ok(synced)) break; }
    Check(Ok(synced), "the first pull: " + CanonicalJson(synced));
  }
  void Restart() { join = std::make_unique<DesktopReplica>(join_config); Check(Ok(join->Open()), "the joined Mac reopens"); }
  std::map<std::string, HubNode> HubTree() { return HubNodes(Call("tree")); }
  bool Command(Json command) {
    Json args = Json::MakeObject();
    args.Set("command", std::move(command));
    return Ok(Call("command", args));
  }
};

Json PhoneCommand(std::vector<Json> ops) {
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  actor.Set("name", "phone");
  Json list = Json::MakeArray();
  for (Json& op : ops) list.Push(std::move(op));
  Json command = Json::MakeObject();
  command.Set("actor", actor);
  command.Set("ops", std::move(list));
  return command;
}
Json Meta(const std::string& name) { Json m = Json::MakeObject(); m.Set("name", name); return m; }
Json Content(const std::string& url, const std::string& title) { Json c = Json::MakeObject(); c.Set("url", url); c.Set("title", title); return c; }
Json CreateOp(const std::string& id, const std::string& type, const std::string& parent, const std::string& pos, const Json& group) {
  Json op = Json::MakeObject();
  op.Set("op", "node.create"); op.Set("id", id); op.Set("type", type); op.Set("parent", parent); op.Set("pos", pos);
  op.Set(type == "pin" ? "content" : "meta", group);
  return op;
}
Json MoveOp(const std::string& id, const std::string& parent, const std::string& pos) {
  Json op = Json::MakeObject();
  op.Set("op", "node.move"); op.Set("id", id); op.Set("parent", parent); op.Set("pos", pos);
  return op;
}
Json MetaOp(const std::string& id, const std::string& name) {
  Json op = Json::MakeObject();
  op.Set("op", "node.setMeta"); op.Set("id", id); op.Set("meta", Meta(name));
  return op;
}
Json ContentOp(const std::string& id, const std::string& url, const std::string& title, int64_t snooze = 0) {
  Json op = Json::MakeObject();
  Json content = Content(url, title);
  if (snooze) content.Set("snooze", snooze);
  op.Set("op", "node.setContent"); op.Set("id", id); op.Set("content", content);
  return op;
}
Json TrashOp(const std::string& id) { Json op = Json::MakeObject(); op.Set("op", "node.trash"); op.Set("id", id); return op; }

std::string PosIn(World* w, const std::string& parent, bool first) {
  std::vector<std::pair<std::string, std::string>> kids;
  for (const auto& [id, n] : w->HubTree()) if (n.parent == parent) kids.push_back({n.pos, id});
  std::sort(kids.begin(), kids.end());
  if (kids.empty()) return PosBetween(nullptr, nullptr, "phone1");
  if (first) return PosBetween(nullptr, &kids.front().first, "phone1");
  return PosBetween(&kids.back().first, nullptr, "phone1");
}

// A Mac: its model browser, the record of what it last told the Hub, and its edits.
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
  ApprovedRemovals send_asked;              // what the held question is about
  ApprovedRemovals send_confirmed;          // what the person agreed to remove ("Remove them")
  std::map<std::string, std::string> archive;  // this computer's Archive: a closed page, and the Space it is kept under
  std::string draft_first;                     // a Space not finished, at the front of this computer's registry: the snapshot leaves it out
  size_t at_once = 0;                          // the first actions of a plan the browser makes in one round, the rest left for the next (0: all; mac_sync_policy.h: kActionsAtOnce)
  bool sends_partly = false;                   // it sends after a part too, which the browser does not do (mac_sync.cc, SendStep: what the Hub has comes first)
  bool cannot_delete_last = false;             // no other Profile here has a Space for the window to move to: Delete Space refuses a Profile's last Space (space_menu.cc)
  // Removals without questions (docs/plans/removals-without-questions.md): this computer notes every removal the person makes (PublishSnapshot::removals_noted), with a marker each, kept until the
  // send reports it carried out or kept; and moves the orphans it sees (RescueOrphans).
  bool noted = false;
  std::set<std::string> closed;  // the Profiles with no window: read from their preferences, sent for (PublishSnapshot::windowless), and nothing is applied to them until a window opens
  std::set<std::string> listed;  // the Profiles with no window whose pins cannot be read (an older build's data): only listed, with their Spaces
  std::map<std::string, PublishSnapshot::Removal> removals;  // the markers in the Profiles' preferences: one that has ended stays in those of a Profile with no window until one opens
  std::map<std::string, ProfileStamp> stamps;                // what each Profile's preferences say of themselves
  std::map<std::string, std::string> held;                   // (what they held when they were last looked at: Touch)
  std::set<std::string> marks_used;                          // the Profiles whose mark a record may have by now
  std::set<std::string> ended;                               // removals.json: the markers that have come to their end, which do nothing any more
  std::map<std::string, std::string> own_move;               // where this computer's person has moved a thing that was not sent yet
  bool binds_late = false;                                   // the marker of a Profile that is not loaded is not in the first send that finds it: its Hub id is written down first (phone_sync_collector.cc)
  std::set<std::string> bound;                               // the markers that are
  std::vector<std::vector<std::string>> splits;             // the split views of this computer (not synced)
  std::map<std::string, std::string> going;                 // the pins the round that is made moves, and where to
  std::function<void(const ApplyAction&)> called;            // told of every pin the browser makes or changes for the Hub (NamesOnTwoComputers)
  void Bind() { for (const auto& [id, removal] : removals) bound.insert(removal.marker); }
  std::map<std::string, PublishSnapshot::Removal> OpenMarkers() const {
    std::map<std::string, PublishSnapshot::Removal> out;
    for (const auto& [id, removal] : removals) if (!ended.count(removal.marker)) out[id] = removal;
    return out;
  }
  RescueState rescue;
  size_t marker_next = 0;
  std::set<std::string> removed_here;                // every id this computer's person removed
  std::map<std::string, std::string> given;          // the ids that could not be used any more, and what the things have instead (ids.json: also what comes back from an older copy of the preferences has it)
  std::set<std::string> away;                        // the Profiles that are out of the library for now: no snapshot has anything of them
  std::map<std::string, std::string> known_profile;  // the Profile each node was last seen in here (the host knows it: every marker hangs on a Profile's preferences)
  std::vector<std::pair<int, std::function<void()>>> comebacks;  // what happens to this computer after N more rounds (a lost registry that comes back)
  void RememberProfiles() {
    std::map<std::string, std::string> up;
    for (const PublishNode& n : snap.nodes) up[n.id] = n.parent;
    for (const PublishNode& n : snap.nodes) {
      std::string at = n.id;
      for (size_t step = 0; step < up.size() + 2 && !at.empty(); ++step) {
        const auto next_up = up.find(at);
        if (next_up == up.end()) break;
        const PublishNode* node = nullptr;
        for (const PublishNode& x : snap.nodes) if (x.id == at) node = &x;
        if (node && node->type == "profile") { known_profile[n.id] = at; break; }
        at = Strip(next_up->second);
      }
    }
  }
  void Removed(const std::vector<std::string>& ids);

  PublishSnapshot View(const std::map<std::string, HubNode>* hub) const {
    PublishSnapshot out = snap;
    out.covered = linked;
    if (joined && hub) {
      const Published rec = Published::Parse(record);
      MatchProfileText(&out, *hub, linked, g_apply.profile_names ? &rec : nullptr);
    }
    out.library = linked;
    for (const std::string& id : away) out.library.erase(id);
    out.keep_profile_places = joined;  // as the browser's send does (a joined Mac never writes a Profile)
    out.removals_noted = noted;
    out.removals = OpenMarkers();
    if (binds_late) {
      std::erase_if(out.removals, [&](const auto& removal) {
        if (bound.count(removal.second.marker) || !(closed.count(removal.second.profile) || listed.count(removal.second.profile))) return false;
        if (!removal.second.to.empty()) out.awaited.insert(removal.second.to);
        out.set_aside.insert(removal.first);
        return true;
      });
    }
    if (noted) for (const auto& [id, profile] : known_profile) if (id == "home-" + profile) out.bound_homes.insert(id);  // (a Space of this browser is, or was, bound to it)
    for (const PublishNode& n : snap.nodes) if (n.type == "profile") out.stamps[n.id] = stamps.count(n.id) ? stamps.at(n.id) : ProfileStamp();
    if (!closed.empty() || !listed.empty()) out.pins_kept = true;
    for (const std::string& id : closed) if (out.covered.count(id)) out.windowless.insert(id);
    for (const std::string& id : listed) out.covered.erase(id);
    if (!away.empty()) {
      std::erase_if(out.nodes, [&](const PublishNode& n) { return std::any_of(away.begin(), away.end(), [&](const std::string& id) { return IsBelow(snap, n.type == "tab" ? n.parent.substr(6) : n.id, id); }); });
      std::erase_if(out.removals, [&](const auto& removal) { return away.count(removal.second.profile) > 0; });
      for (const std::string& id : away) out.stamps.erase(id);
    }
    std::erase_if(out.nodes, [&](const PublishNode& n) { return n.type != "space" && n.type != "profile" && std::any_of(listed.begin(), listed.end(), [&](const std::string& id) { return IsBelow(snap, n.id, id); }); });
    return out;
  }
  // What an apply round may read: the Profiles that have a window (phone_sync_collector.h: a round never asks for the others).
  PublishSnapshot ApplyView(const std::map<std::string, HubNode>* hub) const {
    PublishSnapshot out = View(hub);
    for (const std::string& id : closed) out.covered.erase(id);
    out.windowless.clear();
    return out;
  }
  bool NoWindowAtAll() const { return std::all_of(linked.begin(), linked.end(), [this](const std::string& id) { return closed.count(id) || listed.count(id); }) && !(closed.empty() && listed.empty()); }
  bool NothingToRead() const { return NoWindowAtAll() && closed.empty(); }
  // Some ids have the real length (two UUIDs joined by "_": 73 characters).
  std::string NewId(const char* kind) {
    const int n = ++next;
    std::string id = tag + "_" + kind + std::to_string(n);
    if (n % 7 == 0) {
      char one[40], two[40];
      std::snprintf(one, sizeof(one), "%08x-%04x-4%03x-8%03x-%012x", 0x1a2b3c4du + static_cast<unsigned>(n) + (static_cast<unsigned>(tag.empty() ? 0 : tag[0]) << 20), 0x5e6fu, static_cast<unsigned>(n) & 0xfffu, 0xabcu, 0xfeed0000u + static_cast<unsigned>(n));
      std::snprintf(two, sizeof(two), "%08x-%04x-4%03x-9%03x-%012x", 0x9d8c7b6au + static_cast<unsigned>(n), 0x4f3eu, 0x2d1u, static_cast<unsigned>(n) & 0xfffu, 0xbeef0000u + static_cast<unsigned>(n));
      id = std::string(one) + "_" + two;
      id.resize(std::min<size_t>(id.size(), 128));
    }
    return id;
  }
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
          Removed({id});
        }
        break;
      case 10:
        if (!folders.empty()) {
          const std::string id = OneOf(folders);
          const PublishSnapshot before = snap;
          snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [&](const PublishNode& x) { return IsBelow(before, x.id, id); }), snap.nodes.end());
          std::vector<std::string> gone;
          for (const PublishNode& x : before.nodes) if (IsBelow(before, x.id, id)) gone.push_back(x.id);
          Removed(gone);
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
          std::vector<std::string> gone;
          for (const PublishNode& x : before.nodes) if (IsBelow(before, x.id, id)) gone.push_back(x.id);
          Removed(gone);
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

std::set<std::string> g_late;  // folders and Spaces that something was added to while another computer deleted them (a late addition: they may stay, for it, though it is deleted later)
std::set<std::string> g_empty_folders_removed;  // folders a computer made in a container the Hub deleted, never sent, and empty when the container went: they go with it
std::set<std::string> g_empty_folders_gone;     // every folder that was removed because it was empty: nothing of the person's is lost with one the Hub never had (it was made in a folder that was being deleted)
std::map<std::string, std::string> g_removed_from;  // the Profile a person's deletion named (its marker's Profile)
std::set<std::string> g_removed_by_person;  // every id a Mac's person removed (with a marker when the Mac notes removals), in the removals runs

void Mac::Removed(const std::vector<std::string>& ids) {
  for (const std::string& id : ids) {
    g_removed_by_person.insert(id);
    removed_here.insert(id);
    if (noted) removals[id] = {tag + "-m" + std::to_string(++marker_next), known_profile.count(id) ? known_profile.at(id) : std::string("pa")};
    g_removed_from[id] = known_profile.count(id) ? known_profile.at(id) : std::string("pa");
  }
}

// An id the Hub has purged is never used again: what has it here is given another (phone_sync_collect.cc: ReissuePurged), and is a new thing for everybody.
std::map<std::string, std::string> g_reissued;  // the new id -> the one it had
void Reissue(Mac* m, const PublishResult& result) {
  for (const std::string& id : result.purged_ids) {
    if (!Find(&m->snap, id)) continue;
    const std::string fresh = m->NewId("again");
    m->given[id] = fresh;
    if (std::getenv("CRESCENT_TWO_DESKTOP_PLAN")) std::fprintf(stderr, "REISSUE %s %s -> %s\n", m->tag.c_str(), id.c_str(), fresh.c_str());
    g_reissued[fresh] = id;
    if (g_removed_by_person.count(id)) g_removed_by_person.insert(fresh);
    for (PublishNode& n : m->snap.nodes) {
      if (n.id == id) n.id = fresh;
      if (n.parent == id) n.parent = fresh;
    }
    if (m->known_profile.count(id)) m->known_profile[fresh] = m->known_profile.at(id);
    if (m->snap.displaced.erase(id)) m->snap.displaced.insert(fresh);
  }
}
// The id a thing had first, before any was given another.
std::string FirstId(std::string id) {
  while (g_reissued.count(id)) id = g_reissued.at(id);
  return id;
}

// What a send reports of the markers: carried out or kept ends the marker (the host's removals.json); a refused one stays.
void Report(Mac* m, const PublishResult& result) {
  if (!m->noted) return;
  m->ended.insert(result.carried_out.begin(), result.carried_out.end());
  m->ended.insert(result.kept.begin(), result.kept.end());
  for (auto it = m->removals.begin(); it != m->removals.end();) {
    if (m->ended.count(it->second.marker) && !m->closed.count(it->second.profile) && !m->listed.count(it->second.profile)) {
      if (std::getenv("CRESCENT_TWO_DESKTOP_PLAN")) std::fprintf(stderr, "MARKER %s %s %s (%s) of %s\n", m->tag.c_str(), it->first.c_str(), it->second.marker.c_str(), result.carried_out.count(it->second.marker) ? "carried out" : "kept", it->second.profile.c_str());
      it = m->removals.erase(it);
    }
    else ++it;
  }
}
// What a computer does about orphans: asks RescueOrphans (from the confirmed tree, the view, its record and the Profiles it publishes), and sends what it gives. The clock is the test's own, a minute and more each time.
int64_t g_rescue_clock = 0;
std::set<std::string> g_rescued;  // what a rescue has moved: if somebody deletes it, the queued move can bring it out once (7.11)
size_t RescueRound(Mac* m, const std::function<std::string(const std::string&, const std::string&)>& call) {
  if (!m->noted) return 0;
  const std::map<std::string, HubNode> confirmed = HubNodesOfAnswer(call("confirmedTree", "{}"));
  const std::map<std::string, HubNode> optimistic = HubNodesOfAnswer(call("tree", "{}"));
  if (confirmed.empty()) return 0;
  g_rescue_clock += 70 * 1000;
  const RescueResult result = RescueOrphans(confirmed, optimistic, Published::Parse(m->record), m->linked.empty() ? std::set<std::string>{"pa"} : m->linked, g_rescue_clock, &m->rescue, RemovalEvidenceOfAnswer(call("tree", "{}")), m->tag + "res001");
  size_t ops = result.waiting;
  for (const Json& command : result.commands) {
    Json args = Json::MakeObject();
    args.Set("command", command);
    call("command", CanonicalJson(args));
    ops += command.Get("ops")->items().size();
    for (const Json& op : command.Get("ops")->items()) if (op.Get("op") && (op.Get("op")->as_string() == "node.move" || op.Get("op")->as_string() == "node.create")) g_rescued.insert(op.Get("id")->as_string());
  }
  call("sync", "{}");
  return ops;
}

// One action as a computer makes it. Delete Space moves what the Archive had of the Space to another (space_menu.cc): the one the plan names (ArchiveSpaceOf), else the browser's own main Space,
// the Profile's first that stays, a Space not finished among them. Putting the Spaces in an order leaves such a Space last (phone_sync_apply.cc: OrderSpaces).
bool Make(Mac* m, const ApplyAction& a) {
  // The pages of a split view, as phone_sync_apply.cc has them: they move together only when all of them go there (SplitMovesWhole), and an order that needs one moved is not made (StripMoves).
  const auto split_of = [m](const std::string& id) {
    for (size_t i = 0; i < m->splits.size(); ++i) if (std::count(m->splits[i].begin(), m->splits[i].end(), id)) return static_cast<int>(i);
    return -1;
  };
  const auto take_out = [m](const std::string& id) {
    for (std::vector<std::string>& split : m->splits) std::erase(split, id);
    std::erase_if(m->splits, [](const std::vector<std::string>& split) { return split.size() < 2; });
  };
  if (const int split = a.kind == ApplyAction::Kind::kMove && a.type == "pin" ? split_of(a.id) : -1; split >= 0) {
    std::vector<std::pair<std::string, bool>> others;
    for (const std::string& id : m->splits[static_cast<size_t>(split)]) {
      const PublishNode* page = Find(&m->snap, id);
      if (page && id != a.id) others.push_back({id, page->parent == a.parent});
    }
    if (crescent::phone_sync::SplitMovesWhole(others, m->going, a.parent)) {
      for (const auto& [id, there] : others) {
        PublishNode* page = Find(&m->snap, id);
        page->parent = a.parent;
        if (IsFav(a.parent)) page->snooze = 0;
      }
    } else {
      take_out(a.id);
    }
  }
  if (a.kind == ApplyAction::Kind::kOrder && a.type != "profile" && !m->splits.empty()) {
    std::vector<crescent::phone_sync::StripTab> strip;
    for (const PublishNode& n : m->snap.nodes) if (n.type == "pin") strip.push_back({n.id, split_of(n.id), IsFav(n.parent)});
    std::vector<std::string> pins;
    for (const std::string& id : a.order) if (const PublishNode* n = Find(&m->snap, id); n && n->type == "pin") pins.push_back(id);
    if (!crescent::phone_sync::StripMoves(strip, pins, a.type == "fav")) return false;
  }
  if ((a.kind == ApplyAction::Kind::kRemove || a.kind == ApplyAction::Kind::kUnpin) && a.type == "pin") take_out(a.id);
  const bool unsent_folder = a.kind == ApplyAction::Kind::kRemoveEmpty && a.type == "folder" && !Published::Parse(m->record).entries.count(a.id);
  std::string into;
  if (a.kind == ApplyAction::Kind::kRemove && a.type == "space") {
    into = ArchiveSpaceOf(a, [m](const std::string& id) { return Find(&m->snap, id) != nullptr; });
    if (into.empty()) into = m->draft_first;
    for (const PublishNode& n : m->snap.nodes) if (into.empty() && n.type == "space" && n.parent == a.parent && n.id != a.id) into = n.id;
  }
  if (a.kind == ApplyAction::Kind::kRemove && a.type == "space" && a.may_be_last && m->cannot_delete_last) return false;
  // Delete Space puts the pages the Space holds into the Archive (under `into`, or under the Space that went when the Profile has no other): a pin that was live is one of them.
  std::vector<std::string> pages;
  if (a.kind == ApplyAction::Kind::kRemove && a.type == "space") {
    for (const PublishNode& n : m->snap.nodes) if (n.type == "pin" && IsBelow(m->snap, n.id, a.id)) pages.push_back(n.id);
  }
  // Today tabs too (space_menu.cc DeleteSpaceOf: SpaceTabs are every tab of the Space, pinned or Today, and they all go into the Archive): sent to the Hub or not.
  std::vector<std::string> tabs;
  if (a.kind == ApplyAction::Kind::kRemove && a.type == "space") {
    for (const PublishNode& n : m->snap.nodes) if (n.type == "tab" && n.parent == "today:" + a.id) tabs.push_back(n.id);
  }
  // (What is in a Profile of which only the Spaces can be read is not seen by anything: a page moved there, never sent, with the record lost, is made again. Not played.)
  if (a.kind == ApplyAction::Kind::kCreate && a.type != "space" && Find(&m->snap, a.id) && std::any_of(m->listed.begin(), m->listed.end(), [&](const std::string& id) { return IsBelow(m->snap, a.id, id); })) return false;
  if (!Execute(&m->snap, a)) return false;
  if (m->called && a.type == "pin") m->called(a);
  if (unsent_folder) g_empty_folders_removed.insert(a.id);
  if (a.kind == ApplyAction::Kind::kRemoveEmpty && a.type == "folder") g_empty_folders_gone.insert(a.id);
  for (const std::string& page : pages) m->archive["pin:" + page] = into.empty() ? a.id : into;
  for (const std::string& tab : tabs) {
    m->archive["tab:" + tab] = into.empty() ? a.id : into;
    m->snap.nodes.erase(std::remove_if(m->snap.nodes.begin(), m->snap.nodes.end(), [&](const PublishNode& n) { return n.id == tab; }), m->snap.nodes.end());
  }
  if (a.kind == ApplyAction::Kind::kOrder && a.type == "profile") m->draft_first.clear();
  if (!into.empty()) for (auto& [page, space] : m->archive) if (space == a.id) space = into;
  return true;
}

// The preferences of a Profile count their changes, each in the write that makes it (here: when they are looked at, before anything else is).
void Touch(Mac* m) {
  std::map<std::string, std::string> holds;
  for (const std::string& profile : m->linked) {
    for (const PublishNode& n : m->snap.nodes)
      if (n.type != "profile" && n.type != "tab" && IsBelow(m->snap, n.id, profile)) holds[profile] += n.id + "|" + n.parent + "|" + n.name + "|" + n.icon + "|" + n.url + "|" + n.title + "|" + std::to_string(n.snooze.value_or(0)) + "\n";
    if (m->held.count(profile) && m->held.at(profile) == holds[profile]) continue;
    m->held[profile] = holds[profile];
    static uint64_t fresh = 0;
    ProfileStamp& stamp = m->stamps[profile];
    stamp.Change(stamp.since.empty() || m->marks_used.count(profile) ? m->tag + "m" + std::to_string(++fresh) : std::string());
    m->marks_used.erase(profile);
  }
}
// After a record is written, the preferences of the Profiles that are loaded (those with a window, here) know of it.
void Acknowledge(Mac* m) {
  const Published record = Published::Parse(m->record);
  for (const std::string& profile : m->linked) {
    m->marks_used.insert(profile);
    const auto entry = record.entries.find(profile);
    if (entry != record.entries.end() && !m->closed.count(profile) && !m->listed.count(profile)) m->stamps[profile].Written(entry->second.made_with);
  }
}

// What the host does before a send (mac_sync.cc, phone_sync.cc): a send that would trash a mass of a Profile waits for the person, unless that Profile was confirmed.
bool SendMayGo(Mac* m, const PublishSnapshot& view) {
  m->send_held = false;
  if (!g_apply.hold_mass_removals) return true;
  m->send_asked.clear();
  for (const DroppedCount& count : CountDropped(view, Published::Parse(m->record))) {
    if (!count.mass() || RemovalApproved(m->send_confirmed, count.profile, count.ids)) continue;
    m->send_held = true;
    m->send_asked[count.profile] = count.ids;
  }
  return !m->send_held;
}

// CRESCENT_TWO_DESKTOP_WATCH=<id>: what the Hub has of one thing, after each round that changed it.
void Watch(World* w, const std::string& tag) {
  const char* watch = std::getenv("CRESCENT_TWO_DESKTOP_WATCH");
  if (!watch) return;
  static std::string last;
  const std::map<std::string, HubNode> tree = w->HubTree();
  const auto at = tree.find(watch);
  const std::string now = at == tree.end() ? "not there" : "under " + at->second.parent + " at " + at->second.pos + " " + at->second.meta + at->second.content;
  if (now != last) std::fprintf(stderr, "WATCH after %s: %s %s\n", tag.c_str(), watch, now.c_str());
  last = now;
}

// The moves of this computer's person that the Hub has now. (One into a folder that is in a deleted container is sent to the live place above it first, and there once the folder is back.)
void ForgetOwnMoves(World* w, Mac* m) {
  const std::map<std::string, HubNode> hub = w->HubTree();
  std::erase_if(m->own_move, [&](const auto& move) {
    const PublishNode* n = Find(&m->snap, move.first);
    const auto there = hub.find(move.first);
    return !n || n->parent != move.second || there == hub.end() || there->second.parent == move.second;
  });
}

std::string ReplicaDevice(World* w) { return S(ParseJson(w->join->CallText("status", "{}")), "device"); }

// The Hub Mac's round, as PhoneSync does it: apply what the Hub has that the browser lacks, then publish.
struct Counts { size_t actions = 0, ops = 0; bool owes = false; };  // `owes`: the last send asked for another apply round
Counts HubRound(World* w, Mac* m, bool failing) {
  Counts c;
  Touch(m);
  if (m->NothingToRead()) return c;
  for (int again = 0; again < 3; ++again) {
    const std::string tree = w->hub->CallText("tree", "{}");
    const std::map<std::string, HubNode> nodes = HubNodesOfAnswer(tree);
    PublishSnapshot snap = m->ApplyView(nullptr);
    const Published rec = Published::Parse(m->record);
    ApplyOptions options = g_apply;
    if (snap.open_tabs) options.device = S(w->Call("status"), "device");  // (a pin that another computer has as its open tab is unpinned: apply.h)
    if (m->noted) options.evidence = RemovalEvidenceOfAnswer(tree);
    const ApplyPlan plan = m->NoWindowAtAll() ? ApplyPlan() : PlanApply(snap, rec, nodes, options);  // (no window at all: no round is made)
    Check(plan.error.empty(), m->tag + ": the plan is made");
    if (std::getenv("CRESCENT_TWO_DESKTOP_PLAN")) {
      for (const ApplyAction& a : plan.actions) std::fprintf(stderr, "PLAN %s kind %d %s %s -> %s\n", m->tag.c_str(), static_cast<int>(a.kind), a.type.c_str(), a.id.c_str(), a.parent.c_str());
      for (const ApplySkip& k : plan.skipped) std::fprintf(stderr, "PLAN %s skip %s %s\n", m->tag.c_str(), k.id.c_str(), k.reason.c_str());
    }
    std::vector<bool> done;
    m->going.clear();
    for (const ApplyAction& a : plan.actions) if (a.kind == ApplyAction::Kind::kMove && a.type == "pin") m->going[a.id] = a.parent;
    for (size_t i = 0; i < plan.actions.size(); ++i) done.push_back(!(failing && Pick(3) == 0) && Make(m, plan.actions[i]));
    c.actions += plan.actions.size();
    for (const ApplyAction& a : plan.actions) g_space_removals += a.kind == ApplyAction::Kind::kRemove && a.type == "space";
    for (const ApplySkip& s : plan.skipped) if (s.reason == "KEPT" || s.reason == "KEPT_PURGED") ++m->kept;
    if (!m->NoWindowAtAll()) {
      Touch(m);
      m->record = RecordTextAfterApply(plan, m->record, done, m->ApplyView(nullptr));
      Acknowledge(m);
    }
    if (!SendMayGo(m, m->View(nullptr))) break;
    const PublishResult result = PublishNow(m->View(nullptr), m->record, std::string(), [w](const std::string& a, const std::string& b) { return w->Watched(true, a, b); });
    m->Bind();
    if (result.error.rfind("COMMAND_REFUSED", 0) == 0) ++w->refused;
    m->record = result.record;
    Acknowledge(m);
    Report(m, result);
    Reissue(m, result);
    if (result.error.empty() && m->closed.empty() && m->listed.empty()) ForgetOwnMoves(w, m);  // (with no window a move may wait)
    c.ops += result.ops;
    c.owes = result.apply_owed;
    if (!result.apply_owed && std::all_of(done.begin(), done.end(), [](bool d) { return d; })) break;
    failing = false;
  }
  c.ops += RescueRound(m, [w](const std::string& a, const std::string& b) { return w->Watched(true, a, b); });
  Watch(w, m->tag);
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
  Touch(m);
  if (!PullAll(w)) return c;  // the Hub did not answer: nothing is queued
  if (m->NothingToRead()) return c;
  if (m->linked.empty()) return c;  // no Profile is linked (it was let go of): there is nothing to read, apply or send (mac_sync.cc: LinkedFolders().empty())
  for (int again = 0; again < 3; ++again) {
    const std::string tree = w->join->CallText("tree", "{}");
    const std::map<std::string, HubNode> nodes = HubNodesOfAnswer(tree);
    PublishSnapshot snap = m->ApplyView(&nodes);
    const Published rec = Published::Parse(m->record);
    ApplyOptions options = g_apply;
    options.adopt_profile_names = g_apply.profile_names;  // a joined Mac first makes the Hub's name its own
    if (snap.open_tabs) options.device = ReplicaDevice(w);
    if (m->noted) options.evidence = RemovalEvidenceOfAnswer(tree);
    const ApplyPlan plan = m->NoWindowAtAll() ? ApplyPlan() : PlanApply(snap, rec, nodes, options);
    Check(plan.error.empty(), m->tag + ": the plan is made");
    std::vector<bool> done;
    m->going.clear();
    for (const ApplyAction& a : plan.actions) if (a.kind == ApplyAction::Kind::kMove && a.type == "pin") m->going[a.id] = a.parent;
    for (size_t i = 0; i < plan.actions.size(); ++i) done.push_back((!m->at_once || i < m->at_once) && !(failing && Pick(3) == 0) && Make(m, plan.actions[i]));
    if (std::getenv("CRESCENT_TWO_DESKTOP_PLAN")) for (size_t i = 0; i < plan.actions.size(); ++i) std::fprintf(stderr, "PLAN %s kind %d %s %s -> %s %s\n", m->tag.c_str(), static_cast<int>(plan.actions[i].kind), plan.actions[i].type.c_str(), plan.actions[i].id.c_str(), plan.actions[i].parent.c_str(), done[i] ? "done" : "NOT DONE");
    if (std::getenv("CRESCENT_TWO_DESKTOP_PLAN")) for (const ApplySkip& k : plan.skipped) std::fprintf(stderr, "PLAN %s skip %s %s\n", m->tag.c_str(), k.id.c_str(), k.reason.c_str());
    c.actions += plan.actions.size();
    for (const ApplyAction& a : plan.actions) g_space_removals += a.kind == ApplyAction::Kind::kRemove && a.type == "space";
    for (const ApplySkip& s : plan.skipped) if (s.reason == "KEPT" || s.reason == "KEPT_PURGED") ++m->kept;
    if (!m->NoWindowAtAll()) {
      Touch(m);
      m->record = RecordTextAfterApply(plan, m->record, done, m->ApplyView(&nodes));
      Acknowledge(m);
    }
    if (m->at_once && !m->sends_partly && plan.actions.size() > m->at_once) break;
    // What an earlier failed send left in the outbox goes out with this one: it counts as sent, since the Hub Mac has not seen it yet.
    const Json waiting = w->join->Status();
    c.ops += static_cast<size_t>(std::max<int64_t>(0, waiting.Get("pending") && waiting.Get("pending")->is_int() ? waiting.Get("pending")->as_int() : 0));
    if (!SendMayGo(m, m->View(&nodes))) break;
    const PublishResult result = PublishNow(m->View(&nodes), m->record, std::string(), [w](const std::string& a, const std::string& b) {
      const std::string answer = w->Watched(false, a, b);
      if (a == "command" && answer.find("\"ok\":false") != std::string::npos) std::fprintf(stderr, "refused command: %s -> %s\n", b.c_str(), answer.c_str());
      return answer;
    });
    m->Bind();
    if (result.error.rfind("COMMAND_REFUSED", 0) == 0) { ++w->refused; std::fprintf(stderr, "refused: %s\n", result.error.c_str()); w->last_refusal = m->record; }
    if (!result.error.empty() && std::getenv("CRESCENT_TWO_DESKTOP_DEBUG")) std::fprintf(stderr, "joined send: %s (ops %zu)\n", result.error.c_str(), result.ops);
    m->record = result.record;
    Acknowledge(m);
    Report(m, result);
    Reissue(m, result);
    if (result.error.empty() && m->closed.empty() && m->listed.empty()) ForgetOwnMoves(w, m);  // (with no window a move may wait)
    c.ops += result.ops;
    c.owes = result.apply_owed;
    if (!result.apply_owed && std::all_of(done.begin(), done.end(), [](bool d) { return d; })) break;
    if (m->at_once) break;
    failing = false;
  }
  c.ops += RescueRound(m, [w](const std::string& a, const std::string& b) { return w->Watched(false, a, b); });
  Watch(w, m->tag);
  return c;
}

// ---- The oracle ----
struct Form {
  std::string type, parent, name, url, title;
  int64_t snooze = 0;
  bool operator==(const Form&) const = default;
};
using Forms = std::map<std::string, Form>;
using Orders = std::map<std::string, std::vector<std::string>>;

void Read(const PublishSnapshot& snap, Forms* forms, Orders* orders, bool profile_name) {
  for (const PublishNode& n : snap.nodes) {
    Form f;
    f.type = n.type; f.parent = n.parent;
    if (n.type == "pin") { f.url = n.url; f.title = n.title; f.snooze = n.snooze.value_or(0); } else if (n.type != "profile" || profile_name) f.name = n.name;
    (*forms)[n.id] = f;
    (*orders)[n.parent].push_back(n.id);
  }
}
// The Hub's live tree under `profile` (and its Favorites).
void ReadHub(World* w, const std::set<std::string>& profiles, Forms* forms, Orders* orders) {
  const std::map<std::string, HubNode> hub = w->HubTree();
  std::map<std::string, std::vector<std::pair<std::string, std::string>>> kids;
  for (const auto& [id, n] : hub) kids[n.parent].push_back({n.pos, id});
  for (auto& [parent, list] : kids) std::sort(list.begin(), list.end());
  std::vector<std::string> stack = {"root"};
  std::set<std::string> live;
  while (!stack.empty()) {
    const std::string key = stack.back();
    stack.pop_back();
    for (const auto& [pos, id] : kids[key]) {
      if (key == "root" && !profiles.count(id)) continue;
      live.insert(id);
      stack.push_back(id);
      if (hub.at(id).type == "profile") stack.push_back("fav:" + id);
    }
  }
  for (const std::string& id : live) {
    const HubNode& n = hub.at(id);
    if (n.type == "split" || (hub.count(n.parent) && hub.at(n.parent).type == "split")) continue;  // (a split and its pages are the Hub's alone: no browser has them)
    Form f;
    f.type = n.type; f.parent = n.parent;
    if (n.type == "pin") {
      const Json c = ParseJson(n.content);
      f.url = BrowserUrl(S(c, "url")); f.title = BrowserTitle(S(c, "title")); f.snooze = IsFav(n.parent) ? 0 : SnoozeOf(c);
    } else if (n.type != "profile" || g_apply.profile_names) {
      f.name = S(ParseJson(n.meta), "name");
    }
    (*forms)[id] = f;
  }
  for (const std::string& id : live) {
    if (hub.at(id).type == "split") continue;
    for (const auto& [pos, k] : kids[id]) if (live.count(k) && hub.at(k).type != "split") (*orders)[id].push_back(k);
    if (hub.at(id).type == "profile") for (const auto& [pos, k] : kids["fav:" + id]) if (live.count(k)) (*orders)["fav:" + id].push_back(k);
  }
  for (const auto& [pos, k] : kids["root"]) if (profiles.count(k)) (*orders)["root"].push_back(k);
}

std::string Describe(const Form& f) { return f.type + " under " + f.parent + " '" + f.name + f.url + "' '" + f.title + "' z" + std::to_string(f.snooze); }

bool Same(const Forms& a, const Orders& ao, const Forms& b, const Orders& bo, const std::string& what, const std::string& left, const std::string& right) {
  bool same = true;
  for (const auto& [id, f] : a) {
    const auto o = b.find(id);
    if (o == b.end()) { Check(false, what + ": " + id + " (" + Describe(f) + ") is in " + left + " and not in " + right); same = false; continue; }
    if (!(f == o->second)) { Check(false, what + ": " + id + " is " + Describe(f) + " in " + left + " and " + Describe(o->second) + " in " + right); same = false; }
  }
  for (const auto& [id, f] : b) if (!a.count(id)) { Check(false, what + ": " + id + " (" + Describe(f) + ") is in " + right + " and not in " + left); same = false; }
  for (const auto& [parent, list] : ao) {
    const auto o = bo.find(parent);
    if (o == bo.end() || o->second != list) {
      std::string x, y;
      for (const std::string& i : list) x += i + " ";
      if (o != bo.end()) for (const std::string& i : o->second) y += i + " ";
      Check(false, what + ": the order under " + parent + " is [" + x + "] in " + left + " and [" + y + "] in " + right);
      same = false;
    }
  }
  for (const auto& [parent, list] : bo) if (!ao.count(parent)) { Check(false, what + ": " + right + " has a list under " + parent + " that " + left + " lacks"); same = false; }
  return same;
}

void Converged(World* w, Mac* hub_mac, Mac* joined, const std::string& what, const std::set<std::string>& shared_profiles = {}) {
  const std::set<std::string> shared = shared_profiles.empty() ? std::set<std::string>{hub_mac->profile} : shared_profiles;
  Forms hf, jf, nf;
  Orders ho, jo, no;
  Read(hub_mac->snap, &hf, &ho, g_apply.profile_names);
  Read(joined->snap, &jf, &jo, g_apply.profile_names);
  ReadHub(w, shared, &nf, &no);
  // The Hub's own Profile node carries a name the model compares only when a Profile's name is synced (the Hub's order then decides which of two renames stands).
  for (const std::string& profile : shared) if (nf.count(profile) && !g_apply.profile_names) nf[profile].name.clear();
  // The Hub Mac's browser may hold other Profiles: only the shared Profiles' nodes are compared.
  Forms hf_shared, nf_shared = nf;
  Orders ho_shared;
  for (const auto& [id, f] : hf) {
    std::string at = id;
    bool is_shared = false;
    for (int step = 0; step < 300 && !is_shared; ++step) {
      if (shared.count(at)) is_shared = true;
      const auto it = hf.find(at);
      if (it == hf.end() || it->second.type == "profile") break;
      at = Strip(it->second.parent);
    }
    if (is_shared) hf_shared[id] = f;
  }
  for (const std::string& id : ho["root"]) if (shared.count(id)) ho_shared["root"].push_back(id);
  for (const auto& [parent, list] : ho) {
    if (parent == "root") continue;
    const std::string owner = Strip(parent);
    if (hf_shared.count(owner) || shared.count(owner)) ho_shared[parent] = list;
  }
  const bool hub_ok = Same(hf_shared, ho_shared, nf_shared, no, what, "the Hub Mac", "the Hub");
  const bool join_ok = Same(jf, jo, nf_shared, no, what, "the joined Mac", "the Hub");
  if ((!hub_ok || !join_ok) && std::getenv("CRESCENT_TWO_DESKTOP_DEBUG")) {
    const std::map<std::string, HubNode> hub = w->HubTree();
    for (const auto& [parent, list] : ho_shared) {
      const auto other = no.find(parent);
      if (other != no.end() && other->second == list) continue;
      std::fprintf(stderr, "  list %s:\n", parent.c_str());
      for (const std::string& id : list) {
        const Published rec = Published::Parse(hub_mac->record);
        const auto e = rec.entries.find(id);
        std::fprintf(stderr, "    hubmac %s hub pos %s record pos %s/%s\n", id.c_str(), hub.count(id) ? hub.at(id).pos.c_str() : "-", e != rec.entries.end() ? e->second.pos.c_str() : "-", e != rec.entries.end() ? e->second.parent.c_str() : "-");
      }
      if (other != no.end()) for (const std::string& id : other->second) std::fprintf(stderr, "    hub %s pos %s\n", id.c_str(), hub.at(id).pos.c_str());
    }
  }
}

// ---- Scenarios ----
// Builds the Hub Mac's library (browser model) and publishes it; the phone adds some.
void FirstPublish(World* w, Mac* hub_mac) {
  const Counts c = HubRound(w, hub_mac, false);
  Check(c.ops > 0 || hub_mac->snap.nodes.size() <= 1, "the Hub Mac's first send");
}

void PhoneEdits(World* w, bool snoozes, int next) {
  const std::map<std::string, HubNode> hub = w->HubTree();
  std::vector<std::string> live;
  {
    std::map<std::string, std::vector<std::string>> kids;
    for (const auto& [id, n] : hub) kids[n.parent].push_back(id);
    std::vector<std::string> stack = {"root"};
    while (!stack.empty()) {
      const std::string key = stack.back();
      stack.pop_back();
      for (const std::string& id : kids[key]) {
        live.push_back(id);
        stack.push_back(id);
        if (hub.at(id).type == "profile") stack.push_back("fav:" + id);
      }
    }
    std::sort(live.begin(), live.end());
  }
  // The phone edits the shared Profile "pa" (never the other one, which only the Hub Mac holds): its nodes only.
  auto in_pa = [&](std::string id) {
    for (int step = 0; step < 100; ++step) {
      const auto n = hub.find(id);
      if (n == hub.end()) return false;
      if (n->second.type == "profile") return id == "pa";
      id = Strip(n->second.parent);
    }
    return false;
  };
  std::vector<std::string> mine;
  for (const std::string& id : live) if (in_pa(id)) mine.push_back(id);
  auto of_type = [&](std::initializer_list<const char*> types) {
    std::vector<std::string> out;
    for (const std::string& id : mine) for (const char* t : types) if (hub.at(id).type == t) out.push_back(id);
    return out;
  };
  std::vector<Json> ops;
  const std::string n = "ph" + std::to_string(next);
  const std::vector<std::string> holders = of_type({"space", "folder"}), pins = of_type({"pin"}), folders = of_type({"folder"}), spaces = of_type({"space"});
  switch (Pick(g_apply.profile_names ? 10 : 9)) {
    case 9: ops.push_back(MetaOp("pa", "Profile " + n)); break;  // the phone renames the Profile
    case 0: ops.push_back(CreateOp("PH-" + n, "space", "pa", PosIn(w, "pa", Pick(2)), Meta("Space " + n))); break;
    case 1: if (!holders.empty()) { const std::string p = OneOf(holders); ops.push_back(CreateOp("PH-" + n, "folder", p, PosIn(w, p, Pick(2)), Meta("Folder " + n))); } break;
    case 2: case 3: if (!holders.empty()) { const std::string p = Pick(5) == 0 ? "fav:pa" : OneOf(holders); ops.push_back(CreateOp("PH-" + n, "pin", p, PosIn(w, p, Pick(2)), Content("https://example.org/" + n, "Page " + n))); } break;
    case 4: if (!pins.empty() && !holders.empty()) { const std::string p = Pick(6) == 0 ? "fav:pa" : OneOf(holders); ops.push_back(MoveOp(OneOf(pins), p, PosIn(w, p, Pick(2)))); } break;
    case 5:
      if (!pins.empty()) {
        const std::string id = OneOf(pins);
        const Json c = ParseJson(hub.at(id).content);
        const bool keep_url = Pick(2);
        ops.push_back(ContentOp(id, keep_url ? S(c, "url") : "https://example.net/" + n, "Title " + n, snoozes && !IsFav(hub.at(id).parent) && Pick(2) ? kWake + static_cast<int64_t>(Pick(1000)) : 0));
      }
      break;
    case 6: if (!holders.empty()) ops.push_back(MetaOp(OneOf(holders), "Name " + n)); break;
    case 7: if (!pins.empty()) ops.push_back(TrashOp(OneOf(pins))); break;
    default:
      if (!folders.empty() && Pick(2)) ops.push_back(TrashOp(OneOf(folders)));
      else if (!spaces.empty() && Pick(4) == 0) ops.push_back(TrashOp(OneOf(spaces)));  // a Space: the browsers keep it, and the Hub gets it back
      break;
  }
  if (!ops.empty()) Check(w->Command(PhoneCommand(ops)), "the phone's command");
}

// One run: both Macs' libraries, the link, random edits with faults, the settle and the oracle.
struct Options {
  bool profile_names = false;  // a Profile's name is synced both ways (ApplyOptions::profile_names): both Macs rename it, and the three end with one name
  bool starter = false;      // the joined Mac has only the starter Space
  bool own_library = false;  // the joined Mac has its own Spaces and pins, some with the ids the Hub's import has
  bool snoozes = false;
  int rounds = 150;
};

// Everything a run needs: the Hub (with the phone), the Hub Mac and the joined Mac with their model browsers.
struct Scene {
  World w;
  Mac hub_mac, joined;
  std::map<std::string, HubNode> hub_before;
  std::set<std::string> was_here, was_on_hub;
};

// The two Macs' libraries, the link, the first rounds and what linking must and must not do (phase A's checks).
void Begin(const Options& o, Scene* sc) {
  World& w = sc->w;
  Mac& hub_mac = sc->hub_mac;
  Mac& joined = sc->joined;
  std::map<std::string, HubNode>& hub_before = sc->hub_before;
  hub_mac.tag = "h"; joined.tag = "j";
  hub_mac.profile = joined.profile = "pa";
  hub_mac.snoozes = joined.snoozes = o.snoozes;
  hub_mac.linked = {"pa", "pb"};
  hub_mac.snap.nodes = {Group("pa", "profile", "root", "Work"), Group("pb", "profile", "root", "Private"), Group("pa_s1", "space", "pa", "Home"), Group("pa_s2", "space", "pa", "Reading"),
                        Group("pb_s1", "space", "pb", "Mine"), Pin("pb_x", "pb_s1", "https://private.example.com/", "Private page"),
                        Group("pa_f1", "folder", "pa_s1", "Docs"), Pin("pa_a", "pa_s1", "https://example.com/a", "A"), Pin("pa_b", "pa_f1", "https://example.com/b", "B"),
                        Pin("pa_fav", "fav:pa", "https://example.com/fav", "Fav")};
  for (int i = 0; i < 6; ++i) hub_mac.Edit();
  FirstPublish(&w, &hub_mac);
  for (int i = 0; i < 4; ++i) PhoneEdits(&w, o.snoozes, i);
  HubRound(&w, &hub_mac, false);

  w.Join();
  hub_before = w.HubTree();
  // The joined Mac's own library.
  joined.linked = {"pa"};
  joined.joined = true;
  if (o.starter) {
    // The starter Space was bound to the Hub's first Space: it has that id.
    std::vector<std::pair<std::string, std::string>> spaces;
    for (const auto& [id, n] : hub_before) if (n.type == "space" && n.parent == "pa") spaces.push_back({n.pos, id});
    std::sort(spaces.begin(), spaces.end());
    joined.snap.nodes = {Group("pa", "profile", "root", "Starter Profile"), Group(spaces.front().second, "space", "pa", "Space 1")};
  } else if (o.own_library) {
    joined.snap.nodes = {Group("pa", "profile", "root", "My Mac"), Group("pa_s1", "space", "pa", "Same import, other name"), Group("pa_jsp", "space", "pa", "Only here"),
                         Group("pa_jf", "folder", "pa_jsp", "Only here folder"), Pin("pa_jp", "pa_jf", "https://only-here.example.com/", "Only here pin"),
                         Pin("pa_a", "pa_s1", "https://example.com/a-moved/", "A, the joined Mac's"),  // an id both have
                         Pin("pa_jfav", "fav:pa", "https://j-fav.example.com/", "Joined fav")};
    for (int i = 0; i < 4; ++i) joined.Edit();
  } else {
    joined.snap.nodes = hub_mac.snap.nodes;  // the same library on both (a link after an earlier join)
    joined.snap.nodes.erase(std::remove_if(joined.snap.nodes.begin(), joined.snap.nodes.end(), [&](const PublishNode& n) { return n.id == "pb" || IsBelow(joined.snap, n.id, "pb"); }), joined.snap.nodes.end());
  }
  // The first send is not an ordinary send: the record is the link's baseline (the Hub's version wins for what both have, nothing is removed on either side).
  const PublishSnapshot first = joined.View(&hub_before);
  const LinkResult seeded = LinkBaseline("", "pa", first, hub_before);
  Check(seeded.error.empty(), "the baseline is made");
  joined.record = seeded.record;
  { const Json linked_now = w.join->LinkProfile("Default", "pa"); Check(Ok(linked_now), "the Profile is linked: " + CanonicalJson(linked_now) + " " + CanonicalJson(w.join->Status())); }
  sc->was_here = [&] { std::set<std::string> ids; for (const PublishNode& n : joined.snap.nodes) ids.insert(n.id); return ids; }();
  std::set<std::string>& was_on_hub = sc->was_on_hub;
  for (const auto& [id, n] : hub_before) if (n.parent != "trash" && id.rfind("pb", 0) != 0) was_on_hub.insert(id);

  // The join itself: apply, then send, until nothing is left.
  for (int i = 0; i < 6; ++i) { JoinedRound(&w, &joined, false); HubRound(&w, &hub_mac, false); }
  Converged(&w, &hub_mac, &joined, "after linking");
  // Nothing was removed on either side: everything either had is on both (apart from what the phone or a Space's keeping may have moved: only ids are compared).
  for (const std::string& id : sc->was_here) Check(Find(&joined.snap, id) && Find(&hub_mac.snap, id), "linking removed " + id + ", which the joined Mac had");
  for (const std::string& id : was_on_hub) {
    if (id == "pa" || hub_before.at(id).type == "profile") continue;
    std::string at = id;
    bool in_pa = false;
    for (int step = 0; step < 100 && !in_pa; ++step) { if (at == "pa") in_pa = true; const auto it = hub_before.find(at); if (it == hub_before.end() || it->second.type == "profile") break; at = Strip(it->second.parent); }
    if (in_pa) Check(Find(&joined.snap, id) != nullptr, "the Hub's " + id + " did not come to the joined Mac");
  }
  // The Hub's version of what both had.
  if (o.own_library) {
    const PublishNode* shared = Find(&joined.snap, "pa_s1");
    const auto on_hub = hub_before.find("pa_s1");
    // (The Hub's own edits before the join may have deleted the shared Space, or its name may be this Mac's own: then there is no Hub name to stand.)
    if (on_hub != hub_before.end() && on_hub->second.parent == "pa" && shared) Check(shared->name != "Same import, other name" || S(ParseJson(on_hub->second.meta), "name") == "Same import, other name", "the Hub's name for the shared Space stands");
  }
  for (const PublishNode& n : joined.snap.nodes) Check(n.id.rfind("pb", 0) != 0, "the joined Mac never gets the Hub Mac's other Profile (" + n.id + ")");
}

void Run(uint64_t seed, const Options& o) {
  const bool names_before = g_apply.profile_names;
  g_apply.profile_names = o.profile_names;
  g_scenario = std::string("seed ") + std::to_string(seed) + (o.starter ? " starter" : o.own_library ? " own library" : " twin") + (o.snoozes ? " snoozes" : "") + (o.profile_names ? " Profile names" : "");
  g_rng = seed;
  auto scene = std::make_unique<Scene>();
  Begin(o, scene.get());
  World& w = scene->w;
  Mac& hub_mac = scene->hub_mac;
  Mac& joined = scene->joined;
  // Random rounds.
  size_t quiet_rounds = 0;
  for (int round = 0; round < o.rounds; ++round) {
    const std::string what = "round " + std::to_string(round);
    bool edited = false;
    for (size_t k = Pick(3); k > 0; --k) { hub_mac.Edit(); edited = true; }
    for (size_t k = Pick(3); k > 0; --k) { joined.Edit(); edited = true; }
    if (Pick(2)) { PhoneEdits(&w, o.snoozes, round * 3); edited = true; }
    if (Pick(8) == 0) { joined.snap.nodes.front().name = "Renamed here " + std::to_string(round); }  // a Profile's name stays per Mac
    // Faults.
    if (Pick(7) == 0) w.up = false;
    else if (!w.up && Pick(2)) w.up = true;
    w.fail_every = Pick(6) == 0 ? 3 + static_cast<int>(Pick(5)) : 0;
    const bool failing = Pick(6) == 0;
    // The two Macs run in either order, or one only.
    const size_t order = Pick(4);
    if (order != 1) HubRound(&w, &hub_mac, failing && Pick(2));
    if (order != 0) JoinedRound(&w, &joined, failing);
    if (order == 2) HubRound(&w, &hub_mac, false);
    if (Pick(10) == 0) { w.Restart(); }
    if (Pick(9) == 0) { joined.record = Published::Parse(joined.record).Serialize(); hub_mac.record = Published::Parse(hub_mac.record).Serialize(); }
    (void)quiet_rounds;
    (void)edited;
  }
  // Settle: the Hub answers, nothing is edited, the three agree.
  w.up = true;
  w.fail_every = 0;
  size_t settled_at = 0;
  for (size_t i = 0; i < 60; ++i) {
    const Counts a = HubRound(&w, &hub_mac, false);
    const Counts b = JoinedRound(&w, &joined, false);
    if (a.actions + a.ops + b.actions + b.ops == 0) { settled_at = i + 1; break; }
  }
  Check(settled_at > 0, "the two Macs settle (nothing left to apply or send)");
  Converged(&w, &hub_mac, &joined, "at rest");
  Check(w.refused == 0, "nothing the joined Mac sent was refused (" + std::to_string(w.refused) + ")");
  for (const PublishNode& n : joined.snap.nodes) Check(n.id.rfind("pb", 0) != 0, "the joined Mac never has the Hub Mac's other Profile (" + n.id + ")");

  // No echo: one side changes things, the other only applies them, and neither sends anything back.
  for (int turn = 0; turn < 12 && !g_failures; ++turn) {
    const bool by_joined = turn % 2 == 0;
    Mac& editor = by_joined ? joined : hub_mac;
    if (turn % 4 == 2) {
      PhoneEdits(&w, o.snoozes, 900 + turn);
    } else {
      for (int k = 0; k < 3; ++k) editor.Edit();
    }
    Counts first_mover, second_mover;
    if (by_joined) { first_mover = JoinedRound(&w, &joined, false); second_mover = HubRound(&w, &hub_mac, false); }
    else { first_mover = HubRound(&w, &hub_mac, false); second_mover = JoinedRound(&w, &joined, false); }
    const bool phone_turn = turn % 4 == 2;
    if (!phone_turn) {
      (void)first_mover;
      Check(second_mover.ops == 0 || joined.kept + hub_mac.kept > 0, g_scenario + " turn " + std::to_string(turn) + ": the Mac that only applied sends nothing back (" + std::to_string(second_mover.ops) + " ops)");
    }
    // And the next round of each finds nothing to do.
    const Counts again_h = HubRound(&w, &hub_mac, false), again_j = JoinedRound(&w, &joined, false);
    if (!phone_turn) Check(again_h.ops + again_j.ops == 0 || joined.kept + hub_mac.kept > 0, "turn " + std::to_string(turn) + ": nothing more is sent (" + std::to_string(again_h.ops) + ", " + std::to_string(again_j.ops) + ")");
    Converged(&w, &hub_mac, &joined, "echo turn " + std::to_string(turn));
  }
  Check(w.refused == 0, "still nothing refused");
  if (g_failures) {
    std::fprintf(stderr, "(%s: hub mac %zu nodes, joined %zu nodes)\n", g_scenario.c_str(), hub_mac.snap.nodes.size(), joined.snap.nodes.size());
  }
  g_apply.profile_names = names_before;
}


// ---- Phase B scenarios: deleting a Profile, and a mass removal ----

void Settle(Scene* sc, const std::string& what) {
  sc->w.up = true;
  sc->w.fail_every = 0;
  size_t settled_at = 0;
  for (size_t i = 0; i < 60; ++i) {
    const Counts a = HubRound(&sc->w, &sc->hub_mac, false);
    const Counts b = JoinedRound(&sc->w, &sc->joined, false);
    if (a.actions + a.ops + b.actions + b.ops == 0) { settled_at = i + 1; break; }
  }
  Check(settled_at > 0, what + ": the two Macs settle");
}
std::set<std::string> LiveUnder(World* w, const std::string& profile) {
  const std::map<std::string, HubNode> hub = w->HubTree();
  std::set<std::string> live;
  std::vector<std::string> stack = {profile};
  while (!stack.empty()) {
    const std::string key = stack.back();
    stack.pop_back();
    for (const auto& [id, n] : hub) {
      if (n.parent != key && n.parent != "fav:" + key) continue;
      if (live.insert(id).second) stack.push_back(id);
    }
  }
  if (hub.count(profile) && hub.at(profile).parent == "root") live.insert(profile);
  return live;
}
void Pages(Mac* m, const std::string& space, int count, const std::string& tag) {
  for (int i = 0; i < count; ++i) m->snap.nodes.push_back(Pin(m->NewId(("bulk" + tag).c_str()), space, "https://bulk-" + tag + std::to_string(i) + ".example.com/", "Bulk " + tag + std::to_string(i)));
}

// ---- Removals without questions (docs/plans/removals-without-questions.md, section 7, and removals-own-mark.md) ----
// The Hub Mac is "A", the joined Mac "B" (and in the random runs a third, "C"). Each computer that follows the rule notes every removal the person makes (PublishSnapshot::removals_noted), reads the Hub's
// evidence of removals, and moves the orphans it sees (RescueOrphans); an old computer is one that plans without the flag.

// Two computers with one Profile "pa": Spaces Home (with a folder F holding two pins, and a pin) and Work (with a pin), linked and settled.
// `two`: a second shared Profile "pb" (Spaces pb_s1 and pb_s2, a folder, pins) next to "pa", linked on both computers.
std::unique_ptr<Scene> RemovalScene(bool noted, bool two = false, bool three = false) {
  g_rng = 0x2545f4914f6cdd1dull;
  g_crypto_state = 0x243f6a8885a308d3ull ^ (g_world_seed * 0x9e3779b97f4a7c15ull);
  g_removed_by_person.clear();
  g_removed_from.clear();
  g_rescue_clock = 0;
  g_rescued.clear();
  g_reissued.clear();
  g_empty_folders_removed.clear();
  g_empty_folders_gone.clear();
  g_late.clear();
  auto scene = std::make_unique<Scene>();
  World& w = scene->w;
  Mac& a = scene->hub_mac;
  Mac& b = scene->joined;
  a.tag = "a"; b.tag = "b";
  a.profile = b.profile = "pa";
  a.noted = b.noted = noted;
  a.linked = {"pa"};
  a.snap.nodes = {Group("pa", "profile", "root", "Work"), Group("pa_s1", "space", "pa", "Home"), Group("pa_s2", "space", "pa", "Reading"), Group("pa_f", "folder", "pa_s1", "F"),
                  Pin("pa_p1", "pa_f", "https://example.com/p1", "P1"), Pin("pa_p2", "pa_f", "https://example.com/p2", "P2"), Pin("pa_x", "pa_s1", "https://example.com/x", "X"),
                  Pin("pa_w", "pa_s2", "https://example.com/w", "W")};
  if (two) {
    a.linked = {"pa", "pb"};
    for (const PublishNode& n : std::vector<PublishNode>{Group("pb", "profile", "root", "Play"), Group("pb_s1", "space", "pb", "Home B"), Group("pb_s2", "space", "pb", "Reading B"), Group("pb_f", "folder", "pb_s1", "FB"),
                                                         Pin("pb_p1", "pb_f", "https://example.com/q1", "Q1"), Pin("pb_p2", "pb_f", "https://example.com/q2", "Q2"), Pin("pb_x", "pb_s1", "https://example.com/y", "Y"),
                                                         Pin("pb_w", "pb_s2", "https://example.com/z", "Z")})
      a.snap.nodes.push_back(n);
  }
  if (three) {
    a.linked.insert("pc");
    for (const PublishNode& n : std::vector<PublishNode>{Group("pc", "profile", "root", "Third"), Group("pc_s1", "space", "pc", "Home C"), Group("pc_f", "folder", "pc_s1", "FC"), Pin("pc_x", "pc_s1", "https://example.com/c", "C")}) a.snap.nodes.push_back(n);
  }
  FirstPublish(&w, &a);
  w.Join();
  b.linked = {"pa"};
  if (two) b.linked = {"pa", "pb"};
  b.joined = true;
  b.snap.nodes = a.snap.nodes;
  const std::map<std::string, HubNode> hub = w.HubTree();
  const LinkResult seeded = LinkBaseline("", "pa", b.View(&hub), hub);
  Check(seeded.error.empty(), "the baseline is made");
  b.record = seeded.record;
  if (two) {
    const LinkResult second = LinkBaseline(b.record, "pb", b.View(&hub), hub);
    Check(second.error.empty(), "the second baseline is made");
    b.record = second.record;
  }
  if (three) {
    b.linked.insert("pc");
    const LinkResult third = LinkBaseline(b.record, "pc", b.View(&hub), hub);
    Check(third.error.empty() && Ok(w.join->LinkProfile("Profile 2", "pc")), "the third Profile is linked");
    b.record = third.record;
  }
  Check(Ok(w.join->LinkProfile("Default", "pa")), "the Profile is linked");
  if (two) Check(Ok(w.join->LinkProfile("Profile 1", "pb")), "the second Profile is linked");
  Settle(scene.get(), "linked");
  return scene;
}
bool LiveOnHub(World* w, const std::string& id) {
  const std::set<std::string> live = LiveUnder(w, "pa");
  return live.count(id) > 0;
}
// The person deletes `ids` and what is in them on `m`: each thing gets its own marker (Mac::Removed), contents and all. `other`: what the other computer has under them that this one does not (a late addition).
void RemoveFrom(Mac* m, const std::set<std::string>& ids, const Mac* other = nullptr) {
  const PublishSnapshot before = m->snap;
  if (other) {
    std::set<std::string> mine;
    for (const PublishNode& n : before.nodes) mine.insert(n.id);
    for (const PublishNode& n : other->snap.nodes) {
      if (mine.count(n.id)) continue;
      for (const std::string& id : ids) {
        if (!IsBelow(other->snap, n.id, id)) continue;
        for (std::string at = n.parent; !at.empty() && at != "pa";) {
          g_late.insert(at);
          const PublishNode* up = Find(const_cast<PublishSnapshot*>(&other->snap), at);
          if (!up || at == id) break;
          at = up->parent;
        }
      }
    }
  }
  std::vector<std::string> gone;
  for (const PublishNode& n : before.nodes) {
    for (const std::string& id : ids) if (IsBelow(before, n.id, id)) { gone.push_back(n.id); break; }
  }
  m->snap.nodes.erase(std::remove_if(m->snap.nodes.begin(), m->snap.nodes.end(), [&](const PublishNode& n) { return std::find(gone.begin(), gone.end(), n.id) != gone.end(); }), m->snap.nodes.end());
  m->Removed(gone);
}
// What every computer and the Hub show at the end of a scenario, for the ids named.
void Shows(Scene* sc, const std::set<std::string>& live, const std::set<std::string>& gone, const std::string& what) {
  for (const std::string& id : live) Check(LiveOnHub(&sc->w, id) && Find(&sc->hub_mac.snap, id) && Find(&sc->joined.snap, id), what + ": " + id + " is live on the Hub and on both computers");
  for (const std::string& id : gone) Check(!LiveOnHub(&sc->w, id) && !Find(&sc->hub_mac.snap, id) && !Find(&sc->joined.snap, id), what + ": " + id + " is gone from the Hub and from both computers");
  Converged(&sc->w, &sc->hub_mac, &sc->joined, what);
  Check(sc->w.refused == 0, what + ": nothing was refused");
}

// A page is added while the folder is deleted. Both orders of arrival, and the page waiting in a queue; the page can be added on either computer.
void AnAdditionToADeletedFolder(int order, bool noted, bool hub_adds = false) {
  const char* names[] = {"the page arrives first", "the deletion arrives first", "the page waits in a queue and the deleter reads the deletion", "the page waits in a queue and only the deleter looks"};
  g_scenario = std::string("an addition to a deleted folder: ") + names[order] + (hub_adds ? ", added on the Hub Mac" : ", added on the joined Mac") + (noted ? "" : ", a host that notes nothing");
  auto sc = RemovalScene(noted);
  World& w = sc->w;
  Mac& adder = hub_adds ? sc->hub_mac : sc->joined;
  Mac& deleter = hub_adds ? sc->joined : sc->hub_mac;
  const auto round = [&](Mac* m) { if (m == &sc->hub_mac) HubRound(&w, m, false); else JoinedRound(&w, m, false); };
  adder.snap.nodes.push_back(Pin("q", "pa_f", "https://example.com/q", "Q"));
  RemoveFrom(&deleter, {"pa_f"});
  if (order == 0) {  // the page is on the Hub, then the deletion is sent
    round(&adder);
    round(&deleter);
  } else if (order == 1) {  // the deletion is on the Hub, then the other computer reads it, with its page not sent yet
    round(&deleter);
    round(&adder);
  } else if (!hub_adds) {
    w.block_posts = true;  // the joined Mac's send is made and waits in its outbox
    JoinedRound(&w, &adder, false);
    w.block_posts = false;
    round(&deleter);  // the deletion reaches the Hub before the page does
    if (order == 3) w.join->CallText("sync", "{}");  // the page is delivered, and the joined Mac has not read the deletion
    else round(&adder);
  } else {
    w.block_posts = true;  // the joined Mac's deletion waits in its outbox while the Hub Mac's page goes to the Hub
    round(&deleter);
    w.block_posts = false;
    round(&adder);
    if (order == 3) w.join->CallText("sync", "{}");  // the deletion is delivered after the page, and nobody has read it
    else round(&deleter);
  }
  Settle(sc.get(), "settled");
  if (noted) {
    Shows(sc.get(), {"q"}, {"pa_f", "pa_p1", "pa_p2"}, "the folder goes whole, and the page is in the Space");
    Check(w.HubTree().at("q").parent == "pa_s1", "the page is in the Space the folder was in");
  } else {
    Converged(&w, &sc->hub_mac, &sc->joined, "nothing noted");
  }
}

// A computer adds a page to a folder or a Space and closes the Profile's last window; another computer deletes that folder or Space meanwhile (with a mark, or without one as v0.1.5 and a phone do), and what was
// added is sent with no window. It must be at a live place, on both roles, and nothing may be refused (a refused command stops the whole Profile).
void AnAdditionInAClosedProfile(bool on_hub, bool space, bool marked) {
  g_scenario = std::string("a page added to a deleted ") + (space ? "Space" : "folder") + " of a Profile with no window, on the " + (on_hub ? "Hub's computer" : "joined computer") + (marked ? "" : ", deleted without a mark");
  auto sc = RemovalScene(true);
  World& w = sc->w;
  Mac& adder = on_hub ? sc->hub_mac : sc->joined;
  Mac& other = on_hub ? sc->joined : sc->hub_mac;
  const auto round = [&](Mac* m) { return m == &sc->hub_mac ? HubRound(&w, m, false) : JoinedRound(&w, m, false); };
  const std::string gone = space ? "pa_s2" : "pa_f";
  adder.snap.nodes.push_back(Pin("q", gone, "https://example.com/q", "Q"));
  adder.closed = {"pa"};
  if (marked) {
    RemoveFrom(&other, {gone});
    round(&other);
  } else {
    Check(w.Command(PhoneCommand({TrashOp(gone)})), "it is trashed without a mark");
  }
  round(&adder);
  Check(w.refused == 0, "nothing was refused");
  Check(LiveOnHub(&w, "q"), "the page is live on the Hub while its Profile has no window");
  Check(!LiveOnHub(&w, gone), "and what was deleted stays deleted");
  round(&adder);
  Check(round(&adder).ops == 0, "and nothing more is sent");
  adder.closed.clear();
  Settle(sc.get(), "a window opens");
  // (A deletion without a mark gives way to a page that was added in it, as with a window: the page is what must not be lost.)
  Shows(sc.get(), {"q"}, marked ? std::set<std::string>{gone} : std::set<std::string>(), "the page is in the Profile, the deletion stands");
}

// Two folders are each moved into the other: one here, just before the last window closes, the other elsewhere. The move that would make a circle waits for the window, and what else was done here still goes.
void FoldersMovedIntoEachOther(bool on_hub) {
  g_scenario = std::string("two folders moved into each other, one in a Profile with no window, on the ") + (on_hub ? "Hub's computer" : "joined computer");
  auto sc = RemovalScene(true);
  World& w = sc->w;
  Mac& mover = on_hub ? sc->hub_mac : sc->joined;
  const auto round = [&](Mac* m) { return m == &sc->hub_mac ? HubRound(&w, m, false) : JoinedRound(&w, m, false); };
  mover.snap.nodes.push_back(Group("pa_g", "folder", "pa_s1", "G"));
  mover.snap.nodes.push_back(Pin("pa_g1", "pa_g", "https://example.com/g1", "G1"));
  Settle(sc.get(), "two folders");
  Find(&mover.snap, "pa_f")->parent = "pa_g";
  mover.snap.nodes.push_back(Pin("q", "pa_f", "https://example.com/q", "Q"));
  mover.closed = {"pa"};
  Check(w.Command(PhoneCommand({MoveOp("pa_g", "pa_f", "m")})), "the other computer's move is on the Hub");
  round(&mover);
  const std::map<std::string, HubNode> hub = w.HubTree();
  Check(w.refused == 0 && hub.count("q") && hub.at("q").parent == "pa_f", "the page added beside it is on the Hub");
  Check(hub.at("pa_g").parent == "pa_f" && hub.at("pa_f").parent == "pa_s1", "and the other computer's move stands meanwhile");
  mover.closed.clear();
  Settle(sc.get(), "a window opens");
  Shows(sc.get(), {"pa_f", "pa_g", "pa_p1", "pa_p2", "pa_g1", "q"}, {}, "everything is there");
}

// A folder is moved into one that somebody else deletes, and the folder it was in is moved into it: its place on the Hub is inside itself now. The deletion must still finish, and the computers agree.
void AFolderMovedIntoADeletedOne(bool on_hub) {
  g_scenario = std::string("a folder moved into a deleted one, and what it was in moved into it, on the ") + (on_hub ? "Hub's computer" : "joined computer");
  auto sc = RemovalScene(true);
  World& w = sc->w;
  Mac& mover = on_hub ? sc->hub_mac : sc->joined;
  Mac& other = on_hub ? sc->joined : sc->hub_mac;
  mover.snap.nodes.push_back(Group("pa_in", "folder", "pa_f", "In"));
  mover.snap.nodes.push_back(Pin("pa_in1", "pa_in", "https://example.com/in1", "In 1"));
  mover.snap.nodes.push_back(Group("pa_d", "folder", "pa_s1", "D"));
  Settle(sc.get(), "three folders");
  RemoveFrom(&other, {"pa_d"});
  if (on_hub) JoinedRound(&w, &other, false); else HubRound(&w, &other, false);
  Find(&mover.snap, "pa_in")->parent = "pa_d";
  Find(&mover.snap, "pa_f")->parent = "pa_in";
  Settle(sc.get(), "moved and deleted");
  Shows(sc.get(), {"pa_f", "pa_in", "pa_in1", "pa_p1", "pa_p2"}, {"pa_d"}, "the deletion is done, and everything else is there");
  Converged(&w, &sc->hub_mac, &sc->joined, "in the end");
}

// A page is deleted elsewhere and purged, and here its list was put in another order meanwhile (one new pin can number the whole list again). The page stays deleted.
void APurgedPageWhoseListWasReordered(bool on_hub) {
  g_scenario = std::string("a purged page whose list has another order here, on the ") + (on_hub ? "Hub's computer" : "joined computer");
  auto sc = RemovalScene(true);
  World& w = sc->w;
  Mac& here = on_hub ? sc->hub_mac : sc->joined;
  Mac& other = on_hub ? sc->joined : sc->hub_mac;
  RemoveFrom(&other, {"pa_p2"});
  if (on_hub) JoinedRound(&w, &other, false); else HubRound(&w, &other, false);
  Json purge = Json::MakeObject();
  purge.Set("op", "node.purge");
  purge.Set("id", "pa_p2");
  Check(w.Command(PhoneCommand({purge})), "it is purged");
  auto at = [&](const char* id) { return std::find_if(here.snap.nodes.begin(), here.snap.nodes.end(), [&](const PublishNode& n) { return n.id == id; }); };
  std::iter_swap(at("pa_p1"), at("pa_p2"));
  Settle(sc.get(), "settled");
  size_t back = 0;
  for (const auto& [id, n] : w.HubTree()) back += n.type == "pin" && LiveOnHub(&w, id) && n.content.find("https://example.com/p2\"") != std::string::npos;
  Check(back == 0 && LiveOnHub(&w, "pa_p1"), "it stays deleted, and the other one is there");
  Converged(&w, &sc->hub_mac, &sc->joined, "in the end");
}

// Something is put in a folder that was deleted elsewhere, and the Trash is emptied before this computer hears of it. What was put in it stays; the pages that were deleted with the folder do not come back with it.
void AnAdditionToAPurgedFolder(bool on_hub) {
  g_scenario = std::string("an addition to a folder that is purged, on the ") + (on_hub ? "Hub's computer" : "joined computer");
  auto sc = RemovalScene(true);
  World& w = sc->w;
  Mac& adder = on_hub ? sc->hub_mac : sc->joined;
  Mac& other = on_hub ? sc->joined : sc->hub_mac;
  adder.snap.nodes.push_back(Pin("q", "pa_f", "https://example.com/q", "Q"));
  RemoveFrom(&other, {"pa_f"});
  if (on_hub) JoinedRound(&w, &other, false); else HubRound(&w, &other, false);
  for (const char* id : {"pa_p1", "pa_p2", "pa_f"}) {
    Json purge = Json::MakeObject();
    purge.Set("op", "node.purge");
    purge.Set("id", id);
    Check(w.Command(PhoneCommand({purge})), std::string(id) + " is purged");
  }
  Settle(sc.get(), "settled");
  size_t added = 0, deleted = 0;
  for (const auto& [id, n] : w.HubTree()) {
    if (n.type != "pin" || !LiveOnHub(&w, id)) continue;
    added += n.content.find("https://example.com/q\"") != std::string::npos;
    deleted += n.content.find("https://example.com/p1\"") != std::string::npos || n.content.find("https://example.com/p2\"") != std::string::npos;
  }
  Check(added == 1, "what was added is on the Hub, once");
  Check(deleted == 0, "the pages deleted with the folder stay deleted");
  Converged(&w, &sc->hub_mac, &sc->joined, "in the end");
}

// A create the Hub never took (a vault restored, a command lost with a store that was rolled back): the page is the only copy, and nobody deleted it.
void ALostCreate(bool noted) {
  g_scenario = std::string("a refused create") + (noted ? "" : ", a host that notes nothing");
  auto sc = RemovalScene(noted);
  World& w = sc->w;
  Mac& b = sc->joined;
  const Json before = w.join_device.Dump();
  b.snap.nodes.push_back(Pin("b_q", "pa_s1", "https://example.com/q", "Q"));
  w.block_posts = true;
  JoinedRound(&w, &b, false);
  Check(Published::Parse(b.record).entries.count("b_q") == 1, "B's record says the page was sent");
  w.join_device.Load(before);  // its command is lost with the store (the Hub never got it)
  w.Restart();
  w.block_posts = false;
  Settle(sc.get(), "settled");
  if (noted) {
    Shows(sc.get(), {"b_q"}, {}, "the page is kept and sent again");
  } else {
    Check(!Find(&b.snap, "b_q"), "(a host that reads no evidence: the only copy of the page is removed, which is what this fixes)");
  }
}

// A later deliberate deletion stands: the folder is deleted by A, put back by a phone with a page, taken in by B, and deleted again by B. Each thing has its own mark, so nothing comes back.
void ALaterDeletionStands() {
  g_scenario = "a later deletion of the same folder";
  auto sc = RemovalScene(true);
  World& w = sc->w;
  Mac& a = sc->hub_mac;
  Mac& b = sc->joined;
  RemoveFrom(&a, {"pa_f"});
  HubRound(&w, &a, false);  // A's deletion is on the Hub, and A goes quiet
  Check(w.Command(PhoneCommand({MoveOp("pa_f", "pa_s1", "m"), CreateOp("q", "pin", "pa_f", "t", Content("https://example.com/q", "Q"))})), "a phone puts the folder back with a page");
  JoinedRound(&w, &b, false);
  Check(Find(&b.snap, "pa_f") && Find(&b.snap, "q"), "B has the folder and the page");
  RemoveFrom(&b, {"pa_f"});
  JoinedRound(&w, &b, false);
  Check(!LiveOnHub(&w, "pa_f") && !LiveOnHub(&w, "q"), "B's deletion is on the Hub");
  HubRound(&w, &a, false);  // A returns
  Settle(sc.get(), "settled");
  Shows(sc.get(), {}, {"pa_f", "q", "pa_p1", "pa_p2"}, "the later deletion stands");
}

// Both computers delete the same Space. It is gone on both, in the Trash once, with nothing put back, whichever deletion is the later.
void TwoDeleteTheSameSpace(int order) {
  const char* names[] = {"A first, B reads it", "B first, A reads it", "both before either reads"};
  g_scenario = std::string("two computers delete the same Space: ") + names[order];
  auto sc = RemovalScene(true);
  World& w = sc->w;
  Mac& a = sc->hub_mac;
  Mac& b = sc->joined;
  RemoveFrom(&a, {"pa_s2"});
  RemoveFrom(&b, {"pa_s2"});
  if (order == 0) {
    HubRound(&w, &a, false);
    JoinedRound(&w, &b, false);
  } else if (order == 1) {
    JoinedRound(&w, &b, false);
    HubRound(&w, &a, false);
  } else {
    w.block_posts = true;  // B's deletion waits in its outbox while A's goes to the Hub
    JoinedRound(&w, &b, false);
    w.block_posts = false;
    HubRound(&w, &a, false);
    JoinedRound(&w, &b, false);
  }
  for (int i = 0; i < 3; ++i) { HubRound(&w, &a, false); JoinedRound(&w, &b, false); }
  Settle(sc.get(), "settled");
  Shows(sc.get(), {"pa_s1"}, {"pa_s2", "pa_w"}, "the Space is gone");
  Check(a.removals.empty() && b.removals.empty(), "and no marker is left");
}

// Three computers, random additions, moves (within and across Spaces), nested folders, deletions, undo, offline spells, lost acknowledgements, sends that wait, stores rolled back, restarts, and a split that only
// the Hub has; then a quiet settle. `old_computer`: the third computer plans without the flag, as v0.1.5 does. The oracle has no percentage anywhere:
//  - nothing nobody deleted is unreachable (a folder that was an orphan and had to change its Space is in the Trash with a rescue mark: its pages are in the Space);
//  - the Hub and all computers agree, and the commands settle (no orphan is left waiting);
//  - every deleted thing that is live has a reason the test can name: a queued move (the move was waiting in an outbox when the deletion was seen), a deletion by two computers with different contents, or an
//    old computer in the run; nothing else may come back;
//  - every marker left at the end has a reason too (here: none may be left).
// `two`: two shared Profiles, "pa" and "pb", with moves of pins, folders and Spaces between them, last Spaces deleted, purges, a lost record, a deletion made twice with a restore in between, and
// things displaced by a lost registry; and what ends in a Profile is there only because a person put it there.
// `windows`: the last window of a Profile is closed now and then, on any computer, and opened again some rounds later: meanwhile it is sent for as the disk has it (PublishSnapshot::windowless), or only
// listed; nothing is applied to it, and nobody edits it. Things are renamed too, and a name that somebody has replaced never comes back.
// `damage`: now and then a computer's files are lost or put back from some rounds ago (the record, the preferences of its Profiles, removals.json, or several of them), with a window open or not. Nothing
// else changes: what somebody replaced, moved away or deleted does not come back, and nothing is lost but what was never sent from the preferences that were lost.
void RemovalsRandom(uint64_t seed, int rounds, bool old_computer, bool two = false, bool windows = false, bool damage = false, bool leaves = false) {
  g_scenario = std::string("removals, three computers, seed ") + std::to_string(seed) + (old_computer ? ", one old computer" : "") + (two ? ", two Profiles" : "") + (windows ? ", windows that close" : "") + (leaves ? ", a computer that leaves and comes back" : "") + (damage ? ", files lost or old" : "");
  struct NoQuestions {  // (no question is asked here: what a mass removal would ask is not what these runs are about)
    bool was = g_apply.hold_mass_removals;
    NoQuestions() { g_apply.hold_mass_removals = false; }
    ~NoQuestions() { g_apply.hold_mass_removals = was; }
  } no_questions;
  g_world_seed = seed;
  auto sc = RemovalScene(true, two);
  g_rng = seed;
  World& w = sc->w;
  Mac& a = sc->hub_mac;
  Mac& b = sc->joined;
  // An independently paired third replica, with its own durable state and outbox.
  MemoryStore third;
  auto b_replica = std::move(w.join);
  auto config = w.join_config;
  config.store = third.table();
  w.join = std::make_unique<DesktopReplica>(config);
  w.Join();
  Mac c = b;
  c.tag = "c";
  c.noted = !old_computer;
  Check(Ok(w.join->LinkProfile("Default", "pa")), "the third computer is linked");
  if (two) Check(Ok(w.join->LinkProfile("Profile 1", "pb")), "the third computer is linked to the second Profile");
  w.join.swap(b_replica);
  std::map<std::string, bool> all_sent;  // after its last round nothing of a computer waited to be sent
  const auto third_round = [&] {
    w.join.swap(b_replica);
    const Counts counts = JoinedRound(&w, &c, false);
    all_sent["c"] = w.up && !c.NoWindowAtAll() && counts.ops + counts.actions == 0;
    w.join.swap(b_replica);
    return counts;
  };
  // Splits are Hub-only: a phone's split with two pages in a Space that is deleted in some runs.
  Json split = ParseJson(R"({"op":"node.create","id":"sp","type":"split","parent":"pa_s2","pos":"t","layout":{"orientation":"horizontal","children":["sp-a","sp-b"],"ratios":[5000,5000],"focus":"sp-a"}})");
  Check(w.Command(PhoneCommand({split, CreateOp("sp-a", "pin", "sp", "k", Content("https://example.com/a", "A")), CreateOp("sp-b", "pin", "sp", "m", Content("https://example.com/b", "B"))})), "a split is made on the Hub");
  const bool tracing = std::getenv("CRESCENT_TWO_DESKTOP_TRACE") != nullptr, planning = std::getenv("CRESCENT_TWO_DESKTOP_PLAN") != nullptr;
  struct Trace {
    bool now;  // with the plans: said when it happens, else at the end of a run that failed
    std::vector<std::string> lines = {};
    void push_back(const std::string& line) {
      if (now) std::fprintf(stderr, "%s\n", line.c_str());
      else lines.push_back(line);
    }
  } trace{planning};
  // Witnesses. A move waiting in an outbox shows in the view and not in the confirmed state; what each computer erased under a root shows whether two deletions had the same contents.
  std::map<std::string, std::map<std::string, std::set<std::string>>> contents;
  std::map<std::string, std::set<std::string>> pending, overlap;
  std::set<std::string> moved_meanwhile;  // moved by some computer that may not have heard of a deletion of it: a move that reaches the Hub after the trash brings the page out once (7.11)
  const auto pending_moves = [&](DesktopReplica* replica) {
    const auto view = HubNodesOfAnswer(replica->CallText("tree", "{}"));
    const auto base = HubNodesOfAnswer(replica->CallText("confirmedTree", "{}"));
    for (const auto& [id, n] : view) {
      if (base.count(id) && base.at(id).parent != n.parent && n.parent != "trash") pending[id].insert(n.parent);
      // (Another place in its list waits in a queue while somebody deletes the thing: it brings the thing back once, as a move does. Only a computer that is offline that long has one.)
      if (g_removed_by_person.count(id) && base.count(id) && base.at(id).pos != n.pos && n.parent != "trash") overlap[id].insert(n.parent);
    }
  };
  const auto erase_root = [&](Mac* m, const std::string& root) {
    std::set<std::string>& erased = contents[root][m->tag];
    erased.clear();
    for (const PublishNode& n : m->snap.nodes) {
      if (!IsBelow(m->snap, n.id, root)) continue;
      erased.insert(n.id);
      overlap[n.id] = pending[n.id];
    }
    RemoveFrom(m, {root});
  };
  std::set<std::string> ever{"sp", "sp-a", "sp-b"};
  std::set<std::string> orphan_while_deleted;  // deleted by somebody, and seen on the Hub as an orphan: a rescue that waits in a queue can move it once, after its deletion (7.11)
  // The Profiles a thing may end in: the one it was first seen in, and any a person moved it to (nothing else ever puts a thing in a Profile).
  std::map<std::string, std::set<std::string>> allowed;
  std::map<std::string, std::string> crossed_to;     // what a person moved into a Profile: where to
  std::map<std::string, std::set<std::string>> born_under;  // the containers a thing has been seen in (a thing put in a container that a person moves to another Profile, before it is told, goes with it; one rescued out of a container deleted from a Profile is put in that Profile)
  std::set<std::string> crossed;       // what a person moved into the other Profile (a deletion made before the move was heard of stays below it, protected)
  std::set<std::string> last_spaces;   // the Spaces a person deleted as all of a Profile's Spaces (a Profile keeps one: another computer may keep the first, and the Hub gets it back)
  std::set<std::string> purged_ids;    // what a phone purged (an empty thing in the Trash)
  std::set<std::string> late_added;    // a container a person had deleted, that another computer still had and put something in
  std::set<std::string> told;          // what the Hub has ever had (an open tab's row says nothing of a pin that was made of it)
  const auto remember = [&] {
    for (Mac* m : {&a, &b, &c}) {
      m->RememberProfiles();
      for (const PublishNode& n : m->snap.nodes) {
        ever.insert(n.id);
        if (n.type != "profile" && m->known_profile.count(n.id)) allowed[n.id].insert(m->known_profile.at(n.id));
        std::set<std::string>& chain = born_under[n.id];  // (every container it has been seen in, on any computer)
        for (std::string up = Strip(n.parent); !up.empty() && !chain.count(up);) {
          chain.insert(up);
          const PublishNode* node = Find(&m->snap, up);
          if (!node) break;
          up = Strip(node->parent);
        }
      }
    }
    const std::map<std::string, HubNode> hub_now = w.HubTree();
    for (const auto& [id, n] : hub_now) if (n.type != "tab") told.insert(id);
    for (const auto& [id, n] : hub_now) {
      std::set<std::string>& chain = born_under[id];  // (and every container the Hub has had it in)
      for (std::string at = Strip(n.parent); hub_now.count(at) && !chain.count(at); at = Strip(hub_now.at(at).parent)) chain.insert(at);
    }
    for (const auto& [id, n] : hub_now) {
      const auto up = hub_now.find(n.parent);
      if (up != hub_now.end() && up->second.parent == "trash" && IsRemovalPos(up->second.pos) && g_removed_by_person.count(id)) orphan_while_deleted.insert(id);
    }
  };
  remember();
  const auto put_in_profile = [&](Mac* m, const std::string& root, const std::string& profile) {  // the person put `root` (and what is in it) in `profile`
    for (const PublishNode& n : m->snap.nodes) if (n.id == root || IsBelow(m->snap, n.id, root)) allowed[n.id].insert(profile);
  };
  // Half of the runs with windows have a calm network (offline spells only: no lost acknowledgement, no queue that arrives late, no lost record): in those a name that somebody has replaced never comes back.
  const bool calm = windows && seed % 2 == 0;
  // What the Hub had for each thing before: the names (every name is given once in a run) and the places. No computer puts one of them back, but where its own person moves a thing there again.
  std::map<std::string, std::set<std::string>> earlier_names, earlier_places;
  std::set<std::string> forgotten;                    // deletions that were not sent when the files that say so were lost: the thing may be there again
  const auto hub_name = [&](const HubNode& n) { return S(ParseJson(n.type == "pin" ? n.content : n.meta), n.type == "pin" ? "title" : "name"); };
  const auto person_moves = [&](Mac* m, const std::string& id, const std::string& dest) { m->own_move[id] = dest; };
  // A round of a computer, with or without a window: it puts no name and no place back that the Hub had before, and brings nothing out of the Trash.
  const auto watched = [&](Mac* m, const std::function<void()>& round) {
    const std::map<std::string, HubNode> was = w.HubTree();
    const std::map<std::string, std::string> own_move = m->own_move;
    round();
    // What a person has put in a thing goes with that thing to the Profile the Hub has it in, which may be another one than on this person's computer.
    const std::map<std::string, HubNode> put = w.HubTree();
    for (const auto& [id, dest] : own_move) {
      if (!put.count(id) || Strip(put.at(id).parent) != dest) continue;
      std::string at = dest;
      for (size_t step = 0; step <= put.size() && put.count(at) && put.at(at).type != "profile"; ++step) at = Strip(put.at(at).parent);
      if (at != "trash") for (const auto& [below, n] : put) if (below == id || IsBelow(m->snap, below, id)) allowed[below].insert(at);
    }
    if (!calm) return;
    const std::string by = m->tag + (m->NoWindowAtAll() ? ", which has no window" : "");
    const std::map<std::string, HubNode> now = w.HubTree();
    const auto deleted_in = [](const std::map<std::string, HubNode>& tree, std::string at) {
      for (size_t step = 0; step <= tree.size() && tree.count(at); ++step) {
        if (tree.at(at).parent == "trash") return true;
        at = Strip(tree.at(at).parent);
      }
      return at != "root";
    };
    const auto deleted = [&](const std::string& at) { return deleted_in(now, at); };  // (what was in a thing that is deleted by now goes to the live place above it, wherever it has been before)
    for (const auto& [id, n] : now) {
      const auto before = was.find(id);
      if (before == was.end() || n.type == "split" || n.type == "tab" || before->second.type == "tab") continue;
      const std::string now_named = hub_name(n), was_named = hub_name(before->second), was_under = before->second.parent;
      if (now_named != was_named) {
        Check(!earlier_names[id].count(now_named), id + " was given the name " + now_named + " again by " + by);
        earlier_names[id].insert(was_named);
      }
      if (n.parent == was_under) continue;
      if (was_under == "trash") {
        const bool added_to = !m->NoWindowAtAll() && (late_added.count(id) || last_spaces.count(id) || own_move.count(id));
        Check(g_rescued.count(id) > 0 || added_to, id + " was brought out of the Trash by " + by);
      } else if (n.parent != "trash") {
        // (Its own person's move of this thing; or of something into it, while somebody else moved it into that: one of the two has to give way, and this computer's own stands.)
        const auto inside = [&](std::string at, const std::string& above) {
          for (size_t step = 0; step <= now.size() && at != above && now.count(at); ++step) at = Strip(now.at(at).parent);
          return at == above;
        };
        const bool own = (own_move.count(id) && (own_move.at(id) == n.parent || deleted(own_move.at(id)) || deleted_in(was, own_move.at(id)))) || std::any_of(own_move.begin(), own_move.end(), [&, &id = id](const auto& move) { return inside(move.second, id); });
        Check(own || g_rescued.count(id) || deleted(Strip(was_under)) || !earlier_places[id].count(n.parent), id + " was moved back from " + was_under + " to " + n.parent + " by " + by);
        earlier_places[id].insert(was_under);
      }
    }
  };
  const auto shut = [](Mac* m, const std::string& profile) { return m->closed.count(profile) + m->listed.count(profile) + m->away.count(profile) > 0; };
  const auto name_of = [](PublishNode* n) -> std::string& { return n->type == "pin" ? n->title : n->name; };
  const auto rename = [&](Mac* m) {
    std::vector<std::string> any;
    for (const PublishNode& n : m->snap.nodes) {
      if (n.type == "profile" || n.type == "tab") continue;
      const std::string profile = IsBelow(m->snap, n.id, "pa") ? "pa" : "pb";
      if (!shut(m, profile)) any.push_back(n.id);
    }
    if (any.empty()) return;
    PublishNode* n = Find(&m->snap, OneOf(any));
    name_of(n) = "Named " + m->tag + std::to_string(++m->next);
    trace.push_back(m->tag + " renames " + n->id + " to " + name_of(n));
  };
  const auto edit = [&](Mac* m) {
    const std::string home = two && Pick(2) ? "pb" : "pa";
    const std::string other = home == "pa" ? "pb" : "pa";
    if (shut(m, home) || (two && shut(m, other))) return;  // (nobody edits what has no window)
    m->RememberProfiles();
    const auto into = [&](const std::string& holder) {  // something is put in `holder` here: if the person deleted it elsewhere, that is a late addition
      for (std::string at = holder; !at.empty();) {
        const PublishNode* n = Find(&m->snap, at);
        if (!n) break;
        if (g_removed_by_person.count(at)) late_added.insert(at);
        at = Strip(n->parent);
      }
    };
    std::vector<std::string> holders, pins, folders, spaces;
    for (const PublishNode& n : m->snap.nodes) {
      if (n.type == "profile" || !IsBelow(m->snap, n.id, home)) continue;
      if (n.type == "space") { holders.push_back(n.id); if (n.id != home + "_s1") spaces.push_back(n.id); }  // (the Profile keeps its first Space)
      if (n.type == "folder") { holders.push_back(n.id); folders.push_back(n.id); }
      if (n.type == "pin") pins.push_back(n.id);
    }
    switch (Pick(two ? 20 : 15)) {
      case 15: case 16: {  // the person moves a pin or a folder into the other Profile (a folder is made again under new ids there: it changes its Space)
        std::vector<std::string> there;
        for (const PublishNode& n : m->snap.nodes) if (n.type == "space" && n.parent == other) there.push_back(n.id);
        const std::vector<std::string>& candidates = Pick(2) ? pins : folders;
        if (candidates.empty() || there.empty()) break;
        const std::string id = OneOf(candidates), dest = OneOf(there);
        trace.push_back(m->tag + " moves " + id + " to " + dest + " of the other Profile");
        for (const PublishNode& n : m->snap.nodes) if (IsBelow(m->snap, n.id, id)) moved_meanwhile.insert(n.id);
        if (Find(&m->snap, id)->type == "folder") {
          std::map<std::string, std::string> changed;
          for (const std::string& f : folders) if (IsBelow(m->snap, f, id)) { changed[f] = m->NewId("fo"); overlap[f] = pending[f]; m->Removed({f}); }
          Find(&m->snap, id)->parent = dest;
          for (PublishNode& n : m->snap.nodes) {
            if (changed.count(n.id)) n.id = changed.at(n.id);
            if (changed.count(n.parent)) { n.parent = changed.at(n.parent); m->own_move[n.id] = n.parent; }
          }
          crossed.insert(id); crossed_to[id] = other;
          for (const auto& [old_id, new_id] : changed) { allowed[new_id].insert(other); crossed.insert(new_id); crossed_to[new_id] = other; }
          for (const PublishNode& n : m->snap.nodes) if (IsBelow(m->snap, n.id, id) || changed.count(n.id) || n.id == id) allowed[n.id].insert(other);
        } else {
          person_moves(m, id, dest);
          Find(&m->snap, id)->parent = dest;
          allowed[id].insert(other);
          crossed.insert(id); crossed_to[id] = other;
        }
        break;
      }
      case 17: {  // the person moves a whole Space into the other Profile
        if (spaces.empty()) break;
        const std::string id = OneOf(spaces);
        trace.push_back(m->tag + " moves Space " + id + " to the other Profile");
        for (const PublishNode& n : m->snap.nodes) if (IsBelow(m->snap, n.id, id)) moved_meanwhile.insert(n.id);
        person_moves(m, id, other);
        Find(&m->snap, id)->parent = other;
        put_in_profile(m, id, other);
        crossed.insert(id); crossed_to[id] = other;
        crossed_to[id] = other;
        break;
      }
      case 18:  // the host's record is lost
        if (m->noted && !calm) {
          for (const auto& [id, removal] : m->OpenMarkers()) forgotten.insert(id);
          m->record.clear();
          trace.push_back(m->tag + " loses its record");
        }
        break;
      case 19: {  // a thing in the Trash is purged (by a phone)
        std::vector<std::string> trashed;
        {
          const std::map<std::string, HubNode> hub_now = w.HubTree();
          std::set<std::string> holds;  // (nothing purges a container that still has something under it: only what is empty is purged)
          for (const auto& [id, n] : hub_now) holds.insert(n.parent);
          for (const auto& [id, n] : hub_now) if (n.parent == "trash" && (n.type == "pin" || n.type == "folder") && !holds.count(id)) trashed.push_back(id);
        }
        if (trashed.empty()) break;
        const std::string id = OneOf(trashed);
        Json purge = Json::MakeObject();
        purge.Set("op", "node.purge"); purge.Set("id", id);
        trace.push_back(m->tag + " purges " + id);
        purged_ids.insert(id);
        w.Command(PhoneCommand({purge}));
        break;
      }
      case 9: case 10: case 11: case 12: {  // a move, within a Space or across Spaces (a folder that changes its Space is made again under new ids, as the browser does)
        const std::vector<std::string>& candidates = Pick(2) ? pins : folders;
        if (candidates.empty() || holders.empty()) break;
        const std::string id = OneOf(candidates), dest = OneOf(holders);
        if (IsBelow(m->snap, dest, id) || Find(&m->snap, id)->parent == dest) break;
        into(dest);
        trace.push_back(m->tag + " moves " + id + " to " + dest);
        for (const PublishNode& n : m->snap.nodes) if (IsBelow(m->snap, n.id, id)) moved_meanwhile.insert(n.id);
        if (Find(&m->snap, id)->type == "folder" && m->SpaceOf(id) != m->SpaceOf(dest)) {
          std::map<std::string, std::string> changed;
          for (const std::string& f : folders) if (IsBelow(m->snap, f, id)) {
            changed[f] = m->NewId("fo");
            overlap[f] = pending[f];
            m->Removed({f});
          }
          Find(&m->snap, id)->parent = dest;
          for (PublishNode& n : m->snap.nodes) {
            if (changed.count(n.id)) n.id = changed.at(n.id);
            if (changed.count(n.parent)) { n.parent = changed.at(n.parent); m->own_move[n.id] = n.parent; }
          }
        } else {
          person_moves(m, id, dest);
          Find(&m->snap, id)->parent = dest;
        }
        break;
      }
      case 13: {  // the person deletes a pin and undoes it at once
        if (pins.empty()) break;
        const std::string id = OneOf(pins);
        const PublishSnapshot saved = m->snap;
        const std::set<std::string> previous = g_removed_by_person;
        RemoveFrom(m, {id});
        m->snap = saved;
        m->removals.erase(id);
        g_removed_by_person = previous;
        trace.push_back(m->tag + " undoes delete " + id);
        break;
      }
      case 14: {
        if (folders.empty()) break;
        const std::string id = m->NewId("fo"), parent = OneOf(folders);
        into(parent);
        m->snap.nodes.push_back(Group(id, "folder", parent, "Nested " + id));
        trace.push_back(m->tag + " nests " + id + " in " + parent);
        break;
      }
      case 8: {
        const std::string id = m->NewId("sp");
        m->snap.nodes.push_back(Group(id, "space", home, "Space " + std::to_string(m->next)));
        trace.push_back(m->tag + " adds Space " + id);
        break;
      }
      case 0: case 1: case 2:
        if (!holders.empty()) {
          const std::string parent = OneOf(holders), id = m->NewId("pi");
          into(parent);
          m->snap.nodes.push_back(Pin(id, parent, "https://" + m->tag + std::to_string(m->next) + ".example.com/", "Page " + std::to_string(m->next)));
          trace.push_back(m->tag + " adds " + id + " in " + parent);
        }
        break;
      case 3:
        if (!holders.empty()) {
          const std::string parent = OneOf(holders), id = m->NewId("fo");
          into(parent);
          m->snap.nodes.push_back(Group(id, "folder", parent, "Folder " + std::to_string(m->next)));
          trace.push_back(m->tag + " adds folder " + id + " in " + parent);
        }
        break;
      case 4: case 5:
        if (!pins.empty()) { const std::string id = OneOf(pins); erase_root(m, id); trace.push_back(m->tag + " deletes " + id); }
        break;
      case 6:
        if (!folders.empty()) { const std::string id = OneOf(folders); erase_root(m, id); trace.push_back(m->tag + " deletes folder " + id); }
        break;
      default:
        if (!spaces.empty()) { const std::string id = OneOf(spaces); erase_root(m, id); trace.push_back(m->tag + " deletes Space " + id); }
        break;
    }
  };
  // The files of a computer, as they were at the end of each round (`damage`).
  struct Files { PublishSnapshot snap; std::map<std::string, PublishSnapshot::Removal> removals; std::map<std::string, ProfileStamp> stamps; std::map<std::string, std::string> held; std::set<std::string> ended; std::string record; bool all_sent = false; };
  std::map<std::string, std::vector<Files>> kept_files;
  const auto harm = [&](Mac* m) {
    if (!m->comebacks.empty() || !m->away.empty()) return;  // (not while its registry is lost, nor while a Profile is out of the library)
    // (Nor again before a window has settled the last: an old record and then old preferences can make one consistent earlier time together, see below.)
    if (!UnsettledProfiles(m->View(nullptr), Published::Parse(m->record), w.HubTree()).empty()) return;
    std::vector<Files>& all = kept_files[m->tag];
    const auto deletions_of = [&](const std::map<std::string, PublishSnapshot::Removal>& open) { for (const auto& [id, removal] : open) forgotten.insert(id); };
    const Files old = all.empty() ? Files{m->snap, m->removals, m->stamps, m->held, m->ended, m->record} : all[all.size() - 1 - Pick(std::min<size_t>(all.size(), 12))];
    size_t kind = Pick(6);
    // (Everything of an earlier time together is a computer that was away since then. What it had not sent then is a change of its own, which nothing can tell from one made now: only copies with nothing unsent.)
    if (kind == 5 && !old.all_sent) kind = 2;
    // (An old record alone is known by what the preferences remember of a newer one. Those of a Profile that was sent for with no window could not take note of that yet: what was sent then is taken for not sent.)
    const Published last = Published::Parse(m->record);
    for (const std::string& profile : m->linked) if (kind == 1 && last.entries.count(profile) && m->stamps[profile].recorded != last.entries.at(profile).made_with) kind = 0;
    const char* names[] = {"loses its record", "gets an old record", "gets old preferences", "loses removals.json", "loses its record and removals.json", "gets all its files of before"};
    trace.push_back(m->tag + " " + names[kind] + (m->NoWindowAtAll() ? " with no window open" : ""));
    deletions_of(m->OpenMarkers());
    if (kind == 0 || kind == 4) m->record.clear();
    if (kind == 1 || kind == 5) m->record = old.record;
    if (kind == 3 || kind == 4) m->ended.clear();
    if (kind == 5) m->ended = old.ended;
    if (kind == 2 || kind == 5) {
      const PublishSnapshot now = m->snap;
      m->snap.nodes = old.snap.nodes;
      for (bool more = true; more;) {
        more = false;
        for (PublishNode& n : m->snap.nodes) {
          for (std::string* id : {&n.id, &n.parent}) if (const auto now_is = m->given.find(*id); now_is != m->given.end()) { *id = now_is->second; more = true; }
        }
      }
      m->snap.removed_spaces = old.snap.removed_spaces;
      m->snap.displaced = old.snap.displaced;
      m->removals = old.removals;
      m->stamps = old.stamps;
      m->held = old.held;
      m->marks_used.insert(m->linked.begin(), m->linked.end());  // (files are put back with the browser not running, and each run begins marks of its own)
      // (An own move that was not sent and is in the old copy too is still one.)
      std::erase_if(m->own_move, [&](const auto& move) { const PublishNode* n = Find(&m->snap, move.first); return !n || n->parent != move.second; });
      deletions_of(m->OpenMarkers());
      // What was only here, and never sent, is lost with the preferences.
      const std::map<std::string, HubNode> hub_now = w.HubTree();
      for (const PublishNode& n : m->snap.nodes) if (!told.count(n.id)) forgotten.insert(n.id);  // (made and deleted here since, and nobody was ever told of it)
      for (const PublishNode& n : now.nodes) {
        const bool elsewhere = Find(&a.snap, n.id) || Find(&b.snap, n.id) || Find(&c.snap, n.id);
        if (!elsewhere && !hub_now.count(n.id)) ever.erase(n.id);
      }
    }
  };
  int duplicate_marks = 0;
  // Events of a two-Profile run: the last Spaces of a Profile deleted (with the older note too), a deletion made twice by two computers with a restore in between, and a lost registry that shows the pages
  // of a missing folder in the first Space for a while (the pages are "displaced").
  const auto events = [&](Mac* m) {
    if (!m->noted || shut(m, "pa") || shut(m, "pb")) return;
    m->RememberProfiles();
    const std::string home = Pick(2) ? "pb" : "pa";
    switch (Pick(6)) {
      case 0: {
        std::vector<std::string> spaces;
        for (const PublishNode& n : m->snap.nodes) if (n.type == "space" && n.parent == home) spaces.push_back(n.id);
        if (spaces.empty()) break;
        trace.push_back(m->tag + " deletes every Space of " + home);
        for (const std::string& id : spaces) { erase_root(m, id); last_spaces.insert(id); }
        m->snap.removed_spaces[spaces.back()] = home;
        m->snap.nodes.push_back(Group(m->NewId("sp"), "space", home, "Fresh " + m->tag));  // (a Profile always has a Space in the browser: the person is given a new one)
        break;
      }
      case 1: {
        const std::map<std::string, HubNode> hub_now = w.HubTree();
        std::vector<std::string> trashed;
        for (const auto& [id, n] : hub_now) if (n.parent == "trash" && n.type == "pin" && IsRemovalPos(n.pos) && m->known_profile.count(id)) trashed.push_back(id);
        if (trashed.empty()) break;
        const std::string id = OneOf(trashed), profile = m->known_profile.at(id);
        std::string space;
        for (const auto& [sid, n] : hub_now) if (n.type == "space" && n.parent == profile) space = sid;
        if (space.empty()) break;
        trace.push_back(m->tag + " restores " + id + " and deletes it again");
        Json trash = TrashOp(id);
        trash.Set("pos", MakeRemovalPos("dup" + std::to_string(++duplicate_marks), profile));
        w.Command(PhoneCommand({MoveOp(id, space, PosIn(&w, space, false)), trash}));
        break;
      }
      case 2: {
        std::vector<std::string> candidates;
        for (const PublishNode& n : m->snap.nodes) {
          if (n.type != "folder" || !IsBelow(m->snap, n.id, home)) continue;
          bool has_pin = false, has_folder = false;  // (a folder with folders in it is not lost alone: they would hang from nothing)
          for (const PublishNode& k : m->snap.nodes) { has_pin = has_pin || (k.type == "pin" && k.parent == n.id); has_folder = has_folder || (k.type == "folder" && k.parent == n.id); }
          if (has_pin && !has_folder) candidates.push_back(n.id);
        }
        const std::string first = home + "_s1";
        if (candidates.empty() || !Find(&m->snap, first)) break;
        const std::string folder_id = OneOf(candidates);
        trace.push_back(m->tag + " loses its registry for " + folder_id);
        // (Deleted and purged elsewhere before the registry is back, it is taken for a folder the person put back, and a page of it for one the person moved out: they come back once.)
        forgotten.insert(folder_id);
        for (const PublishNode& n : m->snap.nodes) if (n.type == "pin" && n.parent == folder_id) forgotten.insert(FirstId(n.id));
        size_t at = 0;
        for (size_t i = 0; i < m->snap.nodes.size(); ++i) if (m->snap.nodes[i].id == folder_id) at = i;
        const PublishNode folder = m->snap.nodes[at];
        std::vector<std::string> pins;
        for (PublishNode& n : m->snap.nodes) if (n.type == "pin" && n.parent == folder_id) { pins.push_back(n.id); n.parent = first; }
        m->snap.nodes.erase(m->snap.nodes.begin() + static_cast<long>(at));
        for (const std::string& pin : pins) m->snap.displaced.insert(pin);
        m->comebacks.push_back({1 + static_cast<int>(Pick(3)), [m, folder, at, pins, &purged_ids] {
          // (the registry is back: the folder returns where it was, unless what held it was removed meanwhile; the pages then stay where they are shown)
          if (!Find(&m->snap, folder.id) && !m->removed_here.count(folder.id)) {  // (nor when it was made again from the Hub meanwhile, and deleted)
            if (Find(&m->snap, Strip(folder.parent))) m->snap.nodes.insert(m->snap.nodes.begin() + static_cast<long>(std::min(at, m->snap.nodes.size())), folder);
            else purged_ids.insert(folder.id);  // (what held it went meanwhile: the registry is not back for it, and nobody deleted it; it is the lost registry's)
          }
          for (const std::string& pin : pins) {
            m->snap.displaced.erase(pin);
            if (PublishNode* n = Find(&m->snap, pin)) if (n->parent != folder.id && Find(&m->snap, folder.id)) n->parent = folder.id;
          }
        }});
        break;
      }
      default:
        break;
    }
  };
  // `leaves`: now and then a Profile of a joined computer leaves the library and is added again some rounds later, with a page pinned meanwhile that this computer had shared as its open tab (a pin keeps the id
  // of its tab). Either the Profile was signed in to another account by mistake (its rows are closed, or not yet), or the Hub's computer removed this one, which comes back as another device (the rows are
  // forgotten, as a Hub of one's own does it, or stay, as in Crescent Cloud).
  struct Away { int rounds = 0; bool removed = false; };
  std::map<Mac*, Away> away;
  const auto on_its_replica = [&](Mac* m, const std::function<void()>& what) {
    if (m == &c) w.join.swap(b_replica);
    what();
    if (m == &c) w.join.swap(b_replica);
  };
  const auto quiet_network = [&] { w.up = true; w.fail_every = w.lose_acks = 0; w.block_posts = false; };
  const auto leave = [&](Mac* m) {
    if (away.count(m) || !m->comebacks.empty() || m->linked.empty()) return;
    const std::string profile = two && Pick(2) ? "pb" : "pa";
    std::string space;
    for (const PublishNode& n : m->snap.nodes) if (n.type == "space" && n.parent == profile && space.empty()) space = n.id;
    if (space.empty() || shut(m, profile)) return;
    quiet_network();
    // (With two Profiles both go: what is moved from one to the other elsewhere while only one is out of the library is here twice, the copy of the one that is out being this computer's own.)
    const bool removed = two || Pick(3) == 0, rows_stay = Pick(2) == 0;
    const std::string id = m->NewId("shared"), url = "https://" + id + ".example.com/";
    bool left = false;
    on_its_replica(m, [&] {
      PublishNode tab = Pin(id, "today:" + space, url, "Shared " + id);
      tab.type = "tab";
      m->snap.nodes.push_back(tab);
      m->snap.open_tabs = true; m->snap.device_name = m->tag; m->snap.device_platform = "macos";
      watched(m, [&] { JoinedRound(&w, m, false); JoinedRound(&w, m, false); });
      if (!Find(&m->snap, space)) return;  // (another computer deleted the Space meanwhile)
      const std::string device = ReplicaDevice(&w);
      if (removed) {
        Json revoke = Json::MakeObject();
        revoke.Set("device", device);
        Check(Ok(w.Call("revoke", revoke)), "the Hub's computer removes " + m->tag);
        if (!rows_stay) Check(w.Command(ForgetDeviceCommand(device, 0)), "and forgets its rows");
        m->record.clear();
        m->away = m->linked;
        left = true;
      } else {
        const HubCall call = [&](const std::string& action, const std::string& args) { return w.join->CallText(action, args); };
        call("sync", "{}");
        if (!rows_stay) {
          const TabsResult closed = CloseProfileTabs(m->record, profile, call);
          Check(closed.error.empty(), "its rows are closed: " + closed.error);
          m->record = closed.record;
        }
        if (Ok(w.join->UnlinkProfile(profile == "pa" ? "Default" : "Profile 1"))) {  // (not while something waits to be delivered)
          m->record = ReleaseProfile(m->record, profile).record;
          m->away = {profile};
          left = true;
        }
      }
    });
    m->snap.open_tabs = false;
    std::erase_if(m->snap.nodes, [&](const PublishNode& n) { return n.type == "tab"; });
    if (Find(&m->snap, space)) m->snap.nodes.push_back(Pin(id, space, url, "Shared " + id));  // (the person pins it)
    if (!left) return;
    for (const std::string& one : m->away) { m->linked.erase(one); m->closed.erase(one); m->listed.erase(one); }
    m->own_move.clear();
    kept_files[m->tag].clear();
    away[m] = {1 + static_cast<int>(Pick(4)), removed};
    trace.push_back(m->tag + (removed ? " is removed from the library" : " leaves the library with " + profile) + (rows_stay ? ", its rows stay" : "") + ", and pins its shared tab " + id);
  };
  const auto come_back = [&](Mac* m) {
    quiet_network();
    on_its_replica(m, [&] {
      if (away.at(m).removed) {
        (m == &c ? third : w.join_device).Load(MemoryStore().Dump());
        w.join = std::make_unique<DesktopReplica>(m == &c ? config : w.join_config);
        w.Join();
      }
      Check(PullAll(&w), m->tag + " reads the library again");
      for (const std::string& profile : m->away) Check(Ok(w.join->LinkProfile(profile == "pa" ? "Default" : "Profile 1", profile)), profile + " is linked again");
      const std::string tree = w.join->CallText("tree", "{}");
      const std::map<std::string, HubNode> hub = HubNodesOfAnswer(tree);
      const RemovalEvidence evidence = RemovalEvidenceOfAnswer(tree);
      const std::set<std::string> back = m->away;
      m->away.clear();
      m->linked.insert(back.begin(), back.end());
      Touch(m);
      for (const std::string& profile : back) m->record = LinkBaseline(m->record, profile, m->View(&hub), hub, nullptr, &evidence).record;
      Acknowledge(m);
    });
    kept_files[m->tag].clear();
    away.erase(m);
    trace.push_back(m->tag + " is back in the library");
  };
  for (int round = 0; round < rounds; ++round) {
    if (leaves) {
      for (Mac* m : {&b, &c}) {
        if (away.count(m)) { if (--away.at(m).rounds <= 0) come_back(m); }
        else if (Pick(9) == 0) leave(m);
      }
    }
    for (Mac* m : {&a, &b, &c}) {
      for (auto it = m->comebacks.begin(); it != m->comebacks.end();) {
        if (--it->first <= 0) { it->second(); it = m->comebacks.erase(it); } else ++it;
      }
    }
    if (windows) {
      for (Mac* m : {&a, &b, &c}) {
        for (const std::string& id : m->linked) if (shut(m, id) && Pick(3) == 0) { m->closed.erase(id); m->listed.erase(id); trace.push_back(m->tag + " opens a window of " + id); }
        if (Pick(2)) rename(m);
      }
    }
    pending.clear();
    pending_moves(w.join.get());
    pending_moves(b_replica.get());
    for (size_t k = Pick(3); k > 0; --k) edit(&a);
    for (size_t k = Pick(3); k > 0; --k) edit(&b);
    for (size_t k = Pick(3); k > 0; --k) edit(&c);
    if (two) for (Mac* m : {&a, &b, &c}) if (Pick(4) == 0) events(m);
    remember();
    if (windows) {
      for (Mac* m : {&a, &b, &c}) {
        if (!m->noted || !m->comebacks.empty()) continue;  // (a build that follows the rule; not while its registry is lost)
        for (const std::string& id : m->linked) {
          if (shut(m, id) || Pick(4)) continue;
          (Pick(4) ? m->closed : m->listed).insert(id);
          trace.push_back(m->tag + " closes the last window of " + id + (m->listed.count(id) ? " (only listed)" : ""));
        }
      }
    }
    // (A deletion made before a window has settled what the lost files left open is one of those too.)
    {
      const std::map<std::string, HubNode> hub_now = w.HubTree();
      for (Mac* m : {&a, &b, &c}) {
        const std::set<std::string> open = UnsettledProfiles(m->View(nullptr), Published::Parse(m->record), hub_now);
        for (const auto& [id, removal] : m->OpenMarkers()) if (open.count(removal.profile)) forgotten.insert(id);
      }
    }
    w.up = Pick(6) != 0;
    w.fail_every = Pick(6) == 0 ? 3 + static_cast<int>(Pick(5)) : 0;
    w.lose_acks = Pick(5) == 0 ? 2 + static_cast<int>(Pick(3)) : 0;
    w.block_posts = Pick(5) == 0;
    if (calm) { w.fail_every = w.lose_acks = 0; w.block_posts = false; }
    const size_t order = Pick(4);
    trace.push_back("-- round " + std::to_string(round) + (w.up ? "" : " (Hub down)") + (w.block_posts ? " (B's sends wait)" : "") + (w.lose_acks ? " (acks lost)" : "") + (w.fail_every ? " (requests fail)" : "") + " order " + std::to_string(order));
    const auto rounded = [&](Mac* m, const Counts& counts) { all_sent[m->tag] = (w.up || m == &a) && !m->NoWindowAtAll() && counts.ops + counts.actions == 0; };
    all_sent.clear();
    if (order != 1) watched(&a, [&] { rounded(&a, HubRound(&w, &a, false)); });
    const bool rollback = w.block_posts && order && Pick(3) == 0;
    Json prior;
    if (rollback) prior = w.join_device.Dump();
    if (order != 0) watched(&b, [&] { rounded(&b, JoinedRound(&w, &b, false)); });
    if (rollback) {  // B's store is rolled back: its queued commands are lost, its record still says they were sent
      w.join_device.Load(prior);
      w.Restart();
      trace.push_back("B rolls store back");
    }
    if (Pick(4)) watched(&c, [&] { third_round(); });
    if (order == 2) watched(&a, [&] { rounded(&a, HubRound(&w, &a, false)); });
    if (Pick(8) == 0) { w.Restart(); trace.push_back("B restarts"); }
    remember();
    if (damage) {
      for (Mac* m : {&a, &b, &c}) {
        if (Pick(9) == 0) harm(m);
        Touch(m);
        kept_files[m->tag].push_back({m->snap, m->removals, m->stamps, m->held, m->ended, m->record, all_sent[m->tag]});
      }
    }
  }
  w.up = true;
  w.fail_every = 0;
  w.lose_acks = 0;
  w.block_posts = false;
  for (Mac* m : {&b, &c}) if (away.count(m)) come_back(m);
  for (Mac* m : {&a, &b, &c}) {
    m->closed.clear();
    m->listed.clear();
    for (auto& [rounds_left, comes_back] : m->comebacks) comes_back();  // (a lost registry comes back, also when the history ends before it would have)
    m->comebacks.clear();
  }
  int quiet = 0;
  bool owes = false;
  for (int j = 0; j < 40 && quiet < 3; ++j) {
    Counts x, y, z;
    watched(&a, [&] { x = HubRound(&w, &a, false); });
    watched(&b, [&] { y = JoinedRound(&w, &b, false); });
    watched(&c, [&] { z = third_round(); });
    quiet = (x.actions + x.ops + y.actions + y.ops + z.actions + z.ops == 0) ? quiet + 1 : 0;
    owes = x.owes || y.owes || z.owes;
  }
  if (!old_computer) Check(!owes, "with nothing left to send or apply no computer asks for another round (each would be a pull at once, for ever)");
  // With an old computer in the run the three do not always settle: an old computer applies an unmarked trash as it always did, and a computer that follows the rule keeps what it has unsent, as before. What
  // is asserted then is the safety: nothing undeleted is lost (it is on the Hub or on a computer), and nothing the person deleted comes back without a reason (7.11).
  if (!old_computer) {
    Check(quiet == 3, "the commands settle (nothing is left to apply, send or move)");
    // (With two Profiles the computers need not agree: a page, folder or Space a person moved into another Profile stays where it was on the computers that did not move it: apply.h, OTHER_PROFILE.)
    if (!two) {
      Converged(&w, &a, &c, "the third computer");
      Converged(&w, &a, &b, "the end");
    }
    Check(w.refused == 0, "nothing was refused");
  }
  remember();
  std::set<std::string> in_a_browser;
  for (const Mac* m : {&a, &b, &c}) for (const PublishNode& n : m->snap.nodes) in_a_browser.insert(n.id);
  std::set<std::string> live = LiveUnder(&w, "pa");
  if (two) for (const std::string& id : LiveUnder(&w, "pb")) live.insert(id);
  const std::map<std::string, HubNode> hub = w.HubTree();
  // Nothing ends in a Profile that no person moved it to. (An old computer knows no Profile of a mark and moves what it likes.)
  if (two && !old_computer) {
    for (const std::string& id : live) {
      if (id == "pa" || id == "pb" || !hub.count(id)) continue;
      std::string at = id;
      for (size_t step = 0; step < hub.size() + 2 && hub.count(at) && hub.at(at).type != "profile"; ++step) at = Strip(hub.at(at).parent);
      if (!hub.count(at) || !allowed.count(id)) continue;
      bool inside_crossed = false;  // put in a container that a person moved to that Profile
      for (std::string up = id; hub.count(up) && !inside_crossed; up = Strip(hub.at(up).parent)) inside_crossed = crossed.count(up) > 0;
      if (inside_crossed) continue;
      bool born_in_crossed = false;  // put in a container that a person moved into this Profile, before it was told
      for (const std::string& up : born_under[id]) if (crossed_to.count(up) && crossed_to.at(up) == at) born_in_crossed = true;
      if (born_in_crossed) continue;
      if (!allowed.at(id).count(at)) {
        std::string chain;
        for (std::string up = id; hub.count(up); up = Strip(hub.at(up).parent)) chain += up + (crossed.count(up) ? "(crossed)" : "") + " < ";
        Check(false, id + " is in the Profile " + at + ", and no person put it there (" + chain + ")");
      }
    }
  }
  Check(hub.count("sp-a") && hub.at("sp-a").parent == "sp" && hub.count("sp-b") && hub.at("sp-b").parent == "sp", "the split stayed together");
  std::set<std::string> given_another;  // (a thing whose id could not be used any more is looked at under its new one)
  for (const auto& [fresh, old] : g_reissued) given_another.insert(old);
  size_t lost = 0, back = 0, unnamed = 0;
  for (const std::string& id : ever) {
    if (id == "pa" || id == "pb") continue;
    const bool is_live = live.count(id) > 0;
    // A folder that was an orphan and had to change its Space is in the Trash with a rescue mark: its pages and splits are in the Space.
    const bool rescued_folder = !is_live && hub.count(id) && hub.at(id).type == "folder" && hub.at(id).parent == "trash" && IsRemovalPos(hub.at(id).pos) && ReadRemovalPos(hub.at(id).pos)->rfind("rescue", 0) == 0;
    // An old computer that deletes a container wipes the mark of an earlier deletion: what was still waiting under it stays in the Trash (accepted, and gone when all are updated).
    bool wiped = false;
    if (old_computer && !is_live && hub.count(id)) {
      for (std::string at = id; hub.count(at) && !wiped;) {
        if (hub.at(at).parent == "trash") { wiped = !IsRemovalPos(hub.at(at).pos); break; }
        at = hub.at(at).parent;
      }
    }
    if (!is_live && !rescued_folder && !wiped && !given_another.count(id) && !purged_ids.count(id) && !g_removed_by_person.count(id) && !g_empty_folders_removed.count(id) && !(g_empty_folders_gone.count(id) && !told.count(id)) && !((old_computer || two) && in_a_browser.count(id)) && !(old_computer && two && !hub.count(id))) { ++lost; Check(false, id + " is gone from the Hub and nobody deleted it (" + (hub.count(id) ? hub.at(id).type + " under " + hub.at(id).parent + " pos " + hub.at(id).pos : std::string("not on the Hub")) + ")"); }
    if (!is_live || !g_removed_by_person.count(id)) continue;
    ++back;
    bool different = false;
    for (const auto& [root, by_device] : contents) {
      if (root == id || by_device.size() < 2) continue;
      size_t had = 0;
      for (const auto& [tag, members] : by_device) had += members.count(id);
      if (had && had < by_device.size()) different = true;
    }
    std::vector<std::string> names = {id};  // (what was given a new id is the thing it was)
    while (g_reissued.count(names.back())) names.push_back(g_reissued.at(names.back()));
    const auto noted_in = [&](const std::set<std::string>& ids) { return std::any_of(names.begin(), names.end(), [&](const std::string& name) { return ids.count(name) > 0; }); };
    const bool queued = std::any_of(names.begin(), names.end(), [&](const std::string& name) { return overlap[name].count(hub.at(id).parent) > 0; });
    bool below_crossed = false, space_kept = false, rescued_above = false;
    for (std::string at = id; hub.count(at) && !below_crossed; at = Strip(hub.at(at).parent)) {
      below_crossed = crossed.count(at) > 0;
      space_kept = space_kept || last_spaces.count(at) > 0;
      rescued_above = rescued_above || g_rescued.count(at) > 0 || orphan_while_deleted.count(at) > 0;  // (what is in a thing that was moved out of a deleted container went with it)
    }
    const bool in_a_home = hub.count(hub.at(id).parent) && (hub.at(id).parent.rfind("home-", 0) == 0 || hub.at(id).parent.rfind("rescued-home-", 0) == 0);  // (what ends in a Profile's Home was an orphan, or sent there)
    const char* why = queued ? "queued" : noted_in(forgotten) ? "a deletion that was not sent when the files were lost" : noted_in(late_added) ? "late addition" : id.rfind("home-", 0) == 0 || id.rfind("rescued-home-", 0) == 0 ? "a Home made for what was left" : in_a_home ? "sent at the Home" : below_crossed ? "moved to another Profile" : space_kept ? "last Space kept" : noted_in(moved_meanwhile) ? "moved meanwhile" : rescued_above || orphan_while_deleted.count(id) || g_rescued.count(id) ? "rescue queued" : different ? "different" : old_computer ? "old computer" : "unnamed";
    if (std::getenv("CRESCENT_TWO_DESKTOP_BACK")) std::fprintf(stderr, "BACK %llu %s under %s: %s\n", static_cast<unsigned long long>(seed), id.c_str(), hub.at(id).parent.c_str(), why);
    if (std::string(why) == "unnamed") { ++unnamed; Check(false, id + " is a deleted thing that is live, and no reason can be named for it (parent " + hub.at(id).parent + ")"); }
  }
  for (const Mac* m : {&a, &b, &c}) {
    for (const auto& [id, marker] : m->OpenMarkers()) {
      if (!m->noted || old_computer) continue;
      const auto on_hub = hub.find(id);
      const Published rec = Published::Parse(m->record);
      const auto entry = rec.entries.find(id);
      Check(false, std::string("a marker is left at the end on ") + m->tag + ": " + id + " " + marker.marker + " (Hub: " + (on_hub != hub.end() ? on_hub->second.type + " under " + on_hub->second.parent + " pos " + on_hub->second.pos : std::string("none")) +
                       "; record: " + (entry != rec.entries.end() ? "parent " + entry->second.parent + " gone " + std::to_string(entry->second.gone_at) + " mark " + entry->second.mark : std::string("none")) + "; in browser: " + (std::any_of(m->snap.nodes.begin(), m->snap.nodes.end(), [&](const PublishNode& n) { return n.id == id; }) ? "yes" : "no") + ")");
    }
  }
  // No orphan is left under a container that is in the Trash with a mark.
  for (const auto& [id, n] : hub) {
    const auto up = hub.find(n.parent);
    if (up != hub.end() && up->second.parent == "trash" && IsRemovalPos(up->second.pos) && (n.type == "pin" || n.type == "folder") && !old_computer) Check(false, id + " is an orphan at the end, under " + n.parent);
  }
  if (g_failures && std::getenv("CRESCENT_TWO_DESKTOP_DEBUG_END")) {
    const auto dump = [&](Mac* m, const std::string& tree) {
      const std::map<std::string, HubNode> nodes = HubNodesOfAnswer(tree);
      ApplyOptions options = g_apply;
      options.evidence = RemovalEvidenceOfAnswer(tree);
      const ApplyPlan plan = PlanApply(m->View(&nodes), Published::Parse(m->record), nodes, options);
      std::fprintf(stderr, "  %s: %zu actions, publish_owed %d\n", m->tag.c_str(), plan.actions.size(), plan.publish_owed);
      {
        const Json tree_json = ParseJson(tree);
        const std::map<std::string, std::string> parents = HubParents(tree_json);
        const PublishPlan send = PlanPublish(m->View(&nodes), Published::Parse(m->record), "dbg0001", &parents, &nodes);
        std::fprintf(stderr, "    a send would be %zu ops, %zu skipped, %zu refused\n", send.ops, send.skipped.size(), send.refused.size());
        for (const Json& command : send.commands) std::fprintf(stderr, "    %s\n", CanonicalJson(command).substr(0, 400).c_str());
        for (const PublishSkip& k : send.skipped) std::fprintf(stderr, "    send skip %s %s\n", k.id.c_str(), k.reason.c_str());
      }
      for (const ApplyAction& act : plan.actions) std::fprintf(stderr, "    action kind %d %s %s -> %s\n", static_cast<int>(act.kind), act.type.c_str(), act.id.c_str(), act.parent.c_str());
      for (const ApplySkip& k : plan.skipped) std::fprintf(stderr, "    skip %s %s\n", k.id.c_str(), k.reason.c_str());
      const Published rec = Published::Parse(m->record);
      for (const PublishNode& n : m->snap.nodes) {
        const auto h0 = nodes.find(n.id);
        const auto e0 = rec.entries.find(n.id);
        if (h0 != nodes.end() && h0->second.parent != n.parent) std::fprintf(stderr, "    misplaced %s: browser %s, hub %s, record %s\n", n.id.c_str(), n.parent.c_str(), h0->second.parent.c_str(), e0 == rec.entries.end() ? "none" : (e0->second.parent + (e0->second.gone_at ? " gone" : " live")).c_str());
      }
      for (const PublishNode& n : m->snap.nodes) {
        if (n.type == "profile" || live.count(n.id)) continue;
        const auto e = rec.entries.find(n.id);
        const auto h = nodes.find(n.id);
        std::fprintf(stderr, "    stuck %s %s under %s; record %s; hub %s\n", n.type.c_str(), n.id.c_str(), n.parent.c_str(), e == rec.entries.end() ? "none" : (e->second.parent + (e->second.gone_at ? " gone" : " live")).c_str(),
                     h == nodes.end() ? "none" : (h->second.parent + (IsRemovalPos(h->second.pos) ? " marked" : "")).c_str());
      }
    };
    dump(&a, w.hub->CallText("tree", "{}"));
    dump(&b, w.join->CallText("tree", "{}"));
    dump(&c, b_replica->CallText("tree", "{}"));
  }
  if (g_failures && tracing) for (const std::string& line : trace.lines) std::fprintf(stderr, "%s\n", line.c_str());
  if (g_failures) std::fprintf(stderr, "(%s: %zu lost, %zu back, %zu unnamed, %zu ids, %zu deleted)\n", g_scenario.c_str(), lost, back, unnamed, ever.size(), g_removed_by_person.size());
}

// ---- A computer that has lost or old knowledge must not act as if it knew (docs/plans/all-profiles-sync.md, section 10) ----
struct Pair {  // `here` is the computer the scenario is about, `other` the one that does things meanwhile
  std::unique_ptr<Scene> scene;
  Mac *here, *other;
  bool on_hub;
  Pair(const std::string& what, bool on_hub_, bool two = false, bool three = false) : on_hub(on_hub_) {
    g_scenario = what + (on_hub ? ", on the Hub's computer" : ", on the joined computer");
    scene = RemovalScene(true, two, three);
    here = on_hub ? &scene->hub_mac : &scene->joined;
    other = on_hub ? &scene->joined : &scene->hub_mac;
  }
  World& w() { return scene->w; }
  Counts Round(Mac* m) { return m == &scene->hub_mac ? HubRound(&scene->w, m, false) : JoinedRound(&scene->w, m, false); }
  // The other computer's own command, of the device that it is.
  bool Command(Mac* m, Json command) {
    if (m == &scene->hub_mac) return scene->w.Command(std::move(command));
    PullAll(&scene->w);
    Json args = Json::MakeObject();
    args.Set("command", std::move(command));
    const bool ok = Ok(ParseJson(scene->w.join->CallText("command", CanonicalJson(args))));
    return Ok(ParseJson(scene->w.join->CallText("sync", "{}"))) && ok;
  }
  std::string ParentOnHub(const std::string& id) {
    const std::map<std::string, HubNode> hub = scene->w.HubTree();
    return hub.count(id) ? hub.at(id).parent : "nowhere";
  }
};
size_t CopiesOf(const Mac& m, const std::string& id) { return static_cast<size_t>(std::count_if(m.snap.nodes.begin(), m.snap.nodes.end(), [&](const PublishNode& n) { return n.id == id; })); }

// A Space went to another Profile elsewhere. Here its old Profile has no window, the record is lost, and the other Profile has a window: the Space is not made there a second time.
void ASpaceMovedOutOfAClosedProfile(bool on_hub) {
  Pair p("a Space moved to another Profile, its old one closed here and the record lost", on_hub, /*two=*/true);
  Find(&p.other->snap, "pa_s2")->parent = "pb";
  p.Round(p.other);
  p.here->closed = {"pa"};
  p.here->record.clear();
  for (int i = 0; i < 3; ++i) p.Round(p.here);
  Check(CopiesOf(*p.here, "pa_s2") == 1 && CopiesOf(*p.here, "pa_w") == 1, "the Space and its page are here once");
  Check(p.ParentOnHub("pa_s2") == "pb", "and the Hub has the Space where the person put it");
  p.here->closed.clear();
  Settle(p.scene.get(), "a window opens");
  Check(CopiesOf(*p.here, "pa_s2") == 1 && p.ParentOnHub("pa_s2") == "pb" && p.w().refused == 0, "nor does a window move it back");
}

// The person moves `id` (a pin, or a folder with what is in it) into `dest`, a Space or folder of another Profile on this computer: everything is made again there under new ids, and leaves its old place with a marker
// that says which (space_menu.cc: StartRowMove). `to_today`: the page becomes an open tab there, which is not told. Returns the new ids by the old ones.
std::map<std::string, std::string> MoveAway(Mac* m, const std::string& id, const std::string& dest, bool to_today = false) {
  m->RememberProfiles();
  std::string profile = dest;
  for (const PublishNode* n = Find(&m->snap, profile); n && n->type != "profile"; n = Find(&m->snap, profile)) profile = Strip(n->parent);
  std::vector<PublishNode> moved;
  for (const PublishNode& n : m->snap.nodes) if (IsBelow(m->snap, n.id, id)) moved.push_back(n);
  std::map<std::string, std::string> given;
  std::vector<std::string> old_ids;
  for (const PublishNode& n : moved) {
    given[n.id] = m->NewId(n.type == "pin" ? "mpi" : "mfo");
    old_ids.push_back(n.id);
  }
  std::erase_if(m->snap.nodes, [&](const PublishNode& n) { return given.count(n.id) > 0; });
  m->Removed(old_ids);
  for (PublishNode& n : moved) {
    if (!to_today) {
      m->removals[n.id].to = given.at(n.id);
      m->removals[n.id].to_profile = profile;
    }
    n.parent = n.id == id ? dest : given.at(n.parent);
    n.id = given.at(n.id);
    m->known_profile[n.id] = profile;
    if (!to_today) m->snap.nodes.push_back(n);
  }
  return given;
}

enum class Gone { kMarked, kUnmarked, kPurged, kClosed };
// `m` takes pa_x away, in one of the ways a thing goes: deleted with a mark, trashed with none (v0.1.5 and a phone), purged after that, or unpinned and then closed.
void TakeAway(Pair* p, Mac* m, Gone how) {
  if (how == Gone::kClosed) {
    Json hold = MoveOp("pa_x", "today:pa_s1", "m");
    hold.Set("hold", true);
    Check(p->Command(m, PhoneCommand({hold})), "it is unpinned elsewhere");
    Json close = Json::MakeObject();
    close.Set("op", "tab.close");
    close.Set("id", "pa_x");
    Check(p->Command(m, PhoneCommand({close})), "and closed there");
    m->snap.nodes.erase(std::remove_if(m->snap.nodes.begin(), m->snap.nodes.end(), [](const PublishNode& n) { return n.id == "pa_x"; }), m->snap.nodes.end());
    p->Round(m);
    return;
  }
  if (how == Gone::kMarked) RemoveFrom(m, {"pa_x"});
  else Check(p->w().Command(PhoneCommand({TrashOp("pa_x")})), "it is trashed");
  p->Round(m);
  if (how != Gone::kPurged) return;
  Json purge = Json::MakeObject();
  purge.Set("op", "node.purge");
  purge.Set("id", "pa_x");
  Check(p->w().Command(PhoneCommand({purge})), "it is purged");
  p->Round(m);
}
std::string Named(Gone how) { return how == Gone::kMarked ? "deleted" : how == Gone::kUnmarked ? "trashed with no mark" : how == Gone::kPurged ? "purged" : "unpinned and closed"; }
// Nothing of a page that went elsewhere is on the Hub or on a computer, under any id.
void StaysAway(Pair* p, const std::string& what) {
  size_t copies = 0;
  for (const auto& [id, n] : p->w().HubTree()) copies += n.type == "pin" && n.content.find("https://example.com/x") != std::string::npos && LiveOnHub(&p->w(), id);
  for (const Mac* m : {p->here, p->other}) for (const PublishNode& n : m->snap.nodes) copies += n.type == "pin" && n.url == "https://example.com/x";
  Check(copies == 0, what + ": the page does not come back (" + std::to_string(copies) + " copies)");
}

// A page went elsewhere while its Profile has no window here, and the record is lost (or not): it does not come back, and what this computer sends comes to an end.
void AThingGoneWhileClosed(bool on_hub, Gone how, bool record_lost) {
  Pair p("a page " + Named(how) + " while its Profile has no window here" + (record_lost ? ", the record lost" : ""), on_hub);
  p.here->closed = {"pa"};
  TakeAway(&p, p.other, how);
  if (record_lost) p.here->record.clear();
  for (int i = 0; i < 3; ++i) p.Round(p.here);
  Check(!LiveOnHub(&p.w(), "pa_x"), "it is not sent again with no window");
  Check(p.Round(p.here).ops == 0 && p.w().refused == 0, "and there is an end to what is sent");
  p.here->closed.clear();
  Settle(p.scene.get(), "a window opens");
  StaysAway(&p, "a window opens");
  Check(LiveOnHub(&p.w(), "pa_p1") && Find(&p.here->snap, "pa_p1"), "the rest is as it was");
}

// A page that this computer shares as an open tab is pinned (Cmd+D), and the Profile's last window is closed at once, before anything is sent.
void AnOpenTabPinnedBeforeTheWindowCloses(bool on_hub, bool rows_closed) {
  Pair p(std::string("a shared tab is pinned and the window closed") + (rows_closed ? ", with this computer's rows closed" : ""), on_hub);
  for (Mac* m : {p.here, p.other}) { m->snap.open_tabs = true; m->snap.device_name = m->tag; m->snap.device_platform = "macos"; }
  for (const std::string name : {"t", "u"}) {
    PublishNode tab = Pin("pa_" + name, "today:pa_s1", "https://example.com/" + name, name);
    tab.type = "tab";
    p.here->snap.nodes.push_back(tab);
  }
  Settle(p.scene.get(), "the tabs are shared");
  Check(p.ParentOnHub("pa_t") == "today:pa_s1", "it is on the Hub as this computer's open tab");
  p.here->snap.nodes.erase(std::remove_if(p.here->snap.nodes.begin(), p.here->snap.nodes.end(), [](const PublishNode& n) { return n.type == "tab"; }), p.here->snap.nodes.end());
  p.here->snap.nodes.push_back(Pin("pa_t", "pa_s1", "https://example.com/t", "T"));
  p.here->closed = {"pa"};
  if (rows_closed) p.here->snap.no_open_tabs = {"pa"};  // (its last window was closed, and with it its open tabs)
  p.Round(p.here);
  const std::map<std::string, HubNode> hub = p.w().HubTree();
  Check(hub.count("pa_t") && hub.at("pa_t").type == "pin" && hub.at("pa_t").parent == "pa_s1" && hub.at("pa_t").held_device.empty(), "it is a pin on the Hub at once, with no window (it is under " + p.ParentOnHub("pa_t") + ")");
  p.Round(p.here);
  Check(p.ParentOnHub("pa_t") == "pa_s1" && p.w().refused == 0, "and stays one");
  Check(p.Round(p.here).ops == 0, "and nothing more is sent");
  p.Round(p.other);
  Check(Find(&p.other->snap, "pa_t") && Find(&p.other->snap, "pa_t")->type == "pin", "the other computer has the pin");
}

// The files of a computer are lost or put back from yesterday, after a day in which both computers changed things. Everything ends as the day left it.
enum class Harm { kRecordLost, kRecordOld, kPreferencesOld, kBothOld };
void FilesOfYesterday(bool on_hub, Harm harm, bool closed) {
  const std::string names[] = {"the record lost", "the record of yesterday", "the preferences of yesterday", "all files of yesterday"};
  Pair p(names[static_cast<int>(harm)] + (closed ? ", with no window" : ", with a window"), on_hub);
  Mac& here = *p.here;
  Mac& other = *p.other;
  // (Yesterday was a day with a change too.)
  Find(&here.snap, "pa_f")->name = "F of yesterday";
  Settle(p.scene.get(), "yesterday");
  const std::vector<PublishNode> nodes = here.snap.nodes;
  const std::map<std::string, ProfileStamp> stamps = here.stamps;
  const std::map<std::string, std::string> held = here.held;
  const std::string record = here.record;
  // The day: each computer renames, moves, adds and deletes, and all of it reaches everybody.
  Find(&here.snap, "pa_x")->title = "X of today";
  Find(&here.snap, "pa_w")->parent = "pa_s1";
  here.snap.nodes.push_back(Group("pa_s3", "space", "pa", "New today"));
  here.snap.nodes.push_back(Pin("pa_n", "pa_s3", "https://example.com/n", "N"));
  Settle(p.scene.get(), "the morning");
  Find(&other.snap, "pa_s2")->name = "Reading of today";
  Find(&other.snap, "pa_p1")->parent = "pa_s2";
  RemoveFrom(&other, {"pa_p2"});
  Settle(p.scene.get(), "the afternoon");
  if (harm == Harm::kRecordLost) here.record.clear();
  if (harm == Harm::kRecordOld || harm == Harm::kBothOld) here.record = record;
  if (harm == Harm::kPreferencesOld || harm == Harm::kBothOld) { here.snap.nodes = nodes; here.stamps = stamps; here.held = held; }
  if (closed) here.closed = {"pa"};
  const auto as_the_day_left_it = [&](const std::string& when) {
    const std::map<std::string, HubNode> hub = p.w().HubTree();
    const auto text = [&](const std::string& id) { return hub.at(id).type == "pin" ? S(ParseJson(hub.at(id).content), "title") : S(ParseJson(hub.at(id).meta), "name"); };
    Check(text("pa_x") == "X of today" && text("pa_s2") == "Reading of today", when + ": the names of today stand on the Hub (" + text("pa_x") + ", " + text("pa_s2") + ")");
    Check(hub.at("pa_w").parent == "pa_s1" && hub.at("pa_p1").parent == "pa_s2" && hub.at("pa_n").parent == "pa_s3", when + ": the places of today stand (" + hub.at("pa_w").parent + ", " + hub.at("pa_p1").parent + ", " + hub.at("pa_n").parent + ")");
    Check(!LiveOnHub(&p.w(), "pa_p2") && LiveOnHub(&p.w(), "pa_n") && LiveOnHub(&p.w(), "pa_s3"), when + ": what was deleted is gone, and what was made is there");
  };
  for (int i = 0; i < 3; ++i) p.Round(&here);
  as_the_day_left_it("at once");
  if (closed) {
    Check(p.Round(&here).ops == 0, "nothing is sent for it");
    here.closed.clear();
  }
  Settle(p.scene.get(), "a window opens");
  as_the_day_left_it("with a window");
  Shows(p.scene.get(), {"pa_x", "pa_w", "pa_p1", "pa_n", "pa_s3"}, {"pa_p2"}, "in the end");
  // And an ordinary change goes at once again.
  Find(&here.snap, "pa_x")->title = "X of tomorrow";
  here.closed = {"pa"};
  p.Round(&here);
  Check(S(ParseJson(p.w().HubTree().at("pa_x").content), "title") == "X of tomorrow", "a change made after that is sent at once, with no window");
}

// removals.json is lost: the marker of a deletion that was carried out is still in the preferences of a Profile with no window. The page was put back elsewhere since, and stays.
void AnOldMarkerAfterItsLedgerIsLost(bool on_hub, bool record_lost, bool closed) {
  Pair p(std::string("removals.json lost, a page put back elsewhere") + (record_lost ? ", the record lost too" : "") + (closed ? ", with no window" : ", with a window"), on_hub);
  RemoveFrom(p.here, {"pa_x"});
  p.here->closed = {"pa"};
  p.Round(p.here);
  p.Round(p.here);
  Check(!LiveOnHub(&p.w(), "pa_x") && p.here->OpenMarkers().empty() && p.here->removals.count("pa_x"), "it is deleted, and the marker has ended");
  p.Round(p.other);
  Check(p.w().Command(PhoneCommand({MoveOp("pa_x", "pa_s1", PosIn(&p.w(), "pa_s1", false))})), "it is put back elsewhere");
  p.Round(p.other);
  p.Round(p.here);
  p.here->ended.clear();
  if (record_lost) p.here->record.clear();
  if (!closed) p.here->closed.clear();
  for (int i = 0; i < 3; ++i) p.Round(p.here);
  Check(LiveOnHub(&p.w(), "pa_x"), "it is not deleted again");
  p.here->closed.clear();
  Settle(p.scene.get(), "a window opens");
  Shows(p.scene.get(), {"pa_x"}, {}, "it is everywhere");
  RemoveFrom(p.here, {"pa_x"});
  Settle(p.scene.get(), "deleted here again");
  Shows(p.scene.get(), {}, {"pa_x"}, "a new deletion counts");
}

// The link of a Profile is ended (a mistaken sign-in, Stop syncing), a page of it goes elsewhere meanwhile, and the Profile is added again.
void AddedAgainAfterAPageWent(Gone how) {
  Pair p("a page " + Named(how) + " while the link was ended, and the Profile added again", /*on_hub=*/false);
  Mac& here = *p.here;
  const ReleaseResult released = ReleaseProfile(here.record, "pa");
  Check(released.error.empty(), "the link is ended");
  here.record = released.record;
  here.linked.clear();
  here.snap.nodes.push_back(Pin("pa_new", "pa_s1", "https://example.com/new", "New here"));
  TakeAway(&p, p.other, how);
  PullAll(&p.w());
  const std::string tree = p.w().join->CallText("tree", "{}");
  const std::map<std::string, HubNode> hub = HubNodesOfAnswer(tree);
  here.linked = {"pa"};
  const RemovalEvidence evidence = RemovalEvidenceOfAnswer(tree);
  const LinkResult linked = LinkBaseline(here.record, "pa", here.View(&hub), hub, nullptr, &evidence);
  Check(linked.error.empty(), "the Profile is added again");
  here.record = linked.record;
  Settle(p.scene.get(), "added again");
  StaysAway(&p, "added again");
  Shows(p.scene.get(), {"pa_new", "pa_p1", "pa_w"}, {}, "what was made here meanwhile goes to the Hub, and the rest is as it was");
}

// A page is open here and shared as this computer's open tab; its Profile leaves the library, by a sign-in to another account that was a mistake (its rows are closed: ReleaseTask, or not yet), or because
// the Hub's computer removed this one, which joins again as a new device (a Hub of one's own forgets the rows of a removed computer; Crescent Cloud leaves them, and nobody else may write them).
// Meanwhile the person pins the page, and a pin keeps its tab's id. Added again, it is a pin here and on the other computer: that the row ended, or is somebody's, says nothing of the pin.
enum class Left { kSignedInElsewhere, kRowsStillThere, kRemovedAndForgotten, kRemovedRowsStay };
void ASharedTabPinnedWhileTheLinkWasEnded(Left how) {
  const char* names[] = {"signed in to another account by mistake", "the same, with its rows still there", "removed from the Hub, and back", "removed from Crescent Cloud, and back"};
  Pair p(std::string("a shared tab is pinned while its Profile is out of the library: ") + names[static_cast<int>(how)], /*on_hub=*/false);
  Mac& here = *p.here;
  World& w = p.w();
  here.snap.open_tabs = true; here.snap.device_name = "b"; here.snap.device_platform = "macos";
  for (const std::string name : {"t", "u"}) {
    PublishNode tab = Pin("pa_" + name, "today:pa_s1", "https://example.com/" + name, name);
    tab.type = "tab";
    here.snap.nodes.push_back(tab);
  }
  Settle(p.scene.get(), "the tabs are shared");
  Check(p.ParentOnHub("pa_t") == "today:pa_s1" && p.ParentOnHub("pa_u") == "today:pa_s1", "they are on the Hub as this computer's open tabs");
  const HubCall call = [&w](const std::string& action, const std::string& args) { return w.join->CallText(action, args); };
  MemoryStore new_store;
  if (how == Left::kSignedInElsewhere || how == Left::kRowsStillThere) {
    if (how == Left::kSignedInElsewhere) {
      const TabsResult closed = CloseProfileTabs(here.record, "pa", call);
      Check(closed.error.empty() && closed.closed == 2, "its rows are closed");
      here.record = closed.record;
    }
    here.record = ReleaseProfile(here.record, "pa").record;
  } else {
    const std::string old_device = ReplicaDevice(&w);
    Json revoke = Json::MakeObject();
    revoke.Set("device", old_device);
    Check(Ok(w.Call("revoke", revoke)), "the Hub's computer removes this one");
    if (how == Left::kRemovedAndForgotten) Check(w.Command(ForgetDeviceCommand(old_device, 0)), "and forgets its rows");
    here.record.clear();
  }
  here.linked.clear();
  // The person pins one of the pages; the other stays an open tab.
  here.snap.nodes.erase(std::remove_if(here.snap.nodes.begin(), here.snap.nodes.end(), [](const PublishNode& n) { return n.id == "pa_t"; }), here.snap.nodes.end());
  here.snap.nodes.push_back(Pin("pa_t", "pa_s1", "https://example.com/t", "T"));
  if (how == Left::kRemovedAndForgotten || how == Left::kRemovedRowsStay) {
    w.join_config.store = new_store.table();
    w.join = std::make_unique<DesktopReplica>(w.join_config);
    w.Join();
    Check(Ok(w.join->LinkProfile("Default", "pa")), "it is back as another device, with its Profile linked again");
  }
  PullAll(&w);
  const std::string tree = w.join->CallText("tree", "{}");
  const std::map<std::string, HubNode> hub = HubNodesOfAnswer(tree);
  here.linked = {"pa"};
  const RemovalEvidence evidence = RemovalEvidenceOfAnswer(tree);
  const LinkResult linked = LinkBaseline(here.record, "pa", here.View(&hub), hub, nullptr, &evidence);
  Check(linked.error.empty(), "the Profile is added again");
  here.record = linked.record;
  Settle(p.scene.get(), "added again");
  const auto pins = [](const std::vector<PublishNode>& nodes) { return std::count_if(nodes.begin(), nodes.end(), [](const PublishNode& n) { return n.type == "pin" && n.url == "https://example.com/t" && n.parent == "pa_s1"; }); };
  Check(pins(here.snap.nodes) == 1, "the page is still a pin here, once");
  size_t on_hub = 0;
  for (const auto& [id, n] : w.HubTree()) on_hub += n.type == "pin" && n.parent == "pa_s1" && n.content.find("https://example.com/t\"") != std::string::npos;
  Check(on_hub == 1, "and a pin on the Hub, once (" + std::to_string(on_hub) + ")");
  Check(pins(p.other->snap.nodes) == 1, "and on the other computer");
  Check(LiveOnHub(&w, "pa_x") && LiveOnHub(&w, "pa_p1") && w.refused == 0, "the rest is as it was, and nothing was refused");
  if (how == Left::kSignedInElsewhere || how == Left::kRowsStillThere) Check(p.ParentOnHub("pa_u") == "today:pa_s1", "the page that is only open is this computer's open tab again");
  Check(p.Round(&here).ops == 0, "and there is an end to what is sent");
}

// The record of this computer lost its entry for a page, which is deleted elsewhere (with no mark: v0.1.5, a phone). What it does not know stays deleted, and goes from here.
void AnUnknownThingInTheTrash(bool on_hub) {
  Pair p("a page the record has nothing of is in the Trash", on_hub);
  Published record = Published::Parse(p.here->record);
  record.entries.erase("pa_x");
  p.here->record = record.Serialize();
  Check(p.Command(p.other, PhoneCommand({TrashOp("pa_x")})), "it is deleted elsewhere");
  for (int i = 0; i < 3; ++i) p.Round(p.here);
  Check(!LiveOnHub(&p.w(), "pa_x"), "it is not brought out of the Trash");
  Settle(p.scene.get(), "settled");
  Check(!LiveOnHub(&p.w(), "pa_x") && !Find(&p.here->snap, "pa_x") && !Find(&p.other->snap, "pa_x"), "it is gone from both computers");
  Check(LiveOnHub(&p.w(), "pa_p1") && Find(&p.here->snap, "pa_w") && p.w().refused == 0, "and the rest is as it was");
}

// The other side of it: a pin that another computer unpinned while the link was ended is no pin here either, also while that computer still has the page open.
void APinOpenElsewhereWhenAddedAgain() {
  Pair p("a pin was unpinned elsewhere, where the page is still open, and the Profile is added again", /*on_hub=*/false);
  Mac& here = *p.here;
  for (Mac* m : {p.here, p.other}) { m->snap.open_tabs = true; m->snap.device_name = m->tag; m->snap.device_platform = "macos"; }
  Settle(p.scene.get(), "both share");
  here.record = ReleaseProfile(here.record, "pa").record;
  here.linked.clear();
  PublishNode* pin = Find(&p.other->snap, "pa_x");
  pin->type = "tab";
  pin->parent = "today:pa_s1";
  p.Round(p.other);
  Check(p.ParentOnHub("pa_x") == "today:pa_s1", "it is the other computer's open tab");
  PullAll(&p.w());
  const std::string tree = p.w().join->CallText("tree", "{}");
  const std::map<std::string, HubNode> hub = HubNodesOfAnswer(tree);
  here.linked = {"pa"};
  const RemovalEvidence evidence = RemovalEvidenceOfAnswer(tree);
  here.record = LinkBaseline(here.record, "pa", here.View(&hub), hub, nullptr, &evidence).record;
  Settle(p.scene.get(), "added again");
  StaysAway(&p, "added again");
  Check(p.ParentOnHub("pa_x") == "today:pa_s1" && p.w().refused == 0, "the other computer's open tab is as it was");
}

// A page is unpinned and closed on a computer that is removed from the library after that (a new one took its place). Here its Profile had no window all the while: the page goes all the same.
void APinUnpinnedByAComputerThatIsGone() {
  Pair p("a page unpinned and closed on a computer that was removed after that", /*on_hub=*/true);
  p.here->closed = {"pa"};
  TakeAway(&p, p.other, Gone::kClosed);
  p.Round(p.here);
  Json revoke = Json::MakeObject();
  revoke.Set("device", ReplicaDevice(&p.w()));
  Check(Ok(p.w().Call("revoke", revoke)), "that computer is removed");
  for (int i = 0; i < 3; ++i) p.Round(p.here);
  Check(!LiveOnHub(&p.w(), "pa_x"), "it is not sent again with no window");
  p.here->closed.clear();
  for (int i = 0; i < 4; ++i) p.Round(p.here);
  Check(!LiveOnHub(&p.w(), "pa_x") && !Find(&p.here->snap, "pa_x") && p.w().refused == 0, "nor with one, and it is gone here");
  Check(LiveOnHub(&p.w(), "pa_p1") && Find(&p.here->snap, "pa_w"), "the rest is as it was");
}

// A Space is deleted elsewhere. Here a page is open in it, shared as this computer's open tab, and something was just pinned in it: the pin goes to a live Space, the row waits with the Space, and nothing is refused.
void AnOpenTabInADeletedSpace(bool on_hub, bool was_shared) {
  Pair p(std::string("a page is open in a Space that is deleted elsewhere") + (was_shared ? ", and was shared before" : ""), on_hub);
  p.here->snap.open_tabs = true; p.here->snap.device_name = p.here->tag; p.here->snap.device_platform = "macos";
  PublishNode tab = Pin("pa_t", "today:pa_s2", "https://example.com/t", "T");
  tab.type = "tab";
  if (was_shared) p.here->snap.nodes.push_back(tab);
  Settle(p.scene.get(), "both share");
  RemoveFrom(p.other, {"pa_s2"});
  p.Round(p.other);
  if (!was_shared) p.here->snap.nodes.push_back(tab);
  p.here->snap.nodes.push_back(Pin("pa_n", "pa_s2", "https://example.com/n", "N"));
  p.Round(p.here);
  Check(LiveOnHub(&p.w(), "pa_n") && p.w().refused == 0, "the new pin is on the Hub at once, and nothing was refused (" + std::to_string(p.w().refused) + ")");
  Settle(p.scene.get(), "settled");
  Check(LiveOnHub(&p.w(), "pa_n") && !LiveOnHub(&p.w(), "pa_s2") && !Find(&p.here->snap, "pa_s2") && p.w().refused == 0, "in the end the Space is gone, the pin is there");
}

// A page that is archived because another computer asked for it (SPEC 6.14) ends as this computer's own open tab. That row is no pin's past: taken back out of the Archive and pinned, the page stays a pin
// everywhere. And a pin that was unpinned there before, and archived as an open tab after that, is gone here too.
void AnArchivedTabAndAPin(bool on_hub) {
  Pair p("an open tab is archived, comes back and is pinned", on_hub);
  for (Mac* m : {p.here, p.other}) { m->snap.open_tabs = true; m->snap.device_name = m->tag; m->snap.device_platform = "macos"; }
  PublishNode tab = Pin("pa_t", "today:pa_s1", "https://example.com/t", "T");
  tab.type = "tab";
  p.here->snap.nodes.push_back(tab);
  Settle(p.scene.get(), "both share");
  Check(p.ParentOnHub("pa_t") == "today:pa_s1", "it is an open tab");
  const size_t pins = p.other->snap.nodes.size();
  const auto archive = [](Mac* m, const std::string& id) { std::erase_if(m->snap.nodes, [&](const PublishNode& n) { return n.id == id; }); };
  archive(p.here, "pa_t");
  p.Round(p.here);
  Check(p.ParentOnHub("pa_t") == "nowhere", "its row goes at once");
  Settle(p.scene.get(), "archived");
  Check(p.other->snap.nodes.size() == pins && LiveOnHub(&p.w(), "pa_x") && LiveOnHub(&p.w(), "pa_p1"), "and nothing else does");
  p.here->snap.nodes.push_back(Pin("pa_t", "pa_s1", "https://example.com/t", "T"));
  Settle(p.scene.get(), "taken back and pinned");
  for (int i = 0; i < 2; ++i) { p.Round(p.here); p.Round(p.other); }
  Check(LiveOnHub(&p.w(), "pa_t") && Find(&p.here->snap, "pa_t") && Find(&p.other->snap, "pa_t") && Find(&p.other->snap, "pa_t")->type == "pin", "it is a pin on both, and stays one");
  // Unpinned on the other computer, archived there as its open tab, while the Profile here has no window.
  p.here->closed = {"pa"};
  PublishNode* pin = Find(&p.other->snap, "pa_x");
  pin->type = "tab";
  pin->parent = "today:pa_s1";
  p.Round(p.other);
  archive(p.other, "pa_x");
  p.Round(p.other);
  p.Round(p.here);
  Check(!LiveOnHub(&p.w(), "pa_x"), "it does not come back");
  p.here->closed.clear();
  Settle(p.scene.get(), "a window opens");
  Check(!Find(&p.here->snap, "pa_x") && Find(&p.here->snap, "pa_t") && !LiveOnHub(&p.w(), "pa_x") && LiveOnHub(&p.w(), "pa_t") && p.w().refused == 0, "that pin is gone here, the other stays");
}

void LostOrOldKnowledge() {
  for (const bool on_hub : {true, false}) AnArchivedTabAndAPin(on_hub);
  for (const bool on_hub : {false, true}) for (const bool was_shared : {false, true}) AnOpenTabInADeletedSpace(on_hub, was_shared);
  APinOpenElsewhereWhenAddedAgain();
  APinUnpinnedByAComputerThatIsGone();
  for (const Left how : {Left::kSignedInElsewhere, Left::kRowsStillThere, Left::kRemovedAndForgotten, Left::kRemovedRowsStay}) ASharedTabPinnedWhileTheLinkWasEnded(how);
  for (const bool on_hub : {false, true}) {
    AnUnknownThingInTheTrash(on_hub);
    ASpaceMovedOutOfAClosedProfile(on_hub);
    for (const Gone how : {Gone::kMarked, Gone::kUnmarked, Gone::kPurged, Gone::kClosed}) for (const bool lost : {false, true}) AThingGoneWhileClosed(on_hub, how, lost);
    for (const bool rows_closed : {false, true}) AnOpenTabPinnedBeforeTheWindowCloses(on_hub, rows_closed);
    for (const Harm harm : {Harm::kRecordLost, Harm::kRecordOld, Harm::kPreferencesOld, Harm::kBothOld}) for (const bool closed : {false, true}) FilesOfYesterday(on_hub, harm, closed);
    for (int i = 0; i < 4; ++i) AnOldMarkerAfterItsLedgerIsLost(on_hub, (i & 1) != 0, (i & 2) != 0);
  }
  for (const Gone how : {Gone::kMarked, Gone::kUnmarked, Gone::kPurged, Gone::kClosed}) AddedAgainAfterAPageWent(how);
}

// Every second one has two Profiles, two of four have files that are lost or old, and in every third one a joined computer leaves the library and comes back.
void AHistoryWithWindowsThatClose(uint64_t i) { RemovalsRandom(0x9e3779b97f4a7c15ull * i + 0x632be59bd9b4e019ull, 60, false, i % 2 == 0, true, i % 4 > 1, i % 3 == 0); }

// The Profiles with no window (docs/plans/all-profiles-sync.md, section 10).
// ---- Pages and folders moved to another Profile (docs/plans/all-profiles-sync.md, section 12) ----

// The pages with this address that are live: on the Hub, and on one computer.
size_t LivePages(World* w, const std::string& url) {
  size_t count = 0;
  const std::map<std::string, HubNode> hub = w->HubTree();
  for (const auto& [id, n] : hub) {
    if (n.type != "pin" || S(ParseJson(n.content), "url") != url) continue;
    std::string at = id;
    for (size_t step = 0; step <= hub.size() && hub.count(at); ++step) at = Strip(hub.at(at).parent);
    count += at == "root";
  }
  return count;
}
size_t PagesHere(const Mac& m, const std::string& url) { return static_cast<size_t>(std::count_if(m.snap.nodes.begin(), m.snap.nodes.end(), [&](const PublishNode& n) { return n.type == "pin" && n.url == url; })); }

const char kP1[] = "https://example.com/p1", kP2[] = "https://example.com/p2", kX[] = "https://example.com/x";

enum class Target { kOpen, kClosed, kUnreadable, kUnsettled };
void Shut(Mac* m, const std::string& profile, Target how) {
  if (how == Target::kClosed) m->closed.insert(profile);
  if (how == Target::kUnreadable) m->listed.insert(profile);
  if (how == Target::kUnsettled) {
    m->closed.insert(profile);
    m->stamps[profile] = ProfileStamp();
    m->stamps[profile].Change("other");
  }
}
void Open(Mac* m, const std::string& profile) {
  m->closed.erase(profile);
  m->listed.erase(profile);
}

// A folder with two pages and a page go to another Profile, which can speak for them or not. The other computers never have a moment without them, and one that cannot speak holds back nothing else.
void AMoveToAnotherProfile(bool on_hub, Target how) {
  Pair p(std::string("a move to another Profile that is ") + (how == Target::kOpen ? "open" : how == Target::kClosed ? "closed" : how == Target::kUnreadable ? "only listed" : "not settled"), on_hub, true);
  const auto folder = MoveAway(p.here, "pa_f", "pb_s2");
  const auto page = MoveAway(p.here, "pa_x", "pb_f");
  Shut(p.here, "pb", how);
  Find(&p.here->snap, "pa_w")->title = "Renamed while it waits";
  p.here->snap.nodes.push_back(Pin("pa_new", "pa_s1", "https://example.com/new", "New"));
  const bool speaks = how == Target::kOpen || how == Target::kClosed;
  for (int i = 0; i < 4; ++i) {
    const Counts c = p.Round(p.here);
    Check(LivePages(&p.w(), kP1) == 1 && LivePages(&p.w(), kP2) == 1 && LivePages(&p.w(), kX) == 1, "each page is on the Hub once");
    if (i == 3) Check(c.ops == 0, "and there is an end to what is sent");
    p.Round(p.other);
    Check(PagesHere(*p.other, kP1) == 1 && PagesHere(*p.other, kX) == 1, "and on the other computer");
  }
  Check(LiveOnHub(&p.w(), "pa_f") == !speaks && LiveOnHub(&p.w(), "pa_p1") == !speaks && LiveOnHub(&p.w(), "pa_x") == !speaks, speaks ? "the old ones are gone at once" : "the old ones wait");
  Check(LiveOnHub(&p.w(), "pa_new") && p.w().HubTree().at("pa_w").content.find("Renamed while it waits") != std::string::npos, "everything else of the old Profile is sent");
  Check(p.here->OpenMarkers().empty() == speaks, speaks ? "no deletion is left open" : "their deletions are open");
  Check(PagesHere(*p.here, kP1) == 1 && !Find(&p.here->snap, "pa_p1"), "and here the page is only in its new place");
  Open(p.here, "pb");
  Settle(p.scene.get(), "the other Profile opens");
  Check(p.ParentOnHub(folder.at("pa_f")) == "pb_s2" && p.ParentOnHub(folder.at("pa_p1")) == folder.at("pa_f") && p.ParentOnHub(page.at("pa_x")) == "pb_f", "everything is where it was put");
  Check(!LiveOnHub(&p.w(), "pa_f") && !LiveOnHub(&p.w(), "pa_p1") && !LiveOnHub(&p.w(), "pa_x") && p.here->OpenMarkers().empty(), "and nowhere else");
  for (const Mac* m : {p.here, p.other}) Check(PagesHere(*m, kP1) == 1 && PagesHere(*m, kP2) == 1 && PagesHere(*m, kX) == 1, "once on computer " + m->tag);
  Check(p.w().refused == 0, "nothing was refused");
}

// While the old page waits, somebody works on it on the other computer.
enum class Meanwhile { kRename, kAddress, kMove, kIntoFolder, kFavorite, kReorder, kDelete, kUnpin, kFolderRenamed, kAddedToFolder, kPageTakenOut, kSpaceDeleted, kPurged, kSnooze, kFolderMoved, kInASplit, kFolderMovedByAPhone, kCount };
void TheOldPageIsChangedElsewhere(bool on_hub, Meanwhile what) {
  static const char* const kNames[] = {"renamed", "given another address", "moved to another Space", "put in a folder", "made a Favorite", "moved in its list", "deleted", "unpinned", "in a folder that is renamed", "in a folder that a page is added to", "taken out of its folder", "in a Space that is deleted", "deleted and purged", "put to sleep", "in a folder that is put elsewhere", "put in a split view by a phone", "in a folder that a phone puts in another Space"};
  const bool of_folder = what == Meanwhile::kFolderRenamed || what == Meanwhile::kAddedToFolder || what == Meanwhile::kPageTakenOut || what == Meanwhile::kFolderMoved || what == Meanwhile::kFolderMovedByAPhone;
  Pair p(std::string("the old page is ") + kNames[static_cast<int>(what)] + " elsewhere while it waits", on_hub, true);
  const auto given = MoveAway(p.here, of_folder ? "pa_f" : what == Meanwhile::kSpaceDeleted ? "pa_w" : "pa_x", "pb_s2");
  Shut(p.here, "pb", Target::kUnreadable);
  p.Round(p.here);
  p.Round(p.other);
  PublishNode* x = Find(&p.other->snap, "pa_x");
  switch (what) {
    case Meanwhile::kRename: x->title = "Named elsewhere"; break;
    case Meanwhile::kAddress: x->url = "https://example.com/other"; break;
    case Meanwhile::kMove: x->parent = "pa_s2"; break;
    case Meanwhile::kIntoFolder: x->parent = "pa_f"; break;
    case Meanwhile::kFavorite: x->parent = "fav:pa"; break;
    case Meanwhile::kReorder: { const PublishNode moved = *x; std::erase_if(p.other->snap.nodes, [](const PublishNode& n) { return n.id == "pa_x"; }); p.other->snap.nodes.insert(p.other->snap.nodes.begin(), moved); break; }
    case Meanwhile::kDelete: RemoveFrom(p.other, {"pa_x"}); break;
    case Meanwhile::kPurged: {
      RemoveFrom(p.other, {"pa_x"});
      p.Round(p.other);
      Json purge = Json::MakeObject();
      purge.Set("op", "node.purge");
      purge.Set("id", "pa_x");
      Check(p.w().Command(PhoneCommand({purge})), "it is purged");
      break;
    }
    case Meanwhile::kUnpin: {
      Json hold = MoveOp("pa_x", "today:pa_s1", "m");
      hold.Set("hold", true);
      Check(p.Command(p.other, PhoneCommand({hold})), "it is unpinned elsewhere");
      std::erase_if(p.other->snap.nodes, [](const PublishNode& n) { return n.id == "pa_x"; });
      p.other->snap.open_tabs = true;
      p.other->snap.device_name = p.other->tag;
      p.other->snap.device_platform = "macos";
      PublishNode tab = Pin("pa_x", "today:pa_s1", kX, "X");
      tab.type = "tab";
      p.other->snap.nodes.push_back(tab);
      break;
    }
    case Meanwhile::kFolderRenamed: Find(&p.other->snap, "pa_f")->name = "Named elsewhere"; break;
    case Meanwhile::kAddedToFolder: p.other->snap.nodes.push_back(Pin("pa_added", "pa_f", "https://example.com/added", "Added elsewhere")); break;
    case Meanwhile::kPageTakenOut: Find(&p.other->snap, "pa_p1")->parent = "pa_s2"; break;
    case Meanwhile::kSpaceDeleted: RemoveFrom(p.other, {"pa_s2"}); break;
    case Meanwhile::kSnooze: x->snooze = kLater; break;
    case Meanwhile::kFolderMoved: p.other->snap.nodes.push_back(Group("pa_g", "folder", "pa_s1", "G")); Find(&p.other->snap, "pa_f")->parent = "pa_g"; break;
    case Meanwhile::kInASplit: {
      Json split = ParseJson(R"({"op":"node.create","id":"split1","type":"split","parent":"pa_s1","pos":"t","layout":{"orientation":"horizontal","children":["pa_x","split1-b"],"ratios":[5000,5000],"focus":"pa_x"}})");
      Check(p.w().Command(PhoneCommand({split, CreateOp("split1-b", "pin", "split1", "m", Content("https://example.com/b", "B")), MoveOp("pa_x", "split1", "k")})), "a phone puts it in a split view");
      break;
    }
    case Meanwhile::kFolderMovedByAPhone: Check(p.w().Command(PhoneCommand({MoveOp("pa_f", "pa_s2", "m")})), "a phone puts the folder in another Space"); break;
    case Meanwhile::kCount: break;
  }
  for (int i = 0; i < 3; ++i) { p.Round(p.other); p.Round(p.here); }
  Open(p.here, "pb");
  Settle(p.scene.get(), "the other Profile opens");
  for (const auto& [old_id, new_id] : given) Check(p.ParentOnHub(new_id) != "nowhere" && p.ParentOnHub(new_id) != "trash", "the copy of " + old_id + " is on the Hub");
  // What stays: the thing that was changed there, as it was changed, and nothing else of the old.
  std::set<std::string> stays;
  // (A name counts for nothing: the Hub's text does not say whether somebody gave it, or the page itself, which does so at any time.)
  if (what == Meanwhile::kAddress || what == Meanwhile::kSnooze || what == Meanwhile::kMove || what == Meanwhile::kIntoFolder || what == Meanwhile::kFavorite) stays = {"pa_x"};
  if (what == Meanwhile::kFolderRenamed) stays = {"pa_f"};
  if (what == Meanwhile::kAddedToFolder) stays = {"pa_added"};
  if (what == Meanwhile::kPageTakenOut) stays = {"pa_p1"};
  for (const std::string& id : stays) Check(LiveOnHub(&p.w(), id) && Find(&p.here->snap, id) && Find(&p.other->snap, id), id + " stays on the Hub and on both computers");
  for (const auto& [old_id, new_id] : given) if (!stays.count(old_id) && what != Meanwhile::kUnpin) Check(!LiveOnHub(&p.w(), old_id) && !Find(&p.here->snap, old_id) && !Find(&p.other->snap, old_id), old_id + " is gone everywhere");
  if (what == Meanwhile::kFolderRenamed) Check(Find(&p.here->snap, "pa_f") && Find(&p.here->snap, "pa_f")->name == "Named elsewhere", "with the name it was given");
  if (what == Meanwhile::kFavorite) Check(Find(&p.here->snap, "pa_x") && Find(&p.here->snap, "pa_x")->parent == "fav:pa", "among the Favorites");
  if (what == Meanwhile::kMove || what == Meanwhile::kPageTakenOut) Check(Find(&p.here->snap, *stays.begin()) && Find(&p.here->snap, *stays.begin())->parent == "pa_s2", "in the Space it was moved to");
  if (what == Meanwhile::kUnpin) Check(p.ParentOnHub("pa_x") == "today:pa_s1", "the other computer's open tab stays its own");
  Check(p.here->OpenMarkers().empty(), "no deletion is left open");
  Check(p.w().refused == 0, "nothing was refused");
}

// A page goes from Profile to Profile before the copies are told, with one of the three closed, and with sends in between or not; back to where it came from at the end, or not.
void AChainOfMoves(bool on_hub, int shut, bool sends, bool back) {
  static const char* const kProfiles[] = {"pa", "pb", "pc"};
  Pair p(std::string("a page goes through three Profiles") + (back ? " and back" : "") + ", " + (shut < 0 ? "none" : kProfiles[shut]) + " cannot be read" + (sends ? ", sends in between" : ""), on_hub, true, true);
  // (A Profile must be open for the moment of the move itself; it is shut again right after.)
  const auto turn = [&](const std::string& id, const std::string& dest) {
    const std::string now = MoveAway(p.here, id, dest).at(id);
    if (sends) {
      if (shut >= 0) Shut(p.here, kProfiles[shut], Target::kUnreadable);
      for (int i = 0; i < 2; ++i) {
        p.Round(p.here);
        Check(LivePages(&p.w(), kX) >= 1, "the page is on the Hub");
        p.Round(p.other);
        Check(PagesHere(*p.other, kX) >= 1, "and on the other computer");
      }
      if (shut >= 0) Open(p.here, kProfiles[shut]);
    }
    return now;
  };
  std::string at = turn(turn("pa_x", "pb_s1"), "pc_s1");
  if (back) at = turn(at, "pa_s2");
  if (shut >= 0) Shut(p.here, kProfiles[shut], Target::kUnreadable);
  for (int i = 0; i < 4; ++i) {
    const Counts c = p.Round(p.here);
    if (i == 3) Check(c.ops == 0, "there is an end to what is sent");
    p.Round(p.other);
    Check(LivePages(&p.w(), kX) >= 1 && PagesHere(*p.other, kX) >= 1, "the page is never nowhere");
  }
  if (shut >= 0) Open(p.here, kProfiles[shut]);
  Settle(p.scene.get(), "everything is open");
  Check(LivePages(&p.w(), kX) == 1 && PagesHere(*p.here, kX) == 1 && PagesHere(*p.other, kX) == 1 && Find(&p.other->snap, at), "the page is once everywhere, where it was put last");
  Check(p.here->OpenMarkers().empty() && p.w().refused == 0, "no deletion is left open, and nothing was refused");
}

// The files between the move and the send: which is lost, or from before the move. Never lost; twice only where nothing can tell.
enum class Lost { kRecord, kLedger, kBothBeforeTheMove, kSourceBeforeTheMove, kTargetBeforeTheMove, kCount };
void AFileIsLostAfterAMove(bool on_hub, Lost what, bool waits) {
  static const char* const kNames[] = {"published.json is lost", "removals.json is lost", "the preferences of both Profiles are from before the move", "the old Profile's preferences are from before the move", "the new Profile's preferences are from before the move"};
  Pair p(std::string("after a move ") + kNames[static_cast<int>(what)] + (waits ? ", the copy not told yet" : ""), on_hub, true);
  const Mac before = *p.here;
  const auto given = MoveAway(p.here, "pa_x", "pb_s2");
  if (waits) {
    Shut(p.here, "pb", Target::kUnreadable);
    p.Round(p.here);
    p.Round(p.other);
    Open(p.here, "pb");
  }
  const auto from_before = [&](const std::string& profile) {
    std::erase_if(p.here->snap.nodes, [&](const PublishNode& n) { return (n.id == "pa_x" || n.id == given.at("pa_x")) && IsBelow(p.here->snap, n.id, profile); });
    for (const PublishNode& n : before.snap.nodes) if (n.id == "pa_x" && profile == "pa") p.here->snap.nodes.push_back(n);
    if (profile == "pa") p.here->removals.clear();
    p.here->stamps[profile] = before.stamps.at(profile);
    p.here->held[profile] = before.held.at(profile);
  };
  if (what == Lost::kRecord) p.here->record.clear();
  if (what == Lost::kLedger) p.here->ended.clear();
  if (what == Lost::kBothBeforeTheMove || what == Lost::kSourceBeforeTheMove) from_before("pa");
  if (what == Lost::kBothBeforeTheMove || what == Lost::kTargetBeforeTheMove) from_before("pb");
  Settle(p.scene.get(), "after the loss");
  const size_t on_the_hub = LivePages(&p.w(), kX);
  Check(on_the_hub >= 1 && PagesHere(*p.here, kX) == on_the_hub && PagesHere(*p.other, kX) == on_the_hub, "the page is there, and as often on both computers (" + std::to_string(on_the_hub) + ")");
  Check(on_the_hub == (what == Lost::kSourceBeforeTheMove || what == Lost::kRecord ? 2u : 1u), "twice only when the old Profile's own word is lost (" + std::to_string(on_the_hub) + ")");
  Check(p.here->OpenMarkers().empty(), "no deletion is left open");
}

// The copy is deleted, unpinned or renamed before it was told; its Profile leaves the library or is deleted; the pages of one folder go to two Profiles.
void ACopyThatNeverComes(bool on_hub, int how) {
  static const char* const kNames[] = {"deleted before it is told", "unpinned before it is told", "in a Profile that leaves the library", "in a Profile that is deleted", "given an address that is not sent", "renamed before it is told"};
  Pair p(std::string("the copy is ") + kNames[how], on_hub, true);
  const std::string copy = MoveAway(p.here, "pa_x", "pb_s2").at("pa_x");
  Shut(p.here, "pb", Target::kUnreadable);
  p.Round(p.here);
  Check(LiveOnHub(&p.w(), "pa_x"), "the old page waits");
  Open(p.here, "pb");
  if (how == 0) RemoveFrom(p.here, {copy});
  if (how == 1) MoveAway(p.here, copy, "pb_s1", /*to_today=*/true);  // (an unpin is a deletion of the pin: its marker, and an open tab that is not told)
  if (how == 2) {
    Check(Ok(p.w().join->UnlinkProfile("Profile 1")), "the link is undone");
    p.here->record = ReleaseProfile(p.here->record, "pb").record;
    p.here->away = {"pb"};
    p.here->linked.erase("pb");
  }
  if (how == 3) {
    std::erase_if(p.here->snap.nodes, [snap = p.here->snap](const PublishNode& n) { return IsBelow(snap, n.id, "pb"); });
    p.here->linked.erase("pb");
  }
  if (how == 4) Find(&p.here->snap, copy)->url = "crescent://settings/";
  if (how == 5) Find(&p.here->snap, copy)->title = "Named here";
  for (int i = 0; i < 4; ++i) { p.Round(p.here); p.Round(p.other); }
  Check(!LiveOnHub(&p.w(), "pa_x") && !Find(&p.other->snap, "pa_x") && p.here->OpenMarkers().empty(), "the old page goes: nothing is waited for");
  if (how == 2) {
    // It is added again: what was put in it meanwhile is told, and the page is there once.
    Check(Ok(p.w().join->LinkProfile("Profile 1", "pb")), "the Profile is added again");
    p.here->away.clear();
    p.here->linked.insert("pb");
    const std::string tree = p.w().join->CallText("tree", "{}");
    const std::map<std::string, HubNode> hub = HubNodesOfAnswer(tree);
    const RemovalEvidence evidence = RemovalEvidenceOfAnswer(tree);
    Touch(p.here);
    p.here->record = LinkBaseline(p.here->record, "pb", p.here->View(&hub), hub, nullptr, &evidence).record;
    Acknowledge(p.here);
    Settle(p.scene.get(), "the Profile is added again");
    Check(p.ParentOnHub(copy) == "pb_s2" && LivePages(&p.w(), kX) == 1 && PagesHere(*p.here, kX) == 1 && PagesHere(*p.other, kX) == 1, "and the page is once on the Hub and on both computers");
  }
  if (how == 5) Check(p.ParentOnHub(copy) == "pb_s2" && p.w().HubTree().at(copy).content.find("Named here") != std::string::npos && Find(&p.other->snap, copy), "and the copy is told as it is now");
  Check(p.w().refused == 0, "nothing was refused");
}
// A page is moved out of a folder and waits, and then the folder (or its Space) is deleted here, or moved to another Profile that is open: it waits with the page, and what else was in it goes.
void TheOldPlaceGoesWhileAPageWaits(bool on_hub, int how) {
  static const char* const kNames[] = {"the folder is deleted", "the folder is moved to an open Profile", "the Space is deleted"};
  Pair p(std::string("a page waits, and ") + kNames[how], on_hub, true, true);
  const std::string copy = MoveAway(p.here, "pa_p1", "pb_s2").at("pa_p1");
  if (how == 0) RemoveFrom(p.here, {"pa_f"});
  if (how == 1) MoveAway(p.here, "pa_f", "pc_s1");
  if (how == 2) RemoveFrom(p.here, {"pa_s1"});
  Shut(p.here, "pb", Target::kUnreadable);
  for (int i = 0; i < 4; ++i) {
    const Counts c = p.Round(p.here);
    p.Round(p.other);
    Check(LivePages(&p.w(), kP1) == 1 && PagesHere(*p.other, kP1) == 1 && p.ParentOnHub("pa_p1") == "pa_f", "the page is where it was for the others");
    Check(!LiveOnHub(&p.w(), "pa_p2") && LivePages(&p.w(), kP2) == (how == 1 ? 1u : 0u), "the other page of the folder is gone from it");
    if (i == 3) Check(c.ops == 0, "and there is an end to what is sent");
  }
  Open(p.here, "pb");
  Settle(p.scene.get(), "the other Profile opens");
  Check(!LiveOnHub(&p.w(), "pa_f") && LivePages(&p.w(), kP1) == 1 && p.ParentOnHub(copy) == "pb_s2" && p.here->OpenMarkers().empty() && p.w().refused == 0, "then the page and its old place are gone together");
}
// The review's cases. What a send leaves out says nothing of what is over: a page goes from Profile to Profile while the computer is offline, the first Profile's window closes, and the copy is deleted (or goes on). The
// first Profile's marker is not in the first send, as its Hub id has to be written down first.
void ACopyIsGoneAndItsMarkerIsAlone(bool on_hub, bool goes_on, bool settled) {
  Pair p(std::string("the copy is ") + (goes_on ? "moved on" : "deleted") + " offline, and the old Profile is " + (settled ? "closed" : "not settled"), on_hub, true, true);
  p.here->binds_late = true;
  const std::string copy = MoveAway(p.here, "pa_x", "pc_s1").at("pa_x");
  Shut(p.here, "pa", settled ? Target::kClosed : Target::kUnsettled);
  const std::string last = goes_on ? MoveAway(p.here, copy, "pb_s2").at(copy) : std::string();
  if (!goes_on) RemoveFrom(p.here, {copy});
  for (int i = 0; i < 4; ++i) { p.Round(p.here); p.Round(p.other); }
  if (settled) Check(!LiveOnHub(&p.w(), "pa_x") && LivePages(&p.w(), kX) == (goes_on ? 1u : 0u), "it does not come back");
  Open(p.here, "pa");
  Settle(p.scene.get(), "the old Profile opens");
  // (In a Profile that is not settled no deletion counts: section 10. The old page is there again.)
  const size_t wanted = (goes_on ? 1u : 0u) + (settled ? 0u : 1u);
  Check(LivePages(&p.w(), kX) == wanted && PagesHere(*p.here, kX) == wanted && PagesHere(*p.other, kX) == wanted && p.here->OpenMarkers().empty(), "and is as often everywhere as it should be (" + std::to_string(LivePages(&p.w(), kX)) + ")");
}
// The deletion waited in the queue of a computer whose store was put back: the record says that it was sent. It is planned again; and it ends, also when somebody has taken the page out of the Trash meanwhile.
void ALostDeletion(bool folder) {
  Pair p(std::string("the deletion of a moved ") + (folder ? "folder" : "page") + " was lost with the queue", false, true);
  const std::string id = folder ? "pa_f" : "pa_x";
  const std::string copy = MoveAway(p.here, id, "pb_s2").at(id);
  p.w().block_posts = true;
  const Json store = p.w().join_device.Dump();
  p.Round(p.here);
  p.w().join_device.Load(store);
  p.w().Restart();
  p.w().block_posts = false;
  Check(LiveOnHub(&p.w(), id), "the old one is still there for the others");
  Settle(p.scene.get(), "it is sent again");
  Check(!LiveOnHub(&p.w(), id) && !Find(&p.other->snap, id) && p.ParentOnHub(copy) == "pb_s2" && LivePages(&p.w(), kP1) == 1 && LivePages(&p.w(), kX) == 1 && p.here->OpenMarkers().empty(), "the old one is gone, the copy is there, and nothing waits");
}
// A moved folder is gone from the Hub, the deletion of a page in it got lost, and the page was brought out by itself meanwhile: nobody's work.
void AMovedPageIsRescued() {
  Pair p("the folder of a moved page is gone, and the page was brought out of it", false, true);
  MoveAway(p.here, "pa_f", "pb_s2");
  Check(p.w().Command(PhoneCommand({TrashOp("pa_f"), MoveOp("pa_p1", "pa_s1", "m")})), "the folder is gone, and the page at the top of its Space");
  Settle(p.scene.get(), "the move is sent");
  Check(!LiveOnHub(&p.w(), "pa_p1") && LivePages(&p.w(), kP1) == 1 && LivePages(&p.w(), kP2) == 1 && p.here->OpenMarkers().empty(), "each page is there once");
}
// The Hub takes the command and leaves the copy out (it is full), or the copy is on the Hub and the record does not say so.
// While a moved folder waits, somebody takes a page out of it on the other computer and deletes the folder (`whole`: moves the folder to another Space, which makes a new folder there with the same pages). The page is
// where they put it, though the place it was told in is gone.
void SomebodyPutsItElsewhereAndTheOldFolderGoes(bool on_hub, bool whole) {
  Pair p(std::string("a page of a moved folder is put elsewhere, and the folder is ") + (whole ? "made again there" : "deleted"), on_hub, true);
  const auto given = MoveAway(p.here, "pa_f", "pb_s2");
  Shut(p.here, "pb", Target::kUnreadable);
  p.Round(p.here);
  p.Round(p.other);
  if (whole) p.other->snap.nodes.push_back(Group("pa_again", "folder", "pa_s2", "F"));
  Find(&p.other->snap, "pa_p1")->parent = whole ? "pa_again" : "pa_s2";
  if (whole) Find(&p.other->snap, "pa_p2")->parent = "pa_again";
  RemoveFrom(p.other, {"pa_f"});
  for (int i = 0; i < 3; ++i) { p.Round(p.other); p.Round(p.here); }
  Open(p.here, "pb");
  Settle(p.scene.get(), "the other Profile opens");
  Check(p.ParentOnHub("pa_p1") == (whole ? "pa_again" : "pa_s2") && Find(&p.here->snap, "pa_p1") && Find(&p.other->snap, "pa_p1"), "the page is where somebody put it");
  Check(LiveOnHub(&p.w(), "pa_p2") == whole && !LiveOnHub(&p.w(), "pa_f") && p.ParentOnHub(given.at("pa_p1")) == given.at("pa_f"), "and the copies are where they were put here");
  Check(p.here->OpenMarkers().empty() && p.w().refused == 0, "no deletion is left open, and nothing was refused");
}
// A joined computer: the copy is in its own tree, and not on the Hub yet. The old page does not go before it; what else was deleted does.
void TheCopyIsOnlyInTheQueue() {
  Pair p("the copy waits in the queue", false, true);
  MoveAway(p.here, "pa_p1", "pb_s2");
  RemoveFrom(p.here, {"pa_w"});
  p.w().block_posts = true;
  Touch(p.here);
  const auto trashed = [&](const std::string& id) { const auto tree = HubNodesOfAnswer(p.w().join->CallText("tree", "{}")); return !tree.count(id) || tree.at(id).parent == "trash"; };
  for (int i = 0; i < 2; ++i) {  // (the second send finds the copy in this computer's own tree)
    p.Round(p.here);
    Touch(p.here);
    Check(!trashed("pa_p1"), "the old page is not in what this computer means to send");
    Check(trashed("pa_w"), "another deletion is");
  }
  const std::map<std::string, HubNode> hub = p.w().HubTree();
  const PublishResult result = PublishNow(p.here->View(&hub), p.here->record, std::string(), [&](const std::string& action, const std::string& args) { return p.w().join->CallText(action, args); });
  Check(result.error.rfind("SYNC_FAILED:", 0) == 0, "and the reason that is given is the network (" + result.error + ")");
  p.w().block_posts = false;
  Settle(p.scene.get(), "the queue goes");
  Check(!LiveOnHub(&p.w(), "pa_p1") && !LiveOnHub(&p.w(), "pa_w") && LivePages(&p.w(), kP1) == 1 && p.here->OpenMarkers().empty(), "then both are carried out");
}
void TheHubAndTheCopy(bool on_hub) {
  Pair p("the Hub does not take the copy", on_hub, true);
  const std::string copy = MoveAway(p.here, "pa_x", "pb_s2").at("pa_x");
  RemoveFrom(p.here, {"pa_w"});
  // (And a page is moved out of a folder, which is deleted then: on the Hub the folder still holds the page.)
  MoveAway(p.here, "pa_p1", "pb_s2");
  RemoveFrom(p.here, {"pa_f"});
  bool full = true;
  const HubCall call = [&](const std::string& action, const std::string& args) {
    if (full && action == "command") {
      Json given = ParseJson(args), ops = Json::MakeArray();
      for (const Json& op : given.Get("command")->Get("ops")->items()) if (S(op, "op") != "node.create") ops.Push(op);
      if (ops.items().empty()) return std::string("{\"ok\":true}");
      Json command = *given.Get("command");
      command.Set("ops", ops);
      given.Set("command", command);
      return on_hub ? p.w().hub->CallText(action, CanonicalJson(given)) : p.w().join->CallText(action, CanonicalJson(given));
    }
    return on_hub ? p.w().hub->CallText(action, args) : p.w().join->CallText(action, args);
  };
  Touch(p.here);
  const std::map<std::string, HubNode> hub = p.w().HubTree();
  PublishResult result = PublishNow(p.here->View(on_hub ? nullptr : &hub), p.here->record, std::string(), call);
  Check(result.error == "COPY_NOT_TAKEN" && LiveOnHub(&p.w(), "pa_x"), "the old page is not trashed (" + result.error + ")");
  Check(!LiveOnHub(&p.w(), "pa_w"), "an ordinary deletion does not wait with it");
  Check(LiveOnHub(&p.w(), "pa_f") && LiveOnHub(&p.w(), "pa_p1"), "the deletion of the folder that holds one of them does");
  full = false;
  // Now the copy is taken, and the browser ends before the record is written; the other Profile cannot be read any more.
  Mac before = *p.here;
  result = PublishNow(p.here->View(on_hub ? nullptr : &hub), p.here->record, std::string(), [&](const std::string& action, const std::string& args) {
    if (action == "command" && args.find("node.trash") != std::string::npos) return std::string("{\"ok\":false,\"error\":\"GONE\"}");
    return call(action, args);
  });
  Check(p.ParentOnHub(copy) == "pb_s2" && LiveOnHub(&p.w(), "pa_x"), "both are there for a moment");
  p.here->record = before.record;
  Shut(p.here, "pb", Target::kUnreadable);
  for (int i = 0; i < 3; ++i) { p.Round(p.here); p.Round(p.other); }
  Check(!LiveOnHub(&p.w(), "pa_x") && p.ParentOnHub(copy) == "pb_s2" && p.here->OpenMarkers().empty(), "a copy that the Hub has is enough");
}
// A Profile cannot be read (its file is damaged) and stays so: it may have markers that point to anything. A page added and deleted before it was ever sent keeps its marker, and that is no reason to hold up the others: the
// hosts count what is owed as below, and wait up to eight minutes between two sends while something is.
void OneProfileStaysUnread(bool on_hub) {
  Pair p("one Profile stays unread", on_hub, true);
  p.here->snap.nodes.push_back(Pin("pa_short", "pa_s1", "https://example.com/short", "Short"));
  RemoveFrom(p.here, {"pa_short", "pa_w"});
  for (int i = 0; i < 3; ++i) {
    Find(&p.here->snap, "pa_x")->title = "Named " + std::to_string(i);
    Touch(p.here);
    const std::map<std::string, HubNode> hub = p.w().HubTree();
    PublishSnapshot view = p.here->View(on_hub ? nullptr : &hub);
    for (const auto& [id, removal] : view.removals) view.awaited.insert(id);
    const PublishResult result = PublishNow(view, p.here->record, std::string(), [&](const std::string& action, const std::string& args) { return on_hub ? p.w().hub->CallText(action, args) : p.w().join->CallText(action, args); });
    p.here->record = result.record;
    size_t owed = 0;
    for (const auto& [id, removal] : view.removals) owed += result.carried_out.count(removal.marker) || result.kept.count(removal.marker) || result.held_back.count(removal.marker) ? 0 : 1;
    Check(result.error.empty() && owed == 0, "nothing is owed (" + result.error + ", " + std::to_string(owed) + ")");
    Check(!view.removals.count("pa_short") || (!result.carried_out.count(view.removals.at("pa_short").marker) && result.held_back.count(view.removals.at("pa_short").marker)), "the marker of the page that was never sent stays");
    Check(p.w().HubTree().at("pa_x").content.find("Named " + std::to_string(i)) != std::string::npos && !LiveOnHub(&p.w(), "pa_w"), "an ordinary change is sent, and an ordinary deletion");
  }
}
void PagesOfAFolderToTwoProfiles(bool on_hub) {
  Pair p("the pages of a folder go to two Profiles", on_hub, true, true);
  const std::string one = MoveAway(p.here, "pa_p1", "pb_s2").at("pa_p1"), two = MoveAway(p.here, "pa_p2", "pc_f").at("pa_p2");
  Shut(p.here, "pc", Target::kUnreadable);
  for (int i = 0; i < 2; ++i) { p.Round(p.here); p.Round(p.other); }
  Check(!LiveOnHub(&p.w(), "pa_p1") && LiveOnHub(&p.w(), "pa_p2"), "each waits for its own copy");
  Open(p.here, "pc");
  Settle(p.scene.get(), "the third Profile opens");
  Check(p.ParentOnHub(one) == "pb_s2" && p.ParentOnHub(two) == "pc_f" && LiveOnHub(&p.w(), "pa_f") && LivePages(&p.w(), kP1) == 1 && LivePages(&p.w(), kP2) == 1, "both are where they were put, and the folder stays");
}

// Histories: two computers and three Profiles; pages and folders are moved between the Profiles as ordinary steps, beside the other edits, on both computers; windows close, Profiles cannot be read or are not settled
// (some never open again until the very end), the network goes, a browser is killed between the two halves of a move, and files are lost or from before. Every page has an address of its own, which it keeps, so a page is
// followed through all its ids. Asked: never nowhere (on the Hub, after every round, and on both computers at the end), twice only when two people's work met or a file was lost, and nothing that waits when nothing can
// come any more.
// ---- A whole Space moved to another Profile ----

const char kW[] = "https://example.com/w";
// The Spaces of this name that are live: on the Hub, and on one computer.
size_t LiveSpaces(World* w, const std::string& name) {
  const std::map<std::string, HubNode> hub = w->HubTree();
  return static_cast<size_t>(std::count_if(hub.begin(), hub.end(), [&](const auto& n) {
    return n.second.type == "space" && S(ParseJson(n.second.meta), "name") == name && hub.count(n.second.parent) && hub.at(n.second.parent).parent == "root";
  }));
}
size_t SpacesHere(const Mac& m, const std::string& name) { return static_cast<size_t>(std::count_if(m.snap.nodes.begin(), m.snap.nodes.end(), [&](const PublishNode& n) { return n.type == "space" && n.name == name; })); }
// The Space that is moved: "Reading" (pa_s2), with a page and a folder with one in it.
void FillTheSpace(Pair* p) {
  p->here->snap.nodes.push_back(Group("pa_sf", "folder", "pa_s2", "Later"));
  p->here->snap.nodes.push_back(Pin("pa_sp", "pa_sf", "https://example.com/in-folder", "In the folder"));
  Settle(p->scene.get(), "the Space is filled");
}
// Once everywhere: the Space, its folder and its pages.
void TheSpaceIsThereOnce(Pair* p, const std::string& id, const std::string& profile, const std::string& what) {
  Check(LiveSpaces(&p->w(), "Reading") == 1 && p->ParentOnHub(id) == profile, what + ": the Space is on the Hub once, in its new Profile");
  for (const Mac* m : {p->here, p->other}) {
    const PublishNode* space = Find(const_cast<PublishSnapshot*>(&m->snap), id);
    Check(SpacesHere(*m, "Reading") == 1 && space && space->parent == profile, what + ": once on computer " + m->tag);
    for (const std::string& url : std::vector<std::string>{kW, "https://example.com/in-folder"}) Check(PagesHere(*m, url) == 1 && LivePages(&p->w(), url) == 1, what + ": " + url + " is there once, on computer " + m->tag);
    Check(m->OpenMarkers().empty(), what + ": no deletion is left open on computer " + m->tag);
  }
  Check(p->w().refused == 0, what + ": nothing was refused");
}

// The new Profile can speak for it or not, here or on the other computer. Nobody ever sees less than one, and it does not come back in the old Profile for a moment.
void ASpaceToAnotherProfile(bool on_hub, Target how, bool closed_there) {
  Pair p(std::string("a Space goes to another Profile that is ") + (how == Target::kOpen ? "open" : how == Target::kClosed ? "closed" : how == Target::kUnreadable ? "only listed" : "not settled") + (closed_there ? ", and closed on the other computer" : ""), on_hub, true);
  FillTheSpace(&p);
  const std::string id = MoveAway(p.here, "pa_s2", "pb").at("pa_s2");
  Shut(p.here, "pb", how);
  if (closed_there) p.other->closed = {"pb"};
  const bool speaks = how == Target::kOpen || how == Target::kClosed;
  for (int i = 0; i < 4; ++i) {
    const Counts c = p.Round(p.here);
    // (Of a Profile that is only listed the Hub has the Spaces: the new one is there already, empty, and the old one goes when its pages may.)
    Check(LiveSpaces(&p.w(), "Reading") == (how == Target::kUnreadable ? 2 : 1) && LivePages(&p.w(), kW) == 1, "the Space is on the Hub once, at every moment");
    Check(p.ParentOnHub(speaks ? id : "pa_s2") == (speaks ? "pb" : "pa"), speaks ? "in its new Profile at once" : "in its old one while the copy waits");
    Check(!Find(&p.here->snap, "pa_s2") && SpacesHere(*p.here, "Reading") == 1, "and here it does not come back in the old one");
    if (i == 3) Check(c.ops == 0 && c.actions == 0, "and there is an end to it");
    p.Round(p.other);
    Check(SpacesHere(*p.other, "Reading") == (closed_there && speaks ? 0u : how == Target::kUnreadable && !closed_there ? 2u : 1u) && PagesHere(*p.other, kW) == (closed_there && speaks ? 0u : 1u), closed_there && speaks ? "the other computer shows it once its new Profile has a window" : "the other computer has it once");
  }
  Open(p.here, "pb");
  Open(p.other, "pb");
  Settle(p.scene.get(), "everything is open");
  TheSpaceIsThereOnce(&p, id, "pb", "at the end");
}

// The same with no Hub in reach for a while, with a send whose answer is lost, and there and back, sent in between or not.
void ASpaceOnBadDays(bool on_hub, int what) {
  static const char* const kNames[] = {"with no Hub in reach", "with every second answer lost", "with requests that fail", "and back before anything is sent", "and back, sent in between", "and back while its new Profile cannot be read"};
  Pair p(std::string("a Space goes to another Profile ") + kNames[what], on_hub, true);
  FillTheSpace(&p);
  std::string id = MoveAway(p.here, "pa_s2", "pb").at("pa_s2");
  p.w().up = what != 0;
  p.w().lose_acks = what == 1 ? 2 : 0;
  p.w().fail_every = what == 2 ? 3 : 0;
  if (what == 5) Shut(p.here, "pb", Target::kUnreadable);
  if (what != 3) for (int i = 0; i < 3; ++i) { p.Round(p.here); p.Round(p.other); Check(SpacesHere(*p.here, "Reading") == 1 && SpacesHere(*p.other, "Reading") >= 1, "the Space is never nowhere"); }
  p.w().up = true;
  p.w().lose_acks = p.w().fail_every = 0;
  if (what >= 3) {
    Open(p.here, "pb");
    id = MoveAway(p.here, id, "pa").at(id);
  }
  Settle(p.scene.get(), "a good day");
  TheSpaceIsThereOnce(&p, id, what >= 3 ? "pa" : "pb", "at the end");
}

// While the copy waits, somebody works on the old Space on the other computer. Its name and look are nothing that keeps it: the copy has the one it had. What is in it is kept, each thing for itself.
enum class InTheSpace { kRenamed, kColored, kPageAdded, kFolderAdded, kPageAddress, kPageMovedOut, kPageDeleted, kFolderRenamed, kSpaceDeleted, kSpaceReordered, kSpaceMovedToo, kPhoneAddsAPage, kCount };
void TheOldSpaceIsChangedElsewhere(bool on_hub, InTheSpace what) {
  static const char* const kNames[] = {"renamed", "given another color", "given a page", "given a folder", "changed in a page's address", "left by a page", "left by a page that is deleted", "changed in a folder's name", "deleted", "moved in the list", "moved to a third Profile", "given a page by a phone"};
  Pair p(std::string("the old Space is ") + kNames[static_cast<int>(what)] + " elsewhere while its copy waits", on_hub, true, true);
  FillTheSpace(&p);
  const auto given = MoveAway(p.here, "pa_s2", "pb");
  Shut(p.here, "pb", Target::kUnreadable);
  p.Round(p.here);
  p.Round(p.other);
  PublishSnapshot& there = p.other->snap;
  std::string third;
  switch (what) {
    case InTheSpace::kRenamed: Find(&there, "pa_s2")->name = "Named elsewhere"; break;
    case InTheSpace::kColored: Find(&there, "pa_s2")->theme = "blue"; break;
    case InTheSpace::kPageAdded: there.nodes.push_back(Pin("pa_added", "pa_s2", "https://example.com/added", "Added elsewhere")); break;
    case InTheSpace::kFolderAdded:
      there.nodes.push_back(Group("pa_gadded", "folder", "pa_s2", "New there"));
      there.nodes.push_back(Pin("pa_added", "pa_gadded", "https://example.com/added", "Added elsewhere"));
      break;
    case InTheSpace::kPageAddress: Find(&there, "pa_w")->url = "https://example.com/other"; break;
    case InTheSpace::kPageMovedOut: Find(&there, "pa_w")->parent = "pa_s1"; break;
    case InTheSpace::kPageDeleted: RemoveFrom(p.other, {"pa_w"}); break;
    case InTheSpace::kFolderRenamed: Find(&there, "pa_sf")->name = "Named elsewhere"; break;
    case InTheSpace::kSpaceDeleted: RemoveFrom(p.other, {"pa_s2"}); break;
    case InTheSpace::kSpaceReordered: {
      const PublishNode moved = *Find(&there, "pa_s2");
      std::erase_if(there.nodes, [](const PublishNode& n) { return n.id == "pa_s2"; });
      there.nodes.insert(there.nodes.begin(), moved);
      break;
    }
    case InTheSpace::kSpaceMovedToo: third = MoveAway(p.other, "pa_s2", "pc").at("pa_s2"); break;
    case InTheSpace::kPhoneAddsAPage: Check(p.w().Command(PhoneCommand({CreateOp("phone-page", "pin", "pa_s2", "m", Content("https://example.com/added", "Added elsewhere"))})), "a phone adds a page"); break;
    case InTheSpace::kCount: break;
  }
  for (int i = 0; i < 3; ++i) { p.Round(p.other); p.Round(p.here); }
  Open(p.here, "pb");
  Settle(p.scene.get(), "the new Profile opens");
  const std::string id = given.at("pa_s2");
  const size_t spaces = what == InTheSpace::kSpaceMovedToo ? 2 : 1;  // (nobody can refuse that: one in each place, and both are whole)
  Check(LiveSpaces(&p.w(), "Reading") == spaces && LiveSpaces(&p.w(), "Named elsewhere") == 0 && p.ParentOnHub(id) == "pb", "the Space is on the Hub once, in its new Profile");
  Check(!LiveOnHub(&p.w(), "pa_s2") && (third.empty() || p.ParentOnHub(third) == "pc"), "and not in its old one");
  for (const Mac* m : {p.here, p.other}) {
    Check(SpacesHere(*m, "Reading") == spaces && SpacesHere(*m, "Named elsewhere") == 0, "nor on computer " + m->tag);
    Check(m->OpenMarkers().empty(), "no deletion is left open on computer " + m->tag);
    if (what == InTheSpace::kPageAdded || what == InTheSpace::kFolderAdded || what == InTheSpace::kPhoneAddsAPage) Check(PagesHere(*m, "https://example.com/added") == 1, "what was added to the old one is still there, on computer " + m->tag);
    if (what == InTheSpace::kPageAddress) Check(PagesHere(*m, "https://example.com/other") == 1 && PagesHere(*m, kW) == 1, "the page with its other address is there, beside the one that went along");
    else Check(PagesHere(*m, kW) == (what == InTheSpace::kPageMovedOut ? 2 : spaces), "its page is there as often as somebody put it somewhere, on computer " + m->tag);
    Check(PagesHere(*m, "https://example.com/in-folder") == spaces, "the page in its folder too");
  }
  Check(p.w().refused == 0, "nothing was refused");
}

// The saved page of the old pin, and what can come between: the first send after the move does not know the marker yet (the old Profile is not loaded), the old pin gets another address elsewhere with a saved page of that, or
// the new one gets another address here. A page is never given to a pin of another one.
enum class BeforeItGoes { kNothing, kMarkerLater, kOldAddress, kNewAddress, kOwnPage };
Json SavedPage(char hash) { return ParseJson(R"({"bytes":10,"capturedAt":5,"hash":")" + std::string(64, hash) + R"(","key":")" + std::string(43, 'A') + R"(=","mode":"reader"})"); }
void SaveAPage(Pair* p, const std::string& id, char hash) {
  Json op = ParseJson(R"({"op":"node.setCapture"})");
  op.Set("id", id);
  op.Set("capture", SavedPage(hash));
  Check(p->w().Command(PhoneCommand({op})), "a phone saves a page");
}
void ASavedPageGoesWithItsPin(bool on_hub, BeforeItGoes what) {
  static const char* const kNames[] = {"nothing", "a send that does not know the marker", "another address for the old pin", "another address for the new pin", "a page saved for the new pin"};
  Pair p(std::string("a pin with a saved page goes to another Profile, and between: ") + kNames[static_cast<int>(what)], on_hub, true, true);
  p.here->snap.nodes.push_back(Pin("pa_v", "pa_s2", "https://example.com/v", "V"));
  Settle(p.scene.get(), "both have the Space");
  if (what != BeforeItGoes::kOldAddress) SaveAPage(&p, "pa_v", 'a');
  Settle(p.scene.get(), "everybody knows");
  const std::string now = MoveAway(p.here, "pa_s2", "pb").at("pa_v");
  if (what == BeforeItGoes::kMarkerLater) {
    p.here->binds_late = true;
    p.here->closed = {"pa"};
    p.Round(p.here);
    Check(p.ParentOnHub(now) != "nowhere" && LiveOnHub(&p.w(), "pa_v"), "the new pin is there, and the old one waits");
  }
  if (what == BeforeItGoes::kOldAddress) {
    Find(&p.other->snap, "pa_v")->url = "https://example.com/other";
    p.Round(p.other);
    SaveAPage(&p, "pa_v", 'a');
  }
  if (what == BeforeItGoes::kNewAddress) Find(&p.here->snap, now)->url = "https://example.com/other";
  if (what == BeforeItGoes::kOwnPage) {
    Shut(p.here, "pa", Target::kUnreadable);
    p.Round(p.here);
    SaveAPage(&p, now, 'b');
    Open(p.here, "pa");
  }
  Settle(p.scene.get(), "the Space moves");
  p.here->closed.clear();
  Settle(p.scene.get(), "everything is open");
  const std::map<std::string, HubNode> hub = p.w().HubTree();
  const std::string has = hub.count(now) ? hub.at(now).capture : std::string("(no pin)");
  const bool none = what == BeforeItGoes::kOldAddress || what == BeforeItGoes::kNewAddress;
  Check(has == (none ? std::string() : CanonicalJson(SavedPage(what == BeforeItGoes::kOwnPage ? 'b' : 'a'))), none ? "the new pin has no page of another address" : "the new pin has its saved page");
  Check(LiveOnHub(&p.w(), "pa_v") == (what == BeforeItGoes::kOldAddress), "the old pin is there only when it was changed");
  Check(p.w().refused == 0 && p.here->OpenMarkers().empty(), "nothing was refused, and no deletion is left open");
}

// Delete Profile after a move, as the host does it. `rule`: a Profile that holds moves is kept (removal_markers.h: HoldsMovedThings); without it this shows what is lost.
bool HoldsMoves(const Mac& m, const std::string& profile) {
  std::vector<crescent::removals::Marker> markers;
  for (const auto& [id, removal] : m.removals) {
    if (removal.profile != profile) continue;
    crescent::removals::Marker marker;
    marker.id = removal.marker;
    crescent::removals::SetMovedTo(&marker, removal.to, removal.to_profile);
    markers.push_back(marker);
  }
  return crescent::removals::HoldsMovedThings(markers, [&m](const std::string& id) { return m.ended.count(id) > 0; });
}
void DropProfile(Mac* m, const std::string& profile) {
  const PublishSnapshot before = m->snap;
  std::erase_if(m->snap.nodes, [&](const PublishNode& n) { return IsBelow(before, n.id, profile); });
  std::erase_if(m->removals, [&](const auto& removal) { return removal.second.profile == profile; });
}
// On a joined computer, signed out or with no Hub in reach: the Space is moved, and its old Profile deleted before anything is sent.
void AProfileIsDeletedBeforeTheMoveIsTold(bool rule) {
  Pair p(std::string("a joined computer deletes a Profile before it told what moved out") + (rule ? "" : " (the rule broken once)"), false, true, true);
  FillTheSpace(&p);
  p.w().up = false;
  const std::string id = MoveAway(p.here, "pa_s2", "pb").at("pa_s2");
  p.Round(p.here);
  const bool kept = HoldsMoves(*p.here, "pa");
  Check(kept, "the Profile holds what was moved");
  if (!rule) {
    DropProfile(p.here, "pa");
    p.here->linked.erase("pa");
    p.here->record = ReleaseProfile(p.here->record, "pa").record;
    Check(Ok(p.w().join->UnlinkProfile("Default")), "it is unlinked");
  }
  p.w().up = true;
  Settle(p.scene.get(), "signed in again");
  if (!rule) {
    Check(LiveSpaces(&p.w(), "Reading") == 2 && SpacesHere(*p.other, "Reading") == 2, "(without the rule the Space is there twice: the test sees it)");
    return;
  }
  TheSpaceIsThereOnce(&p, id, "pb", "at the end");
  Check(!HoldsMoves(*p.here, "pa"), "and now the Profile can go");
}
// On the Hub's computer: its Hub does not take the send before the deletion. The page that a phone saved must not go with the Profile.
void AProfileIsDeletedOnTheHubBeforeTheMoveIsTold(bool rule) {
  Pair p(std::string("the Hub's computer deletes a Profile before it told what moved out") + (rule ? "" : " (the rule broken once)"), true, true, true);
  SaveAPage(&p, "pa_w", 'a');
  Settle(p.scene.get(), "everybody knows");
  const std::string now = MoveAway(p.here, "pa_s2", "pb").at("pa_w");
  Check(HoldsMoves(*p.here, "pa"), "the Profile holds what was moved");
  if (rule) Settle(p.scene.get(), "the Hub takes it");
  Check(HoldsMoves(*p.here, "pa") == !rule, "and lets it go when that is over");
  DropProfile(p.here, "pa");
  const ForgetResult forgot = ForgetDeletedProfile(p.here->record, "pa", p.here->View(nullptr));
  Check(forgot.error.empty(), "the deleted Profile is forgotten");
  p.here->record = forgot.record;
  for (int i = 0; i < 4; ++i) p.Round(p.here);
  const std::map<std::string, HubNode> hub = p.w().HubTree();
  Check(hub.count(now) && hub.at(now).parent != "trash" && !LiveUnder(&p.w(), "pa").count("pa"), "the pin is in its new Profile, and the old one is gone");
  Check(hub.count(now) && hub.at(now).capture == (rule ? CanonicalJson(SavedPage('a')) : std::string()), rule ? "with its saved page" : "(without the rule its saved page went with the Profile: the test sees it)");
}
// Every Space of a Profile moves, and the last one leaves a new Home behind (what Delete Profile does first).
void EverySpaceOfAProfileMoves(bool on_hub, bool offline, bool closed_there) {
  Pair p(std::string("every Space of a Profile moves") + (offline ? ", with no Hub in reach" : "") + (closed_there ? ", the new Profile closed on the other computer" : ""), on_hub, true, true);
  FillTheSpace(&p);
  std::vector<std::string> spaces, urls;
  for (const PublishNode& n : p.here->snap.nodes) {
    if (n.type == "space" && n.parent == "pa") spaces.push_back(n.id);
    if (n.type == "pin" && IsBelow(p.here->snap, n.id, "pa") && !IsFav(n.parent)) urls.push_back(n.url);
  }
  if (closed_there) p.other->closed.insert("pb");
  p.w().up = !offline;
  std::map<std::string, std::string> now;
  for (const std::string& space : spaces) {
    if (space == spaces.back()) p.here->snap.nodes.push_back(Group("pa_newhome", "space", "pa", "Home"));
    now[space] = MoveAway(p.here, space, "pb").at(space);
    if (!offline) { p.Round(p.here); p.Round(p.other); }
  }
  p.w().up = true;
  Settle(p.scene.get(), "sent");
  Open(p.other, "pb");
  Settle(p.scene.get(), "everything is open");
  for (const auto& [was, is] : now) Check(!LiveOnHub(&p.w(), was) && p.ParentOnHub(is) == "pb", was + " is in the new Profile only");
  for (const Mac* m : {p.here, p.other}) {
    for (const std::string& url : urls) Check(PagesHere(*m, url) == 1 && LivePages(&p.w(), url) == 1, url + " is there once, on computer " + m->tag);
    Check(std::count_if(m->snap.nodes.begin(), m->snap.nodes.end(), [](const PublishNode& n) { return n.type == "space" && n.parent == "pa"; }) == 1 && m->OpenMarkers().empty(), "one Space is left in the old Profile, and no deletion is open");
  }
  Check(p.w().refused == 0, "nothing was refused");
}

struct MoveTotals { size_t moves = 0, folders = 0, chained = 0, kills = 0, losses = 0, met = 0, twice = 0, pages = 0, waited = 0, alone = 0, titles = 0, spaces = 0, whole_spaces = 0, stores = 0, placed = 0; } g_moves;
void MovesRandom(uint64_t seed) {
  g_world_seed = seed;
  Pair p("moves between three Profiles, history " + std::to_string(seed), seed % 2 == 0, true, true);
  g_scenario = "moves between three Profiles, seed " + std::to_string(seed);
  struct NoQuestions {
    bool was = g_apply.hold_mass_removals;
    NoQuestions() { g_apply.hold_mass_removals = false; }
    ~NoQuestions() { g_apply.hold_mass_removals = was; }
  } no_questions;
  g_rng = seed;
  World& w = p.w();
  Mac* const macs[] = {&p.scene->hub_mac, &p.scene->joined};
  const std::string profiles[] = {"pa", "pb", "pc"};
  const bool tracing = std::getenv("CRESCENT_TWO_DESKTOP_TRACE") != nullptr;
  const char* const watched = std::getenv("CRESCENT_TWO_DESKTOP_WATCH");  // (here: a page's address)
  const auto say = [&](const std::string& line) { if (tracing) std::fprintf(stderr, "%s\n", line.c_str()); };

  std::set<std::string> known, told, deleted, met;                 // addresses. `met`: something happened to it on one computer before the two and the Hub agreed about it
  std::map<std::string, std::set<std::string>> edited_by;          // who has done something with it since the two and the Hub last had it alike
  std::map<std::string, std::string> put, placed;                  // where somebody put it last, and the same once the Hub had it there and the other computer had nothing of its own to say
  std::map<std::string, std::string> out_of;                       // the folder it was put out of, when it was put just above that: where the things of a folder that is deleted go by themselves
  std::vector<std::string> touched;                                // by the edit under way
  std::map<std::string, std::set<std::string>> at_risk;            // by computer: what was only there when its preferences were put back to before
  const auto shut = [](const Mac* m, const std::string& profile) { return m->closed.count(profile) + m->listed.count(profile) > 0; };
  using Form = std::set<std::string>;
  const auto form_here = [&](const Mac& m, const std::string& url, bool with_title = false) {
    Form out;
    for (const PublishNode& n : m.snap.nodes) if (n.type == "pin" && n.url == url) out.insert(n.id + " in " + n.parent + (with_title ? " as " + n.title : ""));
    return out;
  };
  const auto form_there = [&](const std::map<std::string, HubNode>& hub, const std::string& url, bool with_title = false) {
    Form out;
    for (const auto& [id, n] : hub) {
      if (n.type != "pin" || S(ParseJson(n.content), "url") != url) continue;
      std::string at = id;
      for (size_t step = 0; step <= hub.size() && hub.count(at); ++step) at = Strip(hub.at(at).parent);
      if (at == "root") out.insert(id + " in " + n.parent + (with_title ? " as " + S(ParseJson(n.content), "title") : ""));
    }
    return out;
  };
  // A person does something with this page now. (In a Profile whose files were lost and that no window has settled yet, the Hub's word stands when it is: section 10.)
  // Two people's work met when both have done something with it before everybody had it alike; what one person does alone, however much of it is not sent yet, excuses nothing.
  // Every third history is one person's alone, on one computer, with no kill and no file lost: windows and the network still come and go. No store is put back in one either. Then there is no excuse for anything (`met` stays empty).
  Mac* const alone = seed % 3 == 0 ? macs[Pick(2)] : nullptr;
  for (Mac* m : macs) m->binds_late = true;
  std::set<std::string> unsettled;
  const auto touch = [&](const Mac* m, const std::string& url) {
    known.insert(url);
    touched.push_back(url);
    put.erase(url);
    placed.erase(url);
    if (alone) return;
    if (!unsettled.empty()) met.insert(url);
    const Form there = form_there(w.HubTree(), url);
    std::set<std::string>& by = edited_by[url];
    if (form_here(*macs[0], url) == there && form_here(*macs[1], url) == there) by.clear();
    by.insert(m->tag);
    if (by.size() > 1) met.insert(url);
  };
  const auto pages_below = [&](const Mac* m, const std::string& id) {
    std::vector<std::string> out;
    for (const PublishNode& n : m->snap.nodes) if (n.type == "pin" && IsBelow(m->snap, n.id, id)) out.push_back(n.url);
    return out;
  };
  for (const PublishNode& n : macs[0]->snap.nodes) if (n.type == "pin") known.insert(n.url);

  const auto edit = [&](Mac* m) {
    m->RememberProfiles();
    std::vector<std::string> open;
    for (const std::string& profile : profiles) if (!shut(m, profile)) open.push_back(profile);
    if (open.empty()) return;
    const std::string home = OneOf(open);
    unsettled = UnsettledProfiles(m->View(nullptr), Published::Parse(m->record), w.HubTree());
    std::vector<std::string> pins, folders, holders;
    for (const PublishNode& n : m->snap.nodes) {
      if (!IsBelow(m->snap, n.id, home)) continue;
      if (n.type == "pin") pins.push_back(n.id);
      if (n.type == "folder") folders.push_back(n.id);
      if (n.type == "space" || n.type == "folder") holders.push_back(n.id);
    }
    if (holders.empty()) return;
    const std::string n = std::to_string(++m->next);
    const size_t kind = Pick(15);
    if (kind < 6 && open.size() > 1) {  // to another Profile
      const std::string other = [&] { std::string to; do to = OneOf(open); while (to == home); return to; }();
      std::vector<std::string> there;
      for (const PublishNode& x : m->snap.nodes) if ((x.type == "space" || x.type == "folder") && IsBelow(m->snap, x.id, other)) there.push_back(x.id);
      const bool whole = kind == 5;
      std::vector<std::string> spaces;
      for (const std::string& x : holders) if (Find(&m->snap, x)->type == "space" && x != home + "_s1") spaces.push_back(x);
      const bool space = whole && !spaces.empty() && Pick(2);
      const std::vector<std::string>& of = space ? spaces : whole ? folders : pins;
      if (of.empty() || there.empty()) return;
      const std::string id = OneOf(of), dest = space ? other : OneOf(there);
      for (const std::string& url : pages_below(m, id)) touch(m, url);
      ++(space ? g_moves.whole_spaces : whole ? g_moves.folders : g_moves.moves);
      for (const auto& [old_id, removal] : m->OpenMarkers()) g_moves.chained += removal.to == id;
      const bool killed = !alone && Pick(12) == 0;
      const PublishSnapshot before = m->snap;
      const auto markers = m->removals;
      const auto given = MoveAway(m, id, dest);
      say(m->tag + " moves " + id + " to " + dest + " as " + given.at(id) + (killed ? ", killed in between" : ""));
      if (killed) {  // the copies count, and nothing of the old Profile was written: both stay
        ++g_moves.kills;
        for (const PublishNode& x : before.nodes) if (given.count(x.id)) m->snap.nodes.push_back(x);
        m->removals = markers;
        for (const std::string& url : pages_below(m, id)) met.insert(url);
      }
      return;
    }
    switch (kind) {
      case 6: case 7: {
        const std::string url = "https://" + m->tag + n + ".example.com/", id = m->NewId("pi");
        known.insert(url);
        m->snap.nodes.push_back(Pin(id, OneOf(holders), url, "Page " + m->tag + n));
        say(m->tag + " adds " + id + " (" + url + ")");
        break;
      }
      case 8: {
        if (pins.empty()) break;
        PublishNode* pin = Find(&m->snap, OneOf(pins));
        touch(m, pin->url);
        touched.clear();  // (it is put nowhere)
        pin->title = "Named " + m->tag + n;
        say(m->tag + " names " + pin->id + " " + pin->title);
        break;
      }
      case 9: {
        if (pins.empty()) break;
        // (Often one that the other computer has moved to another Profile, and whose deletion waits.)
        std::vector<std::string> waiting;
        for (const Mac* other : macs) if (other != m) for (const auto& [id, removal] : other->OpenMarkers()) if (!removal.to.empty() && std::count(pins.begin(), pins.end(), id)) waiting.push_back(id);
        PublishNode* pin = Find(&m->snap, OneOf(!waiting.empty() && Pick(3) ? waiting : pins));
        touch(m, pin->url);
        const std::string from = pin->parent;
        pin->parent = Pick(5) ? OneOf(holders) : "fav:" + home;
        say(m->tag + " puts " + pin->id + " in " + pin->parent);
        if (pin->parent == from) touched.clear();  // (it was there)
        out_of.erase(pin->url);
        if (IsBelow(m->snap, from, pin->parent)) out_of[pin->url] = from;
        // (And now and then the folder it was in goes, with what is left in it.)
        const PublishNode* old = Find(&m->snap, from);
        if (Pick(2) && old && old->type == "folder" && !IsBelow(m->snap, pin->parent, from)) {
          for (const std::string& url : pages_below(m, from)) { touch(m, url); deleted.insert(url); }
          RemoveFrom(m, {from});
          say(m->tag + " deletes " + from + ", which it was in");
        }
        break;
      }
      case 10: {
        const bool whole = Pick(3) == 0;
        const std::vector<std::string>& of = whole ? folders : pins;
        if (of.empty()) break;
        const std::string id = OneOf(of);
        for (const std::string& url : pages_below(m, id)) { touch(m, url); deleted.insert(url); }
        RemoveFrom(m, {id});
        say(m->tag + " deletes " + id);
        break;
      }
      case 11: case 12: {  // a page gives itself another title (an inbox's count): nobody has done anything
        if (pins.empty()) break;
        PublishNode* pin = Find(&m->snap, OneOf(pins));
        pin->title = "Page (" + m->tag + n + ")";
        ++g_moves.titles;
        say(m->tag + " shows " + pin->id + " as " + pin->title);
        break;
      }
      case 13: {
        std::vector<std::string> spaces;
        for (const std::string& id : holders) if (Find(&m->snap, id)->type == "space" && id != home + "_s1") spaces.push_back(id);
        if (spaces.empty()) {
          const std::string id = m->NewId("sp");
          m->snap.nodes.push_back(Group(id, "space", home, "Space " + m->tag + n));
          say(m->tag + " adds the Space " + id);
          break;
        }
        const std::string id = OneOf(spaces);
        for (const std::string& url : pages_below(m, id)) { touch(m, url); deleted.insert(url); }
        RemoveFrom(m, {id});
        ++g_moves.spaces;
        say(m->tag + " deletes the Space " + id);
        break;
      }
      default: {
        const std::string id = m->NewId("fo");
        m->snap.nodes.push_back(Group(id, "folder", OneOf(holders), "Folder " + m->tag + n));
        say(m->tag + " adds the folder " + id);
        break;
      }
    }
  };

  const auto edit_and_note = [&](Mac* m) {
    touched.clear();
    edit(m);
    if (!unsettled.empty()) return;
    for (const std::string& url : touched) {
      std::vector<std::string> in;
      for (const PublishNode& n : m->snap.nodes) if (n.type == "pin" && n.url == url) in.push_back(n.parent);
      if (in.size() == 1) put[url] = in[0];
    }
  };
  // Nothing takes a page away from the place where the last one put it, once the Hub has it there: not even another computer that had moved the page to another Profile before and waits for its copy to be told.
  const auto note_placed = [&] {
    const std::map<std::string, HubNode> hub = w.HubTree();
    for (const auto& [url, place] : put) {
      bool there = false, quiet = true;
      for (const auto& [id, n] : hub) there = there || (n.type == "pin" && n.parent == place && S(ParseJson(n.content), "url") == url);
      for (const Mac* m : macs) {
        const auto open = m->OpenMarkers();
        for (const PublishNode& n : m->snap.nodes) {
          if (n.type != "pin" || n.url != url || (hub.count(n.id) && hub.at(n.id).parent == n.parent)) continue;
          quiet = quiet && std::any_of(open.begin(), open.end(), [&](const auto& marker) { return marker.second.to == n.id; });
        }
        // (Nor a deletion that it has sent, and that is still in its queue.)
        const Published told_there = Published::Parse(m->record);
        for (const auto& [id, n] : hub) {
          if (n.type != "pin" || n.parent != place || S(ParseJson(n.content), "url") != url) continue;
          if (const auto e = told_there.entries.find(id); e != told_there.entries.end() && e->second.gone_at) quiet = false;
        }
        for (const auto& [id, removal] : open) quiet = quiet && !(removal.to.empty() && hub.count(id) && hub.at(id).type == "pin" && S(ParseJson(hub.at(id).content), "url") == url);
      }
      if (there && quiet) placed[url] = place;
    }
  };

  struct Files { PublishSnapshot snap; std::map<std::string, PublishSnapshot::Removal> removals; std::map<std::string, ProfileStamp> stamps; std::map<std::string, std::string> held; };
  std::map<std::string, std::vector<Files>> kept_files;
  const auto harm = [&](Mac* m) {
    if (kept_files[m->tag].empty() || !UnsettledProfiles(m->View(nullptr), Published::Parse(m->record), w.HubTree()).empty()) return;
    ++g_moves.losses;
    const std::map<std::string, HubNode> hub = w.HubTree();
    for (const std::string& url : known) if (form_here(*m, url) != form_there(hub, url)) { met.insert(url); put.erase(url); placed.erase(url); }
    for (const std::string& url : deleted) if (!told.count(url)) met.insert(url);  // (added and deleted before the Hub ever had it: the adding may still be in the queue, and what says that it was deleted is lost here)
    const size_t kind = Pick(4);
    if (kind == 0 || kind == 2) m->record.clear();
    if (kind == 1 || kind == 2) m->ended.clear();
    say(m->tag + (kind == 0 ? " loses its record" : kind == 1 ? " loses removals.json" : kind == 2 ? " loses both" : " gets old preferences"));
    if (kind != 3) return;
    const std::vector<Files>& all = kept_files[m->tag];
    const Files& old = all[all.size() - 1 - Pick(std::min<size_t>(all.size(), 6))];
    const std::string profile = profiles[Pick(3)];
    say("  of " + profile);
    const PublishSnapshot now = m->snap;
    std::erase_if(m->snap.nodes, [&](const PublishNode& n) { return n.type != "profile" && IsBelow(now, n.id, profile); });
    for (const PublishNode& n : old.snap.nodes) if (n.type != "profile" && IsBelow(old.snap, n.id, profile)) m->snap.nodes.push_back(n);
    std::erase_if(m->removals, [&](const auto& removal) { return removal.second.profile == profile; });
    for (const auto& [id, removal] : old.removals) if (removal.profile == profile) m->removals[id] = removal;
    if (old.stamps.count(profile)) m->stamps[profile] = old.stamps.at(profile);
    if (old.held.count(profile)) m->held[profile] = old.held.at(profile);
    m->marks_used.insert(profile);
    for (const PublishSnapshot* snap : {&now, &old.snap})
      for (const PublishNode& n : snap->nodes) if (n.type == "pin" && IsBelow(*snap, n.id, profile)) { put.erase(n.url); placed.erase(n.url); if (form_here(*m, n.url) != form_there(hub, n.url)) met.insert(n.url); if (!told.count(n.url)) at_risk[m->tag].insert(n.url); }
  };

  const auto look = [&](const std::string& when) {
    const std::map<std::string, HubNode> hub = w.HubTree();
    std::set<std::string> live, orphans;  // (orphans: put in a folder on one computer that another one was taking away: the next rounds bring them out, RescueOrphans)
    for (const auto& [id, n] : hub) {
      if (n.type != "pin") continue;
      std::string at = id;
      for (size_t step = 0; step <= hub.size() && hub.count(at); ++step) at = Strip(hub.at(at).parent);
      if (at == "root") live.insert(S(ParseJson(n.content), "url"));
      else if (n.parent != "trash") orphans.insert(S(ParseJson(n.content), "url"));
    }
    for (const std::string& url : told) if (!deleted.count(url) && !orphans.count(url)) Check(live.count(url) > 0, when + ": " + url + " is nowhere on the Hub");
    told.insert(live.begin(), live.end());
    for (const std::string& url : orphans) if (!live.count(url) && !deleted.count(url)) { if (!alone) met.insert(url); say("   (" + url + " is inside something that was deleted)"); }
  };
  // One Profile of one computer is not opened again before the end, in half of the histories.
  Mac* const never = Pick(2) ? macs[Pick(2)] : nullptr;
  const std::string never_profile = profiles[Pick(3)];
  for (int round = 0; round < 40; ++round) {
    say("-- round " + std::to_string(round));
    for (Mac* m : macs) {
      for (const std::string& profile : profiles) if (shut(m, profile) && Pick(3) == 0 && !(m == never && profile == never_profile && round > 20)) { Open(m, profile); say(m->tag + " opens " + profile); }
      for (size_t k = Pick(4); k > 0; --k) if (!alone || m == alone) edit_and_note(m);
      m->RememberProfiles();
      for (const std::string& profile : profiles) {
        if (shut(m, profile)) continue;
        const bool stays_shut = m == never && profile == never_profile && round > 20;
        if (!stays_shut && Pick(4)) continue;
        const size_t how = Pick(5);
        (how < 2 ? m->closed : m->listed).insert(profile);
        say(m->tag + " shuts " + profile + (how < 2 ? "" : " (cannot be read)"));
      }
    }
    // The network: no Hub, requests with no answer, sends that the Hub took and whose answer is lost, sends that wait; and what waited is lost for good with the store that held it, though the record says it was sent.
    w.up = Pick(6) != 0;
    w.fail_every = Pick(7) == 0 ? 3 + static_cast<int>(Pick(5)) : 0;
    w.lose_acks = Pick(6) == 0 ? 2 + static_cast<int>(Pick(3)) : 0;
    w.block_posts = Pick(6) == 0;
    const bool store_put_back = w.block_posts && Pick(2) && !alone;
    Json store;
    if (store_put_back) store = w.join_device.Dump();
    if (Pick(2)) { HubRound(&w, macs[0], false); JoinedRound(&w, macs[1], false); }
    else { JoinedRound(&w, macs[1], false); HubRound(&w, macs[0], false); }
    if (store_put_back) {
      // (A new place that was in the queue is lost for good: the record says that it was told, and the Hub has the page where it was. To this computer that is somebody else's work from now on, and when the page is moved to
      // another Profile the old one stays beside the copy. The only thing such a loss excuses.)
      const std::map<std::string, HubNode> hub = w.HubTree();
      for (const PublishNode& n : macs[1]->snap.nodes) if (const auto there = hub.find(n.id); n.type == "pin" && there != hub.end() && there->second.parent != n.parent) { met.insert(n.url); put.erase(n.url); placed.erase(n.url); }
      w.join_device.Load(store);
      w.Restart();
      ++g_moves.stores;
      say(macs[1]->tag + "'s store is put back: what waited in it is lost");
    }
    if (w.block_posts || w.lose_acks || w.fail_every || !w.up) say(std::string("  (") + (w.up ? "" : "no Hub ") + (w.block_posts ? "sends wait " : "") + (w.lose_acks ? "answers lost " : "") + (w.fail_every ? "requests fail" : "") + ")");
    w.up = true;
    w.fail_every = w.lose_acks = 0;
    w.block_posts = false;
    look("round " + std::to_string(round));
    note_placed();
    if (watched && known.count(watched)) {
      const auto show = [&](const std::string& where, const Form& forms) { for (const std::string& form : forms) say("   on " + where + ": " + form); };
      show("the Hub", form_there(w.HubTree(), watched));
      for (const Mac* m : macs) show(m->tag, form_here(*m, watched));
      for (const Mac* m : macs) for (const auto& [id, removal] : m->removals) say("   " + m->tag + " marker of " + id + (removal.to.empty() ? "" : " for " + removal.to) + (m->ended.count(removal.marker) ? " (ended)" : ""));
    }
    for (Mac* m : macs) {
      g_moves.waited += static_cast<size_t>(std::count_if(m->removals.begin(), m->removals.end(), [&](const auto& removal) { return !removal.second.to.empty() && !m->ended.count(removal.second.marker); }));
      if (!alone && Pick(10) == 0) harm(m);
      Touch(m);
      kept_files[m->tag].push_back({m->snap, m->removals, m->stamps, m->held});
    }
  }
  const auto rest = [&](const std::string& when) {
    bool quiet = false;
    for (int i = 0; i < 40 && !quiet; ++i) {
      const Counts x = HubRound(&w, macs[0], false), y = JoinedRound(&w, macs[1], false);
      quiet = x.actions + x.ops + y.actions + y.ops == 0;
    }
    Check(quiet, when + ": there is an end to what is sent");
    look(when);
  };
  if (never) {
    for (Mac* m : macs) for (const std::string& profile : profiles) if (!(m == never && profile == never_profile)) Open(m, profile);
    rest("with " + never_profile + " of " + never->tag + " never opened");
    for (Mac* m : macs) for (const auto& [id, removal] : m->OpenMarkers()) {
      // (One that nothing points out of may still be asked for: another marker that is open says that this is what its own thing became.)
      const std::map<std::string, PublishSnapshot::Removal> open = m->OpenMarkers();
      const bool asked_for = std::any_of(open.begin(), open.end(), [&, &id = id](const auto& other) { return other.second.to == id; });
      // (Nor does a folder or Space go before a page in it that waits.)
      const std::map<std::string, HubNode> hub = w.HubTree();
      const bool holds_one = std::any_of(open.begin(), open.end(), [&, &id = id](const auto& other) {
        if (other.second.to.empty()) return false;
        std::string at = other.first;
        for (size_t step = 0; step <= hub.size() && hub.count(at) && at != id; ++step) at = Strip(hub.at(at).parent);
        return at == id;
      });
      Check(m == never && (removal.profile == never_profile || !removal.to.empty() || asked_for || holds_one), m->tag + " has the deletion of " + id + " open, and waits for nothing");
    }
  }
  for (Mac* m : macs) for (const std::string& profile : profiles) Open(m, profile);
  rest("the end");
  const std::map<std::string, HubNode> hub = w.HubTree();
  std::set<std::string> live;
  for (const std::string& profile : profiles) for (const std::string& id : LiveUnder(&w, profile)) live.insert(id);
  for (const std::string& url : known) {
    const Form there = form_there(hub, url, true), a = form_here(*macs[0], url, true), b = form_here(*macs[1], url, true);
    Check(there == a && a == b, url + " is the same on the Hub and on both computers (" + std::to_string(there.size()) + ", " + std::to_string(a.size()) + ", " + std::to_string(b.size()) + ")");
    ++g_moves.pages;
    g_moves.met += met.count(url);
    g_moves.twice += there.size() > 1;
    if (deleted.count(url)) {
      Check(there.empty() || met.count(url), url + " was deleted, and is there");
      continue;
    }
    const bool only_there = at_risk["a"].count(url) || at_risk["b"].count(url);  // (made since the old copy of the preferences, and never told)
    Check(!there.empty() || (only_there && !told.count(url)), url + " is lost");
    // (Put just above a folder that is gone by now: nobody can tell that somebody put it there. It goes with the old page, and the copy stays.)
    const bool as_if_rescued = out_of.count(url) && !live.count(out_of.at(url));
    if (const auto last = placed.find(url); last != placed.end() && !as_if_rescued && (last->second.rfind("fav:", 0) == 0 || live.count(last->second))) {
      ++g_moves.placed;
      Check(std::any_of(hub.begin(), hub.end(), [&](const auto& n) { return n.second.type == "pin" && n.second.parent == last->second && S(ParseJson(n.second.content), "url") == url; }),
            url + " is not in " + last->second + ", where the last one put it");
    }
    Check(there.size() <= 1 || met.count(url), url + " is there " + std::to_string(there.size()) + " times, and nobody can say why");
  }
  for (const Mac* m : macs) for (const auto& [id, removal] : m->OpenMarkers()) Check(false, m->tag + " has the deletion of " + id + " open at the end");
  if (alone) {
    ++g_moves.alone;
    std::set<std::string> here, there;  // folders and Spaces too: exactly what that person has
    for (const PublishNode& n : alone->snap.nodes) here.insert(n.id + " in " + n.parent + " " + n.name);
    for (const auto& [id, n] : hub) {
      std::string at = id;
      for (size_t step = 0; step <= hub.size() && hub.count(at); ++step) at = Strip(hub.at(at).parent);
      if (at == "root") there.insert(id + " in " + n.parent + " " + (n.type == "pin" ? std::string() : S(ParseJson(n.meta), "name")));
    }
    Check(here == there, "the Hub has exactly what the person has (" + std::to_string(here.size()) + ", " + std::to_string(there.size()) + ")");
  }
  Check(w.refused == 0, "nothing was refused");
}

uint64_t MoveSeed(uint64_t i) { return 0x9e3779b97f4a7c15ull * i + 0x3c6ef372fe94f82bull; }
void MovesBetweenProfiles() {
  for (const bool on_hub : {true, false}) {
    for (const Target how : {Target::kOpen, Target::kClosed, Target::kUnreadable, Target::kUnsettled}) AMoveToAnotherProfile(on_hub, how);
    for (int what = 0; what < static_cast<int>(Meanwhile::kCount); ++what) TheOldPageIsChangedElsewhere(on_hub, static_cast<Meanwhile>(what));
    for (int shut = -1; shut < 3; ++shut) for (const bool sends : {false, true}) for (const bool back : {false, true}) AChainOfMoves(on_hub, shut, sends, back);
    for (int what = 0; what < static_cast<int>(Lost::kCount); ++what) for (const bool waits : {false, true}) AFileIsLostAfterAMove(on_hub, static_cast<Lost>(what), waits);
    for (int how = 0; how < 6; ++how) if (how != 2 || !on_hub) ACopyThatNeverComes(on_hub, how);
    for (int how = 0; how < 3; ++how) TheOldPlaceGoesWhileAPageWaits(on_hub, how);
    PagesOfAFolderToTwoProfiles(on_hub);
    for (const bool goes_on : {false, true}) for (const bool settled : {true, false}) ACopyIsGoneAndItsMarkerIsAlone(on_hub, goes_on, settled);
    TheHubAndTheCopy(on_hub);
    OneProfileStaysUnread(on_hub);
    for (const bool whole : {false, true}) SomebodyPutsItElsewhereAndTheOldFolderGoes(on_hub, whole);
    for (const Target how : {Target::kOpen, Target::kClosed, Target::kUnreadable, Target::kUnsettled}) for (const bool closed_there : {false, true}) ASpaceToAnotherProfile(on_hub, how, closed_there);
    for (int what = 0; what < 6; ++what) ASpaceOnBadDays(on_hub, what);
    for (int what = 0; what < static_cast<int>(InTheSpace::kCount); ++what) TheOldSpaceIsChangedElsewhere(on_hub, static_cast<InTheSpace>(what));
    for (const bool offline : {false, true}) for (const bool closed_there : {false, true}) EverySpaceOfAProfileMoves(on_hub, offline, closed_there);
    for (const BeforeItGoes what : {BeforeItGoes::kNothing, BeforeItGoes::kMarkerLater, BeforeItGoes::kOldAddress, BeforeItGoes::kNewAddress, BeforeItGoes::kOwnPage}) ASavedPageGoesWithItsPin(on_hub, what);
  }
  for (const bool rule : {true, false}) {
    AProfileIsDeletedBeforeTheMoveIsTold(rule);
    AProfileIsDeletedOnTheHubBeforeTheMoveIsTold(rule);
  }
  TheCopyIsOnlyInTheQueue();
  ALostDeletion(false);
  ALostDeletion(true);
  AMovedPageIsRescued();
  for (uint64_t i = 1; i <= 12; ++i) MovesRandom(MoveSeed(i));
}

void ClosedProfiles() {
  for (int i = 0; i < 8; ++i) AnAdditionInAClosedProfile((i & 1) != 0, (i & 2) != 0, (i & 4) == 0);
  for (const bool on_hub : {false, true}) {
    FoldersMovedIntoEachOther(on_hub);
    AFolderMovedIntoADeletedOne(on_hub);
    AnAdditionToAPurgedFolder(on_hub);
    APurgedPageWhoseListWasReordered(on_hub);
  }
  LostOrOldKnowledge();
  const char* more = std::getenv("CRESCENT_TWO_DESKTOP_CLOSED");  // (=N for more histories; the usual run has a few)
  const uint64_t count = std::max<uint64_t>(4, more ? std::strtoull(more, nullptr, 10) : 0);
  const char* from_text = std::getenv("CRESCENT_TWO_DESKTOP_REMOVAL_FROM");
  const uint64_t from = from_text ? std::strtoull(from_text, nullptr, 10) : 0;
  for (uint64_t i = from + 1; i <= from + count && (g_failures < 6 || std::getenv("CRESCENT_TWO_DESKTOP_KEEP_GOING")); ++i) AHistoryWithWindowsThatClose(i);
}

// All of the above: the sequences of the plan, with both orders of arrival, and the random runs (a few, for the normal suite; CRESCENT_TWO_DESKTOP_REMOVAL_SEEDS=N for more).
void RemovalsWithoutQuestions() {
  for (int order = 0; order < 4; ++order) AnAdditionToADeletedFolder(order, true);
  for (int order = 0; order < 4; ++order) AnAdditionToADeletedFolder(order, true, true);
  AnAdditionToADeletedFolder(0, false);
  AnAdditionToADeletedFolder(1, false);
  ClosedProfiles();
  MovesBetweenProfiles();
  ALostCreate(true);
  ALostCreate(false);
  ALaterDeletionStands();
  for (int order = 0; order < 3; ++order) TwoDeleteTheSameSpace(order);
  for (uint64_t seed : {0x2545f4914f6cdd1dull, 0x9e3779b97f4a7c15ull, 0xd1b54a32d192ed03ull}) RemovalsRandom(seed, 60, false);
  RemovalsRandom(0xfeedfacecafebeefull, 60, true);
  for (uint64_t seed : {0x2545f4914f6cdd1dull, 0x9e3779b97f4a7c15ull}) RemovalsRandom(seed, 60, false, true);  // two Profiles
}

// A Profile made with "Add Profile" on the Hub Mac, with a page pinned in it, and then Added on the joined Mac (real two-Mac run, 2026-12-06: the page never arrived, the joined Mac's page never
// reached the Hub, and Settings said "Up to date"). `made_up`: the Hub Mac's Profile has no Space of its own (what the build of that day made), so the Hub's first Space is the Space the Hub Mac
// made up, "home-pn"; otherwise the Profile has its first Space as every Profile now has (a window opened for it gives it one). `then_real`: the Hub Mac then gets its first real Space (the
// update, and its window for the Profile): the made-up Home goes, and the pages move.
// What a browser knows of its pins: the page's own title (what it was made with, until its page is loaded) and the name the person gave it. As phone_sync_apply.cc has it: a pin made for the Hub gets the Hub's
// title for its page's, and one whose title changed there has it for a name, unless that is what its page is called.
struct Called {
  struct Text { std::string page, name; };
  Mac* m;
  bool older = false;  // a build that says of no title whose it is
  std::map<std::string, Text> pins;
  explicit Called(Mac* mac) : m(mac) {
    for (const PublishNode& n : m->snap.nodes) if (n.type == "pin") pins[n.id] = {n.title, std::string()};
    m->called = [this](const ApplyAction& a) {
      if (a.kind == ApplyAction::Kind::kCreate) pins[a.id] = {a.title, a.named ? a.title : std::string()};
      if (a.kind == ApplyAction::Kind::kSetContent && a.title_changed) pins[a.id].name = a.title == pins[a.id].page ? std::string() : a.title;
      Tell(a.id);
    };
    for (const auto& [id, text] : pins) Tell(id);
  }
  void Tell(const std::string& id) {
    PublishNode* n = Find(&m->snap, id);
    if (!n) return;
    n->title = pins[id].name.empty() ? pins[id].page : pins[id].name;
    n->page_title = !older && pins[id].name.empty();
  }
  void Name(const std::string& id, const std::string& name) { pins[id].name = name; Tell(id); }
  void Page(const std::string& id, const std::string& title) { pins[id].page = title; Tell(id); }
};
std::string TitleOnHub(World* w, const std::string& id) {
  const std::map<std::string, HubNode> hub = w->HubTree();
  return hub.count(id) ? S(ParseJson(hub.at(id).content), "title") : std::string("(none)");
}
// `on_hub`: the names are given on the Hub's own computer, and the joined one opens the pages; else the other way round. `older`: that other computer has a build from before names were told apart.
void NamesOnTwoComputers(bool on_hub, bool older) {
  g_scenario = std::string("names, given on ") + (on_hub ? "the Hub's computer" : "the joined computer") + (older ? ", beside an older build" : "");
  const auto scene = RemovalScene(true);
  Called here(on_hub ? &scene->hub_mac : &scene->joined), there(on_hub ? &scene->joined : &scene->hub_mac);
  there.older = older;
  for (const auto& [id, text] : there.pins) there.Tell(id);
  World* w = &scene->w;
  Settle(scene.get(), "both know their titles");
  // A pin that is new on the other computer has its name there as the page's title; then the page is opened there.
  here.m->snap.nodes.push_back(Pin("new", "pa_s1", "https://example.com/new", ""));
  here.pins["new"] = {"New page", "z"};
  here.Tell("new");
  Settle(scene.get(), "a pin made and named");
  Check(there.pins["new"].page == "z" && there.pins["new"].name.empty(), "it is new there, with the name for its page's title");
  there.Page("new", "New page (2)");
  Settle(scene.get(), "opened on the other computer");
  if (older) {  // (it says what it always said; the two come to rest all the same)
    Check(TitleOnHub(w, "new") == "New page (2)", "an older build still writes over it");
    here.Name("new", "z again");
    Settle(scene.get(), "named again beside an older build");
    Check(TitleOnHub(w, "new") == "z again" && there.pins["new"].name == "z again", "a name given once both have the pin stays");
    return;
  }
  Check(TitleOnHub(w, "new") == "z" && here.pins["new"].name == "z" && there.pins["new"].name.empty(), "the name stays on the Hub and where it was given");
  // Pages that call themselves something else all the time, on both: nothing is said, and nobody gets a name.
  for (int i = 0; i < 8; ++i) {
    here.Page("pa_x", "X (" + std::to_string(i) + ")");
    there.Page("pa_x", "X (" + std::to_string(i + 3) + ")");
    there.Page("new", "New page (" + std::to_string(i) + ")");
    const Counts a = HubRound(w, &scene->hub_mac, false), b = JoinedRound(w, &scene->joined, false);
    Check(a.ops + a.actions + b.ops + b.actions == 0, "titles that change by themselves are not sent to and fro");
  }
  Check(here.pins["pa_x"].name.empty() && there.pins["pa_x"].name.empty() && TitleOnHub(w, "pa_x") == "X", "and are nobody's name");
  // A name for a pin both have, given on one and changed on the other.
  here.Name("pa_x", "mine");
  Settle(scene.get(), "a pin both have is named");
  Check(there.pins["pa_x"].name == "mine", "the other computer has the name");
  there.Name("pa_x", "ours");
  Settle(scene.get(), "and named again there");
  Check(here.pins["pa_x"].name == "ours" && TitleOnHub(w, "pa_x") == "ours", "and the other way round");
  // The name is taken away again: the page's own title goes, and the other computer has no name for it when its page is called the same.
  there.Page("pa_x", "X");
  here.Page("pa_x", "X");
  here.Name("pa_x", "");
  Settle(scene.get(), "the name is taken away");
  Check(TitleOnHub(w, "pa_x") == "X" && there.pins["pa_x"].name.empty(), "it is gone on the Hub and on the other computer");
  there.Page("pa_x", "X (9)");
  Settle(scene.get(), "and its page changes there");
  Check(TitleOnHub(w, "pa_x") == "X" && here.pins["pa_x"].name.empty(), "nor does that become a name");
  // A pin made while its page is loading.
  here.m->snap.nodes.push_back(Pin("slow", "pa_s1", "https://example.com/slow", ""));
  here.pins["slow"] = {"", ""};
  here.Tell("slow");
  Settle(scene.get(), "a pin whose page is loading");
  Check(TitleOnHub(w, "slow") == "https://example.com/slow", "it is called by its address");
  here.Page("slow", "Slow page");
  Settle(scene.get(), "loaded");
  Check(TitleOnHub(w, "slow") == "Slow page", "and by its title once that is known");
}
// Somebody names a pin while another computer, which has not heard of it, learns its page's title or has just taken the older name away: the name given last stays (`cleared`: the second of the two).
void ANameGivenMeanwhile(bool on_hub, bool cleared) {
  g_scenario = std::string("a name given meanwhile, on ") + (on_hub ? "the Hub's computer" : "the joined computer") + (cleared ? ", over one that was taken away" : "");
  const auto scene = RemovalScene(true);
  Called here(on_hub ? &scene->hub_mac : &scene->joined), there(on_hub ? &scene->joined : &scene->hub_mac);
  World* w = &scene->w;
  const auto round = [&](Called& c) { if (c.m == &scene->hub_mac) HubRound(w, c.m, false); else JoinedRound(w, c.m, false); };
  here.m->snap.nodes.push_back(Pin("bare", "pa_s1", "https://example.com/bare", ""));
  here.pins["bare"] = {"", cleared ? "Budget" : ""};
  here.Tell("bare");
  Settle(scene.get(), "both have the pin");
  if (cleared) {
    there.Name("bare", "Costs");
    Settle(scene.get(), "both have its name");
    there.pins["bare"].page.clear();
    there.Name("bare", "");
    round(there);
    Check(TitleOnHub(w, "bare") == "Costs", "the name is taken away, and the page's title is not known: it waits");
  }
  here.Name("bare", "Important");
  round(here);
  there.Page("bare", "Home");
  round(there);
  Settle(scene.get(), "both know of it");
  Check(TitleOnHub(w, "bare") == "Important" && here.pins["bare"].name == "Important" && there.pins["bare"].name == "Important", "the name that was given meanwhile stays: " + TitleOnHub(w, "bare"));
  there.Page("bare", "Home (2)");
  here.Page("bare", "Home");
  Settle(scene.get(), "and later");
  Check(TitleOnHub(w, "bare") == "Important" && here.pins["bare"].name == "Important" && there.pins["bare"].name == "Important", "and stays from then on");
}
// A computer whose pages call themselves something else by now loses its record, or leaves the library and joins again: no title becomes a name.
void NoNamesFromANewLink(bool on_hub, bool joins) {
  g_scenario = std::string("titles after ") + (joins ? "joining again" : "a lost record") + (on_hub ? ", on the Hub's computer" : ", on the joined computer");
  const auto scene = RemovalScene(true);
  Called a(&scene->hub_mac), b(&scene->joined);
  Called& c = on_hub ? a : b;
  World* w = &scene->w;
  for (int i = 0; i < 40; ++i) {
    const std::string id = "t" + std::to_string(i);
    c.m->snap.nodes.push_back(Pin(id, "pa_s1", "https://example.com/" + id, ""));
    c.pins[id] = {"Page " + id, i == 7 ? "named" : ""};
    c.Tell(id);
  }
  Settle(scene.get(), "forty pins");
  for (int i = 0; i < 40; ++i) c.Page("t" + std::to_string(i), "Page (" + std::to_string(i) + ")");
  Settle(scene.get(), "their pages call themselves something else");
  if (joins) {
    const std::map<std::string, HubNode> hub = w->HubTree();
    c.m->record = LinkBaseline("", "pa", c.m->View(&hub), hub).record;
  } else {
    c.m->record.clear();
  }
  Settle(scene.get(), "linked again");
  size_t names = 0;
  for (int i = 0; i < 40; ++i) for (const Called* one : {&a, &b}) names += i != 7 && !one->pins.at("t" + std::to_string(i)).name.empty();
  Check(names == 0, "no title is a name: " + std::to_string(names));
  Check(c.pins.at("t7").name == "named" && TitleOnHub(w, "t7") == "named" && TitleOnHub(w, "t3") == "Page t3", "the name is one still, and the Hub has what it had");
}
// Names given and taken away, pages that call themselves something else, other addresses, new pins and lost records, on both computers, some at once: they always come to rest, the Hub's title is a name a
// computer has, when one has any, and a name that nobody took away or changed is not lost everywhere.
void NamesRandom(uint64_t seed) {
  g_scenario = "names, seed " + std::to_string(seed);
  const auto scene = RemovalScene(true);
  g_rng = seed;
  Called a(&scene->hub_mac), b(&scene->joined);
  a.older = seed % 5 == 0;
  int next = 0;
  std::map<std::string, std::set<std::string>> given;  // by pin: the names it may end with
  std::set<std::string> ended;                         // what had its name taken away, or another address, since both were at rest: whichever is sent last stands
  const auto kept = [&] {
    for (auto& [id, names] : given) {
      const std::string title = TitleOnHub(&scene->w, id);
      if (a.older || ended.count(id)) continue;
      Check(names.count(title) > 0, id + " was given a name, and nobody has it: the Hub has \"" + title + "\"");
      names = {title};
    }
    for (const std::string& id : ended) given.erase(id);
    ended.clear();
  };
  for (int step = 0; step < 40 && !g_failures; ++step) {
    for (int edits = 1 + static_cast<int>(Pick(3)); edits > 0; --edits) {
      Called& c = Pick(2) ? a : b;
      std::vector<std::string> ids;
      for (const PublishNode& n : c.m->snap.nodes) if (n.type == "pin") ids.push_back(n.id);
      const std::string id = OneOf(ids), n = std::to_string(++next);
      switch (Pick(7)) {
        case 0: case 1: c.Page(id, "Page " + n); break;
        case 2: c.Page(id, ""); break;
        case 3: c.Name(id, "name " + n); given[id].insert("name " + n); if (c.m->record.empty()) ended.insert(id); break;  // (a new link takes the Hub's)
        case 4: if (!c.pins[id].name.empty()) ended.insert(id); c.Name(id, ""); break;
        case 5: ended.insert(id); Find(&c.m->snap, id)->url = "https://example.com/other" + n; c.Page(id, Pick(2) ? "Other " + n : std::string()); break;
        default: {
          const std::string made = "made" + n;
          c.m->snap.nodes.push_back(Pin(made, "pa_s1", "https://example.com/" + made, ""));
          c.pins[made] = {Pick(2) ? "Made " + n : std::string(), Pick(2) ? "name " + n : std::string()};
          c.Tell(made);
          if (!c.pins[made].name.empty()) given[made].insert(c.pins[made].name);
        }
      }
    }
    if (Pick(2)) HubRound(&scene->w, &scene->hub_mac, Pick(4) == 0);
    if (Pick(2)) JoinedRound(&scene->w, &scene->joined, Pick(4) == 0);
    if (Pick(4) == 0) {
      Settle(scene.get(), "names");
      kept();
      if (Pick(3) == 0) (Pick(2) ? a : b).m->record.clear();  // (its file is lost)
    }
  }
  Settle(scene.get(), "names, at the end");
  kept();
  for (const auto& [id, node] : scene->w.HubTree()) {
    if (node.type != "pin" || !a.pins.count(id) || !b.pins.count(id)) continue;
    const std::string title = TitleOnHub(&scene->w, id);
    for (const Called* c : {&a, &b}) Check(c->pins.at(id).name.empty() || c->pins.at(id).name == title, id + " is called \"" + c->pins.at(id).name + "\" and the Hub has \"" + title + "\"");
    Check(!title.empty(), id + " has a title");
  }
}

// Split views do not sync: a pin that is a page of one here is a pin of its own on the other computer. (`Put`: the person's own move, which takes the whole split along.)
void Put(Mac* m, const std::string& id, const std::string& parent) {
  std::vector<std::string> pages = {id};
  for (const std::vector<std::string>& split : m->splits) if (std::count(split.begin(), split.end(), id)) pages = split;
  for (const std::string& page : pages) Find(&m->snap, page)->parent = parent;
}
std::string PlaceOf(const Mac& m, const std::string& id) {
  for (const PublishNode& n : m.snap.nodes) if (n.id == id) return n.parent;
  return "nowhere";
}
void SplitsAndMoves(bool on_hub) {
  const auto everywhere = [](Pair* p, const std::string& id, const std::string& parent, const std::string& what) {
    Check(PlaceOf(*p->here, id) == parent && PlaceOf(*p->other, id) == parent && p->ParentOnHub(id) == parent, what + ": " + id + " is in " + PlaceOf(*p->here, id) + " here, " + PlaceOf(*p->other, id) + " there");
  };
  for (const std::string to : {"pa_s1", "pa_s2", "fav:pa"}) {
    Pair p("a page of a split view moved to " + to, on_hub);
    p.here->splits = {{"pa_p1", "pa_p2"}};
    Put(p.other, "pa_p1", to);
    Settle(p.scene.get(), "one page is moved on the other computer");
    everywhere(&p, "pa_p1", to, "the page that was moved");
    everywhere(&p, "pa_p2", "pa_f", "the page that nobody moved stays");
    Check(p.here->splits.empty(), "and is a pin of its own");
    Put(p.other, "pa_p1", "pa_f");
    Settle(p.scene.get(), "and put back");
    everywhere(&p, "pa_p1", "pa_f", "put back");
    everywhere(&p, "pa_p2", "pa_f", "and the other one still there");
    p.here->splits = {{"pa_p1", "pa_p2"}};
    Put(p.other, "pa_p1", to);
    Put(p.other, "pa_p2", to);
    Settle(p.scene.get(), "both pages are moved");
    everywhere(&p, "pa_p1", to, "both pages");
    everywhere(&p, "pa_p2", to, "both pages");
    Check(p.here->splits.size() == 1, "and they are one split view still");
  }
  {
    Pair p("a page of a split view of three moved", on_hub);
    for (Mac* m : {p.here, p.other}) m->snap.nodes.push_back(Pin("pa_p3", "pa_f", "https://example.com/p3", "P3"));
    Settle(p.scene.get(), "three pins");
    p.here->splits = {{"pa_p1", "pa_p2", "pa_p3"}};
    Put(p.other, "pa_p2", "pa_s2");
    Settle(p.scene.get(), "one of three is moved");
    everywhere(&p, "pa_p2", "pa_s2", "the one that was moved");
    everywhere(&p, "pa_p1", "pa_f", "the others stay");
    everywhere(&p, "pa_p3", "pa_f", "the others stay");
    Check(p.here->splits == std::vector<std::vector<std::string>>{{"pa_p1", "pa_p3"}}, "as a split view of two");
  }
  {
    Pair p("a split view in a folder that is deleted elsewhere", on_hub);
    for (const char* id : {"pa_n1", "pa_n2"}) p.here->snap.nodes.push_back(Pin(id, "pa_f", std::string("https://example.com/") + id, id));
    p.here->splits = {{"pa_n1", "pa_n2"}};
    RemoveFrom(p.other, {"pa_f"});
    p.Round(p.here);  // (its two pages are sent, and the other computer deletes the folder without having heard of them)
    Settle(p.scene.get(), "the folder is deleted");
    Check(!LiveOnHub(&p.w(), "pa_f") && LiveOnHub(&p.w(), "pa_n1") && LiveOnHub(&p.w(), "pa_n2") && PlaceOf(*p.here, "pa_n1") == PlaceOf(*p.here, "pa_n2") && PlaceOf(*p.here, "pa_n1") != "pa_f",
          "the split view leaves the folder with both its pages: " + PlaceOf(*p.here, "pa_n1") + ", " + PlaceOf(*p.here, "pa_n2"));
    Check(p.here->splits.size() == 1, "as one split view");
  }
  {
    Pair p("a page of a split view unpinned", on_hub);
    p.here->splits = {{"pa_p1", "pa_p2"}};
    RemoveFrom(p.other, {"pa_p1"});
    Settle(p.scene.get(), "one page is unpinned on the other computer");
    Check(!LiveOnHub(&p.w(), "pa_p1") && !Find(&p.here->snap, "pa_p1"), "it is a pin no more");
    everywhere(&p, "pa_p2", "pa_f", "the other page stays a pin");
  }
}
// Different split views on the two computers, and moves by both, some at once: they come to rest, and a page that nobody moved (nor the split view it is in) is where it was.
void SplitsRandom(uint64_t seed) {
  Pair p("splits, seed " + std::to_string(seed), seed % 2 == 0);
  for (Mac* m : {p.here, p.other}) for (int i = 1; i <= 4; ++i) m->snap.nodes.push_back(Pin("pa_e" + std::to_string(i), "pa_f", "https://example.com/e" + std::to_string(i), "E"));
  Settle(p.scene.get(), "more pins");
  g_rng = seed;
  p.here->splits = {{"pa_p1", "pa_p2"}, {"pa_e1", "pa_e2", "pa_e3"}};
  p.other->splits = {{"pa_p2", "pa_e1"}};
  std::set<std::string> asked;
  for (int step = 0; step < 6; ++step) {
    Mac* m = Pick(2) ? p.here : p.other;
    const std::string id = OneOf(std::vector<std::string>{"pa_p1", "pa_p2", "pa_e1", "pa_e2", "pa_e3", "pa_e4", "pa_x"}), to = OneOf(std::vector<std::string>{"pa_f", "pa_s1", "pa_s2", "fav:pa"});
    for (const std::vector<std::string>& split : m->splits) if (std::count(split.begin(), split.end(), id)) asked.insert(split.begin(), split.end());
    asked.insert(id);
    Put(m, id, to);
    if (Pick(3) == 0) p.Round(Pick(2) ? p.here : p.other);
  }
  // At rest: nothing is sent, and nothing moves. (An order that a split view stands in the way of is planned again in every round, and not made: StripMoves.)
  const auto places = [&p] {
    std::string out;
    for (const Mac* m : {p.here, p.other}) for (const PublishNode& n : m->snap.nodes) out += n.id + " " + n.parent + "\n";
    return out;
  };
  bool rests = false;
  for (int i = 0; i < 20 && !rests; ++i) {
    const std::string before = places();
    rests = p.Round(p.here).ops + p.Round(p.other).ops == 0 && places() == before;
  }
  Check(rests, "moves with split views come to rest");
  for (const char* id : {"pa_p1", "pa_p2", "pa_e1", "pa_e2", "pa_e3", "pa_e4"}) {
    Check(PlaceOf(*p.here, id) == PlaceOf(*p.other, id) && p.ParentOnHub(id) == PlaceOf(*p.here, id), std::string(id) + " is in one place");
    Check(asked.count(id) || PlaceOf(*p.other, id) == "pa_f", std::string("nobody moved ") + id + ", and it is in " + PlaceOf(*p.other, id));
  }
}
void SplitViews(uint64_t seeds) {
  for (const bool on_hub : {false, true}) SplitsAndMoves(on_hub);
  for (uint64_t i = 1; i <= seeds && !g_failures; ++i) SplitsRandom(0x9e3779b97f4a7c15ull * i + 0x632be59bd9b4e019ull);
}

// A Space with a named page and a page with a saved copy (a phone made it) goes to another Profile: the other computer has the name as a name, also when it opens the page, and the saved copy goes along.
void ASpaceTakesNamesAndSavedPages(bool on_hub, bool closed_there, bool twice) {
  Pair p(std::string("a Space with a named page and a saved one goes to another Profile") + (closed_there ? ", closed on the other computer" : "") + (twice ? ", and on to a third before it is sent" : ""), on_hub, true, true);
  p.here->snap.nodes.push_back(Pin("pa_v", "pa_s2", "https://example.com/v", "V"));
  Settle(p.scene.get(), "both have the Space");
  Called here(p.here), there(p.other);
  Settle(p.scene.get(), "both know their titles");
  here.Name("pa_w", "mine");
  Settle(p.scene.get(), "a page is named");
  Check(there.pins["pa_w"].name == "mine", "the other computer has the name");
  const std::string saved = R"({"bytes":10,"capturedAt":5,"hash":")" + std::string(64, 'a') + R"(","key":")" + std::string(43, 'A') + R"(=","mode":"reader"})";
  Json capture = ParseJson(R"({"op":"node.setCapture","id":"pa_v"})");
  capture.Set("capture", ParseJson(saved));
  Check(p.w().Command(PhoneCommand({capture})), "a phone saves a page");
  if (closed_there) p.other->closed = {"pb", "pc"};
  std::map<std::string, std::string> now = {{"pa_w", "pa_w"}, {"pa_v", "pa_v"}, {"pa_s2", "pa_s2"}};
  for (const std::string to : {"pb", "pc"}) {
    if (to == "pc" && !twice) break;
    const auto given = MoveAway(p.here, now.at("pa_s2"), to);
    for (auto& [id, at] : now) {
      if (id != "pa_s2") here.pins[given.at(at)] = here.pins[at];
      at = given.at(at);
    }
  }
  Settle(p.scene.get(), "the Space moves");
  p.other->closed.clear();
  Settle(p.scene.get(), "everything is open");
  Check(there.pins[now.at("pa_w")].name == "mine", "the other computer has the name as a name in the new place");
  Check(there.pins[now.at("pa_v")].name.empty(), "and no name for a page that has none");
  there.Page(now.at("pa_w"), "W (2)");
  there.Page(now.at("pa_v"), "V (2)");
  Settle(p.scene.get(), "the pages are opened there");
  Check(TitleOnHub(&p.w(), now.at("pa_w")) == "mine" && here.pins[now.at("pa_w")].name == "mine", "the name stays on the Hub and where it was given");
  const std::map<std::string, HubNode> hub = p.w().HubTree();
  Check(hub.count(now.at("pa_v")) && hub.at(now.at("pa_v")).capture == CanonicalJson(ParseJson(saved)) && hub.at(now.at("pa_w")).capture.empty(), "the saved page is on the pin it was saved for, in its new place");
  Check(!LiveOnHub(&p.w(), "pa_v") && !LiveOnHub(&p.w(), "pa_w") && p.w().refused == 0, "and the old ones are gone");
}

void PinNames(uint64_t seeds) {
  for (const bool on_hub : {false, true}) for (const bool closed_there : {false, true}) for (const bool twice : {false, true}) ASpaceTakesNamesAndSavedPages(on_hub, closed_there, twice);
  for (const bool on_hub : {false, true}) for (const bool other : {false, true}) {
    NamesOnTwoComputers(on_hub, other);
    ANameGivenMeanwhile(on_hub, other);
    NoNamesFromANewLink(on_hub, other);
  }
  for (uint64_t i = 1; i <= seeds && !g_failures; ++i) NamesRandom(0x9e3779b97f4a7c15ull * i + 0x632be59bd9b4e019ull);
}

void AddedProfile(bool made_up, bool then_real) {
  g_scenario = std::string("an added Profile") + (made_up ? ", the Hub Mac had no Space" : ", the Hub Mac has its first Space") + (then_real ? ", and then makes it" : "");
  g_rng = 0x9e3779b97f4a7c15ull;
  auto scene = std::make_unique<Scene>();
  World& w = scene->w;
  Mac& hub_mac = scene->hub_mac;
  Mac& joined = scene->joined;
  hub_mac.tag = "h"; joined.tag = "j";
  hub_mac.profile = joined.profile = "pn";
  hub_mac.linked = {"pn"};
  const std::string first = made_up ? "home-pn" : "pn_u1";
  hub_mac.snap.nodes = {Group("pn", "profile", "root", "Added Fresh"), Group(first, "space", "pn", "Home"), Pin("pn_x", first, "https://example.org/?fresh=hub", "Example Domain")};
  if (made_up) hub_mac.snap.made_up_spaces = {"home-pn"};
  HubRound(&w, &hub_mac, false);
  Check(w.HubTree().count("pn_x") && w.HubTree().at("pn_x").parent == first, "the Hub has the page in the Hub Mac's first Space");
  w.Join();
  const std::map<std::string, HubNode> hub = w.HubTree();

  // "Add": a new Profile whose starter Space is the Hub Profile's first Space (the same node: its id is the Hub's), linked before anything is sent.
  joined.linked = {"pn"};
  joined.joined = true;
  joined.snap.nodes = {Group("pn", "profile", "root", "Added Fresh"), Group(first, "space", "pn", "Home")};
  const LinkResult seeded = LinkBaseline("", "pn", joined.View(&hub), hub);
  Check(seeded.error.empty(), "the baseline is made");
  joined.record = seeded.record;
  Check(Ok(w.join->LinkProfile("Profile 2", "pn")), "the Profile is linked");
  for (int i = 0; i < 6; ++i) { JoinedRound(&w, &joined, false); HubRound(&w, &hub_mac, false); }
  const auto spaces_of = [](const PublishSnapshot& snap, const std::string& profile) {
    size_t n = 0;
    for (const PublishNode& node : snap.nodes) n += node.type == "space" && node.parent == profile;
    return n;
  };
  const auto live_spaces_on_hub = [&] {
    size_t n = 0;
    for (const auto& [id, node] : w.HubTree()) n += node.type == "space" && node.parent == "pn";
    return n;
  };

  // The Hub's page arrives in the joined Mac's copy, in its one Space.
  const PublishNode* arrived = Find(&joined.snap, "pn_x");
  Check(arrived && arrived->parent == first, "the Hub's page arrived in the joined Mac's Space");
  Check(spaces_of(joined.snap, "pn") == 1 && live_spaces_on_hub() == 1, "no extra Space on the joined Mac or on the Hub");
  Check(spaces_of(hub_mac.snap, "pn") == 1, "and none on the Hub Mac");

  // A page made in the joined Mac's copy reaches the Hub.
  joined.snap.nodes.push_back(Pin("pn_mine", first, "https://example.org/?fresh=mac", "Made on the joined Mac"));
  for (int i = 0; i < 6; ++i) { JoinedRound(&w, &joined, false); HubRound(&w, &hub_mac, false); }
  Check(w.HubTree().count("pn_mine") && w.HubTree().at("pn_mine").parent == first, "the page made on the joined Mac reached the Hub, in the Hub's first Space");
  Check(w.refused == 0, "nothing was refused");
  if (!made_up) {
    Check(Find(&hub_mac.snap, "pn_mine") != nullptr, "and the Hub Mac has it");
    Converged(&w, &hub_mac, &joined, "an added Profile");
  } else if (!then_real) {
    // A Hub Mac that still has no Space of its own cannot put the page anywhere: the plan says so (it is what Settings now says), and nothing else is wrong.
    const std::map<std::string, HubNode> nodes = HubNodesOfAnswer(w.hub->CallText("tree", "{}"));
    const ApplyPlan plan = PlanApply(hub_mac.View(nullptr), Published::Parse(hub_mac.record), nodes, g_apply);
    bool says_so = false;
    for (const ApplySkip& skip : plan.skipped) {
      const auto node = nodes.find(skip.id);
      says_so = says_so || (skip.id == "pn_mine" && node != nodes.end() && node->second.type == "pin" && skip.reason == "NO_PARENT");
    }
    Check(says_so, "the Hub Mac says what it could not place (the page, NO_PARENT: what Settings now shows)");
  }
  if (made_up && then_real) {
    // The Hub Mac gets its first real Space: the made-up Home goes and its pages move into it.
    hub_mac.snap.made_up_spaces.clear();
    hub_mac.snap.nodes.erase(std::remove_if(hub_mac.snap.nodes.begin(), hub_mac.snap.nodes.end(), [](const PublishNode& n) { return n.id == "home-pn"; }), hub_mac.snap.nodes.end());
    hub_mac.snap.nodes.insert(hub_mac.snap.nodes.begin() + 1, Group("pn_u1", "space", "pn", "Home"));
    for (PublishNode& n : hub_mac.snap.nodes) if (n.parent == "home-pn") n.parent = "pn_u1";
    for (int i = 0; i < 8; ++i) { HubRound(&w, &hub_mac, false); JoinedRound(&w, &joined, false); }
    Settle(scene.get(), "after the Hub Mac made its first Space");
    // The Hub Mac stops claiming its made-up Home, and nothing trashes it: the joined Mac's page is in it, so it is a Space like any other (the joined Mac's own Space is bound to it, the Hub Mac makes it), and the
    // Hub's page is in the Hub Mac's first Space on both.
    Check(live_spaces_on_hub() == 2, "the Hub has the Hub Mac's first Space and the Home the joined Mac's page is in");
    Check(spaces_of(hub_mac.snap, "pn") == 2 && spaces_of(joined.snap, "pn") == 2, "and each Mac has both");
    const PublishNode* page = Find(&joined.snap, "pn_x");
    Check(page && Find(&hub_mac.snap, "pn_x") && page->parent == "pn_u1", "the Hub's page is in the Hub Mac's first Space on both Macs");
    Check(Find(&joined.snap, "home-pn") != nullptr && Find(&joined.snap, "pn_mine") && Find(&joined.snap, "pn_mine")->parent == "home-pn" && Find(&hub_mac.snap, "pn_mine") && Find(&hub_mac.snap, "pn_mine")->parent == "home-pn",
          "the page the joined Mac made stays in its Space, which the Hub Mac has too");
    Converged(&w, &hub_mac, &joined, "after the Hub Mac made its first Space");
    Check(w.refused == 0, "still nothing refused");
  }
  // A page made on the Hub Mac in its own Space reaches the joined Mac (when it has a Space of its own).
  if (!made_up || then_real) {
    const std::string home = then_real ? "pn_u1" : first;
    hub_mac.snap.nodes.push_back(Pin("pn_hub2", home, "https://example.org/?fresh=hub2", "Second on the Hub Mac"));
    for (int i = 0; i < 6; ++i) { HubRound(&w, &hub_mac, false); JoinedRound(&w, &joined, false); }
    Check(Find(&joined.snap, "pn_hub2") != nullptr, "a page pinned later on the Hub Mac reaches the joined Mac");
    Settle(scene.get(), "at the end");
    Converged(&w, &hub_mac, &joined, "at the end");
  }
}


// A drag in the footer changes the order of a Profile's Spaces and nothing else (issue: reorder Spaces). The other computer takes the order and neither sends it back. What is sent is the
// fewest moves that give the order, so a change moves the Spaces the publisher says it moved: after a swap of two neighbours that may be the one that was not dragged. When both computers
// reorder before either has synced, each Space that one of them moved takes the place its last mover (the last to reach the Hub) gave it.
std::vector<std::string> SpacesOf(const Mac& m) {
  std::vector<std::string> out;
  for (size_t i : m.Kids(m.profile)) out.push_back(m.snap.nodes[i].id);
  return out;
}
void MoveSpaceOf(Mac* m, const std::string& id, size_t place) {
  const std::vector<std::string> ids = SpacesOf(*m);
  const std::vector<size_t> slots = m->Kids(m->profile);
  std::vector<PublishNode> spaces;
  for (size_t i : slots) spaces.push_back(m->snap.nodes[i]);
  const auto from = std::find(ids.begin(), ids.end(), id) - ids.begin();
  const PublishNode moved = spaces[static_cast<size_t>(from)];
  spaces.erase(spaces.begin() + from);
  spaces.insert(spaces.begin() + static_cast<long>(place), moved);
  for (size_t k = 0; k < slots.size(); ++k) m->snap.nodes[slots[k]] = spaces[k];
}
// Two computers with one Profile "pa" that has the Spaces `names` (each "pa_<name>") and a pin in the first, linked and settled.
std::unique_ptr<Scene> SpaceScene(const std::vector<std::string>& names) {
  g_rng = 0x2545f4914f6cdd1dull;
  auto scene = std::make_unique<Scene>();
  World& w = scene->w;
  Mac& hub_mac = scene->hub_mac;
  Mac& joined = scene->joined;
  hub_mac.tag = "h"; joined.tag = "j";
  hub_mac.profile = joined.profile = "pa";
  hub_mac.linked = {"pa"};
  hub_mac.snap.nodes = {Group("pa", "profile", "root", "Work")};
  for (const std::string& name : names) hub_mac.snap.nodes.push_back(Group("pa_" + name, "space", "pa", name));
  hub_mac.snap.nodes.push_back(Pin("pa_p", "pa_" + names.front(), "https://example.com/p", "P"));
  FirstPublish(&w, &hub_mac);
  w.Join();
  joined.linked = {"pa"};
  joined.joined = true;
  joined.snap.nodes = hub_mac.snap.nodes;
  const std::map<std::string, HubNode> hub = w.HubTree();
  const LinkResult seeded = LinkBaseline("", "pa", joined.View(&hub), hub);
  Check(seeded.error.empty(), "the baseline is made");
  joined.record = seeded.record;
  Check(Ok(w.join->LinkProfile("Default", "pa")), "the Profile is linked");
  Settle(scene.get(), "linked");
  return scene;
}
// While the joined computer signs out, nothing of its library goes to the Hub any more; its own open tabs still come off (DesktopReplica::Config::publish_held).
void HeldWhileSigningOut() {
  const std::unique_ptr<Scene> scene = SpaceScene({"A"});
  World& w = scene->w;
  const std::string joined_id = S(ParseJson(w.join->CallText("status", "{}")), "device");
  w.held = true;
  // Its own tabs' command goes while nothing else is queued.
  Json forget = Json::MakeObject();
  forget.Set("command", ForgetDeviceCommand(joined_id, 0));
  size_t posts = w.posts;
  Check(Ok(ParseJson(w.join->CallText("command", CanonicalJson(forget)))) && Ok(ParseJson(w.join->CallText("sync", "{}"))) && w.posts == posts + 1, "its own tabs still come off while it signs out");
  // A library edit is queued, and stays here.
  Json pin = Json::MakeObject();
  pin.Set("op", "node.create"); pin.Set("id", "pa_held"); pin.Set("type", "pin"); pin.Set("parent", "pa_A"); pin.Set("pos", "z"); pin.Set("content", Content("https://example.com/held", "Held"));
  Json edit = Json::MakeObject();
  edit.Set("command", PhoneCommand({pin}));
  Check(Ok(ParseJson(w.join->CallText("command", CanonicalJson(edit)))), "an edit is queued");
  posts = w.posts;
  const Json held = ParseJson(w.join->CallText("sync", "{}"));
  Check(!Ok(held) && S(held, "error") == "SIGNING_OUT" && w.posts == posts && !w.HubTree().count("pa_held"), "the edit is not sent while it signs out: " + CanonicalJson(held));
  w.held = false;  // (the sign-out failed, or the account signed in again)
  Check(Ok(ParseJson(w.join->CallText("sync", "{}"))) && w.HubTree().count("pa_held"), "and goes once the hold is let go");
}

void SpaceOrder() {
  g_scenario = "the order of Spaces";
  auto scene = SpaceScene({"a", "b", "c", "d"});
  World& w = scene->w;
  Mac& hub_mac = scene->hub_mac;
  Mac& joined = scene->joined;
  using Order = std::vector<std::string>;
  const auto both = [&](const Order& order, const std::string& what) {
    Check(SpacesOf(hub_mac) == order, what + ": the Hub's computer has the order");
    Check(SpacesOf(joined) == order, what + ": the joined computer has the order");
    Converged(&w, &hub_mac, &joined, what);
  };

  MoveSpaceOf(&hub_mac, "pa_c", 0);
  Check(HubRound(&w, &hub_mac, false).ops == 1, "a reorder on the Hub's computer is one change");
  const Counts took = JoinedRound(&w, &joined, false);
  Check(took.actions == 1 && took.ops == 0, "the joined computer makes it and sends nothing back");
  Settle(scene.get(), "after the Hub's computer reorders");
  both({"pa_c", "pa_a", "pa_b", "pa_d"}, "from the Hub's computer");

  MoveSpaceOf(&joined, "pa_d", 1);
  Check(JoinedRound(&w, &joined, false).ops == 1, "a reorder on the joined computer is one change");
  const Counts got = HubRound(&w, &hub_mac, false);
  Check(got.actions == 1 && got.ops == 0, "the Hub's computer makes it and sends nothing back");
  Settle(scene.get(), "after the joined computer reorders");
  both({"pa_c", "pa_d", "pa_a", "pa_b"}, "from the joined computer");

  // Both before either has synced, different Spaces: both moves stand.
  MoveSpaceOf(&hub_mac, "pa_b", 0);   // B C D A
  MoveSpaceOf(&joined, "pa_c", 3);    // D A B C
  HubRound(&w, &hub_mac, false);
  JoinedRound(&w, &joined, false);
  Settle(scene.get(), "after both reorder");
  both({"pa_b", "pa_d", "pa_a", "pa_c"}, "different Spaces");

  // Both move the same Space: the one that reaches the Hub last stands.
  MoveSpaceOf(&hub_mac, "pa_c", 0);   // C B D A
  MoveSpaceOf(&joined, "pa_c", 2);    // B D C A
  HubRound(&w, &hub_mac, false);
  JoinedRound(&w, &joined, false);
  Settle(scene.get(), "after both move one Space");
  both({"pa_b", "pa_d", "pa_c", "pa_a"}, "the same Space, the joined computer last");
  MoveSpaceOf(&hub_mac, "pa_a", 0);
  MoveSpaceOf(&joined, "pa_a", 1);
  JoinedRound(&w, &joined, false);
  HubRound(&w, &hub_mac, false);
  Settle(scene.get(), "after both move one Space the other way round");
  both({"pa_a", "pa_b", "pa_d", "pa_c"}, "the same Space, the Hub's computer last");
  Check(w.refused == 0, "nothing was refused");
}

// Both computers drag the same Space: one to the end, the other one place to the right. The second is a swap of two neighbours, sent as a move of the Space that was not dragged, so the
// two changes moved different Spaces and both stand, whichever reaches the Hub last.
void SpaceOrderAdjacentSwap(bool swap_last) {
  g_scenario = swap_last ? "a swap of two Spaces, sent last" : "a swap of two Spaces, sent first";
  auto scene = SpaceScene({"a", "b", "c", "d"});
  World& w = scene->w;
  Mac& hub_mac = scene->hub_mac;
  Mac& joined = scene->joined;
  MoveSpaceOf(&hub_mac, "pa_a", 3);  // B C D A
  MoveSpaceOf(&joined, "pa_a", 1);   // B A C D
  const std::map<std::string, HubNode> before = w.HubTree();
  if (swap_last) {
    HubRound(&w, &hub_mac, false);
    JoinedRound(&w, &joined, false);
  } else {
    Check(JoinedRound(&w, &joined, false).ops == 1, "the swap is one move");
    const std::map<std::string, HubNode> after = w.HubTree();
    Check(after.at("pa_b").pos != before.at("pa_b").pos && after.at("pa_a").pos == before.at("pa_a").pos, "the swap is sent as a move of B, not of the Space that was dragged");
    HubRound(&w, &hub_mac, false);
  }
  Settle(scene.get(), "after the swap and the move");
  const std::vector<std::string> expected = {"pa_b", "pa_c", "pa_d", "pa_a"};
  Check(SpacesOf(hub_mac) == expected && SpacesOf(joined) == expected, "A is where it was dragged to the end, and B before it");
  Converged(&w, &hub_mac, &joined, "after the swap and the move");
  Check(w.refused == 0, "nothing was refused");
}

// One pull brings a new order and a deleted Space: the pages of the deleted one go where they went on the computer that did it, under the Space that is first once the pull is done.
void SpaceOrderWithDeletion(bool from_hub_mac, bool a_new_space_first) {
  g_scenario = std::string("a new order and a deleted Space in one pull, from the ") + (from_hub_mac ? "Hub's computer" : "joined computer") + (a_new_space_first ? ", a new Space first" : "");
  auto scene = SpaceScene({"a", "b", "c"});
  World& w = scene->w;
  Mac& sender = from_hub_mac ? scene->hub_mac : scene->joined;
  Mac& receiver = from_hub_mac ? scene->joined : scene->hub_mac;
  const std::string first = a_new_space_first ? "pa_e" : "pa_c";
  receiver.archive = {{"a closed page of B", "pa_b"}, {"a closed page of A", "pa_a"}};
  if (a_new_space_first) sender.snap.nodes.push_back(Group("pa_e", "space", "pa", "E"));
  MoveSpaceOf(&sender, first, 0);
  sender.snap.nodes.erase(std::find_if(sender.snap.nodes.begin(), sender.snap.nodes.end(), [](const PublishNode& n) { return n.id == "pa_b"; }));
  const std::vector<std::string> expected = SpacesOf(sender);
  if (from_hub_mac) {
    HubRound(&w, &sender, false);
    JoinedRound(&w, &receiver, false);
  } else {
    JoinedRound(&w, &sender, false);
    HubRound(&w, &receiver, false);
  }
  Check(SpacesOf(receiver) == expected && expected.front() == first, "the order is taken and B is gone");
  Check(receiver.archive.at("a closed page of B") == first, "B's page is kept under the first Space of the new order: " + receiver.archive.at("a closed page of B"));
  Check(receiver.archive.at("a closed page of A") == "pa_a", "another Space's page stays where it is");
  Settle(scene.get(), "after the order and the deletion");
  Converged(&w, &scene->hub_mac, &scene->joined, "after the order and the deletion");
}

// A plain removal, no new order: the pages go where Delete Space puts them on the computer that gets the pull, its own first Space, even one it has not finished making and so never told of.
// With a new order that Space goes after the others, and the pages go to the first of the order.
void SpaceDeletionBehindADraft(bool from_hub_mac, bool reordered) {
  g_scenario = std::string("a deleted Space where an unfinished one is first, from the ") + (from_hub_mac ? "Hub's computer" : "joined computer") + (reordered ? ", with a new order" : "");
  auto scene = SpaceScene({"a", "b", "c"});
  World& w = scene->w;
  Mac& sender = from_hub_mac ? scene->hub_mac : scene->joined;
  Mac& receiver = from_hub_mac ? scene->joined : scene->hub_mac;
  receiver.draft_first = "pa_draft";
  receiver.archive = {{"a closed page of B", "pa_b"}};
  if (reordered) MoveSpaceOf(&sender, "pa_c", 0);
  sender.snap.nodes.erase(std::find_if(sender.snap.nodes.begin(), sender.snap.nodes.end(), [](const PublishNode& n) { return n.id == "pa_b"; }));
  if (from_hub_mac) {
    HubRound(&w, &sender, false);
    JoinedRound(&w, &receiver, false);
  } else {
    JoinedRound(&w, &sender, false);
    HubRound(&w, &receiver, false);
  }
  Check(SpacesOf(receiver) == SpacesOf(sender), "B is gone and the order is the sender's");
  const std::string expected = reordered ? "pa_c" : "pa_draft";
  Check(receiver.archive.at("a closed page of B") == expected, "B's page is kept under " + expected + ": " + receiver.archive.at("a closed page of B"));
}

// A Profile's last Space deleted on one computer (real run, 2026-12-14: a MacBook deleted it and the Mac mini, the Hub, got a new empty "Home" in the Profile). The computer that deleted it is left with the
// Profile and no Space, which the collector publishes as the Profile alone. No computer makes a Space of it, in either direction; the other computer deletes its copy too, its pages in the Archive, and is left with the Profile and no Space (an older build's Home on the Hub keeps it from doing so).
void LastSpaceDeleted(bool on_hub_mac, bool older_build) {
  g_scenario = std::string("a Profile's last Space deleted on the ") + (on_hub_mac ? "Hub's computer" : "joined computer") + (older_build ? ", by a build that still made up a Home" : "");
  auto scene = SpaceScene({"a"});
  World& w = scene->w;
  Mac& deleter = on_hub_mac ? scene->hub_mac : scene->joined;
  Mac& other = on_hub_mac ? scene->joined : scene->hub_mac;
  const auto spaces_of = [](const Mac& m) {
    size_t n = 0;
    for (const PublishNode& node : m.snap.nodes) n += node.type == "space" && node.parent == m.profile && !m.snap.made_up_spaces.count(node.id);
    return n;
  };
  Check(spaces_of(deleter) == 1 && spaces_of(other) == 1, "both computers have the Profile's one Space");
  other.archive = {{"a closed page", "pa_a"}};
  {  // an open page this computer never sent (its tabs are not shared): it is archived with the rest, not lost and not a reason to keep the Space
    PublishNode today;
    today.id = "pa_today"; today.type = "tab"; today.parent = "today:pa_a"; today.url = "https://example.com/open"; today.title = "Open";
    other.snap.nodes.push_back(today);
  }
  // Delete Space as the Profile's last: the Space and its pin leave the registry (the pin is in the Archive), the Profile is kept, and the Space is named (kProfileTrashedSpacePref).
  deleter.snap.nodes.erase(std::remove_if(deleter.snap.nodes.begin(), deleter.snap.nodes.end(), [](const PublishNode& n) { return n.id == "pa_a" || n.id == "pa_p"; }), deleter.snap.nodes.end());
  deleter.snap.removed_spaces = {{"pa_a", "pa"}};
  if (older_build) {  // what the collector used to list for a Profile with no Space: a Home that holds nothing
    deleter.snap.nodes.insert(deleter.snap.nodes.begin() + 1, Group("home-pa", "space", "pa", "Home"));
    deleter.snap.made_up_spaces = {"home-pa"};
  }
  for (int i = 0; i < 4; ++i) {
    if (on_hub_mac) { HubRound(&w, &deleter, false); JoinedRound(&w, &other, false); }
    else { JoinedRound(&w, &deleter, false); HubRound(&w, &other, false); }
  }
  Settle(scene.get(), "after the last Space was deleted");
  const auto made_one = [&](const Mac& m) {
    for (const PublishNode& node : m.snap.nodes) if (node.type == "space" && node.id != "pa_a" && !m.snap.made_up_spaces.count(node.id)) return true;
    return false;
  };
  Check(!made_one(deleter) && !made_one(other), "no computer has a Space it did not have");
  Check(spaces_of(deleter) == 0 && Find(&deleter.snap, "pa") != nullptr, "the computer that deleted the Space still has the Profile, with no Space");
  // The deletion reaches the other computer, with or without an older build's Home on the Hub (a pristine Home is not a Space that is live, and nobody makes it one): its copy goes through Delete Space, its pages
  // into the Archive (the model of it: the simulated Archive below is written by this test's Delete Space, not by the browser's own), and the Profile is left with no Space.
  Check(spaces_of(other) == 0 && Find(&other.snap, "pa_a") == nullptr && Find(&other.snap, "pa_p") == nullptr && Find(&other.snap, "pa") != nullptr, "the other computer deletes its copy too and is left with the Profile and no Space");
  Check(other.archive.count("a closed page") && other.archive.at("a closed page") == "pa_a", "its page is in the Archive, under the Space that went");
  Check(other.archive.count("pin:pa_p") && other.archive.at("pin:pa_p") == "pa_a", "and so is the pin the Space held live");
  Check(other.archive.count("tab:pa_today") && other.archive.at("tab:pa_today") == "pa_a" && Find(&other.snap, "pa_today") == nullptr, "and so is the open page that was never sent");
  size_t hub_spaces = 0;
  bool hub_home = false;
  for (const auto& [id, node] : w.HubTree()) {
    hub_spaces += node.type == "space" && node.parent == "pa";
    hub_home = hub_home || id.rfind("home-", 0) == 0;
  }
  Check((older_build || !hub_home) && hub_spaces <= (older_build ? 1u : 0u), older_build ? "the Hub has at most the Home the older build made up: the deleted Space is gone from it" : "the Hub has no Space in the emptied Profile and no Home made up for it");
  Check(w.refused == 0, "nothing was refused");
  // Left alone, it stays so: more rounds change nothing on either side.
  for (int i = 0; i < 4; ++i) {
    HubRound(&w, &scene->hub_mac, false);
    JoinedRound(&w, &scene->joined, false);
  }
  Check(spaces_of(deleter) == 0 && spaces_of(other) == 0 && !made_one(deleter) && !made_one(other) && Find(&deleter.snap, "pa_a") == nullptr && Find(&other.snap, "pa_a") == nullptr, "and the deleted Space does not come back, nor a Home, on either computer, round after round");
}

// After a restart (the Mac's own state, as it keeps it: the Profile with no Space and its Archive), the Archive still has the page, nothing is made and nothing is sent: the page can be restored into a Space
// the person makes next. (The Archive is the browser's own; a restart is modelled as a Mac made from what the first one keeps.)
void LastSpaceDeletedThenRestart() {
  g_scenario = "a Profile's last Space deleted on the Hub's computer, and the joined computer restarts";
  auto scene = SpaceScene({"a"});
  World& w = scene->w;
  Mac& deleter = scene->hub_mac;
  Mac& other = scene->joined;
  deleter.snap.nodes.erase(std::remove_if(deleter.snap.nodes.begin(), deleter.snap.nodes.end(), [](const PublishNode& n) { return n.id == "pa_a" || n.id == "pa_p"; }), deleter.snap.nodes.end());
  deleter.snap.removed_spaces = {{"pa_a", "pa"}};
  for (int i = 0; i < 4; ++i) { HubRound(&w, &deleter, false); JoinedRound(&w, &other, false); }
  Settle(scene.get(), "after the last Space was deleted");
  Check(Find(&other.snap, "pa_a") == nullptr && other.archive.count("pin:pa_p") == 1, "the joined computer deleted the Space and archived its pin");
  const Mac before = other;
  for (int i = 0; i < 4; ++i) { HubRound(&w, &deleter, false); JoinedRound(&w, &other, false); }
  Check(other.archive == before.archive && other.snap.nodes.size() == before.snap.nodes.size() && other.record == before.record, "a restart changes nothing: the Archive keeps the page, no Space is made, nothing is sent");
  // The person makes a Space and restores the page into it: it is theirs, goes up as a new Space and pin, and the Profile has a Space again on both computers.
  other.snap.nodes.push_back(Group("j_new", "space", "pa", "Back"));
  other.snap.nodes.push_back(Pin("j_p", "j_new", "https://example.com/p", "P"));
  other.archive.erase("pin:pa_p");
  other.snap.removed_spaces.clear();
  Settle(scene.get(), "after the page was restored");
  const std::map<std::string, HubNode> hub = w.HubTree();
  Check(hub.count("j_new") && hub.at("j_new").parent == "pa" && hub.count("j_p") && hub.at("j_p").parent == "j_new", "the restored page reaches the Hub in the Space the person made");
  Check(Find(&deleter.snap, "j_new") == nullptr, "(the computer that has no Space makes none of it: it takes the Profile's next Space when the person makes one there)");
}

// No other Profile on this computer has a Space for the window to move to, so Delete Space refuses a Profile's last Space here (as it does when the person asks). Sync asks every round and is refused every round:
// nothing is changed, nothing is sent, nothing is made, and nothing grows (no note, no second try within a round).
void LastSpaceDeletedNoHandoff() {
  g_scenario = "a Profile's last Space deleted elsewhere, and no other Profile here to take the window";
  auto scene = SpaceScene({"a"});
  World& w = scene->w;
  Mac& deleter = scene->hub_mac;
  Mac& other = scene->joined;
  other.cannot_delete_last = true;
  deleter.snap.nodes.erase(std::remove_if(deleter.snap.nodes.begin(), deleter.snap.nodes.end(), [](const PublishNode& n) { return n.id == "pa_a" || n.id == "pa_p"; }), deleter.snap.nodes.end());
  deleter.snap.removed_spaces = {{"pa_a", "pa"}};
  HubRound(&w, &deleter, false);
  const std::vector<PublishNode> kept = other.snap.nodes;
  for (int round = 0; round < 6; ++round) {
    const Counts c = JoinedRound(&w, &other, false);
    Check(c.ops == 0 && c.actions <= 3, "each round makes no change and sends nothing: " + std::to_string(c.actions) + " action(s) tried");
    Check(other.snap.nodes.size() == kept.size() && Find(&other.snap, "pa_a") != nullptr && Find(&other.snap, "pa_p") != nullptr && other.archive.empty(), "its Space, its pin and its Archive are as they were");
    HubRound(&w, &deleter, false);
  }
  size_t spaces = 0;
  for (const PublishNode& n : deleter.snap.nodes) spaces += n.type == "space";
  Check(spaces == 0 && w.refused == 0, "the computer that deleted it still has none, and nothing was refused by the Hub");
  // Once the window can move (another Profile has a Space), the next round does it.
  other.cannot_delete_last = false;
  Settle(scene.get(), "once the window can move");
  Check(Find(&other.snap, "pa_a") == nullptr && other.archive.count("pin:pa_p") == 1, "and then the Space goes, with its pin in the Archive");
}

// Deleting a Profile on a joined Mac affects that Mac only (B2): the record forgets it, the link goes, nothing is trashed on the Hub, and adding it again brings the Hub's library back.
void ProfileDeletedOnJoinedMac(uint64_t seed) {
  Options o;
  o.starter = true;
  g_scenario = "profile deleted on the joined Mac, seed " + std::to_string(seed);
  g_rng = seed;
  auto scene = std::make_unique<Scene>();
  Begin(o, scene.get());
  Settle(scene.get(), "before");
  World& w = scene->w;
  Mac& hub_mac = scene->hub_mac;
  Mac& joined = scene->joined;
  for (int i = 0; i < 6; ++i) { joined.Edit(); hub_mac.Edit(); }
  Settle(scene.get(), "with edits");
  const std::set<std::string> hub_live_before = LiveUnder(&w, "pa");
  Check(hub_live_before.size() > 5, "the Hub has a library to lose");
  // The person deletes the Profile here. What waits to be sent is sent first (a Profile cannot be let go of with commands in the outbox); then the record forgets it and the link goes.
  JoinedRound(&w, &joined, false);
  const std::vector<DesktopReplica::Link> links_before = w.join->LinkedProfiles();
  Check(links_before.size() == 1, "one link");
  joined.snap.nodes.clear();
  joined.linked.clear();
  const ReleaseResult released = ReleaseProfile(joined.record, "pa");
  Check(released.error.empty() && released.changed, "the record lets go of the Profile");
  joined.record = released.record;
  Check(Ok(w.join->UnlinkProfile("Default")), "the link is undone");
  Check(Published::Parse(joined.record).entries.empty(), "the record holds nothing of it");
  // Rounds go on, on both Macs: nothing is trashed, nothing of the Hub Mac changes.
  const PublishSnapshot hub_before = hub_mac.snap;
  for (int i = 0; i < 4; ++i) { JoinedRound(&w, &joined, false); HubRound(&w, &hub_mac, false); }
  Check(LiveUnder(&w, "pa") == hub_live_before, "the Hub still holds all of the Profile");
  Check(w.refused == 0, "nothing was refused");
  Check(hub_mac.snap.nodes.size() == hub_before.nodes.size(), "the Hub Mac still has everything");
  // Add it again: a new starter Profile linked to the Hub's, bound to the Hub's first Space; the library comes back.
  const std::map<std::string, HubNode> hub = w.HubTree();
  std::vector<std::pair<std::string, std::string>> spaces;
  for (const auto& [id, n] : hub) if (n.type == "space" && n.parent == "pa") spaces.push_back({n.pos, id});
  std::sort(spaces.begin(), spaces.end());
  joined.snap.nodes = {Group("pa", "profile", "root", "Starter Profile"), Group(spaces.front().second, "space", "pa", "Space 1")};
  joined.linked = {"pa"};
  const LinkResult seeded = LinkBaseline("", "pa", joined.View(&hub), hub);
  joined.record = seeded.record;
  Check(Ok(w.join->LinkProfile("Default", "pa")), "linked again");
  for (int i = 0; i < 6; ++i) { JoinedRound(&w, &joined, false); HubRound(&w, &hub_mac, false); }
  Settle(scene.get(), "after adding it again");
  Converged(&w, &hub_mac, &joined, "after adding the Profile again");
  Check(LiveUnder(&w, "pa").size() >= hub_live_before.size() - 2, "nothing of the Hub's was lost");
  Check(w.refused == 0, "still nothing refused");
}

// The Hub's Profile is deleted: the joined Mac lets go of its copy and keeps everything in it.
void ProfileDeletedOnHub(uint64_t seed) {
  Options o;
  o.own_library = true;
  g_scenario = "profile deleted on the Hub, seed " + std::to_string(seed);
  g_rng = seed;
  auto scene = std::make_unique<Scene>();
  Begin(o, scene.get());
  Settle(scene.get(), "before");
  World& w = scene->w;
  Mac& hub_mac = scene->hub_mac;
  Mac& joined = scene->joined;
  const PublishSnapshot joined_before = joined.snap;
  // The Hub Mac deletes the Profile: the publisher puts it in the Trash.
  const std::string hub_profile = hub_mac.profile;
  hub_mac.snap.nodes.erase(std::remove_if(hub_mac.snap.nodes.begin(), hub_mac.snap.nodes.end(), [&](const PublishNode& n) { return n.id == hub_profile || IsBelow(joined_before, n.id, hub_profile) || n.id.rfind("pa_", 0) == 0; }), hub_mac.snap.nodes.end());
  HubRound(&w, &hub_mac, false);  // the snapshot speaks for the Profile and no longer has it: it goes to the Trash
  Check(!LiveUnder(&w, "pa").count("pa"), "the Hub's Profile is in the Trash");
  PullAll(&w);
  const std::map<std::string, HubNode> hub = HubNodesOfAnswer(w.join->CallText("tree", "{}"));
  Check(ProfilesGoneFromHub({"pa"}, hub) == std::set<std::string>{"pa"}, "the joined Mac sees that its Profile is gone from the Hub");
  Check(ProfilesGoneFromHub({"pa"}, {}).empty(), "a tree that could not be read says nothing is gone");
  Check(ProfilesGoneFromHub({"pa", "pb"}, hub) == std::set<std::string>{"pa"}, "another live Profile is not gone");
  // Without letting go, a plain round would remove pages here: that is why the joined Mac lets go before it plans.
  const ApplyPlan unsafe = PlanApply(joined.View(&hub), Published::Parse(joined.record), hub, g_apply);
  const bool removes = std::any_of(unsafe.actions.begin(), unsafe.actions.end(), [](const ApplyAction& a) { return a.kind == ApplyAction::Kind::kRemove; });
  Check(removes || unsafe.actions.empty(), "(a plain round on a trashed Profile is what the release prevents)");
  joined.record = ReleaseProfile(joined.record, "pa").record;
  Check(Ok(w.join->UnlinkProfile("Default")), "the link is undone");
  joined.linked.clear();
  for (int i = 0; i < 4; ++i) { JoinedRound(&w, &joined, false); HubRound(&w, &hub_mac, false); }
  Check(joined.snap.nodes.size() == joined_before.nodes.size(), "the joined Mac keeps everything in its Profile (" + std::to_string(joined.snap.nodes.size()) + " of " + std::to_string(joined_before.nodes.size()) + ")");
  Check(w.refused == 0, "nothing refused");
  size_t hub_ops = 0;
  for (int i = 0; i < 2; ++i) hub_ops += JoinedRound(&w, &joined, false).ops;
  Check(hub_ops == 0, "the joined Mac sends nothing for a Profile it no longer syncs");
}

// A send that would trash most of a Profile waits, on either Mac; "keep" brings the pages back from the Hub, "remove" sends the Trash (and the other Mac then holds it too).
// A computer that joins gets a large library a part at a time. Whatever its person does meanwhile, and whatever the browser shows so far, the Hub loses nothing the person did not delete by hand, and the order of everything is as it
// was: what has not arrived is never taken for deleted (publisher.h: only a marker removes). `kills`: the browser is killed in between, with the pages of an earlier moment on disk. `sends`: it even sends after every part, which the
// browser does not do; the order of lists that are only partly there is not kept then, and everything is still there.
void ALibraryThatArrivesInParts(uint64_t seed, bool kills, bool sends) {
  g_scenario = std::string("a library that arrives in parts") + (sends ? ", each followed by a send" : "") + (kills ? ", with kills" : "") + ", seed " + std::to_string(seed);
  g_rng = seed * 0x9e3779b97f4a7c15ull + 0x632be59bd9b4e019ull;
  g_removed_by_person.clear();
  g_removed_from.clear();
  g_rescue_clock = 0;
  g_rescued.clear();
  g_reissued.clear();
  g_empty_folders_removed.clear();
  g_empty_folders_gone.clear();
  g_late.clear();
  auto scene = std::make_unique<Scene>();
  World& w = scene->w;
  Mac &a = scene->hub_mac, &b = scene->joined;
  a.tag = "a"; b.tag = "b";
  a.profile = b.profile = "pa";
  a.noted = b.noted = true;
  a.linked = {"pa"};
  a.snap.nodes = {Group("pa", "profile", "root", "Work")};
  std::vector<std::string> holders;
  for (int s = 0; s < 3; ++s) {
    const std::string space = "pa_s" + std::to_string(s);
    a.snap.nodes.push_back(Group(space, "space", "pa", "Space " + std::to_string(s)));
    holders.push_back(space);
    for (int f = 0; f < 3; ++f) {
      const std::string folder = space + "f" + std::to_string(f);
      a.snap.nodes.push_back(Group(folder, "folder", f == 2 ? space + "f1" : space, "Folder " + std::to_string(f)));
      holders.push_back(folder);
    }
  }
  for (int i = 0; i < 140; ++i) a.snap.nodes.push_back(Pin("pa_p" + std::to_string(i), holders[static_cast<size_t>(i) % holders.size()], "https://example.com/p" + std::to_string(i), "Page " + std::to_string(i)));
  for (int i = 0; i < 8; ++i) a.snap.nodes.push_back(Pin("pa_v" + std::to_string(i), "fav:pa", "https://example.com/v" + std::to_string(i), "Favorite " + std::to_string(i)));
  FirstPublish(&w, &a);
  HubRound(&w, &a, false);
  w.Join();
  const std::map<std::string, HubNode> before = w.HubTree();
  const std::set<std::string> live_before = LiveUnder(&w, "pa");
  Check(live_before.size() == a.snap.nodes.size(), "the library is on the Hub");
  b.linked = {"pa"};
  b.joined = true;
  b.at_once = 5 + Pick(25);
  b.sends_partly = sends;
  b.snap.nodes = {Group("pa", "profile", "root", "Starter Profile"), Group("pa_s0", "space", "pa", "Space 0")};
  const LinkResult seeded = LinkBaseline("", "pa", b.View(&before), before);
  Check(seeded.error.empty(), "the baseline is made");
  b.record = seeded.record;
  Check(Ok(w.join->LinkProfile("Default", "pa")), "the Profile is linked");
  std::set<std::string> deleted, added, moved;  // (`moved`: whose place is not looked at, also a page that was deleted and that a kill brought back)
  // What is on the disk: the Profile's preferences (its pages, the markers, what they say of themselves) and the record are written at different moments, and the preferences never say less than a record that was written after them.
  struct Disk { PublishSnapshot snap; std::map<std::string, PublishSnapshot::Removal> removals; std::map<std::string, ProfileStamp> stamps; std::map<std::string, std::string> held; std::string record; };
  const auto as_now = [&b] { return Disk{b.snap, b.removals, b.stamps, b.held, b.record}; };
  Disk disk = as_now();
  const auto any = [&](const std::string& type) -> PublishNode* {
    std::vector<PublishNode*> of;
    for (PublishNode& n : b.snap.nodes) if (n.type == type) of.push_back(&n);
    return of.empty() ? nullptr : of[Pick(of.size())];
  };
  int parts = 0;
  for (bool arrived = false; !arrived && parts < 200; ++parts) {
    // The person meanwhile: deletes a page, writes one, moves one, gives one a name.
    if (parts && Pick(2) == 0) {
      switch (Pick(4)) {
        case 0:
          if (PublishNode* page = any("pin")) { const std::string id = page->id; deleted.insert(id); moved.insert(id); added.erase(id); b.RememberProfiles(); RemoveFrom(&b, {id}); }
          break;
        case 1:
          if (PublishNode* space = any("space")) { const std::string parent = space->id, id = b.NewId("new"); added.insert(id); b.snap.nodes.push_back(Pin(id, parent, "https://new.example.com/" + id, "New")); }
          break;
        case 2:
          if (PublishNode* page = any("pin"); page && !IsFav(page->parent)) { const std::string id = page->id; PublishNode* to = any(Pick(2) ? "space" : "folder"); if (to) { Find(&b.snap, id)->parent = to->id; moved.insert(id); } }
          break;
        case 3:
          if (PublishNode* page = any("pin")) page->title = "Named here";
          break;
      }
    }
    if (kills && Pick(4) == 0) {
      // Killed: everything on the disk is of an earlier moment, or only the record is.
      if (Pick(2)) {
        for (const PublishNode& n : b.snap.nodes) if (!Find(&disk.snap, n.id) && !live_before.count(n.id)) added.erase(n.id);
        b.snap = disk.snap;
        b.removals = disk.removals;
        b.stamps = disk.stamps;
        b.held = disk.held;
      }
      b.record = disk.record;
    } else if (kills && Pick(3) == 0) {
      disk = as_now();
    }
    const Counts c = JoinedRound(&w, &b, false);
    // At every moment, not only at the end.
    const std::set<std::string> live = LiveUnder(&w, "pa");
    for (const std::string& id : live_before) if (!live.count(id) && !deleted.count(id)) Check(false, "part " + std::to_string(parts) + ": " + id + " is gone from the Hub, and nobody deleted it");
    arrived = c.actions == 0 && c.ops == 0;
    if (!sends && !kills && c.actions > b.at_once) Check(live.size() == live_before.size(), "nothing is sent before all of it is here");
  }
  Check(parts > 4 && parts < 200, "it took several parts: " + std::to_string(parts));
  b.at_once = 0;
  Settle(scene.get(), "the whole library");
  Converged(&w, &a, &b, "the whole library");
  const std::map<std::string, HubNode> after = w.HubTree();
  const std::set<std::string> live = LiveUnder(&w, "pa");
  for (const std::string& id : live_before) if (!deleted.count(id)) Check(live.count(id) && Find(&a.snap, id) && Find(&b.snap, id), id + " is on the Hub and on both computers");
  for (const std::string& id : added) Check(live.count(id) && Find(&a.snap, id), "what the person added is everywhere: " + id);
  if (!kills) for (const std::string& id : deleted) Check(!live.count(id) && !Find(&a.snap, id), "what the person deleted is gone: " + id);
  // The order of what nobody moved.
  std::map<std::string, std::vector<std::pair<std::string, std::string>>> was, is;
  for (const auto& [id, n] : before) if (live.count(id) && live_before.count(id) && !moved.count(id)) was[n.parent].push_back({n.pos, id});
  for (const auto& [id, n] : after) if (live.count(id) && live_before.count(id) && !moved.count(id)) is[n.parent].push_back({n.pos, id});
  if (sends) was.clear();
  for (auto& [parent, list] : was) {
    std::vector<std::pair<std::string, std::string>>& now = is[parent];
    std::sort(list.begin(), list.end());
    std::sort(now.begin(), now.end());
    std::string x, y;
    for (const auto& [pos, id] : list) x += id + " ";
    for (const auto& [pos, id] : now) y += id + " ";
    Check(x == y, "the order under " + parent + " is as it was: " + x + "/ " + y);
  }
  Check(w.refused == 0, "nothing refused");
}

void MassRemoval(uint64_t seed, bool joined_side, bool keep) {
  Options o;
  o.starter = true;
  g_scenario = std::string("mass removal on the ") + (joined_side ? "joined Mac" : "Hub Mac") + (keep ? ", keep" : ", remove") + ", seed " + std::to_string(seed);
  g_rng = seed;
  auto scene = std::make_unique<Scene>();
  Begin(o, scene.get());
  World& w = scene->w;
  Mac& hub_mac = scene->hub_mac;
  Mac& joined = scene->joined;
  Settle(scene.get(), "before");
  const std::string space = joined.snap.nodes[1].id;
  Pages(&joined, space, 60, "j");
  Settle(scene.get(), "with 60 pages");
  Converged(&w, &hub_mac, &joined, "with 60 pages");
  Mac& loser = joined_side ? joined : hub_mac;
  Mac& other = joined_side ? hub_mac : joined;
  const size_t loser_before = loser.snap.nodes.size(), other_before = other.snap.nodes.size();
  // The browser loses 45 pages (a crash that took what the record holds): the send is held.
  int lost = 0;
  loser.snap.nodes.erase(std::remove_if(loser.snap.nodes.begin(), loser.snap.nodes.end(), [&](const PublishNode& n) { return n.type == "pin" && n.id.find("bulk") != std::string::npos && lost++ < 45; }), loser.snap.nodes.end());
  g_apply.hold_mass_removals = true;
  const size_t hub_before = LiveUnder(&w, "pa").size();
  for (int i = 0; i < 3; ++i) { HubRound(&w, &hub_mac, false); JoinedRound(&w, &joined, false); }
  Check(loser.send_held, "the send that would trash 45 pages is held");
  Check(LiveUnder(&w, "pa").size() == hub_before, "and the Hub still holds them");
  Check(other.snap.nodes.size() == other_before, "the other Mac is not touched");
  if (keep) {
    // "Keep them": the record forgets what the browser lost; the Hub keeps it and the next apply makes it again.
    PublishSnapshot view = loser.View(nullptr);
    const ForgetDroppedResult forgotten = ForgetDropped(loser.record, view, {"pa"});
    Check(forgotten.error.empty() && forgotten.forgotten >= 45, "the record forgets the lost pages");
    loser.record = forgotten.record;
    Settle(scene.get(), "after keep");
    Check(!loser.send_held, "nothing is held any more");
    Converged(&w, &hub_mac, &joined, "after keep");
    Check(loser.snap.nodes.size() == loser_before, "the lost pages are back (" + std::to_string(loser.snap.nodes.size()) + " of " + std::to_string(loser_before) + ")");
  } else {
    // "Remove them": the send goes out; the other Mac would remove 45 pages at once, so it holds them in turn until its person confirms.
    loser.send_confirmed = loser.send_asked;
    for (int i = 0; i < 3; ++i) { HubRound(&w, &hub_mac, false); JoinedRound(&w, &joined, false); }
    Check(!loser.send_held, "confirmed: the send goes");
    Check(LiveUnder(&w, "pa").size() < hub_before, "the Hub has them in the Trash");
    Check(other.snap.nodes.size() == other_before, "the other Mac holds its 45 removals too");
    ApplyOptions confirm = g_apply;
    confirm.confirmed_removals = loser.send_confirmed;  // the other Mac is asked about the same pages
    const ApplyOptions saved = g_apply;
    g_apply = confirm;
    Settle(scene.get(), "after remove");
    g_apply = saved;
    Converged(&w, &hub_mac, &joined, "after remove");
    Check(other.snap.nodes.size() == other_before - 45, "the other Mac removed the 45 once its person confirmed");
  }
  Check(w.refused == 0, "nothing refused");
}

// ---- Theme sync between the two computers ----
// One computer's theme folders and the host's part of theme sync, as the design has the browser do it (docs: the plan is theme_sync.h's, the files are this model's).
struct ThemeBox {
  std::string tag;
  std::map<std::string, ThemeContent> folders;
  std::set<std::string> linked;
  ThemeBase base;
  std::set<std::string> backups;            // payloads sync kept before it changed or removed them
  std::set<std::string> seen, person_dropped;  // payloads ever in a folder here; those the person themselves replaced or removed
  std::map<std::string, std::string> reason;   // the last pass's, by theme
  bool on = true;
  std::set<std::string> confirm_mass_delete;  // the person said yes to these, for the next pass
  bool folder_changed = false;              // the themes folder is another one than the base was made with
  std::function<void()> meanwhile;          // what the person does between the plan and the writes
};

struct ThemeCounts { size_t send = 0, download = 0, take = 0, tombstone = 0, remove = 0, different = 0, left = 0, unfinished = 0, parts = 0, held = 0, changed = 0, replaced = 0; } g_themes;

using Facade = std::function<std::string(const std::string&, const std::string&)>;

// One pass. `faults`: some commands are not made and some writes fail; a step that was not done leaves the base as it was.
size_t ThemePass(World* w, ThemeBox* box, const Facade& call, bool faults) {
  const Crypto crypto(w->provider.table());
  ThemeSyncInput input;
  input.themes = ThemesDir::kReady;
  Check(ReadThemeRecords(w->provider.table(), call("themeRecords", "{}"), &input), box->tag + ": the theme records are read");
  input.confirm_mass_delete = std::exchange(box->confirm_mass_delete, {});
  for (const auto& [id, content] : box->folders) input.folders[id] = ThemeFolder{box->linked.count(id) > 0, true, content};
  input.base = box->base;
  input.themes_folder_changed = std::exchange(box->folder_changed, false);
  if (input.themes_folder_changed) {  // the host forgets the base before it does anything
    box->base.clear();
    ++g_themes.replaced;
  }
  size_t acted = 0;
  box->reason.clear();
  const std::vector<ThemeStep> steps = PlanThemeSync(w->provider.table(), input);
  const std::set<std::string> linked = box->linked;  // as the plan was told
  const std::map<std::string, ThemeContent> planned = box->folders;
  for (const ThemeStep& step : steps) {
    // The plan against the folders it was given, whatever happens to them afterwards.
    const auto was = planned.find(step.id);
    if (step.action == ThemeStep::Action::kDownload) Check(was == planned.end(), box->tag + ": a download is never over a folder: " + step.id);
    if (step.action == ThemeStep::Action::kTake) {
      Check(was != planned.end() && ThemeHash(crypto, was->second) == step.expected && !(was->second == step.content), box->tag + ": a take replaces what the plan saw: " + step.id);
    }
    if (step.action == ThemeStep::Action::kRemove) Check(was != planned.end() && ThemeHash(crypto, was->second) == step.expected, box->tag + ": only what is there is removed: " + step.id);
    if (input.themes_folder_changed) Check(step.action != ThemeStep::Action::kTombstone && step.action != ThemeStep::Action::kRemove, box->tag + ": another folder deletes nothing: " + step.id);
  }
  if (faults && box->meanwhile && Pick(3) == 0) box->meanwhile();
  for (const ThemeStep& step : steps) {
    box->reason[step.id] = step.reason;
    const bool there = box->folders.count(step.id) > 0;
    // The host looks again before it writes, and stops if the folder is not what the plan was made from.
    const bool as_planned = !there ? step.expected.empty() : box->linked.count(step.id) == 0 && ThemeHash(crypto, box->folders[step.id]) == step.expected;
    if (linked.count(step.id)) Check(step.action == ThemeStep::Action::kNone, box->tag + ": a linked theme is left alone: " + step.id);
    g_themes.held += step.reason == "MASS_DELETE_HELD";
    g_themes.different += step.reason == "DIFFERENT_THEME";
    g_themes.left += step.reason == "DELETED_ELSEWHERE";
    if (step.action == ThemeStep::Action::kNone) {
      FinishThemeStep(step, &box->base);
      continue;
    }
    ++acted;
    if (faults && Pick(12) == 0) { ++g_themes.unfinished; continue; }
    const bool writes = step.action == ThemeStep::Action::kDownload || step.action == ThemeStep::Action::kTake || step.action == ThemeStep::Action::kRemove;
    if (writes && !as_planned) { ++g_themes.changed; continue; }
    switch (step.action) {
      case ThemeStep::Action::kSend:
      case ThemeStep::Action::kTombstone: {
        const Json answer = ParseJson(call("command", step.command));
        Check(Ok(answer), box->tag + ": a theme command is taken: " + CanonicalJson(answer));
        ThemeSyncInput after;
        ReadThemeRecords(w->provider.table(), call("themeRecords", "{}"), &after);
        std::map<std::string, ThemeRecord>& now = after.records;
        const bool send = step.action == ThemeStep::Action::kSend;
        const ThemeRecord::Kind want = send ? ThemeRecord::Kind::kLive : ThemeRecord::Kind::kDeleted;
        const bool shows = now.count(step.id) && now.at(step.id).kind == want && now.at(step.id).hash == step.hash;
        Check(shows, box->tag + ": the records show the command: " + step.id);
        if (send) { ++g_themes.send; if (now.count(step.id) && now.at(step.id).parts.size() > 1) ++g_themes.parts; } else ++g_themes.tombstone;
        if (Ok(answer)) FinishThemeStep(step, &box->base);
        break;
      }
      case ThemeStep::Action::kDownload:
        // Over a folder there is no copy kept: the plan may only ask for it where there was none.
        box->folders[step.id] = step.content;
        box->seen.insert(ThemePayload(step.content));
        ++g_themes.download;
        FinishThemeStep(step, &box->base);
        break;
      case ThemeStep::Action::kTake:
        box->backups.insert(ThemePayload(box->folders[step.id]));
        box->folders[step.id] = step.content;
        box->seen.insert(ThemePayload(step.content));
        ++g_themes.take;
        FinishThemeStep(step, &box->base);
        break;
      case ThemeStep::Action::kRemove:
        box->backups.insert(ThemePayload(box->folders[step.id]));
        box->folders.erase(step.id);
        ++g_themes.remove;
        FinishThemeStep(step, &box->base);
        break;
      case ThemeStep::Action::kNone:
        break;
    }
  }
  return acted;
}

ThemeContent ThemeVersion(int n) {
  ThemeContent content;
  content.toml = "name = \"v" + std::to_string(n) + "\"\nrules = \"prism\"\n";
  if (Pick(5) == 0) for (int i = 0; i < 100; ++i) *content.toml += "# " + std::to_string(i) + " " + std::string(50, '~') + "\n";  // several parts
  if (Pick(4) == 0) content.colors = "background = \"#101010\"\nforeground = \"#f0f0f0\"\n# v" + std::to_string(n) + "\n";
  content.light = Pick(8) == 0;
  return content;
}

void ThemeEdit(ThemeBox* box, int* version) {
  const std::string id = "t" + std::to_string(Pick(6));
  auto drop = [box](const std::string& name) {
    if (!box->folders.count(name)) return;
    box->person_dropped.insert(ThemePayload(box->folders[name]));
    box->folders.erase(name);
    box->linked.erase(name);
  };
  auto write = [box, &drop](const std::string& name, ThemeContent content) {
    const bool linked = box->linked.count(name) > 0;
    drop(name);
    box->seen.insert(ThemePayload(content));
    box->folders[name] = std::move(content);
    if (linked) box->linked.insert(name);
  };
  switch (Pick(10)) {
    case 0: case 1: case 2: case 3:
      write(id, ThemeVersion(++*version));
      break;
    case 4: case 5:
      drop(id);
      break;
    case 6: {  // rename: a deletion and a new theme
      const std::string to = "t" + std::to_string(Pick(6));
      if (!box->folders.count(id) || box->folders.count(to)) break;
      ThemeContent content = box->folders[id];
      drop(id);
      box->seen.insert(ThemePayload(content));
      box->folders[to] = std::move(content);
      break;
    }
    case 7: {  // saved half way: it does not parse
      ThemeContent content;
      content.toml = "name = \nv" + std::to_string(++*version);
      write(id, std::move(content));
      break;
    }
    case 8:
      if (box->folders.count(id)) { if (!box->linked.erase(id)) box->linked.insert(id); }
      break;
    default:
      if (!box->on) { box->on = true; HoldThemeDeletions(&box->base); }
      else if (Pick(3) == 0) box->on = false;
      else if (Pick(8) == 0) box->base.clear();  // the base file is lost, or the computer was paired again
      else if (Pick(3) == 0) {                   // the themes folder is emptied at once
        while (!box->folders.empty()) drop(std::string(box->folders.begin()->first));  // a copy: drop erases the key
      } else if (Pick(4) == 0) {                 // another themes folder takes its place, with some of what was there
        if (!box->folders.empty()) drop(std::string(box->folders.begin()->first));
        box->folder_changed = true;
      }
      break;
  }
}

void Themes(uint64_t seed) {
  g_scenario = "themes " + std::to_string(seed);
  g_rng = seed;
  World w;
  Check(w.Command(PhoneCommand({CreateOp("pa", "profile", "root", "i", Meta("Work"))})), "a Profile");
  w.Join();
  Check(Ok(w.join->LinkProfile("Default", "pa")), "it is linked");
  ThemeBox hub, joined;
  hub.tag = "hub computer";
  joined.tag = "joined computer";
  int version = 0;
  hub.meanwhile = [&hub, &version] { ThemeEdit(&hub, &version); };
  joined.meanwhile = [&joined, &version] { ThemeEdit(&joined, &version); };
  const Facade hub_call = [&w](const std::string& a, const std::string& b) { return w.hub->CallText(a, b); };
  const Facade join_call = [&w](const std::string& a, const std::string& b) { return w.join->CallText(a, b); };
  auto hub_round = [&](bool faults) { return hub.on ? ThemePass(&w, &hub, hub_call, faults) : 0; };
  // The joined computer queues only after a pull that reached the Hub, and sends at once.
  auto join_round = [&](bool faults) -> size_t {
    if (!joined.on || !PullAll(&w)) return 0;
    const size_t acted = ThemePass(&w, &joined, join_call, faults);
    w.join->Sync();
    return acted;
  };
  for (int round = 0; round < 90 && !g_failures; ++round) {
    switch (Pick(12)) {
      case 0: case 1: case 2: ThemeEdit(&hub, &version); break;
      case 3: case 4: case 5: ThemeEdit(&joined, &version); break;
      case 6: case 7: hub_round(true); break;
      case 8: case 9: join_round(true); break;
      case 10: w.up = !w.up || Pick(3) != 0; w.fail_every = Pick(4) == 0 ? 3 + static_cast<int>(Pick(5)) : 0; break;
      default: if (Pick(2)) w.Restart(); else w.StartHub(); break;
    }
  }
  // At rest: the Hub answers, both are on, nothing is linked or half written.
  w.up = true;
  w.fail_every = 0;
  for (ThemeBox* box : {&hub, &joined}) {
    if (!box->on) { box->on = true; HoldThemeDeletions(&box->base); }
    box->linked.clear();
    for (auto& [id, content] : box->folders) {
      if (ThemeContentProblem(content).empty()) continue;
      box->person_dropped.insert(ThemePayload(content));
      content = ThemeVersion(++version);
      box->seen.insert(ThemePayload(content));
    }
  }
  for (int i = 0; i < 8; ++i) {
    // Asked about deleting everything, the person says yes.
    for (ThemeBox* box : {&hub, &joined}) {
      for (const auto& [id, reason] : box->reason) if (reason == "MASS_DELETE_HELD") box->confirm_mass_delete.insert(id);
    }
    join_round(false);
    hub_round(false);
  }
  w.Restart();
  w.StartHub();
  const int64_t head = w.Call("devices").Get("head")->as_int();
  const size_t acted = join_round(false) + hub_round(false);
  join_round(false);
  Check(acted == 0, "at rest a restart makes neither computer do anything");
  Check(w.Call("devices").Get("head")->as_int() == head && w.join->Status().Get("pending")->as_int() == 0, "at rest nothing is sent");

  std::map<std::string, ThemeRecord> records;
  ThemeSyncInput at_rest;
  Check(ReadThemeRecords(w.provider.table(), w.hub->CallText("themeRecords", "{}"), &at_rest), "the Hub's records");
  records = at_rest.records;
  std::set<std::string> ids;
  for (const ThemeBox* box : {&hub, &joined}) for (const auto& [id, content] : box->folders) ids.insert(id);
  for (const auto& [id, record] : records) ids.insert(id);
  const Crypto crypto(w.provider.table());
  for (const std::string& id : ids) {
    const bool live = records.count(id) && records[id].kind == ThemeRecord::Kind::kLive;
    const bool on_hub = hub.folders.count(id) > 0, on_join = joined.folders.count(id) > 0;
    if (live) {
      Check(on_hub && on_join, "a live theme is on both computers: " + id);
      for (ThemeBox* box : {&hub, &joined}) {
        if (!box->folders.count(id) || ThemeHash(crypto, box->folders[id]) == records[id].hash) continue;
        // The only way to stay different: the same name made separately, with nothing in common to tell which is newer.
        Check(box->reason[id] == "DIFFERENT_THEME" && !box->base.count(id), box->tag + " differs from the record: " + id + " (" + box->reason[id] + ")");
      }
    } else {
      Check(records.count(id) && records[id].kind == ThemeRecord::Kind::kDeleted, "a folder left over has a deletion on record: " + id);
      for (ThemeBox* box : {&hub, &joined}) {
        if (box->folders.count(id)) Check(box->reason[id] == "DELETED_ELSEWHERE", box->tag + " keeps a deleted theme only when sync may not remove it: " + id + " (" + box->reason[id] + ")");
      }
    }
  }
  for (ThemeBox* box : {&hub, &joined}) {
    std::set<std::string> still = box->backups;
    still.insert(box->person_dropped.begin(), box->person_dropped.end());
    for (const auto& [id, content] : box->folders) still.insert(ThemePayload(content));
    for (const std::string& payload : box->seen) Check(still.count(payload) > 0, box->tag + ": a version is gone without a copy: " + payload.substr(0, 60));
  }
}

}  // namespace

// ---- Open tabs on two computers (SPEC 6.10, docs/desktop-open-tabs-handoff.md): the Hub Mac and a joined Mac each share their open tabs, and each sees the other's ----

PublishNode OpenTabOf(const std::string& id, const std::string& space, const std::string& url, const std::string& title) {
  PublishNode n;
  n.id = id; n.type = "tab"; n.parent = "today:" + space; n.url = url; n.title = title;
  return n;
}
// What the other computer's rows are, as a tree answer tells them: the tabs another device holds, as "<holder>/<id>=<url>".
std::set<std::string> RowsOfOthers(const std::string& tree_answer, const std::string& self) {
  std::set<std::string> out;
  for (const auto& [id, n] : HubNodesOfAnswer(tree_answer)) {
    if (n.type != "tab" || n.held_device.empty() || n.held_device == self) continue;
    out.insert(n.held_device + "/" + id + "=" + S(ParseJson(n.content), "url"));
  }
  return out;
}
std::string LabelIn(const std::string& tree_answer, const std::string& device) {
  const Json tree = ParseJson(tree_answer);
  const Json* state = tree.Get("state");
  const Json* collections = state ? state->Get("collections") : nullptr;
  const Json* labels = collections ? collections->Get("devices") : nullptr;
  const Json* row = labels ? labels->Get(device) : nullptr;
  const Json* value = row ? row->Get("value") : nullptr;
  return value ? S(*value, "name") : std::string();
}
Json OneOpCommand(Json op) {
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  actor.Set("name", "browser");
  Json ops = Json::MakeArray();
  ops.Push(std::move(op));
  Json command = Json::MakeObject();
  command.Set("actor", actor);
  command.Set("ops", std::move(ops));
  Json args = Json::MakeObject();
  args.Set("command", std::move(command));
  return args;
}

void OpenTabsOnTwoComputers() {
  Options o;  // a joined Mac that has the same library as the Hub's
  g_scenario = "open tabs on two computers";
  g_rng = 0x2545f4914f6cdd1dull;
  auto scene = std::make_unique<Scene>();
  Begin(o, scene.get());
  Settle(scene.get(), "before");
  World& w = scene->w;
  Mac& hub_mac = scene->hub_mac;
  Mac& joined = scene->joined;
  const std::string host_id = S(w.Call("status"), "device"), joined_id = ReplicaDevice(&w);
  Check(!host_id.empty() && !joined_id.empty() && host_id != joined_id, "two devices");
  auto share = [](Mac* m, const std::string& name, const std::string& platform) {
    m->snap.open_tabs = true;
    m->snap.device_name = name;
    m->snap.device_platform = platform;
  };
  share(&hub_mac, "Hub computer", "macos");
  share(&joined, "Joined computer", "windows");
  hub_mac.snap.nodes.push_back(OpenTabOf("tab_h1", "pa_s1", "https://example.com/h1", "H one"));
  joined.snap.nodes.push_back(OpenTabOf("tab_j1", "pa_s1", "https://example.com/j1", "J one"));
  joined.snap.nodes.push_back(OpenTabOf("tab_j2", "pa_s2", "https://example.com/j2", "J two"));
  Settle(scene.get(), "both computers share a tab");
  Check(w.refused == 0, "nothing was refused: " + std::to_string(w.refused));
  // Each sees the other's rows, the host through its own Hub and the joined computer through its replica (the read the sidebar view makes).
  const std::string host_tree = w.hub->CallText("tree", "{}"), joined_tree = w.join->CallText("tree", "{}");
  Check(RowsOfOthers(host_tree, host_id) == std::set<std::string>({joined_id + "/tab_j1=https://example.com/j1", joined_id + "/tab_j2=https://example.com/j2"}), "the Hub Mac sees the joined computer's two tabs");
  Check(RowsOfOthers(joined_tree, joined_id) == std::set<std::string>({host_id + "/tab_h1=https://example.com/h1"}), "the joined computer sees the Hub Mac's tab");
  Check(LabelIn(host_tree, joined_id) == "Joined computer" && LabelIn(joined_tree, host_id) == "Hub computer", "and each is called by its name");
  // Rows are held by their own computer, in the Space they are in.
  const std::map<std::string, HubNode> hub = w.HubTree();
  Check(hub.at("tab_j2").parent == "today:pa_s2" && hub.at("tab_j1").held_device == joined_id && hub.at("tab_h1").held_device == host_id, "each row is held by the computer that has it open");

  // What the joined computer may not do: write the Hub Mac's row or label, forget its tabs, or move a tab it does not hold.
  const size_t refused_before = w.refused;
  auto op_of = [](std::initializer_list<std::pair<const char*, std::string>> fields) {
    Json op = Json::MakeObject();
    for (const auto& [k, v] : fields) op.Set(k, v);
    return op;
  };
  for (const Json& op : {op_of({{"op", "tab.close"}, {"id", "tab_h1"}}), op_of({{"op", "tab.forget"}, {"device", host_id}}), op_of({{"op", "node.trash"}, {"id", "tab_h1"}}),
                         op_of({{"op", "node.move"}, {"id", "tab_h1"}, {"parent", "today:pa_s2"}, {"pos", "m"}}), op_of({{"op", "node.setContent"}, {"id", "tab_h1"}})}) {
    const Json answer = ParseJson(w.join->CallText("command", CanonicalJson(OneOpCommand(op))));
    Check(!Ok(answer) && S(answer, "error") == "UNSAFE_OP", "the joined computer may not " + S(op, "op") + " a row the Hub Mac holds: " + CanonicalJson(answer));
  }
  {
    Json put = op_of({{"op", "collection.put"}, {"collection", "devices"}, {"key", host_id}});
    put.Set("value", ParseJson("{\"name\":\"Mine now\"}"));
    const Json answer = ParseJson(w.join->CallText("command", CanonicalJson(OneOpCommand(put))));
    Check(!Ok(answer) && S(answer, "error") == "UNSAFE_OP", "nor the Hub Mac's label: " + CanonicalJson(answer));
    Json mixed = op_of({{"op", "collection.put"}, {"collection", "settings"}, {"key", "x"}});
    const Json other = ParseJson(w.join->CallText("command", CanonicalJson(OneOpCommand(mixed))));
    Check(!Ok(other), "and no other collection than its theme records");
    // a `hold` on anything but a tab under a Today
    Json held = op_of({{"op", "node.create"}, {"id", "pin_x"}, {"type", "pin"}, {"parent", "pa_s1"}, {"pos", "m"}});
    held.Set("hold", true);
    held.Set("content", ParseJson("{\"url\":\"https://example.com/x\",\"title\":\"x\"}"));
    const Json answer_held = ParseJson(w.join->CallText("command", CanonicalJson(OneOpCommand(held))));
    Check(!Ok(answer_held) && S(answer_held, "error") == "UNSAFE_OP", "nor a hold on a pin: " + CanonicalJson(answer_held));
  }
  Check(w.HubTree().at("tab_h1").held_device == host_id && LabelIn(w.hub->CallText("tree", "{}"), host_id) == "Hub computer", "nothing of the Hub Mac's changed");
  Check(w.refused == refused_before, "(the guard refused them before they were queued)");

  // The joined computer navigates, reorders into the other Space, closes one: the Hub Mac follows each.
  PublishNode* j1 = Find(&joined.snap, "tab_j1");
  j1->url = "https://example.com/j1/next";
  PublishNode* j2 = Find(&joined.snap, "tab_j2");
  j2->parent = "today:pa_s1";
  Settle(scene.get(), "the joined computer navigates and moves a tab");
  std::set<std::string> rows = RowsOfOthers(w.hub->CallText("tree", "{}"), host_id);
  Check(rows == std::set<std::string>({joined_id + "/tab_j1=https://example.com/j1/next", joined_id + "/tab_j2=https://example.com/j2"}) && w.HubTree().at("tab_j2").parent == "today:pa_s1", "a navigation is one row's text, and a move is the row's new Space");
  joined.snap.nodes.erase(std::remove_if(joined.snap.nodes.begin(), joined.snap.nodes.end(), [](const PublishNode& n) { return n.id == "tab_j2"; }), joined.snap.nodes.end());
  Settle(scene.get(), "the joined computer closes a tab");
  rows = RowsOfOthers(w.hub->CallText("tree", "{}"), host_id);
  Check(rows == std::set<std::string>({joined_id + "/tab_j1=https://example.com/j1/next"}) && !w.HubTree().count("tab_j2"), "a closed tab leaves the Hub Mac's list (tab.close)");

  // The Hub Mac closes its tab: the joined computer's list loses it.
  hub_mac.snap.nodes.erase(std::remove_if(hub_mac.snap.nodes.begin(), hub_mac.snap.nodes.end(), [](const PublishNode& n) { return n.id == "tab_h1"; }), hub_mac.snap.nodes.end());
  Settle(scene.get(), "the Hub Mac closes its tab");
  Check(RowsOfOthers(w.join->CallText("tree", "{}"), joined_id).empty(), "and the Hub Mac's closed tab leaves the joined computer's list");
  hub_mac.snap.nodes.push_back(OpenTabOf("tab_h1", "pa_s1", "https://example.com/h1", "H one"));
  Settle(scene.get(), "the Hub Mac opens it again");

  // Turning sharing off on the joined computer takes its rows and its label off the Hub (tab.forget and the label's deletion), and nothing else.
  joined.snap.open_tabs = false;
  Settle(scene.get(), "the joined computer stops sharing");
  Check(RowsOfOthers(w.hub->CallText("tree", "{}"), host_id).empty() && LabelIn(w.hub->CallText("tree", "{}"), joined_id).empty(), "the joined computer's rows and its name are gone from the Hub Mac");
  Check(RowsOfOthers(w.join->CallText("tree", "{}"), joined_id) == std::set<std::string>({host_id + "/tab_h1=https://example.com/h1"}) && w.refused == refused_before, "the Hub Mac's tab is still listed, and nothing was refused");
  // Nothing more is sent while it is off.
  const Counts quiet = JoinedRound(&w, &joined, false);
  Check(quiet.ops == 0 && quiet.actions == 0, "and nothing is sent while sharing is off: " + std::to_string(quiet.ops));
  // On again: the tab and the name come back, under the same ids.
  joined.snap.open_tabs = true;
  Settle(scene.get(), "the joined computer shares again");
  Check(RowsOfOthers(w.hub->CallText("tree", "{}"), host_id) == std::set<std::string>({joined_id + "/tab_j1=https://example.com/j1/next"}) && LabelIn(w.hub->CallText("tree", "{}"), joined_id) == "Joined computer", "sharing again lists it again");
  // The Hub Mac turns sharing off: its rows go, the joined computer's stay.
  hub_mac.snap.open_tabs = false;
  Settle(scene.get(), "the Hub Mac stops sharing");
  Check(RowsOfOthers(w.join->CallText("tree", "{}"), joined_id).empty() && RowsOfOthers(w.hub->CallText("tree", "{}"), host_id).size() == 1, "the Hub Mac's rows are gone from the joined computer's list, and the joined computer's stay");

  // A joined computer with no linked Profile can still take its own rows off: such a command names no Profile and no one else's row.
  joined.snap.open_tabs = true;
  Settle(scene.get(), "shared again");
  Check(!RowsOfOthers(w.hub->CallText("tree", "{}"), host_id).empty(), "its row is there");
  Check(Ok(w.join->UnlinkProfile("Default")), "the Profile is unlinked");
  const Json forget = ForgetDeviceCommand(joined_id, 0);
  Json args = Json::MakeObject();
  args.Set("command", forget);
  const Json forgot = ParseJson(w.join->CallText("command", CanonicalJson(args)));
  Check(Ok(forgot), "a joined computer with no linked Profile forgets its own rows: " + CanonicalJson(forgot));
  Check(Ok(ParseJson(w.join->CallText("sync", "{}"))) && RowsOfOthers(w.hub->CallText("tree", "{}"), host_id).empty(), "and they are gone from the Hub Mac");
  Json other_forget = Json::MakeObject();
  other_forget.Set("command", ForgetDeviceCommand(host_id, 0));
  Check(!Ok(ParseJson(w.join->CallText("command", CanonicalJson(other_forget)))), "but never the Hub Mac's");
}

// ---- Open tabs on both computers (SPEC 6.10; the sidebar's "On your other computers") ----
// One computer hosts the Hub and one joined it. Each holds tabs of its own; each must see the other's and never its own, only for a device that is an active member, and a revocation
// must hide the revoked one's tabs with no tab activity at all.
Json HeldTabCommand(const std::string& id, const std::string& space, const std::string& url, const std::string& title, int64_t at) {
  Json op = Json::MakeObject();
  op.Set("op", "node.create"); op.Set("id", id); op.Set("type", "tab"); op.Set("parent", "today:" + space); op.Set("pos", "a"); op.Set("content", Content(url, title)); op.Set("hold", true);
  Json command = PhoneCommand({op});
  command.Set("at", at);
  return command;
}
Json DeviceLabelCommand(const std::string& device, const std::string& name, const std::string& platform) {
  Json value = Json::MakeObject();
  value.Set("name", name); value.Set("platform", platform);
  Json op = Json::MakeObject();
  op.Set("op", "collection.put"); op.Set("collection", "devices"); op.Set("key", device); op.Set("value", value);
  return PhoneCommand({op});
}
bool JoinedCommand(DesktopReplica* join, Json command) {
  Json args = Json::MakeObject();
  args.Set("command", std::move(command));
  const std::string answer = join->CallText("command", CanonicalJson(args));
  return answer.find("\"ok\":true") != std::string::npos;
}
// Another computer joins the Hub (World::Join for a replica of its own).
void JoinMore(World* w, DesktopReplica* other, const std::string& name) {
  Check(Ok(other->Open()), name + " opens");
  Json route = Json::MakeObject();
  route.Set("k", "ip"); route.Set("host", "127.0.0.1"); route.Set("port", 4242);
  Json routes = Json::MakeArray();
  routes.Push(route);
  Json args = Json::MakeObject();
  args.Set("routes", routes);
  const Json code = w->Call("pairingCode", args);
  Check(Ok(code), "a pairing code for " + name);
  Check(S(other->PairStart(S(code, "url"), name), "state") == "pending", name + " waits");
  Json approve = Json::MakeObject();
  approve.Set("pairingId", S(w->prompt, "pairingId"));
  Check(Ok(w->Call("approve", approve)), "the Hub Mac approves " + name);
  Check(S(other->PairPoll(), "state") == "approved", name + " is a member");
  Json synced;
  for (int i = 0; i < 20; ++i) { synced = other->Sync(); if (Ok(synced)) break; }
  Check(Ok(synced), name + " first pull: " + CanonicalJson(synced));
}
// What one computer's sidebar would show: the tabs of the other devices that are active members, as (Space, device, url), from the computer's own local answers.
struct Seen {
  std::vector<std::string> rows;  // "<space>|<device>|<url>"
  std::set<std::string> members;
  bool known = false;
  std::string label;  // the label of the first device shown
};
Seen SeenBy(const std::string& tree, const std::string& status) {
  Seen seen;
  std::string self;
  const std::optional<std::set<std::string>> members = OtherWritersOfStatus(status, &self);
  seen.known = members.has_value();
  if (members) seen.members = *members;
  for (const OtherSpaceTabs& space : OtherTabsOfAnswer(tree, self)) {
    for (const OtherDevice& device : space.devices) {
      if (!members || !members->count(device.device)) continue;
      if (seen.label.empty()) seen.label = device.name;
      for (const OtherTab& tab : device.tabs) seen.rows.push_back(space.space + "|" + device.device + "|" + tab.url);
    }
  }
  std::sort(seen.rows.begin(), seen.rows.end());
  return seen;
}
size_t HeldRowsInTree(const std::string& tree, const std::string& self_not) {
  size_t rows = 0;
  for (const OtherSpaceTabs& space : OtherTabsOfAnswer(tree, self_not)) for (const OtherDevice& device : space.devices) rows += device.tabs.size();
  return rows;
}

void OpenTabsOnBothComputers() {
  g_scenario = "open tabs on both computers";
  World w;
  Check(w.Command(PhoneCommand({CreateOp("pa", "profile", "root", "i", Meta("Work"))})), "a Profile");
  Check(w.Command(PhoneCommand({CreateOp("pa_home", "space", "pa", "i", Meta("Home")), CreateOp("pa_work", "space", "pa", "j", Meta("Reading"))})), "two Spaces");
  w.Join();
  Check(Ok(w.join->LinkProfile("Default", "pa")), "the Profile is linked on the joined computer");
  const std::string host_id = S(w.Call("status"), "device");
  const std::string joined_id = S(ParseJson(w.join->CallText("status", "{}")), "device");
  Check(!host_id.empty() && !joined_id.empty() && host_id != joined_id, "two computers");

  // The joined computer's status carries the member list of its verified chain, as the host's does: the founder, the Recovery Kit's key and the two members.
  {
    const Json status = ParseJson(w.join->CallText("status", "{}"));
    const Json* members = status.Get("members");
    size_t founders = 0, recovery = 0, ordinary = 0;
    if (members && members->is_array()) for (const Json& m : members->items()) { founders += S(m, "role") == "founder"; recovery += S(m, "role") == "recovery"; ordinary += S(m, "role") == "member"; }
    Check(members && members->is_array() && members->items().size() == 3 && founders == 1 && recovery == 1 && ordinary == 1, "the joined computer's status lists the founder, the Kit's key and itself: " + CanonicalJson(status));
    const Json host_status = w.Call("status");
    const Json* host_members = host_status.Get("members");
    Check(host_members && host_members->is_array() && host_members->items().size() == 3, "the host lists the same three");
  }

  // Each holds a tab of its own in Home, and the joined computer another in Reading. The host also gives its label.
  Check(w.Command(HeldTabCommand("tab_host", "pa_home", "https://host-page.example.com/", "Host page", 1'800'000'000'100)), "the host holds a tab");
  Check(w.Command(DeviceLabelCommand(host_id, "Studio", "macos")), "the host writes its label");
  Check(JoinedCommand(w.join.get(), HeldTabCommand("tab_join", "pa_home", "https://joined-page.example.com/", "Joined page", 1'800'000'000'200)), "the joined computer holds a tab in Home");
  Check(JoinedCommand(w.join.get(), HeldTabCommand("tab_read", "pa_work", "https://joined-reading.example.com/", "Reading page", 1'800'000'000'300)), "and another in Reading");
  for (int i = 0; i < 3; ++i) {
    w.Call("sync");
    w.join->Sync();
  }

  const auto host_sees = [&] { return SeenBy(w.hub->CallText("tree", "{}"), w.hub->CallText("status", "{}")); };
  const auto joined_sees = [&] { return SeenBy(w.join->CallText("tree", "{}"), w.join->CallText("status", "{}")); };
  Seen on_host = host_sees(), on_joined = joined_sees();
  Check(on_host.known && on_host.members == std::set<std::string>({joined_id}), "the host counts the joined computer, and not itself nor the Recovery Kit's key");
  Check(on_joined.known && on_joined.members == std::set<std::string>({host_id}), "the joined computer counts the host (the founder), and not itself nor the Kit's key");
  Check(on_host.rows == std::vector<std::string>({"pa_home|" + joined_id + "|https://joined-page.example.com/", "pa_work|" + joined_id + "|https://joined-reading.example.com/"}),
        "the host sees the joined computer's two rows, and never its own");
  Check(on_joined.rows == std::vector<std::string>({"pa_home|" + host_id + "|https://host-page.example.com/"}), "the joined computer sees the host's row, and never its own");
  Check(on_joined.label == "Studio", "with the label the host wrote");

  // A tab the host closes goes from the joined computer's list at its next pull (a joined computer's guard does not yet let it close a tab of its own: that is a later task).
  Json close = Json::MakeObject();
  close.Set("op", "tab.close"); close.Set("id", "tab_host");
  Check(w.Command(PhoneCommand({close})), "the host closes its tab");
  for (int i = 0; i < 3; ++i) { w.Call("sync"); w.join->Sync(); }
  Check(joined_sees().rows.empty() && host_sees().rows.size() == 2, "the joined computer's list follows; the host's own list is unchanged");

  // Revocation: the host removes the joined computer. Its tab is still in the tree (nobody closed it), and the host no longer lists it.
  const size_t held_before = HeldRowsInTree(w.hub->CallText("tree", "{}"), host_id);
  Json revoke = Json::MakeObject();
  revoke.Set("device", joined_id);
  const Json revoked = w.Call("revoke", revoke);
  Check(Ok(revoked), "the host revokes the joined computer: " + CanonicalJson(revoked));
  const Seen after = host_sees();
  Check(held_before == 2 && HeldRowsInTree(w.hub->CallText("tree", "{}"), host_id) == 2, "the revoked computer's two tabs are still in the tree: no tab activity happened");
  Check(after.known && after.members.empty() && after.rows.empty(), "yet the host lists nothing of it: the membership alone hid it");
}

// A third computer: the joined one sees another member's revocation by its own pull, with no tab activity.
void RevokedMemberSeenByAnotherMember() {
  g_scenario = "a revoked member seen by another";
  World w;
  Check(w.Command(PhoneCommand({CreateOp("pa", "profile", "root", "i", Meta("Work"))})), "a Profile");
  Check(w.Command(PhoneCommand({CreateOp("pa_home", "space", "pa", "i", Meta("Home"))})), "a Space");
  w.Join();
  Check(Ok(w.join->LinkProfile("Default", "pa")), "linked");
  MemoryStore store_b;
  DesktopReplica::Config config_b = w.join_config;
  config_b.store = store_b.table();
  DesktopReplica second(config_b);
  JoinMore(&w, &second, "Second computer");
  Check(Ok(second.LinkProfile("Default", "pa")), "the second computer links the Profile too");
  const std::string second_id = S(ParseJson(second.CallText("status", "{}")), "device");
  const std::string joined_id = S(ParseJson(w.join->CallText("status", "{}")), "device");
  Check(JoinedCommand(&second, HeldTabCommand("tab_second", "pa_home", "https://second-page.example.com/", "Second page", 1'800'000'000'400)), "the second computer holds a tab");
  for (int i = 0; i < 3; ++i) { second.Sync(); w.Call("sync"); w.join->Sync(); }
  Seen seen = SeenBy(w.join->CallText("tree", "{}"), w.join->CallText("status", "{}"));
  Check(seen.members.count(second_id) == 1 && seen.rows.size() == 1, "the first joined computer sees the second one's tab");
  Json revoke = Json::MakeObject();
  revoke.Set("device", second_id);
  Check(Ok(w.Call("revoke", revoke)), "the host revokes the second computer");
  for (int i = 0; i < 3; ++i) w.join->Sync();
  seen = SeenBy(w.join->CallText("tree", "{}"), w.join->CallText("status", "{}"));
  Check(HeldRowsInTree(w.join->CallText("tree", "{}"), joined_id) == 1, "its tab is still in the tree");
  Check(seen.known && seen.members.count(second_id) == 0 && seen.rows.empty(), "the first joined computer's pull of the revocation alone hides it");
}

// The variables that steer this test. Any other CRESCENT_TWO_DESKTOP_ name is a mistake (a typed name that does nothing runs the wrong thing and looks green), and stops the run.
#if !defined(_WIN32)  // (there <cstdlib> has it)
extern "C" char** environ;
#endif
void RefuseUnknownVariables() {
  static const char* const kKnown[] = {"CRESCENT_TWO_DESKTOP_DEBUG", "CRESCENT_TWO_DESKTOP_DEBUG_END", "CRESCENT_TWO_DESKTOP_PLAN", "CRESCENT_TWO_DESKTOP_TRACE", "CRESCENT_TWO_DESKTOP_BACK", "CRESCENT_TWO_DESKTOP_WATCH",
                                       "CRESCENT_TWO_DESKTOP_SEEDS", "CRESCENT_TWO_DESKTOP_TABS", "CRESCENT_TWO_DESKTOP_ONE", "CRESCENT_TWO_DESKTOP_ADDED", "CRESCENT_TWO_DESKTOP_ARRIVAL", "CRESCENT_TWO_DESKTOP_NO_SPACE_DELETE", "CRESCENT_TWO_DESKTOP_REMOVALS",
                                       "CRESCENT_TWO_DESKTOP_REMOVAL_SEEDS", "CRESCENT_TWO_DESKTOP_REMOVAL_FROM", "CRESCENT_TWO_DESKTOP_REMOVAL2_SEEDS", "CRESCENT_TWO_DESKTOP_REMOVAL2_FROM", "CRESCENT_TWO_DESKTOP_REMOVAL_ONE",
                                       "CRESCENT_TWO_DESKTOP_KEEP_GOING", "CRESCENT_TWO_DESKTOP_NAMES", "CRESCENT_TWO_DESKTOP_SPLITS", "CRESCENT_TWO_DESKTOP_MOVES", "CRESCENT_TWO_DESKTOP_MOVES_FROM", "CRESCENT_TWO_DESKTOP_MOVES_TO", "CRESCENT_TWO_DESKTOP_CLOSED", "CRESCENT_TWO_DESKTOP_CLOSED_ONE"};
  for (char** at = environ; at && *at; ++at) {
    const std::string entry = *at, name = entry.substr(0, entry.find('='));
    if (name.rfind("CRESCENT_TWO_DESKTOP_", 0) != 0) continue;
    if (std::none_of(std::begin(kKnown), std::end(kKnown), [&](const char* known) { return name == known; })) {
      std::fprintf(stderr, "unknown variable %s (the test reads: CRESCENT_TWO_DESKTOP_REMOVALS with _REMOVAL_SEEDS/_REMOVAL_FROM or _REMOVAL2_SEEDS/_REMOVAL2_FROM, _KEEP_GOING, _TRACE, _PLAN, _DEBUG_END, _WATCH, ...)\n", name.c_str());
      std::exit(2);
    }
  }
}

int main() {
  RefuseUnknownVariables();
  g_apply.spaces_follow_trash = std::getenv("CRESCENT_TWO_DESKTOP_NO_SPACE_DELETE") == nullptr;
  g_apply.hold_mass_removals = true;  // as both desktops run it
  g_apply.last_space_follows_trash = true;
  // CRESCENT_TWO_DESKTOP_ARRIVAL=N: only the first arrival of a library, with N histories of each kind.
  if (const char* more = std::getenv("CRESCENT_TWO_DESKTOP_ARRIVAL")) {
    for (uint64_t i = 1, n = std::strtoull(more, nullptr, 10); i <= n; ++i) for (bool kills : {false, true}) for (bool sends : {false, true}) ALibraryThatArrivesInParts(i, kills, sends);
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  OpenTabsOnBothComputers();
  RevokedMemberSeenByAnotherMember();
  if (const char* more = std::getenv("CRESCENT_TWO_DESKTOP_SPLITS")) {  // (=N: only split views, with N histories)
    SplitViews(std::strtoull(more, nullptr, 10));
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  if (const char* more = std::getenv("CRESCENT_TWO_DESKTOP_NAMES")) {  // (=N: only the pins' names, with N histories)
    PinNames(std::strtoull(more, nullptr, 10));
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  // CRESCENT_TWO_DESKTOP_REMOVALS=1: only the removals-without-questions scenarios.
  if (const char* one = std::getenv("CRESCENT_TWO_DESKTOP_REMOVAL_ONE")) {  // seed number i of the longer list, alone (to look at a failure)
    { const uint64_t i = std::strtoull(one, nullptr, 10); RemovalsRandom(0x9e3779b97f4a7c15ull * i + 0x632be59bd9b4e019ull, 80, i % 5 == 0); }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  if (const char* one = std::getenv("CRESCENT_TWO_DESKTOP_CLOSED_ONE")) {  // history number i of the ones with windows that close, alone (to look at a failure)
    AHistoryWithWindowsThatClose(std::strtoull(one, nullptr, 10));
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  // CRESCENT_TWO_DESKTOP_MOVES=1: only the moves between Profiles.
  // CRESCENT_TWO_DESKTOP_MOVES_FROM=N and _TO=M: the histories N to M of them, and nothing else.
  if (std::getenv("CRESCENT_TWO_DESKTOP_MOVES")) {
    const char *from = std::getenv("CRESCENT_TWO_DESKTOP_MOVES_FROM"), *to = std::getenv("CRESCENT_TWO_DESKTOP_MOVES_TO");
    if (from && to) {
      for (uint64_t i = std::strtoull(from, nullptr, 10); i <= std::strtoull(to, nullptr, 10); ++i) {
        const int was = g_failures;
        MovesRandom(MoveSeed(i));
        if (g_failures > was) std::fprintf(stderr, "history %llu failed\n", static_cast<unsigned long long>(i));
      }
    } else {
      MovesBetweenProfiles();
    }
    std::printf("%zu moves of pages, %zu of folders, %zu of Spaces, %zu of a copy not told yet, %zu kills, %zu files lost or old; deletions that waited, by round: %zu; pages %zu, of those two things met at %zu, there twice %zu; %zu histories of one person alone; %zu titles that changed by themselves, %zu Spaces deleted, %zu stores put back, %zu pages looked for where the last one put them\n", g_moves.moves,
                g_moves.folders, g_moves.whole_spaces, g_moves.chained, g_moves.kills, g_moves.losses, g_moves.waited, g_moves.pages, g_moves.met, g_moves.twice, g_moves.alone, g_moves.titles, g_moves.spaces, g_moves.stores, g_moves.placed);
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  // CRESCENT_TWO_DESKTOP_CLOSED=1: only the scenarios of a Profile with no window.
  if (std::getenv("CRESCENT_TWO_DESKTOP_CLOSED")) {
    ClosedProfiles();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  if (std::getenv("CRESCENT_TWO_DESKTOP_REMOVALS")) {
    // CRESCENT_TWO_DESKTOP_REMOVAL_SEEDS=N (one Profile) or CRESCENT_TWO_DESKTOP_REMOVAL2_SEEDS=N (two Profiles): the histories FROM+1 .. FROM+N, each from a seed of its own, every fifth with an old computer.
    // FROM is CRESCENT_TWO_DESKTOP_REMOVAL_FROM or CRESCENT_TWO_DESKTOP_REMOVAL2_FROM, the one of the same name; default 0. The run prints the range it made. A failing history fails again with
    // the same range: its ids and positions come from its seed.
    const bool one_profile = std::getenv("CRESCENT_TWO_DESKTOP_REMOVAL_SEEDS") != nullptr, two_profiles = std::getenv("CRESCENT_TWO_DESKTOP_REMOVAL2_SEEDS") != nullptr;
    if (one_profile && two_profiles) { std::fprintf(stderr, "CRESCENT_TWO_DESKTOP_REMOVAL_SEEDS and CRESCENT_TWO_DESKTOP_REMOVAL2_SEEDS are two runs: set one\n"); return 2; }
    if ((one_profile && std::getenv("CRESCENT_TWO_DESKTOP_REMOVAL2_FROM")) || (two_profiles && std::getenv("CRESCENT_TWO_DESKTOP_REMOVAL_FROM"))) {
      std::fprintf(stderr, "the FROM of the other run is set: use REMOVAL_FROM with REMOVAL_SEEDS and REMOVAL2_FROM with REMOVAL2_SEEDS\n");
      return 2;
    }
    if (one_profile || two_profiles) {
      const char* more = std::getenv(two_profiles ? "CRESCENT_TWO_DESKTOP_REMOVAL2_SEEDS" : "CRESCENT_TWO_DESKTOP_REMOVAL_SEEDS");
      const char* from_text = std::getenv(two_profiles ? "CRESCENT_TWO_DESKTOP_REMOVAL2_FROM" : "CRESCENT_TWO_DESKTOP_REMOVAL_FROM");
      const uint64_t from = from_text ? std::strtoull(from_text, nullptr, 10) : 0, count = std::strtoull(more, nullptr, 10);
      std::printf("histories %llu to %llu with %s\n", static_cast<unsigned long long>(from + 1), static_cast<unsigned long long>(from + count), two_profiles ? "two Profiles" : "one Profile");
      size_t made = 0;
      for (uint64_t i = from + 1; i <= from + count && (g_failures < 6 || std::getenv("CRESCENT_TWO_DESKTOP_KEEP_GOING")); ++i, ++made) RemovalsRandom(0x9e3779b97f4a7c15ull * i + 0x632be59bd9b4e019ull, 80, i % 5 == 0, two_profiles);
      std::printf("%zu histories made\n", made);
      std::printf("operations the Hub refused (none of them planned twice against the same tree): %zu\n", g_refused_ops);
      for (const auto& [code, count_of] : g_refused_codes) std::printf("  refused %s: %zu\n", code.c_str(), count_of);
    } else {
      RemovalsWithoutQuestions();
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  HeldWhileSigningOut();
  // CRESCENT_TWO_DESKTOP_ADDED=1: only the scenarios of a Profile made on the Hub Mac and added on the joined Mac.
  if (std::getenv("CRESCENT_TWO_DESKTOP_ADDED")) {
    AddedProfile(false, false);
    AddedProfile(true, false);
    AddedProfile(true, true);
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  // CRESCENT_TWO_DESKTOP_ONE=<seed>,<0 starter|1 own library|2 twin>,<0|1 snoozes>: that run alone (to look at a failure).
  if (const char* one = std::getenv("CRESCENT_TWO_DESKTOP_ONE")) {
    unsigned long long seed = 0;
    int variant = 0, snoozes = 0, names = 0;
    std::sscanf(one, "%llu,%d,%d,%d", &seed, &variant, &snoozes, &names);
    Options o;
    o.profile_names = names != 0;
    o.starter = variant == 0;
    o.own_library = variant == 1;
    o.snoozes = snoozes != 0;
    Run(seed, o);
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  OpenTabsOnTwoComputers();
  // CRESCENT_TWO_DESKTOP_TABS=1: only the open-tabs scenario.
  if (std::getenv("CRESCENT_TWO_DESKTOP_TABS")) {
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  for (uint64_t seed = 1; seed <= 10; ++seed) for (bool kills : {false, true}) for (bool sends : {false, true}) ALibraryThatArrivesInParts(seed, kills, sends);
  SpaceOrder();
  SpaceOrderAdjacentSwap(false);
  SpaceOrderAdjacentSwap(true);
  if (g_apply.spaces_follow_trash) {
    for (bool from_hub_mac : {true, false}) {
      for (bool a_new_space_first : {false, true}) SpaceOrderWithDeletion(from_hub_mac, a_new_space_first);
      for (bool reordered : {false, true}) SpaceDeletionBehindADraft(from_hub_mac, reordered);
    }
  }
  for (uint64_t seed : {0x2545f4914f6cdd1dull, 0x9e3779b97f4a7c15ull, 0xd1b54a32d192ed03ull}) {
    for (int variant = 0; variant < 3; ++variant) {
      Options o;
      o.starter = variant == 0;
      o.own_library = variant == 1;
      Run(seed, o);
      if (g_failures) break;
    }
    if (g_failures) break;
  }
  for (uint64_t seed : {0x2545f4914f6cdd1dull, 0x9e3779b97f4a7c15ull}) {
    Options o;
    o.own_library = true;
    o.snoozes = true;
    Run(seed, o);
  }
  // A Profile's name synced both ways: both Macs and the phone rename it in the random rounds, and at rest the Hub, the Hub Mac and the joined Mac have the one name the Hub ordered last.
  for (uint64_t seed : {0x2545f4914f6cdd1dull, 0x9e3779b97f4a7c15ull, 0xd1b54a32d192ed03ull}) {
    for (int variant = 0; variant < 3 && !g_failures; ++variant) {
      Options o;
      o.profile_names = true;
      o.starter = variant == 0;
      o.own_library = variant == 1;
      Run(seed, o);
    }
  }
  if (const char* more = std::getenv("CRESCENT_TWO_DESKTOP_SEEDS")) {
    for (uint64_t i = 1, n = std::strtoull(more, nullptr, 10); i <= n && !g_failures; ++i) {
      for (int variant = 0; variant < 3 && !g_failures; ++variant) {
        Options o;
        o.starter = variant == 0;
        o.own_library = variant == 1;
        o.snoozes = i % 2 == 0;
        Run(0x9e3779b97f4a7c15ull * i + 0x632be59bd9b4e019ull, o);
        o.profile_names = true;
        Run(0x9e3779b97f4a7c15ull * i + 0x632be59bd9b4e019ull, o);
      }
    }
  }
  for (uint64_t i = 1; i <= 30 && !g_failures; ++i) Themes(0x9e3779b97f4a7c15ull * i);
  if (const char* more = std::getenv("CRESCENT_TWO_DESKTOP_SEEDS")) {
    for (uint64_t i = 31, n = 30 + 20 * std::strtoull(more, nullptr, 10); i <= n && !g_failures; ++i) Themes(0x9e3779b97f4a7c15ull * i);
  }
  if (!g_failures) {
    Check(g_themes.send > 100 && g_themes.download > 50 && g_themes.take > 30 && g_themes.tombstone > 20 && g_themes.remove > 10 && g_themes.different > 0 && g_themes.left > 0 &&
              g_themes.unfinished > 0 && g_themes.parts > 0 && g_themes.held > 0 && g_themes.changed > 0 && g_themes.replaced > 0,
          "the theme runs reached every rule (" + std::to_string(g_themes.send) + " sends, " + std::to_string(g_themes.download) + " downloads, " + std::to_string(g_themes.take) +
              " takes, " + std::to_string(g_themes.tombstone) + " deletions, " + std::to_string(g_themes.remove) + " removals, " + std::to_string(g_themes.different) +
              " different, " + std::to_string(g_themes.left) + " left, " + std::to_string(g_themes.unfinished) + " unfinished, " + std::to_string(g_themes.parts) + " in parts, " +
              std::to_string(g_themes.held) + " held, " + std::to_string(g_themes.changed) + " stopped, " + std::to_string(g_themes.replaced) + " folders replaced)");
  }
  RemovalsWithoutQuestions();
  PinNames(60);
  SplitViews(100);
  AddedProfile(false, false);
  AddedProfile(true, false);
  AddedProfile(true, true);
  for (const bool older_build : {false, true}) {
    LastSpaceDeleted(true, older_build);
    LastSpaceDeleted(false, older_build);
  }
  LastSpaceDeletedThenRestart();
  LastSpaceDeletedNoHandoff();
  for (uint64_t seed : {0x2545f4914f6cdd1dull, 0x9e3779b97f4a7c15ull}) {
    if (g_failures) break;
    ProfileDeletedOnJoinedMac(seed);
    ProfileDeletedOnHub(seed);
    for (int side = 0; side < 2; ++side) for (int keep = 0; keep < 2; ++keep) MassRemoval(seed, side != 0, keep != 0);
  }
  if (g_apply.spaces_follow_trash) {
    Check(g_space_deletes > 20, "the runs deleted Spaces on the Macs (" + std::to_string(g_space_deletes) + ")");
    Check(g_space_removals > 10, "a Space another device deleted went from a Mac (" + std::to_string(g_space_removals) + ")");
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
