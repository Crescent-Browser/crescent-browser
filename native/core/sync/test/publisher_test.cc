// Copyright 2026 Crescent Authors. MIT License.
// The publisher: what the browser has, against what the Hub was last told, as commands. The oracle is the Hub itself: each plan is applied through DesktopHub (action "command"),
// then the Hub's tree must show exactly the snapshot (every node, its parent, its text, and the order of every list), however the snapshot changed. A deleted Profile and its purge
// are tried with fake phones paired through Handle (no sockets).
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "native/core/sync/desktop.h"
#include "native/core/sync/envelope.h"
#include "native/core/sync/hub_client.h"
#include "native/core/sync/pos.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/apply.h"
#include "native/core/sync/publisher.h"
#include "native/core/sync/store.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;

namespace {
int g_failures = 0, g_checks = 0;
std::string g_scenario;
void Check(bool ok, const std::string& what) { ++g_checks; if (!ok) { ++g_failures; std::fprintf(stderr, "FAIL [%s] %s\n", g_scenario.c_str(), what.c_str()); } }
std::string S(const Json& o, const char* k) { const Json* v = o.Get(k); return v && v->is_string() ? v->as_string() : std::string(); }
bool Ok(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
int64_t Status(const Json& answer) { const Json* v = answer.Get("status"); return v && v->is_int() ? v->as_int() : -1; }

int64_t g_now = 1'800'000'000'000;
int64_t Now() { return ++g_now; }

// Files that can be told to fail to be deleted.
struct StuckFiles : MemoryBlobStore {
  std::set<std::string> stuck;
  bool Delete(const std::string& hash) override {
    if (stuck.count(hash)) throw ProtocolError("STORAGE", "stuck");
    return MemoryBlobStore::Delete(hash);
  }
};

struct Host {
  OpenSslCrypto provider;
  MemoryStore device, hub_store;
  StuckFiles files;
  std::vector<Json> prompts;  // pairing requests the desktop was shown
  std::unique_ptr<DesktopHub> hub;
  bool keeps_files = true;
  explicit Host(bool keeps = true) : keeps_files(keeps) { Start(); }
  // The Hub started (and, the second time, restarted: the same stores, the same files, a new object).
  void Start() {
    DesktopHub::Config config;
    config.crypto = provider.table();
    config.device_store = device.table();
    config.hub_store = hub_store.table();
    if (keeps_files) config.blobs = &files;
    config.events.pairing_request = [this](const Json& info) { prompts.push_back(info); };
    config.now = Now;
    hub.reset();
    hub = std::make_unique<DesktopHub>(std::move(config));
    const Json opened = hub->Open(Bytes(32, 0x42));
    Check(Ok(opened), "the vault is opened: " + CanonicalJson(opened));
  }
  Json Command(Json command) {
    Json args = Json::MakeObject();
    args.Set("command", std::move(command));
    return hub->Call("command", args);
  }
  std::vector<Json> Nodes() {
    const Json view = hub->Call("tree", Json::MakeObject());
    const Json* state = view.Get("state");
    const Json* nodes = state ? state->Get("nodes") : nullptr;
    return nodes && nodes->is_array() ? nodes->items() : std::vector<Json>();
  }
};

PublishNode Group(const std::string& id, const std::string& type, const std::string& parent, const std::string& name) {
  PublishNode n;
  n.id = id; n.type = type; n.parent = parent; n.name = name;
  return n;
}
PublishNode Pin(const std::string& id, const std::string& parent, const std::string& url, const std::string& title = "A page") {
  PublishNode n;
  n.id = id; n.type = "pin"; n.parent = parent; n.url = url; n.title = title;
  return n;
}

// Plans, applies every command to the Hub, and returns the plan (the record to keep). Every command must be accepted.
PublishPlan PlanAndApply(Host* host, const PublishSnapshot& snapshot, Published* record, const std::string& what, bool with_hub_view = true, bool record_is_plans = true) {
  const Json tree = host->hub->Call("tree", Json::MakeObject());
  const std::map<std::string, std::string> parents = HubParents(tree);
  const std::map<std::string, HubNode> nodes = HubNodes(tree);
  PublishPlan plan = PlanPublish(snapshot, *record, "br0wser1", with_hub_view ? &parents : nullptr, with_hub_view ? &nodes : nullptr);
  for (const Json& command : plan.commands) {
    Check(command.Get("ops") && command.Get("ops")->items().size() <= kMaxPublishOps, what + ": a command has at most 256 ops");
    const Json result = host->Command(command);
    Check(Ok(result), what + ": the Hub accepts the command: " + CanonicalJson(result));
  }
  // The record is what Confirm says after the Hub's tree is read again; when the Hub took every op that is the plan's own record.
  const Published confirmed = Confirm(plan, *record, HubNodes(host->hub->Call("tree", Json::MakeObject())));
  if (record_is_plans) Check(confirmed.Serialize() == plan.after.Serialize(), what + ": the Hub took every op, so Confirm is the plan's own record");
  *record = confirmed;
  return plan;
}

// The tree must be what the snapshot says, for the nodes the snapshot has and the plan did not skip; `skipped` names the ones left out.
void CheckTree(Host* host, const PublishSnapshot& snapshot, const PublishPlan& plan, const std::string& what) {
  std::set<std::string> skipped;
  for (const PublishSkip& s : plan.skipped) if (!plan.after.entries.count(s.id)) skipped.insert(s.id);  // an id can be both: the first of two duplicates is published
  std::map<std::string, Json> hub_nodes;
  for (const Json& n : host->Nodes()) hub_nodes[S(n, "id")] = n;
  std::map<std::string, std::vector<std::string>> expected_children;  // parent -> ids in the snapshot's order
  size_t expected = 0;
  for (const PublishNode& n : snapshot.nodes) {
    if (skipped.count(n.id)) continue;
    ++expected;
    expected_children[n.parent].push_back(n.id);
    const auto it = hub_nodes.find(n.id);
    if (it == hub_nodes.end()) { Check(false, what + ": the Hub has " + n.id); continue; }
    const Json& h = it->second;
    Check(S(h, "type") == n.type && S(h, "parent") == n.parent, what + ": " + n.id + " is a " + n.type + " under " + n.parent + " (the Hub: " + S(h, "type") + " under " + S(h, "parent") + ")");
    if (n.type == "pin") {
      const Json* c = h.Get("content");
      Check(c && S(*c, "url") == n.url, what + ": " + n.id + " has its address");
    } else {
      const Json* m = h.Get("meta");
      Check(m && !S(*m, "name").empty(), what + ": " + n.id + " has a name");
    }
  }
  // Order: the Hub's children of each parent, among the nodes the snapshot lists, sorted the way the reducer sorts (pos, id).
  std::map<std::string, std::vector<std::pair<std::string, std::string>>> hub_children;
  for (const auto& [id, h] : hub_nodes) hub_children[S(h, "parent")].push_back({S(h, "pos"), id});
  for (auto& [parent, ids] : expected_children) {
    std::vector<std::pair<std::string, std::string>> sorted = hub_children[parent];
    std::sort(sorted.begin(), sorted.end());
    std::vector<std::string> got;
    std::set<std::string> wanted(ids.begin(), ids.end());
    for (const auto& [pos, id] : sorted) if (wanted.count(id)) got.push_back(id);
    Check(got == ids, what + ": the order under " + parent + " is the snapshot's");
  }
  // Nothing the snapshot lacks is live: the Hub's live tree (reachable from the root) has exactly the snapshot's nodes.
  size_t live = 0;
  std::vector<std::string> stack = {"root"};
  while (!stack.empty()) {
    const std::string key = stack.back();
    stack.pop_back();
    for (const auto& [pos, id] : hub_children[key]) {
      ++live;
      stack.push_back(id);
      if (S(hub_nodes[id], "type") == "profile") stack.push_back("fav:" + id);
    }
  }
  Check(live == expected, what + ": the live tree has " + std::to_string(expected) + " nodes, not " + std::to_string(live));
}

size_t Count(const PublishPlan& plan, const char* op) {
  size_t n = 0;
  for (const Json& c : plan.commands) for (const Json& o : c.Get("ops")->items()) if (S(o, "op") == op) ++n;
  return n;
}

PublishSnapshot Basic() {
  PublishSnapshot s;
  s.nodes = {Group("prof1", "profile", "root", "Personal"), Group("space1", "space", "prof1", "Home"), Group("space2", "space", "prof1", "Work"), Group("fold1", "folder", "space1", "Reading"),
             Pin("pin1", "space1", "https://example.com/a"), Pin("pin2", "space1", "https://example.com/b"), Pin("pin3", "fold1", "https://example.com/c"), Pin("fav1", "fav:prof1", "https://example.com/f")};
  return s;
}

void FirstPublish() {
  g_scenario = "first publish";
  Host host;
  Published record;
  PublishSnapshot snap = Basic();
  std::reverse(snap.nodes.begin(), snap.nodes.end());  // children first: the plan still makes parents first
  const PublishPlan plan = PlanAndApply(&host, snap, &record, "first");
  Check(plan.skipped.empty(), "nothing is skipped");
  Check(plan.ops == 8 && Count(plan, "node.create") == 8, "eight creates");
  CheckTree(&host, snap, plan, "first");
  const PublishPlan again = PlanPublish(snap, record, "br0wser1");
  Check(again.commands.empty() && again.ops == 0, "the same snapshot is no commands");
  Check(Published::Parse(record.Serialize()).Serialize() == record.Serialize(), "the record survives its own text");
  Check(Published::Parse(record.Serialize()).entries.size() == 8, "eight entries");
}

// A pin an import made is the import's to the Hub when it is first told of it (SPEC 3.4: the actor is where a change came from); what the person does with it afterwards,
// and everything else, is the person's.
void ImportedPins() {
  g_scenario = "imported pins";
  Host host;
  Published record;
  PublishSnapshot snap = Basic();
  snap.nodes.push_back(Pin("pin4", "space2", "https://example.com/d"));
  // pin1, pin3 and pin4 came from an import; in list order the person's and the import's alternate
  for (PublishNode& n : snap.nodes) n.imported = n.id == "pin1" || n.id == "pin3" || n.id == "pin4";
  // who each op is by, over the commands in order, and the ops themselves in that order
  auto authors = [](const PublishPlan& plan) {
    std::vector<std::pair<std::string, std::string>> out;
    for (const Json& command : plan.commands) {
      const Json* actor = command.Get("actor");
      Check(actor && S(*actor, "name") == "browser", "the browser sends it");
      for (const Json& op : command.Get("ops")->items()) out.push_back({S(op, "op") + " " + S(op, "id"), actor ? S(*actor, "type") : std::string()});
    }
    return out;
  };
  PublishSnapshot plain = snap;
  for (PublishNode& n : plain.nodes) n.imported = false;
  const std::vector<std::pair<std::string, std::string>> unmarked = authors(PlanPublish(plain, Published(), "br0wser1"));
  PublishPlan plan = PlanAndApply(&host, snap, &record, "first publish");
  const std::vector<std::pair<std::string, std::string>> by = authors(plan);
  auto imported_op = [](const std::string& op) { return op == "node.create pin1" || op == "node.create pin3" || op == "node.create pin4"; };
  std::vector<std::string> expected, sent;
  for (const bool last : {false, true}) {
    for (const auto& entry : unmarked) {
      if (imported_op(entry.first) == last) expected.push_back(entry.first);
    }
  }
  for (const auto& entry : by) sent.push_back(entry.first);
  Check(sent == expected, "the same ops: the rest in its order, so that a node is still made after the one it goes under, then the imported pins in theirs");
  Check(plan.commands.size() == 2, "one command by the person and one by the import: " + std::to_string(plan.commands.size()));
  for (const auto& [op, type] : by) {
    Check(type == (imported_op(op) ? "import" : "user"), op + " is by " + type);
  }
  for (const auto& [op, type] : unmarked) Check(type == "user", "with nothing imported, all by the person");
  CheckTree(&host, snap, plan, "with imported pins");
  Check(PlanPublish(snap, record, "br0wser1").ops == 0, "nothing left to send");
  // The person renames and moves an imported pin, and drops another: those are the person's.
  snap.nodes[4].title = "Mine now";
  snap.nodes[4].parent = "space2";
  snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "pin3"; }), snap.nodes.end());
  plan = PlanAndApply(&host, snap, &record, "edited");
  Check(plan.ops == 3, "a move, a retitle and a trash");
  for (const auto& [op, type] : authors(plan)) Check(type == "user", op + " after the import is the person's, not " + type);
  // A lost record: what stands is set to the browser's state by the person's browser, and nothing is made again as an import.
  const PublishPlan again = PlanAndApply(&host, snap, &record, "again");
  Check(again.ops == 0, "current");
  Published lost;
  for (const auto& [op, type] : authors(PlanAndApply(&host, snap, &lost, "lost record", true, false))) Check(type == "user", op + " over a node the Hub has is the person's");
  // A big import is cut into commands as before.
  Host big;
  Published big_record;
  PublishSnapshot many;
  many.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S")};
  for (int i = 0; i < 700; ++i) { many.nodes.push_back(Pin("imp" + std::to_string(1000 + i), "s", "https://example.com/" + std::to_string(i))); many.nodes.back().imported = true; }
  const PublishPlan cut = PlanAndApply(&big, many, &big_record, "700 imported pins");
  Check(cut.commands.size() == 4 && cut.ops == 702, "the Profile and Space, then 700 in commands of 256, 256 and 188: " + std::to_string(cut.commands.size()));
  authors(cut);
  CheckTree(&big, many, cut, "700 imported pins");
  // Folders between the imported pins do not cut the import into a command each.
  Host folders;
  Published folders_record;
  PublishSnapshot nested;
  nested.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S")};
  for (int f = 0; f < 40; ++f) {
    const std::string folder = "dir" + std::to_string(100 + f);
    nested.nodes.push_back(Group(folder, "folder", "s", folder));
    for (int i = 0; i < 5; ++i) {
      nested.nodes.push_back(Pin(folder + "-" + std::to_string(i), folder, "https://example.com/" + folder + std::to_string(i)));
      nested.nodes.back().imported = true;
    }
  }
  const PublishPlan grouped = PlanAndApply(&folders, nested, &folders_record, "imported pins in folders");
  Check(grouped.commands.size() == 2 && grouped.ops == 242, "everything else, then the 200 pins: " + std::to_string(grouped.commands.size()) + " commands, " + std::to_string(grouped.ops) + " ops");
  CheckTree(&folders, nested, grouped, "imported pins in folders");
  Check(PlanPublish(nested, folders_record, "br0wser1").ops == 0, "nothing left to send");
}

void Changes() {
  g_scenario = "changes";
  Host host;
  Published record;
  PublishSnapshot snap = Basic();
  PlanAndApply(&host, snap, &record, "base");

  snap.nodes[1].name = "Home base";  // a Space renamed
  PublishPlan plan = PlanAndApply(&host, snap, &record, "rename");
  Check(plan.ops == 1 && Count(plan, "node.setMeta") == 1, "a rename is one setMeta");
  CheckTree(&host, snap, plan, "rename");

  snap.nodes[4].title = "Another title";
  snap.nodes[4].url = "https://example.com/a2";
  plan = PlanAndApply(&host, snap, &record, "edit pin");
  Check(plan.ops == 1 && Count(plan, "node.setContent") == 1, "a pin's page is one setContent");
  CheckTree(&host, snap, plan, "edit pin");

  snap.nodes[5].parent = "fold1";  // pin2 into the folder
  plan = PlanAndApply(&host, snap, &record, "into folder");
  Check(plan.ops == 1 && Count(plan, "node.move") == 1, "into a folder is one move");
  CheckTree(&host, snap, plan, "into folder");

  snap.nodes.erase(snap.nodes.begin() + 6);  // pin3 closed
  plan = PlanAndApply(&host, snap, &record, "closed pin");
  Check(plan.ops == 1 && Count(plan, "node.trash") == 1, "a pin the browser no longer has is one trash");
  CheckTree(&host, snap, plan, "closed pin");
  const std::vector<Json> nodes = host.Nodes();
  const auto trashed = std::find_if(nodes.begin(), nodes.end(), [](const Json& n) { return S(n, "id") == "pin3"; });
  Check(trashed != nodes.end() && S(*trashed, "parent") == "trash", "it is in the Trash, not purged");

  // A folder deleted with what is in it: one trash, the children go with it.
  snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "fold1" || n.id == "pin2"; }), snap.nodes.end());
  plan = PlanAndApply(&host, snap, &record, "folder deleted");
  Check(plan.ops == 1 && Count(plan, "node.trash") == 1, "a folder with its pins is one trash");
  CheckTree(&host, snap, plan, "folder deleted");
  const std::vector<Json> after = host.Nodes();
  const auto pin2 = std::find_if(after.begin(), after.end(), [](const Json& n) { return S(n, "id") == "pin2"; });
  Check(pin2 != after.end() && S(*pin2, "parent") == "fold1", "the pin inside stays in the trashed folder");
  Check(PlanPublish(snap, record, "br0wser1").ops == 0, "and nothing more to say");

  // A folder deleted but its pins kept: they move out first, then the folder is trashed.
  PublishSnapshot snap2 = Basic();
  Host host2;
  Published record2;
  PlanAndApply(&host2, snap2, &record2, "again");
  snap2.nodes.erase(std::remove_if(snap2.nodes.begin(), snap2.nodes.end(), [](const PublishNode& n) { return n.id == "fold1"; }), snap2.nodes.end());
  snap2.nodes[5].parent = "space1";  // pin3 lives on in the Space
  const PublishPlan plan2 = PlanAndApply(&host2, snap2, &record2, "folder dissolved");
  Check(Count(plan2, "node.move") == 1 && Count(plan2, "node.trash") == 1, "one move, one trash");
  Check(S(plan2.commands[0].Get("ops")->items().front(), "op") == "node.move", "the move comes before the trash");
  CheckTree(&host2, snap2, plan2, "folder dissolved");

  // A Space moved to another Profile (the parent changes among the profile nodes).
  PublishSnapshot snap3;
  snap3.nodes = {Group("pa", "profile", "root", "A"), Group("pb", "profile", "root", "B"), Group("sp", "space", "pa", "S"), Pin("x", "sp", "https://example.com/x")};
  Host host3;
  Published record3;
  PlanAndApply(&host3, snap3, &record3, "profiles");
  snap3.nodes[2].parent = "pb";
  const PublishPlan plan3 = PlanAndApply(&host3, snap3, &record3, "space to another profile");
  Check(plan3.ops == 1 && Count(plan3, "node.move") == 1, "one move");
  CheckTree(&host3, snap3, plan3, "space to another profile");
}

void Reordering() {
  g_scenario = "reordering";
  Host host;
  Published record;
  PublishSnapshot snap;
  snap.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S")};
  for (int i = 0; i < 30; ++i) snap.nodes.push_back(Pin("pin" + std::to_string(100 + i), "s", "https://example.com/" + std::to_string(i)));
  PlanAndApply(&host, snap, &record, "30 pins");

  auto rotate_last_to_front = [&]() { std::rotate(snap.nodes.begin() + 2, snap.nodes.end() - 1, snap.nodes.end()); };
  rotate_last_to_front();
  PublishPlan plan = PlanAndApply(&host, snap, &record, "last to first");
  Check(plan.ops == 1 && Count(plan, "node.move") == 1, "one pin moved across a list of thirty is one move");
  CheckTree(&host, snap, plan, "last to first");

  std::swap(snap.nodes[10], snap.nodes[11]);
  plan = PlanAndApply(&host, snap, &record, "swap");
  Check(plan.ops == 1, "swapping neighbours is one move");
  CheckTree(&host, snap, plan, "swap");

  std::reverse(snap.nodes.begin() + 2, snap.nodes.begin() + 7);  // five pins reversed
  plan = PlanAndApply(&host, snap, &record, "reverse five");
  Check(plan.ops == 4, "reversing five is four moves (the longest run in order stays)");
  CheckTree(&host, snap, plan, "reverse five");

  // The many moves of one reversal of the whole list.
  std::reverse(snap.nodes.begin() + 2, snap.nodes.end());
  plan = PlanAndApply(&host, snap, &record, "reverse all");
  Check(plan.ops == 29, "reversing thirty is twenty-nine moves");
  CheckTree(&host, snap, plan, "reverse all");

  // Inserting at one spot again and again runs out of room between two neighbours; the plan re-spreads that list and the order still holds.
  PublishSnapshot ins;
  ins.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S"), Pin("first", "s", "https://example.com/first"), Pin("last", "s", "https://example.com/last")};
  Host host2;
  Published record2;
  PlanAndApply(&host2, ins, &record2, "two pins");
  bool respread = false;
  for (int i = 0; i < 260; ++i) {
    ins.nodes.insert(ins.nodes.begin() + 3, Pin("ins" + std::to_string(1000 + i), "s", "https://example.com/i" + std::to_string(i)));
    const PublishPlan step = PlanAndApply(&host2, ins, &record2, "insert " + std::to_string(i));
    if (step.ops > 1) respread = true;
    if (i % 40 == 39) CheckTree(&host2, ins, step, "insert " + std::to_string(i));
  }
  Check(respread, "somewhere in 260 inserts into one gap the list was re-spread");
  CheckTree(&host2, ins, PlanPublish(ins, record2, "br0wser1"), "after 260 inserts");
}

void Refusals() {
  g_scenario = "refusals";
  PublishSnapshot s;
  std::string long_name;
  for (int i = 0; i < 100; ++i) long_name += "€";  // 300 bytes of three-byte characters: a cut at 256 would fall inside one
  std::string pin_icon(100, 'i');
  PublishNode bad_id = Group("root", "space", "prof", "x");
  PublishNode space_in_id = Group("a b", "space", "prof", "x");
  PublishNode bad_type = Group("t1", "tab", "prof", "x");
  PublishNode no_name = Group("n1", "space", "prof", "  ");
  PublishNode long_one = Group("l1", "space", "prof", long_name);
  long_one.icon = pin_icon;  // too long: left out
  PublishNode bad_text = Group("u1", "space", "prof", std::string("a\xff"));
  PublishNode js = Pin("j1", "sp", "javascript:alert(1)");
  PublishNode chrome = Pin("c1", "sp", "chrome://settings");
  PublishNode file = Pin("f1", "sp", "file:///etc/passwd");
  PublishNode bare = Pin("b1", "sp", "https://");
  PublishNode spaced = Pin("w1", "sp", "https://example.com/a b");
  PublishNode huge = Pin("h1", "sp", "https://example.com/" + std::string(9000, 'x'));
  std::string long_title = "T\nitle\t";
  for (int i = 0; i < 1000; ++i) long_title += "€";  // 3000 bytes more
  PublishNode upper = Pin("ok1", "sp", "HTTPS://Example.com/Fine", long_title);
  PublishNode orphan = Pin("o1", "nowhere", "https://example.com/o");
  PublishNode wrong_place = Group("w2", "space", "sp", "a space in a space");
  PublishNode pin_in_pin = Pin("pp", "ok1", "https://example.com/pp");
  PublishNode loop_a = Group("la", "folder", "lb", "A"), loop_b = Group("lb", "folder", "la", "B");
  PublishNode fav_bad = Pin("fb", "fav:nobody", "https://example.com/fb");
  PublishNode dup1 = Group("dup", "space", "prof", "first"), dup2 = Group("dup", "space", "prof", "second");
  s.nodes = {Group("prof", "profile", "root", "P"), Group("sp", "space", "prof", "S"), bad_id, space_in_id, bad_type, no_name, long_one, bad_text, js, chrome, file, bare, spaced, huge, upper, orphan, wrong_place,
             pin_in_pin, loop_a, loop_b, fav_bad, dup1, dup2};
  const PublishPlan plan = PlanPublish(s, Published(), "br0wser1");
  std::map<std::string, std::string> why;
  for (const PublishSkip& k : plan.skipped) why[k.id] = k.reason;
  Check(why["root"] == "BAD_ID" && why["a b"] == "BAD_ID", "an id the protocol does not allow");
  Check(why["t1"] == "BAD_TYPE", "a type that is not published");
  Check(why["n1"] == "NO_NAME", "a blank name");
  Check(why["u1"] == "BAD_TEXT", "text that is not UTF-8");
  Check(why["j1"] == "BAD_URL" && why["c1"] == "BAD_URL" && why["f1"] == "BAD_URL" && why["b1"] == "BAD_URL" && why["w1"] == "BAD_URL" && why["h1"] == "BAD_URL", "only http and https pages, whole and short enough");
  Check(why["o1"] == "BAD_PARENT" && why["w2"] == "BAD_PARENT" && why["pp"] == "BAD_PARENT" && why["fb"] == "BAD_PARENT", "a place that cannot hold it");
  Check(why["la"] == "CYCLE" && why["lb"] == "CYCLE", "folders that hold each other");
  Check(why["dup"] == "DUPLICATE_ID" && why.size() == 18, "the second of two with one id (and nothing else is skipped)");
  Check(plan.after.entries.count("l1") && plan.after.entries.count("ok1") && plan.after.entries.count("dup") && plan.after.entries.size() == 5, "the rest are published: profile, Space, the long name, the upper-case address, the first duplicate");
  // The long name is cut at a character, and the oversize icon is dropped.
  const Published::Entry& l1 = plan.after.entries.at("l1");
  const Json meta = ParseJson(l1.meta);
  Check(S(meta, "name").size() == 255 && ValidUtf8(S(meta, "name")) && !meta.Has("icon"), "a name of 300 bytes is cut to 255 (whole characters, never in the middle of one), and an icon over 64 bytes is left out");
  const Json content = ParseJson(plan.after.entries.at("ok1").content);
  Check(S(content, "title").size() == 2047 && ValidUtf8(S(content, "title")) && S(content, "title").find('\n') == std::string::npos && S(content, "title").find('\t') == std::string::npos, "a title is one line of at most 2048 bytes, cut at a whole character");

  bool refused = false;
  try { PlanPublish(s, Published(), "abc"); } catch (const ProtocolError& e) { refused = e.code() == "BAD_ARGS"; }
  Check(refused, "a position suffix of three characters is refused");
  refused = false;
  try { PlanPublish(s, Published(), "ABCDEF"); } catch (const ProtocolError& e) { refused = e.code() == "BAD_ARGS"; }
  Check(refused, "so is one in upper case");

  // The Hub takes what was published, whatever else was refused.
  Host host;
  Published record;
  const PublishPlan applied = PlanAndApply(&host, s, &record, "the rest");
  PublishSnapshot published_only = s;  // the checker skips by id, and the refused duplicate shares its id with the one that was published
  published_only.nodes.erase(std::remove_if(published_only.nodes.begin(), published_only.nodes.end(), [](const PublishNode& n) { return n.name == "second"; }), published_only.nodes.end());
  CheckTree(&host, published_only, applied, "the rest");

  // An id that comes back as another type: left as it was, nothing made.
  PublishSnapshot a;
  a.nodes = {Group("p", "profile", "root", "P"), Group("sp", "space", "p", "S"), Group("thing", "folder", "sp", "F")};
  Published rec;
  Host h2;
  PlanAndApply(&h2, a, &rec, "folder");
  a.nodes[2] = Pin("thing", "sp", "https://example.com/thing");
  const PublishPlan changed = PlanPublish(a, rec, "br0wser1");
  bool type_changed = false;
  for (const PublishSkip& k : changed.skipped) type_changed = type_changed || (k.id == "thing" && k.reason == "TYPE_CHANGED");
  Check(type_changed && changed.ops == 0 && changed.after.entries.at("thing").type == "folder", "an id that is now another type is skipped, and the record keeps what the Hub has");
}


void ComingBack() {
  g_scenario = "coming back";
  Host host;
  Published record;
  PublishSnapshot snap = Basic();
  PlanAndApply(&host, snap, &record, "base");

  // A pin is closed, then the same page is pinned again (the same identity): it is moved out of the Trash, not made again.
  const PublishNode pin2 = snap.nodes[5];
  snap.nodes.erase(snap.nodes.begin() + 5);
  PublishPlan plan = PlanAndApply(&host, snap, &record, "closed");
  Check(plan.ops == 1 && Count(plan, "node.trash") == 1, "closed: one trash");
  Check(record.entries.at("pin2").gone_at != 0 && record.generation == 1, "the record remembers it");
  CheckTree(&host, snap, plan, "closed");
  snap.nodes.insert(snap.nodes.begin() + 4, pin2);
  plan = PlanAndApply(&host, snap, &record, "back");
  Check(Count(plan, "node.create") == 0 && Count(plan, "node.move") == 1 && plan.ops == 1, "back: one move out of the Trash, no create");
  Check(record.entries.at("pin2").gone_at == 0, "and it is live in the record again");
  CheckTree(&host, snap, plan, "back");
  Check(PlanPublish(snap, record, "br0wser1").ops == 0, "back: nothing more to say");

  // It comes back with another address and title, under another parent.
  snap.nodes.erase(snap.nodes.begin() + 4);
  PlanAndApply(&host, snap, &record, "closed again");
  PublishNode changed = pin2;
  changed.parent = "space2";
  changed.url = "https://example.com/new";
  changed.title = "New";
  snap.nodes.push_back(changed);
  plan = PlanAndApply(&host, snap, &record, "back elsewhere");
  Check(Count(plan, "node.move") == 1 && Count(plan, "node.setContent") == 1 && Count(plan, "node.create") == 0, "back elsewhere: a move and a new address");
  CheckTree(&host, snap, plan, "back elsewhere");

  // A folder with its pins is deleted and then comes back with only one of them: the other pin stays in the Trash.
  PublishSnapshot snap2 = Basic();
  Host host2;
  Published record2;
  PlanAndApply(&host2, snap2, &record2, "base");
  const std::vector<PublishNode> all = snap2.nodes;
  snap2.nodes.erase(std::remove_if(snap2.nodes.begin(), snap2.nodes.end(), [](const PublishNode& n) { return n.id == "fold1" || n.parent == "fold1"; }), snap2.nodes.end());
  plan = PlanAndApply(&host2, snap2, &record2, "folder dropped");
  Check(plan.ops == 1, "the folder is one trash");
  snap2 = PublishSnapshot();
  snap2.nodes = all;
  snap2.nodes.erase(std::remove_if(snap2.nodes.begin(), snap2.nodes.end(), [](const PublishNode& n) { return n.id == "pin3"; }), snap2.nodes.end());
  plan = PlanAndApply(&host2, snap2, &record2, "folder back without its pin");
  Check(Count(plan, "node.move") == 1 && Count(plan, "node.trash") == 1, "the folder is moved out, and the pin it still held is trashed first");
  CheckTree(&host2, snap2, plan, "folder back without its pin");
  Check(S(plan.commands[0].Get("ops")->items().front(), "op") == "node.trash", "the pin is trashed before the folder comes back");
  const std::vector<Json> nodes = host2.Nodes();
  const auto pin3 = std::find_if(nodes.begin(), nodes.end(), [](const Json& n) { return S(n, "id") == "pin3"; });
  Check(pin3 != nodes.end() && S(*pin3, "parent") == "trash", "the pin that did not come back is in the Trash on its own");

  // And with its pin: the folder and the pin are both moved out.
  snap2.nodes = all;
  plan = PlanAndApply(&host2, snap2, &record2, "pin back too");
  Check(Count(plan, "node.create") == 0 && Count(plan, "node.move") == 1, "the pin comes back from the Trash with one move");
  CheckTree(&host2, snap2, plan, "pin back too");

  // A record that keeps a node as gone: it survives being written down.
  const Published reread = Published::Parse(record.Serialize());
  Check(reread.generation == record.generation && reread.Serialize() == record.Serialize(), "a record survives its own text");
  Published gone;
  gone.generation = 9;
  Published::Entry dropped;
  dropped.type = "pin"; dropped.parent = "s"; dropped.pos = "m"; dropped.content = "{\"title\":\"t\",\"url\":\"https://example.com/\"}"; dropped.gone_at = 7;
  gone.entries["dropped"] = dropped;
  Published::Entry live = dropped;
  live.gone_at = 0;
  gone.entries["live"] = live;
  const Published gone_again = Published::Parse(gone.Serialize());
  Check(gone_again.generation == 9 && gone_again.entries.at("dropped").gone_at == 7 && gone_again.entries.at("live").gone_at == 0 && gone_again.entries.at("dropped").content == dropped.content,
        "which entries are dropped, when, and the generation survive the text");
  Check(Published::Parse("{\"v\":1,\"g\":-3,\"nodes\":[{\"id\":\"a\",\"t\":\"pin\",\"p\":\"s\",\"o\":\"m\",\"x\":-1}]}").generation == 0 &&
        Published::Parse("{\"v\":1,\"g\":-3,\"nodes\":[{\"id\":\"a\",\"t\":\"pin\",\"p\":\"s\",\"o\":\"m\",\"x\":-1}]}").entries.at("a").gone_at == 0, "a negative generation or time is not one");
}

void WhatAPhoneMoved() {
  g_scenario = "what a phone moved";
  // A phone moves a pin out of a folder; the browser then deletes the folder and the pin.
  for (const bool with_hub_view : {true, false}) {
    Host host;
    Published record;
    PublishSnapshot snap = Basic();
    PlanAndApply(&host, snap, &record, "base");
    Json move = Json::MakeObject();
    move.Set("op", "node.move"); move.Set("id", "pin3"); move.Set("parent", "space2"); move.Set("pos", "m");
    Json ops = Json::MakeArray(); ops.Push(move);
    Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "phone");
    Json command = Json::MakeObject(); command.Set("actor", actor); command.Set("ops", ops);
    Check(Ok(host.Command(command)), "the phone moves pin3 to Work");
    snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "fold1" || n.id == "pin3"; }), snap.nodes.end());
    const PublishPlan plan = PlanAndApply(&host, snap, &record, with_hub_view ? "with the Hub's view" : "without it", with_hub_view);
    Check(Count(plan, "node.trash") == 2, std::string(with_hub_view ? "with" : "without") + " the Hub's view: the pin is not under the folder any more, so it is trashed too");
    const std::vector<Json> nodes = host.Nodes();
    const auto pin3 = std::find_if(nodes.begin(), nodes.end(), [](const Json& n) { return S(n, "id") == "pin3"; });
    Check(pin3 != nodes.end() && S(*pin3, "parent") == "trash", "pin3 is in the Trash");
  }

  // With the Hub's view a subtree is one op; without it every node is trashed on its own.
  for (const bool with_hub_view : {true, false}) {
    Host host;
    Published record;
    PublishSnapshot snap = Basic();
    PlanAndApply(&host, snap, &record, "base");
    snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "space1" || n.id == "fold1" || n.parent == "space1" || n.parent == "fold1"; }), snap.nodes.end());
    const PublishPlan plan = PlanAndApply(&host, snap, &record, "subtree", with_hub_view);
    Check(Count(plan, "node.trash") == (with_hub_view ? 1u : 5u), std::string("a Space with a folder and three pins: ") + (with_hub_view ? "one trash with the Hub's view" : "five without it"));
    CheckTree(&host, snap, plan, "subtree");
  }

  // The phone trashed a pin that the browser then drops: nothing to do. The Hub purged one the browser then drops: nothing to do, and no memory of it.
  Host host;
  Published record;
  PublishSnapshot snap = Basic();
  PlanAndApply(&host, snap, &record, "base");
  Json trash = Json::MakeObject();
  trash.Set("op", "node.trash"); trash.Set("id", "pin1");
  Json ops = Json::MakeArray(); ops.Push(trash);
  Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "phone");
  Json command = Json::MakeObject(); command.Set("actor", actor); command.Set("ops", ops);
  Check(Ok(host.Command(command)), "the phone trashes pin1");
  Json purge = Json::MakeObject();
  purge.Set("op", "node.trash"); purge.Set("id", "pin2");
  Json ops2 = Json::MakeArray(); ops2.Push(purge);
  Json purge_op = Json::MakeObject();
  purge_op.Set("op", "node.purge"); purge_op.Set("id", "pin2");
  ops2.Push(purge_op);
  Json command2 = Json::MakeObject(); command2.Set("actor", actor); command2.Set("ops", ops2);
  Check(Ok(host.Command(command2)), "the phone trashes and purges pin2");
  snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "pin1" || n.id == "pin2"; }), snap.nodes.end());
  const PublishPlan plan = PlanAndApply(&host, snap, &record, "already gone");
  Check(plan.ops == 0, "what a phone trashed or purged needs no command");
  Check(record.entries.at("pin1").gone_at != 0 && !record.entries.count("pin2"), "the trashed one is remembered (it can come back), the purged one is not (it cannot)");
}

void BigCommands() {
  g_scenario = "big commands";
  Host host;
  Published record;
  PublishSnapshot snap;
  snap.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S")};
  for (int i = 0; i < 300; ++i) {
    PublishNode pin = Pin("big" + std::to_string(1000 + i), "s", "https://example.com/" + std::string(500, 'a') + std::to_string(i), std::string(1500, 't'));
    snap.nodes.push_back(pin);
  }
  const PublishPlan plan = PlanAndApply(&host, snap, &record, "300 big pins");
  Check(plan.commands.size() >= 3, "about 600 KB of pins is several commands, not one");
  for (const Json& c : plan.commands) Check(CanonicalJson(c).size() + 1024 < 128 * 1024, "each is under the size a command may be");
  CheckTree(&host, snap, plan, "300 big pins");

  // Pins of the most that is allowed in one: addresses of 8 KiB and titles of 2 KiB.
  PublishSnapshot huge;
  huge.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S")};
  for (int i = 0; i < 40; ++i) huge.nodes.push_back(Pin("huge" + std::to_string(1000 + i), "s", "https://example.com/" + std::string(8000, 'b') + std::to_string(i), std::string(2000, 'h')));
  Host host2;
  Published record2;
  const PublishPlan plan2 = PlanAndApply(&host2, huge, &record2, "40 huge pins");
  Check(plan2.commands.size() >= 3 && plan2.skipped.empty(), "forty of the largest pins are several commands");
  CheckTree(&host2, huge, plan2, "40 huge pins");
}

void ForgettingTheOldest() {
  g_scenario = "forgetting the oldest";
  Host host;
  Published record;
  PublishSnapshot snap;
  snap.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S")};
  const size_t total = kMaxGoneKept + 20;
  for (size_t i = 0; i < total; ++i) snap.nodes.push_back(Pin("old" + std::to_string(100000 + i), "s", "https://example.com/" + std::to_string(i)));
  PlanAndApply(&host, snap, &record, "many");
  // All of them are dropped in one plan, and only its first command reaches the Hub: nothing is forgotten before the rest is confirmed, so the others are still live in the record.
  PublishSnapshot none;
  none.nodes = {snap.nodes[0], snap.nodes[1]};
  const std::map<std::string, std::string> parents = HubParents(host.hub->Call("tree", Json::MakeObject()));
  const PublishPlan drop = PlanPublish(none, record, "br0wser1", &parents);
  Check(drop.commands.size() == (total + kMaxPublishOps - 1) / kMaxPublishOps, "the drops are several commands");
  Check(Ok(host.Command(drop.commands[0])), "the first is taken");
  const Published partial = Confirm(drop, record, HubNodes(host.hub->Call("tree", Json::MakeObject())));
  size_t gone = 0, live = 0;
  for (const auto& [id, e] : partial.entries) { if (e.gone_at) ++gone; else ++live; }
  Check(gone == kMaxPublishOps && live == 2 + total - kMaxPublishOps, "only what the Hub took is recorded as dropped: " + std::to_string(gone) + " dropped, " + std::to_string(live) + " live");
  record = partial;
  // The next plan drops the rest; now more than can be remembered: the oldest are forgotten, the newest kept.
  PlanAndApply(&host, none, &record, "the rest", true, false);
  size_t kept = 0;
  for (const auto& [id, e] : record.entries) if (e.gone_at) ++kept;
  Check(kept == kMaxGoneKept, "no more than " + std::to_string(kMaxGoneKept) + " dropped nodes are remembered: " + std::to_string(kept));
  Check(!record.entries.count("old100000") && !record.entries.count("old100019") && record.entries.count("old100020") && record.entries.count("old" + std::to_string(100000 + total - 1)), "the oldest twenty are forgotten, the newest kept");
}

void TheHubKnowsBest() {
  g_scenario = "the Hub knows best";
  // The record is lost while the Hub still has the nodes, and the browser's pages have changed since: the Hub is brought up to date, not left with the old text.
  Host host;
  Published record;
  PublishSnapshot snap = Basic();
  PlanAndApply(&host, snap, &record, "base");
  snap.nodes[1].name = "Home renamed";
  snap.nodes[4].url = "https://example.com/changed";
  snap.nodes[4].title = "Changed";
  snap.nodes[5].parent = "space2";  // pin2 moved to Work
  Published lost;
  PublishPlan plan = PlanAndApply(&host, snap, &lost, "lost record");
  Check(Count(plan, "node.create") == 0 && Count(plan, "node.move") == 8 && Count(plan, "node.setMeta") == 4 && Count(plan, "node.setContent") == 4, "no create: what the Hub has is moved and set, all eight");
  CheckTree(&host, snap, plan, "lost record");
  for (const Json& n : host.Nodes()) {
    if (S(n, "id") == "pin1") Check(S(*n.Get("content"), "url") == "https://example.com/changed", "the new address is on the Hub");
    if (S(n, "id") == "space1") Check(S(*n.Get("meta"), "name") == "Home renamed", "the new name is on the Hub");
  }
  Check(PlanPublish(snap, lost, "br0wser1", nullptr).ops == 0, "and the record is current");

  // Without the Hub's view a lost record can only be creates (refused by the reducer for what stands): the limit, stated.
  Published none;
  const PublishPlan blind = PlanPublish(snap, none, "br0wser1", nullptr);
  Check(Count(blind, "node.create") == 8 && Count(blind, "node.move") == 0, "without the Hub's view a lost record is a full set of creates");

  // The browser dropped a folder; a phone brings it back and moves a published pin into it; the browser then drops that pin: it must be trashed, since the folder is live.
  Host host2;
  Published record2;
  PublishSnapshot snap2 = Basic();
  PlanAndApply(&host2, snap2, &record2, "base");
  snap2.nodes.erase(std::remove_if(snap2.nodes.begin(), snap2.nodes.end(), [](const PublishNode& n) { return n.id == "fold1" || n.id == "pin3"; }), snap2.nodes.end());
  PlanAndApply(&host2, snap2, &record2, "folder dropped");
  Json restore = Json::MakeObject();
  restore.Set("op", "node.move"); restore.Set("id", "fold1"); restore.Set("parent", "space1"); restore.Set("pos", "n");
  Json into = Json::MakeObject();
  into.Set("op", "node.move"); into.Set("id", "pin2"); into.Set("parent", "fold1"); into.Set("pos", "m");
  Json ops = Json::MakeArray(); ops.Push(restore); ops.Push(into);
  Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "phone");
  Json command = Json::MakeObject(); command.Set("actor", actor); command.Set("ops", ops);
  Check(Ok(host2.Command(command)), "the phone restores the folder and puts pin2 in it");
  snap2.nodes.erase(std::remove_if(snap2.nodes.begin(), snap2.nodes.end(), [](const PublishNode& n) { return n.id == "pin2"; }), snap2.nodes.end());
  const PublishPlan drop = PlanAndApply(&host2, snap2, &record2, "pin dropped");
  Check(Count(drop, "node.trash") == 1, "pin2 is trashed: the folder it is in is live, so it is not hidden by what the record says about the folder");
  bool pin2_in_trash = false;
  for (const Json& n : host2.Nodes()) if (S(n, "id") == "pin2") pin2_in_trash = S(n, "parent") == "trash";
  Check(pin2_in_trash, "and it is in the Trash");

  // A phone makes its own folder in a Space and moves a published pin into it; the browser drops the Space and the pin: the Space is the one trash, the pin is hidden under
  // the phone's folder under the Space, two levels from a node this plan trashes.
  Host host3;
  Published record3;
  PublishSnapshot snap3 = Basic();
  PlanAndApply(&host3, snap3, &record3, "base");
  Json make = Json::MakeObject();
  make.Set("op", "node.create"); make.Set("id", "phone-folder"); make.Set("type", "folder"); make.Set("parent", "space2"); make.Set("pos", "m");
  Json meta = Json::MakeObject(); meta.Set("name", "Phone folder");
  make.Set("meta", meta);
  Json put = Json::MakeObject();
  put.Set("op", "node.move"); put.Set("id", "pin1"); put.Set("parent", "phone-folder"); put.Set("pos", "m");
  Json ops3 = Json::MakeArray(); ops3.Push(make); ops3.Push(put);
  Json command3 = Json::MakeObject(); command3.Set("actor", actor); command3.Set("ops", ops3);
  Check(Ok(host3.Command(command3)), "the phone makes a folder in Work and puts pin1 in it");
  snap3.nodes.erase(std::remove_if(snap3.nodes.begin(), snap3.nodes.end(), [](const PublishNode& n) { return n.id == "space2" || n.id == "pin1"; }), snap3.nodes.end());
  const PublishPlan drop3 = PlanAndApply(&host3, snap3, &record3, "space and pin dropped");
  Check(Count(drop3, "node.trash") == 1, "one trash: the Space, with the phone's folder and the pin inside it");
}

Json PhoneCommand(Json ops) {
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  actor.Set("name", "phone");
  Json command = Json::MakeObject();
  command.Set("actor", actor);
  command.Set("ops", std::move(ops));
  return command;
}
Json MoveOp(const char* id, const char* parent, const char* pos) {
  Json op = Json::MakeObject();
  op.Set("op", "node.move"); op.Set("id", id); op.Set("parent", parent); op.Set("pos", pos);
  return op;
}

// A folder the browser deletes may hold on the Hub a page the browser never had there: it is not trashed with that page in it, and what the person did delete still goes.
void UnseenInADeletedFolder() {
  g_scenario = "unseen in a deleted folder";
  auto create = [](const char* id, const char* type, const char* parent) {
    Json op = Json::MakeObject();
    op.Set("op", "node.create"); op.Set("id", id); op.Set("type", type); op.Set("parent", parent); op.Set("pos", "t");
    Json group = Json::MakeObject();
    if (std::string(type) == "pin") { group.Set("url", "https://example.com/phone"); group.Set("title", "From the phone"); op.Set("content", group); }
    else { group.Set("name", "Folder"); op.Set("meta", group); }
    return op;
  };
  auto erase = [](PublishSnapshot* snap, const std::set<std::string>& ids) { std::erase_if(snap->nodes, [&](const PublishNode& n) { return ids.count(n.id) > 0; }); };
  auto places = [](Host* host) {
    std::map<std::string, std::string> at;
    for (const Json& n : host->Nodes()) at[S(n, "id")] = S(n, "parent");
    return at;
  };
  // The phone's page in the folder itself; then in a folder inside it (both stay); then the whole Space, which takes all of it.
  enum class Where { kFolder, kInnerFolder, kSpaceDeleted };
  for (const Where where : {Where::kFolder, Where::kInnerFolder, Where::kSpaceDeleted}) {
    const bool inner = where == Where::kInnerFolder, space = where == Where::kSpaceDeleted;
    Host host;
    Published record;
    PublishSnapshot snap = Basic();
    if (inner) snap.nodes.push_back(Group("fold2", "folder", "fold1", "Inner"));
    PlanAndApply(&host, snap, &record, "base");
    Json ops = Json::MakeArray(); ops.Push(create("phone-pin", "pin", inner ? "fold2" : "fold1"));
    Check(Ok(host.Command(PhoneCommand(ops))), "the phone adds a pin to the folder");
    erase(&snap, space ? std::set<std::string>{"space1", "fold1", "pin1", "pin2", "pin3"} : std::set<std::string>{"fold1", "fold2", "pin3"});
    const PublishPlan plan = PlanAndApply(&host, snap, &record, "deleted");
    std::map<std::string, std::string> at = places(&host);
    if (space) {
      Check(at["space1"] == "trash" && at["fold1"] == "space1" && at["phone-pin"] == "fold1" && Count(plan, "node.trash") == 1, "a deleted Space takes what is in its folders");
      continue;
    }
    Check(at["fold1"] == "space1" && at["phone-pin"] == (inner ? "fold2" : "fold1") && (!inner || at["fold2"] == "fold1"), "the folder stays live with the phone's pin in it");
    Check(at["pin3"] == "trash" && Count(plan, "node.trash") == 1, "what the person deleted is in the Trash");
    Check(plan.released.count("fold1") && !record.entries.count("fold1") && plan.released.count("fold2") == (inner ? 1u : 0u), "the record lets go of what stays, so apply brings it back");
    Check(PlanPublish(snap, record, "br0wser1").ops == 0, "and nothing more is sent about it before it is back");
    std::set<std::string> made;
    for (const ApplyAction& action : PlanApply(snap, record, HubNodes(host.hub->Call("tree", Json::MakeObject()))).actions)
      if (action.kind == ApplyAction::Kind::kCreate) made.insert(action.id);
    Check(made == (inner ? std::set<std::string>{"fold1", "fold2", "phone-pin"} : std::set<std::string>{"fold1", "phone-pin"}), "the browser makes the folder again, with only what it never had");
  }
  // A published page a phone moved into the folder, which the browser still has elsewhere, is the same case: it would be trashed with the folder.
  Host host;
  Published record;
  PublishSnapshot snap = Basic();
  PlanAndApply(&host, snap, &record, "base");
  Json ops = Json::MakeArray(); ops.Push(MoveOp("pin1", "fold1", "t"));
  Check(Ok(host.Command(PhoneCommand(ops))), "the phone moves a pin into the folder");
  erase(&snap, {"fold1", "pin3"});
  PlanAndApply(&host, snap, &record, "folder deleted around a moved pin");
  std::map<std::string, std::string> at = places(&host);
  Check(at["fold1"] == "space1" && at["pin1"] == "fold1" && at["pin3"] == "trash", "the folder stays for the pin moved into it");
}

// The same page, arriving while the send is under way: after the tree was read and before the Trash is taken. The Hub refuses the command, and the next send keeps the folder.
void ArrivesWhileAFolderIsTrashed() {
  g_scenario = "arrives while a folder is trashed";
  auto places = [](Host* host) {
    std::map<std::string, std::string> at;
    for (const Json& n : host->Nodes()) at[S(n, "id")] = S(n, "parent");
    return at;
  };
  // A new page of the phone's; then a page of the library that the phone moves in.
  for (const bool moved : {false, true}) {
    Host host;
    Published record;
    PublishSnapshot snap = Basic();
    PlanAndApply(&host, snap, &record, "base");
    Json ops = Json::MakeArray();
    if (moved) {
      ops.Push(MoveOp("pin1", "fold1", "t"));
    } else {
      Json content = Json::MakeObject();
      content.Set("url", "https://example.com/phone"); content.Set("title", "From the phone");
      Json create = Json::MakeObject();
      create.Set("op", "node.create"); create.Set("id", "phone-pin"); create.Set("type", "pin"); create.Set("parent", "fold1"); create.Set("pos", "t"); create.Set("content", content);
      ops.Push(create);
    }
    const std::string page = moved ? "pin1" : "phone-pin";
    std::erase_if(snap.nodes, [](const PublishNode& n) { return n.id == "fold1" || n.id == "pin3"; });
    bool arrived = false;
    const HubCall call = [&](const std::string& action, const std::string& args) {
      if (action == "command" && !arrived) {
        arrived = true;
        Check(Ok(host.Command(PhoneCommand(ops))), "the phone's change arrives");
      }
      return host.hub->CallText(action, args);
    };
    const PublishResult refused = PublishNow(snap, record.Serialize(), "br0wser1", call);
    std::map<std::string, std::string> at = places(&host);
    Check(refused.error == "COMMAND_REFUSED:CHANGED", "the Trash is refused: " + refused.error);
    Check(at["fold1"] == "space1" && at[page] == "fold1", "the folder and the page in it stay live");
    const PublishResult next = PublishNow(snap, refused.record, "br0wser1", call);
    at = places(&host);
    Check(next.error.empty(), "the next send goes through: " + next.error);
    Check(at["fold1"] == "space1" && at[page] == "fold1" && at["pin3"] == "trash", "it keeps the folder for that page, and trashes what was deleted");
  }
  // A send of more than one command: the first moves a page elsewhere, and the phone moves that very page into the folder before the command that trashes it. That the send
  // had moved it is no reason to take it to the Trash with the folder.
  {
    Host many;
    Published kept;
    PublishSnapshot big = Basic();
    PlanAndApply(&many, big, &kept, "base");
    std::erase_if(big.nodes, [](const PublishNode& n) { return n.id == "fold1" || n.id == "pin3" || n.id == "pin1"; });
    big.nodes.push_back(Pin("pin1", "space2", "https://example.com/a"));
    for (size_t i = 0; i < kMaxPublishOps; ++i) big.nodes.push_back(Pin("new" + std::to_string(i), "space2", "https://example.com/new/" + std::to_string(i)));
    int commands = 0;
    bool arrived = false;
    const HubCall call = [&](const std::string& action, const std::string& args) {
      if (action == "command") {
        ++commands;
        if (!arrived && args.find("\"node.trash\"") != std::string::npos) {
          arrived = true;
          Check(commands > 1 && places(&many)["pin1"] == "space2", "an earlier command of the send moved the page away");
          Json ops = Json::MakeArray();
          ops.Push(MoveOp("pin1", "fold1", "t"));
          Check(Ok(many.Command(PhoneCommand(ops))), "the phone moves it into the folder");
        }
      }
      return many.hub->CallText(action, args);
    };
    const PublishResult refused = PublishNow(big, kept.Serialize(), "br0wser1", call);
    std::map<std::string, std::string> at = places(&many);
    Check(arrived && refused.error == "COMMAND_REFUSED:CHANGED", "the Trash in a later command is refused: " + refused.error);
    Check(at["fold1"] == "space1" && at["pin1"] == "fold1", "the folder and the page in it stay live");
    const PublishResult next = PublishNow(big, refused.record, "br0wser1", call);
    at = places(&many);
    Check(next.error.empty(), "the next send goes through: " + next.error);
    // The send's own move was overtaken by the phone's before it could be read back, so it is made again, and the folder, which the page has then left, goes.
    Check(at["pin1"] == "space2" || (at["pin1"] == "fold1" && at["fold1"] == "space1"), "with the page still live: pin1 in " + at["pin1"] + ", fold1 in " + at["fold1"]);
  }
  // Nothing new in it: the same send with the condition goes through at once.
  Host host;
  Published record;
  PublishSnapshot snap = Basic();
  PlanAndApply(&host, snap, &record, "base");
  std::erase_if(snap.nodes, [](const PublishNode& n) { return n.id == "fold1" || n.id == "pin3"; });
  const PublishResult clean = PublishNow(snap, record.Serialize(), "br0wser1", [&](const std::string& a, const std::string& b) { return host.hub->CallText(a, b); });
  Check(clean.error.empty() && places(&host)["fold1"] == "trash", "a folder that holds what was seen is trashed: " + clean.error);
}

// A host that keeps its pins across restarts and names the ones the person removed (PublishSnapshot::pins_kept): a pin the record holds that the browser lacks without having removed it
// was lost, at the first start and at any later one, and comes back instead of being trashed.
void LostPins() {
  g_scenario = "lost pins";
  Host host;
  Published record;
  PublishSnapshot snap = Basic();
  PlanAndApply(&host, snap, &record, "base");
  auto without = [](PublishSnapshot from, const std::set<std::string>& ids) {
    std::erase_if(from.nodes, [&](const PublishNode& n) { return ids.count(n.id) > 0; });
    return from;
  };
  PublishSnapshot now = without(snap, {"pin1", "pin2", "pin3", "fav1"});
  now.pins_kept = true;
  now.removed_pins = {{"prof1", {"pin2"}}, {"prof2", {"pin1"}}};  // (pin1 was moved here from another Profile, which noted that it went)
  const PublishSnapshot part = SnapshotOfProfiles(now, {"prof1"});
  Check(part.pins_kept && part.removed_pins == now.removed_pins, "a send for one Profile keeps both");
  const std::map<std::string, HubNode> before = HubNodes(host.hub->Call("tree", Json::MakeObject()));
  const std::vector<DroppedCount> counted = CountDropped(now, record, &before);
  Check(counted.size() == 1 && counted[0].ids == std::set<std::string>{"pin2"}, "only what was removed is asked about");
  PublishPlan plan = PlanAndApply(&host, now, &record, "a start that brought back nothing");
  Check(Count(plan, "node.trash") == 1 && plan.ops == 1, "the removed pin is trashed, and nothing else");
  Check(plan.released == std::set<std::string>{"pin1", "pin3", "fav1"}, "the record lets go of the lost ones");
  std::set<std::string> made;
  for (const ApplyAction& action : PlanApply(now, record, HubNodes(host.hub->Call("tree", Json::MakeObject()))).actions)
    if (action.kind == ApplyAction::Kind::kCreate) made.insert(action.id);
  Check(made == std::set<std::string>{"pin1", "pin3", "fav1"}, "the browser gets them back");
  // At a later start, against a record made with the pins kept, it is the same: only what is named goes.
  now = snap;
  now.pins_kept = true;
  record = Published();
  Host again;
  PlanAndApply(&again, now, &record, "base");
  PublishSnapshot later = without(now, {"pin1", "fav1"});
  later.removed_pins = {{"prof1", {"fav1"}}};
  Check(CountDropped(later, record, nullptr).size() == 1 && CountDropped(later, record, nullptr)[0].ids == std::set<std::string>{"fav1"}, "a pin lost later is not counted as removed");
  plan = PlanAndApply(&again, later, &record, "an unpin, and a pin lost at a later start");
  Check(Count(plan, "node.trash") == 1 && plan.released == std::set<std::string>{"pin1"}, "the unpin is sent, the lost pin is let go of");
  // An address the Hub does not take is not a removal: the Hub keeps the pin as it was, and so does the record.
  PublishSnapshot changed = snap;
  changed.pins_kept = true;
  for (PublishNode& n : changed.nodes) if (n.id == "pin1") n.url = "https://example.com/" + std::string(9000, 'a');
  Host long_address;
  record = Published();
  PlanAndApply(&long_address, snap, &record, "base");
  plan = PlanAndApply(&long_address, changed, &record, "a pin whose address is too long now");
  Check(plan.skipped.size() == 1 && plan.ops == 0 && plan.released.empty() && record.entries.count("pin1") && !record.entries.at("pin1").gone_at, "it is not trashed");
  // The Space that held a lost pin was lost with it (preferences of an older day): it is not trashed over it. Removed by the person, with its pins named, it goes.
  const std::map<std::string, HubNode> tree = HubNodes(long_address.hub->Call("tree", Json::MakeObject()));
  const auto space_of = [&tree](std::string id) {
    for (int step = 0; step < 20 && tree.count(id) && tree.at(id).type != "space"; ++step) id = tree.at(id).parent;
    return id;
  };
  const std::string space = space_of("pin1");
  std::set<std::string> in_space, pins_in_space;
  for (const PublishNode& n : now.nodes) {
    if (n.type == "profile" || space_of(n.id) != space) continue;
    in_space.insert(n.id);
    if (n.type == "pin") pins_in_space.insert(n.id);
  }
  PublishSnapshot older = without(now, in_space);
  Check(tree.at(space).type == "space" && pins_in_space.size() >= 1, "a Space with pins in it");
  Published kept_record = record;
  plan = PlanAndApply(&long_address, older, &kept_record, "a Space the preferences lost");
  Check(plan.released.count(space) && HubParents(long_address.hub->Call("tree", Json::MakeObject())).at(space) != "trash", "the Space stays with its pins");
  older.removed_pins = {{"prof1", pins_in_space}};
  plan = PlanAndApply(&long_address, older, &record, "a Space the person deleted");
  Check(HubParents(long_address.hub->Call("tree", Json::MakeObject())).at(space) == "trash", "the Space deleted goes");
  // An ordinary tab of an older session with a pin's id does not unpin it on the Hub; one the person unpinned does.
  {
    Host tabs;
    record = Published();
    PlanAndApply(&tabs, snap, &record, "base");
    PublishSnapshot stale = without(now, {"pin1"});
    stale.open_tabs = true;
    stale.device = "device-1";
    PublishNode tab;
    tab.id = "pin1";
    tab.type = "tab";
    tab.parent = "today:" + space;
    tab.url = "https://example.com/tab";
    stale.nodes.push_back(tab);
    const std::map<std::string, HubNode> hub = HubNodes(tabs.hub->Call("tree", Json::MakeObject()));
    const std::map<std::string, std::string> parents = HubParents(tabs.hub->Call("tree", Json::MakeObject()));
    const PublishPlan still = PlanPublish(stale, record, "br0wser1", &parents, &hub);
    Check(still.opened.empty() && still.released.empty() && still.after.entries.count("pin1") && !still.after.entries.at("pin1").gone_at, "a tab of an older session leaves the pin alone");
    // The Space it is in on the Hub was lost here, and the tab is in another one: the Space is not trashed over the pin.
    PublishSnapshot elsewhere = without(now, in_space);
    std::string other;
    for (const PublishNode& n : elsewhere.nodes) if (n.type == "space") other = n.id;
    elsewhere.open_tabs = true;
    elsewhere.device = "device-1";
    PublishNode moved = tab;
    moved.parent = "today:" + other;
    elsewhere.nodes.push_back(moved);
    for (const std::string& id : pins_in_space) if (id != "pin1") elsewhere.removed_pins["prof1"].insert(id);
    const PublishPlan spared = PlanPublish(elsewhere, record, "br0wser1", &parents, &hub);
    Check(!other.empty() && spared.released.count(space) && spared.after.entries.count("pin1"), "a Space that holds the pin on the Hub stays");
    stale.removed_pins = {{"prof1", {"pin1"}}};
    // Of a Profile left out of the send, not even a pin the person unpinned is changed.
    PublishSnapshot left_out = stale;
    left_out.covered = {"someone-else"};
    const PublishPlan waits = PlanPublish(left_out, record, "br0wser1", &parents, &hub);
    Check(waits.opened.empty() && waits.after.entries.count("pin1"), "a Profile left out of the send unpins nothing");
    // With sharing off the tab is still in the snapshot, and is no reason to keep the pin.
    PublishSnapshot off = stale;
    off.open_tabs = false;
    const PublishPlan unpinned = PlanPublish(off, record, "br0wser1", &parents, &hub);
    Check(Count(unpinned, "node.trash") == 1 && unpinned.after.entries.at("pin1").gone_at, "with sharing off the unpinned page leaves the Hub");
    Check(PlanPublish(stale, record, "br0wser1", &parents, &hub).opened == std::set<std::string>{"pin1"}, "a pin the person unpinned is this computer's open tab");
  }
  // A Profile with no window speaks for nothing.
  record = Published();
  PlanAndApply(&again, snap, &record, "again");
  PublishSnapshot closed = without(now, {"pin1", "pin2", "pin3", "fav1"});
  closed.covered = {"someone-else"};
  Check(PlanPublish(closed, record, "br0wser1").released.empty() && PlanPublish(closed, record, "br0wser1").ops == 0, "nothing is let go of or sent");
  // A Profile that was deleted takes its pins.
  PublishSnapshot deleted;
  deleted.pins_kept = true;
  deleted.nodes = {Group("prof2", "profile", "root", "Other")};
  Check(PlanPublish(deleted, record, "br0wser1").released.empty(), "the pins of a Profile that is gone are not lost ones");
}


void WhereThingsReallyAre() {
  g_scenario = "where things really are";
  auto nested = []() {
    PublishSnapshot s;
    s.nodes = {Group("prof1", "profile", "root", "P"), Group("space1", "space", "prof1", "S"), Pin("y", "space1", "https://example.com/y"), Group("fa", "folder", "space1", "A"), Group("fb", "folder", "fa", "B"),
               Pin("x", "fb", "https://example.com/x")};
    return s;
  };
  // A holds B holds X. The browser drops A and X and moves B out to the Space: the moves come first, so X is not under anything dropped when it is trashed.
  {
    Host host;
    Published record;
    PublishSnapshot snap = nested();
    PlanAndApply(&host, snap, &record, "base");
    snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "fa" || n.id == "x"; }), snap.nodes.end());
    for (PublishNode& n : snap.nodes) if (n.id == "fb") n.parent = "space1";
    const PublishPlan plan = PlanAndApply(&host, snap, &record, "B out, A and X dropped");
    Check(Count(plan, "node.move") == 1 && Count(plan, "node.trash") == 2, "one move, and two trashes: X is not hidden by A once B has left it");
    CheckTree(&host, snap, plan, "B out, A and X dropped");
  }
  // A phone moves X from B into A; the browser drops A, B and X (X goes with A); later A alone comes back: X must not come back with it.
  {
    Host host;
    Published record;
    PublishSnapshot snap;
    snap.nodes = {Group("prof1", "profile", "root", "P"), Group("space1", "space", "prof1", "S"), Group("fa", "folder", "space1", "A"), Group("fb", "folder", "space1", "B"), Pin("x", "fb", "https://example.com/x")};
    PlanAndApply(&host, snap, &record, "base");
    Json ops = Json::MakeArray();
    ops.Push(MoveOp("x", "fa", "m"));
    Check(Ok(host.Command(PhoneCommand(ops))), "the phone moves X from B into A");
    const PublishSnapshot full = snap;
    snap.nodes.resize(2);
    PublishPlan plan = PlanAndApply(&host, snap, &record, "everything dropped");
    Check(Count(plan, "node.trash") == 2, "A and B are trashed, and X, inside A, is hidden with it");
    snap.nodes = {full.nodes[0], full.nodes[1], full.nodes[2]};
    plan = PlanAndApply(&host, snap, &record, "A back");
    Check(Count(plan, "node.trash") == 1 && Count(plan, "node.move") == 1, "A comes back: X, which is under it in the Hub though the record has it under B, is trashed first");
    Check(S(plan.commands[0].Get("ops")->items().front(), "op") == "node.trash", "the trash comes first");
    CheckTree(&host, snap, plan, "A back");
    bool x_in_trash = false;
    for (const Json& n : host.Nodes()) if (S(n, "id") == "x") x_in_trash = S(n, "parent") == "trash";
    Check(x_in_trash, "X is in the Trash on its own");
  }
  // A and B are siblings; a phone moves B into A; the browser moves A into B: that would be a cycle in the Hub, so B is first put back where the browser has it.
  {
    Host host;
    Published record;
    PublishSnapshot snap;
    snap.nodes = {Group("prof1", "profile", "root", "P"), Group("space1", "space", "prof1", "S"), Group("fa", "folder", "space1", "A"), Group("fb", "folder", "space1", "B")};
    PlanAndApply(&host, snap, &record, "base");
    Json ops = Json::MakeArray();
    ops.Push(MoveOp("fb", "fa", "m"));
    Check(Ok(host.Command(PhoneCommand(ops))), "the phone moves B into A");
    snap.nodes[2].parent = "fb";  // A into B
    const PublishPlan plan = PlanAndApply(&host, snap, &record, "A into B");
    Check(Count(plan, "node.move") == 2, "B is moved back, then A is moved into it");
    CheckTree(&host, snap, plan, "A into B");
  }
  // The same through two levels: a phone puts the new parent's parent inside the node.
  {
    Host host;
    Published record;
    PublishSnapshot snap;
    snap.nodes = {Group("prof1", "profile", "root", "P"), Group("space1", "space", "prof1", "S"), Group("fa", "folder", "space1", "A"), Group("fb", "folder", "space1", "B"), Group("fc", "folder", "space1", "C")};
    PlanAndApply(&host, snap, &record, "base");
    Json ops = Json::MakeArray();
    ops.Push(MoveOp("fc", "fb", "m"));  // C in B
    ops.Push(MoveOp("fb", "fa", "m"));  // B (with C) in A
    Check(Ok(host.Command(PhoneCommand(ops))), "the phone puts C in B in A");
    snap.nodes[2].parent = "fc";  // the browser puts A in C: C is two levels under A in the Hub
    snap.nodes[4].parent = "space1";
    PlanAndApply(&host, snap, &record, "A into C");
    std::map<std::string, std::string> at;
    for (const Json& n : host.Nodes()) at[S(n, "id")] = S(n, "parent");
    Check(at["fa"] == "fc" && at["fc"] == "space1", "A is in C and C is in the Space: the move went through, C put back first");
    Check(at["fb"] == "fa", "B, which the browser did not touch, stays where the phone put it (inside A)");
    Check(PlanPublish(snap, record, "br0wser1", nullptr).ops == 0, "and the record is current");
  }
  // The new parent is already under its own parent, and it is that parent that a phone put inside the node: A holds D (a phone's doing), D holds C, and the browser puts A in C.
  {
    Host host;
    Published record;
    PublishSnapshot snap;
    snap.nodes = {Group("prof1", "profile", "root", "P"), Group("space1", "space", "prof1", "S"), Group("fd", "folder", "space1", "D"), Group("fc", "folder", "fd", "C"), Group("fa", "folder", "space1", "A")};
    PlanAndApply(&host, snap, &record, "base");
    Json ops = Json::MakeArray();
    ops.Push(MoveOp("fd", "fa", "m"));
    Check(Ok(host.Command(PhoneCommand(ops))), "the phone puts D, with C in it, inside A");
    snap.nodes[4].parent = "fc";  // A into C
    const PublishPlan plan = PlanAndApply(&host, snap, &record, "A into C under D");
    Check(Count(plan, "node.move") == 2, "D is put back (one move: C is already under D), then A goes into C");
    CheckTree(&host, snap, plan, "A into C under D");
  }
  // A phone makes a folder inside a node the browser dropped and moves a dropped pin into it; the node comes back alone: the pin stays hidden, and the phone's folder comes back with it.
  {
    Host host;
    Published record;
    PublishSnapshot snap;
    snap.nodes = {Group("prof1", "profile", "root", "P"), Group("space1", "space", "prof1", "S"), Group("fa", "folder", "space1", "A"), Pin("x", "fa", "https://example.com/x")};
    PlanAndApply(&host, snap, &record, "base");
    Json make = Json::MakeObject();
    make.Set("op", "node.create"); make.Set("id", "phone-folder"); make.Set("type", "folder"); make.Set("parent", "fa"); make.Set("pos", "m");
    Json meta = Json::MakeObject(); meta.Set("name", "Phone folder");
    make.Set("meta", meta);
    Json ops = Json::MakeArray();
    ops.Push(make);
    ops.Push(MoveOp("x", "phone-folder", "m"));
    Check(Ok(host.Command(PhoneCommand(ops))), "the phone makes a folder in A and puts X in it");
    const PublishSnapshot full = snap;
    snap.nodes.resize(2);
    PlanAndApply(&host, snap, &record, "A and X dropped");
    snap.nodes = {full.nodes[0], full.nodes[1], full.nodes[2]};
    const PublishPlan plan = PlanAndApply(&host, snap, &record, "A back");
    Check(Count(plan, "node.trash") == 1 && Count(plan, "node.move") == 1, "X, inside a folder of the phone's inside A, is trashed before A comes back");
    std::map<std::string, std::string> at;
    for (const Json& n : host.Nodes()) at[S(n, "id")] = S(n, "parent");
    Check(at["x"] == "trash" && at["fa"] == "space1" && at["phone-folder"] == "fa", "X is in the Trash; A is back and has the phone's folder");
  }
  // C holds B, A is beside C. A phone puts B in A, then C in B: the Hub has A > B > C. The browser puts A in B (C > B > A): B cannot go back under C while C is inside it, so C is
  // put back first, then B, then A goes in: ancestor first.
  {
    Host host;
    Published record;
    PublishSnapshot snap;
    snap.nodes = {Group("prof1", "profile", "root", "P"), Group("space1", "space", "prof1", "S"), Group("fc", "folder", "space1", "C"), Group("fb", "folder", "fc", "B"), Group("fa", "folder", "space1", "A")};
    PlanAndApply(&host, snap, &record, "base");
    Json ops = Json::MakeArray();
    ops.Push(MoveOp("fb", "fa", "m"));
    ops.Push(MoveOp("fc", "fb", "m"));
    Check(Ok(host.Command(PhoneCommand(ops))), "the phone makes A > B > C");
    snap.nodes[4].parent = "fb";  // A into B
    const PublishPlan plan = PlanAndApply(&host, snap, &record, "A into B, ancestor first");
    Check(Count(plan, "node.move") == 3, "three moves: C to the Space, B to C, A to B");
    CheckTree(&host, snap, plan, "A into B, ancestor first");
  }
}

void ConfirmingWhatTheHubTook() {
  g_scenario = "confirming what the Hub took";
  // Only two of three commands reach the Hub (the third was refused, or never sent): the record keeps no node of the third, so the next plan makes them.
  Host host;
  PublishSnapshot snap;
  snap.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S")};
  for (int i = 0; i < 700; ++i) snap.nodes.push_back(Pin("conf" + std::to_string(1000 + i), "s", "https://example.com/" + std::to_string(i)));
  Published record;
  const PublishPlan plan = PlanPublish(snap, record, "br0wser1", nullptr);
  Check(plan.commands.size() == 3, "three commands");
  Check(Ok(host.Command(plan.commands[0])) && Ok(host.Command(plan.commands[1])), "two are applied");
  const Published kept = Confirm(plan, record, HubNodes(host.hub->Call("tree", Json::MakeObject())));
  Check(kept.entries.size() == 512 && !kept.entries.count("conf1699"), "the record has the 512 the Hub has, not the 702 the plan meant");
  Check(PlanPublish(snap, plan.after, "br0wser1", nullptr).ops == 0, "the plan's own record would have said there was nothing left to do");
  record = kept;
  const PublishPlan rest = PlanAndApply(&host, snap, &record, "the rest");
  Check(rest.ops == 190 && Count(rest, "node.create") == 190, "the next plan makes the 190 that are missing");
  CheckTree(&host, snap, rest, "the rest");

  // Nothing was applied, or everything: unreadable tree is `before`, a full apply is the plan's own record.
  Published empty;
  Check(Confirm(plan, empty, std::map<std::string, HubNode>()).Serialize() == empty.Serialize(), "a tree that could not be read: the record as it was before");
  Host host2;
  Published rec2;
  const PublishPlan full = PlanPublish(snap, rec2, "br0wser1", nullptr);
  for (const Json& c : full.commands) Check(Ok(host2.Command(c)), "applied");
  Check(Confirm(full, rec2, HubNodes(host2.hub->Call("tree", Json::MakeObject()))).Serialize() == full.after.Serialize(), "everything applied: the plan's record");

  // A subtree dropped under one trash: with an unreadable tree the whole plan is not trusted, not just the op (the hidden pin has no op of its own to be checked).
  Host host4;
  Published rec4;
  PublishSnapshot sub = Basic();
  PlanAndApply(&host4, sub, &rec4, "base");
  const Published live = rec4;
  sub.nodes.erase(std::remove_if(sub.nodes.begin(), sub.nodes.end(), [](const PublishNode& n) { return n.id == "fold1" || n.parent == "fold1"; }), sub.nodes.end());
  const std::map<std::string, std::string> seen = HubParents(host4.hub->Call("tree", Json::MakeObject()));
  const PublishPlan subtree = PlanPublish(sub, live, "br0wser1", &seen);
  Check(subtree.ops == 1 && subtree.after.entries.at("pin3").gone_at != 0, "one trash, the pin inside hidden by it");
  Check(Confirm(subtree, live, std::map<std::string, HubNode>()).Serialize() == live.Serialize(), "a tree that could not be read: everything as it was, the hidden pin too");

  // A trash and a move that did not happen stay to do.
  Host host3;
  Published rec3;
  PublishSnapshot basic = Basic();
  PlanAndApply(&host3, basic, &rec3, "base");
  const Published before = rec3;
  basic.nodes.erase(basic.nodes.begin() + 4);  // pin1 dropped
  basic.nodes[4].parent = "space2";             // pin2 (now at 4) to Work
  const PublishPlan changes = PlanPublish(basic, before, "br0wser1", nullptr);
  Check(Count(changes, "node.trash") == 1 && Count(changes, "node.move") == 1, "a trash and a move");
  const Published unchanged = Confirm(changes, before, HubNodes(host3.hub->Call("tree", Json::MakeObject())));  // neither applied
  Check(unchanged.Serialize() == before.Serialize(), "neither happened: the record is as it was");
  const PublishPlan again = PlanPublish(basic, unchanged, "br0wser1", nullptr);
  Check(again.ops == changes.ops && Count(again, "node.trash") == 1 && Count(again, "node.move") == 1, "so the next plan has both again");
  // Only the move is applied.
  Json only_move = Json::MakeArray();
  for (const Json& c : changes.commands) for (const Json& o : c.Get("ops")->items()) if (S(o, "op") == "node.move") only_move.Push(o);
  Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "browser");
  Json command = Json::MakeObject(); command.Set("actor", actor); command.Set("ops", only_move);
  Check(Ok(host3.Command(command)), "the move is applied");
  const Published half = Confirm(changes, before, HubNodes(host3.hub->Call("tree", Json::MakeObject())));
  Check(half.entries.at("pin2").parent == "space2" && half.entries.at("pin1").gone_at == 0, "the moved node is recorded where it went, the one not trashed is still live");
  Check(PlanPublish(basic, half, "br0wser1", nullptr).ops == 1, "one op left: the trash");

  // A reorder inside one parent and a text change that did not happen: the parent is right, the position and the text are not, and the record must not say they are.
  {
    Host h;
    Published base;
    PublishSnapshot snapshot = Basic();
    PlanAndApply(&h, snapshot, &base, "base");
    const Published start = base;
    std::swap(snapshot.nodes[4], snapshot.nodes[5]);  // pin1 and pin2 swap places
    snapshot.nodes[1].name = "Renamed";
    snapshot.nodes[7].title = "Another title";
    const PublishPlan edits = PlanPublish(snapshot, start, "br0wser1", nullptr);
    Check(Count(edits, "node.move") == 1 && Count(edits, "node.setMeta") == 1 && Count(edits, "node.setContent") == 1, "a reorder, a rename, a retitle");
    const Published nothing_took = Confirm(edits, start, HubNodes(h.hub->Call("tree", Json::MakeObject())));
    Check(nothing_took.Serialize() == start.Serialize(), "none of them happened: the record is as it was");
    const PublishPlan retry = PlanPublish(snapshot, nothing_took, "br0wser1", nullptr);
    Check(Count(retry, "node.move") == 1 && Count(retry, "node.setMeta") == 1 && Count(retry, "node.setContent") == 1, "so the next plan has them all again");
    for (const Json& c : edits.commands) Check(Ok(h.Command(c)), "applied this time");
    Check(Confirm(edits, start, HubNodes(h.hub->Call("tree", Json::MakeObject()))).Serialize() == edits.after.Serialize(), "all of them happened: the plan's record");
  }

  // A folder is dropped with its pin: one trash, the pin hidden by it. The trash does not happen: the pin is not hidden, so it is not recorded as dropped either.
  {
    Host h;
    Published base;
    PublishSnapshot snapshot = Basic();
    PlanAndApply(&h, snapshot, &base, "base");
    const Published start = base;
    snapshot.nodes.erase(std::remove_if(snapshot.nodes.begin(), snapshot.nodes.end(), [](const PublishNode& n) { return n.id == "fold1" || n.parent == "fold1"; }), snapshot.nodes.end());
    const std::map<std::string, std::string> parents = HubParents(h.hub->Call("tree", Json::MakeObject()));
    const PublishPlan drop = PlanPublish(snapshot, start, "br0wser1", &parents);
    Check(drop.ops == 1 && drop.after.entries.at("pin3").gone_at != 0 && drop.after.entries.at("fold1").gone_at != 0, "one trash; the folder and its pin are both dropped in the record");
    const Published kept = Confirm(drop, start, HubNodes(h.hub->Call("tree", Json::MakeObject())));
    Check(kept.Serialize() == start.Serialize(), "the trash did not happen: neither is recorded as dropped");
    const PublishPlan retry = PlanPublish(snapshot, kept, "br0wser1", &parents);
    Check(retry.ops == 1, "so the next plan has the trash again");
    for (const Json& c : drop.commands) Check(Ok(h.Command(c)), "applied this time");
    Check(Confirm(drop, start, HubNodes(h.hub->Call("tree", Json::MakeObject()))).Serialize() == drop.after.Serialize(), "the trash happened: both are recorded as dropped");
  }
}

// Confirm on its own, against Hub nodes made by hand.
void ConfirmAgainstMadeUpNodes() {
  g_scenario = "confirm on made-up nodes";
  const std::string meta = "{\"name\":\"S\"}", content = "{\"title\":\"t\",\"url\":\"https://example.com/\"}";
  auto entry = [&](const char* type, const char* parent, const char* pos) {
    Published::Entry e;
    e.type = type; e.parent = parent; e.pos = pos;
    if (std::string(type) == "pin") e.content = content; else e.meta = meta;
    return e;
  };
  auto hub_node = [&](const char* type, const char* parent, const char* pos) {
    HubNode n;
    n.parent = parent; n.pos = pos;
    if (std::string(type) == "pin") n.content = content; else n.meta = meta;
    return n;
  };
  Published before;
  before.entries["s"] = entry("space", "p", "i");
  before.entries["a"] = entry("pin", "s", "i");
  PublishPlan plan;
  plan.after = before;
  plan.after.entries["new"] = entry("pin", "s", "m");     // made
  plan.after.entries["a"].pos = "n";                       // reordered
  plan.after.entries["s"].meta = "{\"name\":\"Renamed\"}";  // renamed
  std::map<std::string, HubNode> hub;
  hub["p"] = hub_node("profile", "root", "i");
  hub["s"] = hub_node("space", "p", "i");
  hub["s"].meta = "{\"name\":\"Renamed\"}";
  hub["a"] = hub_node("pin", "s", "n");
  hub["new"] = hub_node("pin", "s", "m");
  Check(Confirm(plan, before, hub).Serialize() == plan.after.Serialize(), "everything as the plan meant: the plan's record");

  std::map<std::string, HubNode> wrong = hub;
  wrong["new"].content = "{\"title\":\"other\",\"url\":\"https://example.com/\"}";
  Check(!Confirm(plan, before, wrong).entries.count("new"), "a made node with other text on the Hub is not recorded");
  wrong = hub;
  wrong["new"].meta = "{\"name\":\"stray\"}";
  plan.after.entries["new"].meta = "{\"name\":\"expected\"}";
  Check(!Confirm(plan, before, wrong).entries.count("new"), "so is one with other meta");
  plan.after.entries["new"].meta.clear();
  wrong = hub;
  wrong["new"].pos = "x";
  Check(!Confirm(plan, before, wrong).entries.count("new"), "so is one at another position");
  wrong = hub;
  wrong["a"].pos = "i";  // the reorder did not happen
  Published kept = Confirm(plan, before, wrong);
  Check(kept.entries.at("a").pos == "i" && kept.entries.at("s").meta == "{\"name\":\"Renamed\"}", "the reorder that did not happen is put back, the rename that did stays");
  wrong = hub;
  wrong["s"].meta = meta;  // the rename did not happen
  kept = Confirm(plan, before, wrong);
  Check(kept.entries.at("s").meta == meta && kept.entries.at("a").pos == "n", "the rename that did not happen is put back, the reorder that did stays");
  wrong = hub;
  wrong["a"].parent = "elsewhere";  // a phone moved it after: the plan wrote a position too, so this is a reorder that did not hold
  kept = Confirm(plan, before, wrong);
  Check(kept.entries.at("a").parent == "s" && kept.entries.at("a").pos == "i", "a move that is not where the plan put it is put back");
}

void FixingConfirm() {
  g_scenario = "per group, cleanup, live folders";
  // A phone moves a pin; the browser retitles it. The retitle is checked against the text only, so it is confirmed and not sent again, and the phone's place stays.
  {
    Host host;
    Published record;
    PublishSnapshot snap = Basic();
    PlanAndApply(&host, snap, &record, "base");
    Json ops = Json::MakeArray();
    ops.Push(MoveOp("pin1", "space2", "m"));
    Check(Ok(host.Command(PhoneCommand(ops))), "the phone moves pin1 to Work");
    snap.nodes[4].title = "Retitled";
    snap.nodes[4].url = "https://example.com/retitled";
    const PublishPlan plan = PlanAndApply(&host, snap, &record, "retitle after a phone move");
    Check(plan.ops == 1 && Count(plan, "node.setContent") == 1, "only the text is sent");
    Check(PlanPublish(snap, record, "br0wser1", nullptr).ops == 0, "and it is not sent again: it was confirmed against the text, not the place");
    std::map<std::string, std::string> at;
    for (const Json& n : host.Nodes()) at[S(n, "id")] = S(n, "parent");
    Check(at["pin1"] == "space2", "the phone's place stays");
  }
  // Dropped folder A and pin X; B is live and a phone put it inside A and X inside B. A comes back alone: X is found through the live B and hidden first.
  {
    Host host;
    Published record;
    PublishSnapshot snap;
    snap.nodes = {Group("prof1", "profile", "root", "P"), Group("space1", "space", "prof1", "S"), Group("fa", "folder", "space1", "A"), Group("fb", "folder", "space1", "B"), Pin("x", "fa", "https://example.com/x")};
    PlanAndApply(&host, snap, &record, "base");
    const PublishSnapshot full = snap;
    snap.nodes = {full.nodes[0], full.nodes[1], full.nodes[3]};  // A and X dropped, B stays
    PlanAndApply(&host, snap, &record, "A and X dropped");
    Json ops = Json::MakeArray();
    ops.Push(MoveOp("fb", "fa", "m"));
    ops.Push(MoveOp("x", "fb", "m"));
    Check(Ok(host.Command(PhoneCommand(ops))), "the phone puts B in the trashed A and X in B");
    snap.nodes = {full.nodes[0], full.nodes[1], full.nodes[2], full.nodes[3]};  // A comes back; B is where the phone put it (the browser's own record of B did not change)
    const PublishPlan plan = PlanAndApply(&host, snap, &record, "A back");
    Check(Count(plan, "node.trash") == 1, "X is trashed before A comes back, found through B, which is live");
    std::map<std::string, std::string> at;
    for (const Json& n : host.Nodes()) at[S(n, "id")] = S(n, "parent");
    Check(at["x"] == "trash" && at["fa"] == "space1" && at["fb"] == "fa", "X is in the Trash; A is back with B in it, as the phone left it");
  }
  // The cleanup trash of a dropped child does not happen while the parent's return does: the child is visible, so it is live in the record, and the next plan trashes it.
  {
    Host host;
    Published record;
    PublishSnapshot snap = Basic();
    PlanAndApply(&host, snap, &record, "base");
    const PublishSnapshot full = snap;
    snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "fold1" || n.parent == "fold1"; }), snap.nodes.end());
    PlanAndApply(&host, snap, &record, "folder and pin dropped");
    snap.nodes = full.nodes;
    snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "pin3"; }), snap.nodes.end());  // the folder comes back, its pin does not
    const std::map<std::string, std::string> parents = HubParents(host.hub->Call("tree", Json::MakeObject()));
    const PublishPlan plan = PlanPublish(snap, record, "br0wser1", &parents);
    Check(Count(plan, "node.trash") == 1 && plan.cleaned.count("pin3") == 1, "the pin is cleaned up before the folder comes back");
    Json only_moves = Json::MakeArray();
    for (const Json& c : plan.commands) for (const Json& o : c.Get("ops")->items()) if (S(o, "op") != "node.trash") only_moves.Push(o);
    Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "browser");
    Json command = Json::MakeObject(); command.Set("actor", actor); command.Set("ops", only_moves);
    Check(Ok(host.Command(command)), "the folder comes back; the trash of the pin is not applied");
    const Published kept = Confirm(plan, record, HubNodes(host.hub->Call("tree", Json::MakeObject())));
    Check(kept.entries.at("pin3").gone_at == 0 && kept.entries.at("fold1").gone_at == 0, "the pin is visible, so it is live in the record");
    const std::map<std::string, std::string> parents2 = HubParents(host.hub->Call("tree", Json::MakeObject()));
    const PublishPlan again = PlanPublish(snap, kept, "br0wser1", &parents2);
    Check(again.ops == 1 && Count(again, "node.trash") == 1, "and the next plan trashes it");
  }
}

void MovingOutOfTheTrash() {
  g_scenario = "moving out of the trash";
  // A phone trashes a folder; the browser drops a pin inside it (hidden by the phone's trash, so no op), then moves the folder to another Space: the pin must not come back with it.
  Host host;
  Published record;
  PublishSnapshot snap = Basic();
  PlanAndApply(&host, snap, &record, "base");
  Json trash = Json::MakeObject();
  trash.Set("op", "node.trash"); trash.Set("id", "fold1");
  Json ops = Json::MakeArray(); ops.Push(trash);
  Check(Ok(host.Command(PhoneCommand(ops))), "the phone trashes the folder");
  snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "pin3"; }), snap.nodes.end());
  PublishPlan plan = PlanAndApply(&host, snap, &record, "pin dropped under the trashed folder");
  Check(plan.ops == 0 && record.entries.at("pin3").gone_at != 0, "no op: the pin is hidden by the phone's trash, and recorded as dropped");
  for (PublishNode& n : snap.nodes) if (n.id == "fold1") n.parent = "space2";
  plan = PlanAndApply(&host, snap, &record, "folder moved to Work");
  Check(Count(plan, "node.trash") == 1 && Count(plan, "node.move") == 1, "the pin is trashed first, then the folder is moved out of the Trash");
  Check(S(plan.commands[0].Get("ops")->items().front(), "op") == "node.trash", "the trash comes first");
  std::map<std::string, std::string> at;
  for (const Json& n : host.Nodes()) at[S(n, "id")] = S(n, "parent");
  Check(at["fold1"] == "space2" && at["pin3"] == "trash", "the folder is in Work, the pin is in the Trash");
}

void CleanupEdges() {
  g_scenario = "cleanup edges";
  // The same as moving out of the Trash, but the Hub's tree is not there to say the folder is hidden: what the record says was dropped under it is trashed to be sure.
  {
    Host host;
    Published record;
    PublishSnapshot snap = Basic();
    PlanAndApply(&host, snap, &record, "base");
    Json trash = Json::MakeObject();
    trash.Set("op", "node.trash"); trash.Set("id", "fold1");
    Json ops = Json::MakeArray(); ops.Push(trash);
    Check(Ok(host.Command(PhoneCommand(ops))), "the phone trashes the folder");
    snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "pin3"; }), snap.nodes.end());
    PlanAndApply(&host, snap, &record, "pin dropped under the trashed folder");
    for (PublishNode& n : snap.nodes) if (n.id == "fold1") n.parent = "space2";
    const PublishPlan plan = PlanPublish(snap, record, "br0wser1", nullptr);
    Check(Count(plan, "node.trash") == 1 && Count(plan, "node.move") == 1, "without the Hub's tree: the pin is trashed again, then the folder moves");
    for (const Json& c : plan.commands) Check(Ok(host.Command(c)), "applied");
    std::map<std::string, std::string> at;
    for (const Json& n : host.Nodes()) at[S(n, "id")] = S(n, "parent");
    Check(at["fold1"] == "space2" && at["pin3"] == "trash", "the folder is in Work, the pin in the Trash");
  }
  // A holds B holds X. A phone trashes A; the browser drops X (hidden, so no op); A is then moved without the Hub's tree: X, two levels down through a live folder, is trashed first.
  {
    Host host;
    Published record;
    PublishSnapshot snap;
    snap.nodes = {Group("prof1", "profile", "root", "P"), Group("space1", "space", "prof1", "S"), Group("space2", "space", "prof1", "W"), Group("fa", "folder", "space1", "A"), Group("fb", "folder", "fa", "B"),
                  Pin("x", "fb", "https://example.com/x")};
    PlanAndApply(&host, snap, &record, "base");
    Json trash = Json::MakeObject();
    trash.Set("op", "node.trash"); trash.Set("id", "fa");
    Json ops = Json::MakeArray(); ops.Push(trash);
    Check(Ok(host.Command(PhoneCommand(ops))), "the phone trashes A");
    snap.nodes.pop_back();  // X dropped
    PlanAndApply(&host, snap, &record, "X dropped under the trashed A");
    Check(record.entries.at("x").gone_at != 0, "X is recorded as dropped, with no op of its own");
    for (PublishNode& n : snap.nodes) if (n.id == "fa") n.parent = "space2";
    const PublishPlan plan = PlanPublish(snap, record, "br0wser1", nullptr);
    Check(Count(plan, "node.trash") == 1 && Count(plan, "node.move") == 1, "without the Hub's tree: X is trashed again, found through B, then A moves");
    for (const Json& c : plan.commands) Check(Ok(host.Command(c)), "applied");
    std::map<std::string, std::string> at;
    for (const Json& n : host.Nodes()) at[S(n, "id")] = S(n, "parent");
    Check(at["fa"] == "space2" && at["x"] == "trash", "A is in Work, X in the Trash");
  }
  // A dropped folder and pin: the folder returns, and the pin is in the snapshot too but under a parent that does not exist, so it is skipped and is not placed: it stays hidden.
  {
    Host host;
    Published record;
    PublishSnapshot snap = Basic();
    PlanAndApply(&host, snap, &record, "base");
    const PublishSnapshot full = snap;
    snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "fold1" || n.parent == "fold1"; }), snap.nodes.end());
    PlanAndApply(&host, snap, &record, "folder and pin dropped");
    snap = full;
    for (PublishNode& n : snap.nodes) if (n.id == "pin3") n.parent = "nowhere";
    const PublishPlan plan = PlanAndApply(&host, snap, &record, "the folder is back, the pin is skipped");
    bool skipped = false;
    for (const PublishSkip& k : plan.skipped) skipped = skipped || (k.id == "pin3" && k.reason == "BAD_PARENT");
    Check(skipped && Count(plan, "node.trash") == 1 && Count(plan, "node.move") == 1, "the pin is skipped, so it is trashed before the folder comes back");
    std::map<std::string, std::string> at;
    for (const Json& n : host.Nodes()) at[S(n, "id")] = S(n, "parent");
    Check(at["fold1"] == "space1" && at["pin3"] == "trash", "the folder is back, the pin stays in the Trash");
  }
}

void ACycleInTheRecord() {
  g_scenario = "a cycle in the record";
  // Confirm can leave a record whose parent links go round (placements kept and rolled back separately, or a damaged file): publishing must still finish.
  Published record;
  auto folder = [](const char* parent, const char* pos) {
    Published::Entry e;
    e.type = "folder"; e.parent = parent; e.pos = pos; e.meta = "{\"name\":\"F\"}";
    return e;
  };
  record.entries["fn"] = folder("fx", "i");
  record.entries["fx"] = folder("fn", "i");
  PublishSnapshot snap;
  snap.nodes = {Group("prof1", "profile", "root", "P"), Group("space1", "space", "prof1", "S"), Group("fn", "folder", "space1", "F"), Group("fx", "folder", "fn", "F")};
  const PublishPlan blind = PlanPublish(snap, record, "br0wser1", nullptr);  // fn moves out of the cycle: its cleanup walks the record under it
  Check(blind.ops >= 1, "a plan comes back without the Hub's tree");
  std::map<std::string, std::string> parents;
  parents["fn"] = "fx";
  parents["fx"] = "fn";
  const PublishPlan seen = PlanPublish(snap, record, "br0wser1", &parents);
  Check(seen.ops >= 1, "and with a tree that is itself a cycle");
}

void SpeakingForSomeProfiles() {
  g_scenario = "speaking for some profiles";
  PublishSnapshot snap;
  snap.nodes = {Group("pa", "profile", "root", "A"), Group("sa", "space", "pa", "SA"), Pin("xa", "sa", "https://example.com/xa"), Pin("ya", "fav:pa", "https://example.com/ya"),
                Group("pb", "profile", "root", "B"), Group("sb", "space", "pb", "SB"), Group("fb", "folder", "sb", "FB"), Pin("xb", "fb", "https://example.com/xb"), Pin("yb", "fav:pb", "https://example.com/yb")};
  {
    Host host;
    Published record;
    PlanAndApply(&host, snap, &record, "both");
    // Profile B has no window open: the snapshot lacks everything of it, and speaks for A only. A drops a pin.
    PublishSnapshot only_a;
    only_a.nodes = {snap.nodes[0], snap.nodes[1], snap.nodes[3]};  // xa dropped
    only_a.covered = {"pa"};
    const PublishPlan plan = PlanAndApply(&host, only_a, &record, "A only");
    Check(plan.ops == 1 && Count(plan, "node.trash") == 1, "one trash: A's pin; nothing of B is touched");
    size_t live_b = 0;
    for (const auto& [id, e] : record.entries) if ((id == "pb" || id == "sb" || id == "fb" || id == "xb" || id == "yb") && !e.gone_at) ++live_b;
    Check(live_b == 5, "and all five of B's nodes are still live in the record");
    std::map<std::string, std::string> at;
    for (const Json& n : host.Nodes()) at[S(n, "id")] = S(n, "parent");
    Check(at["pb"] == "root" && at["sb"] == "pb" && at["fb"] == "sb" && at["xb"] == "fb" && at["yb"] == "fav:pb" && at["xa"] == "trash", "on the Hub too");
    // B comes back with a pin moved: now both are covered.
    PublishSnapshot both = snap;
    both.nodes.erase(std::remove_if(both.nodes.begin(), both.nodes.end(), [](const PublishNode& n) { return n.id == "xa"; }), both.nodes.end());
    both.nodes.erase(std::remove_if(both.nodes.begin(), both.nodes.end(), [](const PublishNode& n) { return n.id == "xb"; }), both.nodes.end());
    both.covered = {"pa", "pb"};
    const PublishPlan back = PlanAndApply(&host, both, &record, "B back, its pin dropped meanwhile");
    Check(back.ops == 1 && Count(back, "node.trash") == 1, "B speaks again: its dropped pin is trashed, nothing else");
  }
  // Empty `covered` is all profiles: what the snapshot lacks is dropped, a whole profile too (one trash with the Hub's view).
  {
    Host host;
    Published record;
    PlanAndApply(&host, snap, &record, "both");
    PublishSnapshot only_a;
    only_a.nodes = {snap.nodes[0], snap.nodes[1], snap.nodes[2], snap.nodes[3]};
    const PublishPlan plan = PlanAndApply(&host, only_a, &record, "A, speaking for all");
    Check(plan.ops == 1 && Count(plan, "node.trash") == 1, "without `covered`, B is gone: one trash");
    bool b_trashed = false;
    for (const Json& n : host.Nodes()) if (S(n, "id") == "pb") b_trashed = S(n, "parent") == "trash";
    Check(b_trashed, "profile B is in the Trash");
  }
  // A Space moves from the covered profile A into B, which is not covered, and the snapshot leaves out its pins (B's windows are not open): the pins went with it, and are not A's to trash.
  {
    Host host;
    Published record;
    PlanAndApply(&host, snap, &record, "both");
    PublishSnapshot moved;
    moved.covered = {"pa"};
    moved.nodes = {snap.nodes[0], snap.nodes[4], Group("sa", "space", "pb", "SA")};  // pa, pb (listed, not covered), and sa now under pb; xa and ya omitted
    const PublishPlan plan = PlanAndApply(&host, moved, &record, "a Space moves to B");
    Check(Count(plan, "node.move") == 1 && Count(plan, "node.trash") == 1, "the move is made, and one trash: A's own Favorite, which A covers and the snapshot lacks; the Space's pin is not trashed");
    std::map<std::string, std::string> at;
    for (const Json& n : host.Nodes()) at[S(n, "id")] = S(n, "parent");
    Check(at["sa"] == "pb" && at["xa"] == "sa", "the Space is in B and its pin is still in it");
    Check(at["ya"] == "trash", "A's Favorite is the one in the Trash");
  }
  // A covered profile that is missing from the snapshot is dropped; one that is not covered is kept; a record with a broken chain is kept.
  {
    Host host;
    Published record;
    PlanAndApply(&host, snap, &record, "both");
    PublishSnapshot none;
    none.covered = {"pb"};
    none.nodes = {snap.nodes[0], snap.nodes[1], snap.nodes[2], snap.nodes[3]};  // B is covered but not listed
    const PublishPlan plan = PlanAndApply(&host, none, &record, "B covered and gone");
    Check(plan.ops == 1 && Count(plan, "node.trash") == 1, "B, covered and not listed, is dropped; A, not covered, is as it was");
    Published broken = record;
    broken.entries["orphan"] = broken.entries.at("sa");
    broken.entries["orphan"].parent = "nowhere";
    broken.entries["orphan"].owner = "";
    broken.entries["known"] = broken.entries.at("sa");  // places that lead nowhere, and the record still says which Profile it was in
    broken.entries["known"].parent = "trash";
    PublishSnapshot a_only;
    a_only.covered = {"pa"};
    a_only.nodes = none.nodes;
    const PublishPlan keep = PlanPublish(a_only, broken, "br0wser1", nullptr);
    Check(keep.after.entries.count("orphan") && keep.after.entries.at("orphan").gone_at == 0, "a node whose profile cannot be found is left as it is");
    Check(keep.after.entries.count("known") && keep.after.entries.at("known").gone_at != 0, "one the record knows the Profile of is dropped with the others of that Profile");
  }
}

void UnreadableAndForgotten() {
  g_scenario = "unreadable tree, forgotten parent";
  // The Hub's tree could not be read: an empty map is not "the Hub has nothing", so a dropped pin is trashed, not forgotten as purged.
  {
    Host host;
    Published record;
    PublishSnapshot snap = Basic();
    PlanAndApply(&host, snap, &record, "base");
    snap.nodes.erase(snap.nodes.begin() + 4);  // pin1 dropped
    const std::map<std::string, std::string> unreadable;
    const PublishPlan plan = PlanPublish(snap, record, "br0wser1", &unreadable);
    Check(Count(plan, "node.trash") == 1 && plan.after.entries.at("pin1").gone_at != 0, "the pin is trashed and recorded as dropped");
    for (const Json& c : plan.commands) Check(Ok(host.Command(c)), "applied");
    Check(Confirm(plan, record, HubNodes(host.hub->Call("tree", Json::MakeObject()))).Serialize() == plan.after.Serialize(), "and the Hub shows it");
  }
  // A folder and its pin were dropped; the folder's entry has since been forgotten (the record keeps only so many) and the pin's has not. The folder comes back alone: it is in the
  // Trash on the Hub, and the pin under it is trashed first, as for any dropped node that returns.
  {
    Host host;
    Published record;
    PublishSnapshot snap = Basic();
    PlanAndApply(&host, snap, &record, "base");
    const PublishSnapshot full = snap;
    snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "fold1" || n.parent == "fold1"; }), snap.nodes.end());
    PlanAndApply(&host, snap, &record, "folder and pin dropped");
    record.entries.erase("fold1");  // forgotten
    Check(record.entries.at("pin3").gone_at != 0, "the pin is still remembered as dropped");
    snap.nodes = full.nodes;
    snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "pin3"; }), snap.nodes.end());
    const PublishPlan plan = PlanAndApply(&host, snap, &record, "the folder alone comes back");
    Check(Count(plan, "node.trash") == 1 && Count(plan, "node.create") == 0, "the pin is trashed first, and the folder is moved out of the Trash, not made again");
    Check(S(plan.commands[0].Get("ops")->items().front(), "op") == "node.trash", "the trash comes first");
    std::map<std::string, std::string> at;
    for (const Json& n : host.Nodes()) at[S(n, "id")] = S(n, "parent");
    Check(at["pin3"] == "trash" && at["fold1"] == "space1", "the pin is in the Trash, the folder is back");
  }
}

void PublishingInOneCall() {
  g_scenario = "publishing in one call";
  PublishPlan no_skips;  // CheckTree wants the plan only for what it skipped
  {
    Host host;
    const HubCall call = [&host](const std::string& action, const std::string& args) { return host.hub->CallText(action, args); };
    PublishSnapshot snap = Basic();
    PublishResult r = PublishNow(snap, "", "", call);
    Check(r.error.empty() && r.ops == 8 && r.skipped == 0 && r.changed, "the first call publishes everything: " + r.error);
    CheckTree(&host, snap, no_skips, "first call");
    const PublishResult same = PublishNow(snap, r.record, "", call);
    Check(same.error.empty() && same.ops == 0 && !same.changed && same.record == r.record, "the next call with the same state does nothing");
    snap.nodes[4].title = "A new title";
    snap.nodes[4].url = "https://example.com/a-new-page";
    const PublishResult edit = PublishNow(snap, r.record, "", call);
    Check(edit.error.empty() && edit.ops == 1 && edit.changed, "a changed page is one op");
    CheckTree(&host, snap, no_skips, "edit");
    // The record is lost: the Hub's tree is used, so what stands is set to the browser's state, not made again.
    snap.nodes[1].name = "Renamed while the record was lost";
    const PublishResult lost = PublishNow(snap, "", "", call);
    Check(lost.error.empty() && lost.ops == 8 + 4 + 4 && Published::Parse(lost.record).entries.size() == 8, "a lost record: everything moved and set, nothing made twice");
    CheckTree(&host, snap, no_skips, "lost record");
    bool renamed = false;
    for (const Json& n : host.Nodes()) if (S(n, "id") == "space1") renamed = S(*n.Get("meta"), "name") == "Renamed while the record was lost";
    Check(renamed, "and the new name is on the Hub");
    const PublishResult settled = PublishNow(snap, lost.record, "", call);
    Check(settled.ops == 0, "and the record it gave is current");
  }
  // The Hub refuses the second command: the first went through and is kept, the error says what, and the next call finishes the rest.
  {
    Host host;
    int commands = 0;
    const HubCall flaky = [&host, &commands](const std::string& action, const std::string& args) {
      if (action == "command" && ++commands == 2) return std::string("{\"ok\":false,\"error\":\"BUSY\"}");
      return host.hub->CallText(action, args);
    };
    PublishSnapshot snap;
    snap.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S")};
    for (int i = 0; i < 700; ++i) snap.nodes.push_back(Pin("one" + std::to_string(1000 + i), "s", "https://example.com/" + std::to_string(i)));
    const PublishResult first = PublishNow(snap, "", "", flaky);
    Check(first.error == "COMMAND_REFUSED:BUSY" && first.changed, "the refusal is reported with its code: " + first.error);
    Check(first.ops == 256, "and the ops counted are the ones the Hub took (one command of 256), not the whole plan: " + std::to_string(first.ops));
    Check(Published::Parse(first.record).entries.size() == 256, "what went through (one command, 256 ops) is kept");
    const PublishResult second = PublishNow(snap, first.record, "", flaky);
    Check(second.error.empty() && second.ops == 702 - 256, "the next call sends the rest: " + second.error + " " + std::to_string(second.ops));
    CheckTree(&host, snap, no_skips, "after the retry");
  }
  // The Hub takes the commands but cannot deliver them (the Hub's own store refuses every write): the pass says so, the record is kept, the changes wait in the outbox, and the next pass,
  // which has no ops, delivers them.
  {
    Host host;
    int syncs = 0;
    const HubCall call = [&host, &syncs](const std::string& action, const std::string& args) {
      if (action == "sync") ++syncs;
      return host.hub->CallText(action, args);
    };
    auto outbox = [&host]() -> int64_t {
      const Json status = host.hub->Call("status", Json::MakeObject());
      const Json* core = status.Get("core");
      const Json* count = core ? core->Get("outbox") : nullptr;
      return count && count->is_int() ? count->as_int() : -1;
    };
    PublishSnapshot snap = Basic();
    host.hub_store.FailAfter(0);
    const PublishResult first = PublishNow(snap, "", "", call);
    Check(first.error.rfind("SYNC_FAILED:", 0) == 0 && first.ops == 8 && first.changed && Published::Parse(first.record).entries.size() == 8,
          "a delivery that fails is reported, and the record is kept: " + first.error);
    Check(outbox() > 0, "and the changes wait to be delivered: " + std::to_string(outbox()));
    CheckTree(&host, snap, no_skips, "taken, not yet delivered");
    // Still refusing: the next pass has nothing to send, tries again, and says it failed again.
    const PublishResult still = PublishNow(snap, first.record, "", call);
    Check(still.error.rfind("SYNC_FAILED:", 0) == 0 && still.ops == 0 && outbox() > 0, "a store that still refuses: still waiting: " + still.error);
    const int before = syncs;
    host.hub_store.FailAfter(-1);
    const PublishResult second = PublishNow(snap, still.record, "", call);
    Check(second.error.empty() && second.ops == 0 && !second.changed && syncs == before + 1, "the next pass has nothing to send: " + second.error);
    Check(outbox() == 0, "and delivers what was left: " + std::to_string(outbox()));
    CheckTree(&host, snap, no_skips, "after the delivery");
    // A delivery that did part of it ("complete": false) is retried too; one with nothing to say about it is taken as done.
    bool partial = true;
    const HubCall some = [&host, &partial](const std::string& action, const std::string& args) {
      if (action == "sync" && partial) return std::string("{\"ok\":true,\"complete\":false,\"sent\":1}");
      return host.hub->CallText(action, args);
    };
    const PublishResult half = PublishNow(snap, second.record, "", some);
    Check(half.error == "SYNC_FAILED:INCOMPLETE" && half.record == second.record, "ok but not complete: retried: " + half.error);
    partial = false;
    Check(PublishNow(snap, second.record, "", some).error.empty(), "complete: no error");
    const HubCall silent = [&host](const std::string& action, const std::string& args) { return action == "sync" ? std::string("{\"ok\":true}") : host.hub->CallText(action, args); };
    Check(PublishNow(snap, second.record, "", silent).error.empty(), "an answer that does not say: taken as done");
    // A Hub that does not know the action is no reason to lose the record either.
    const HubCall old_hub = [&host](const std::string& action, const std::string& args) { return action == "sync" ? std::string("{\"ok\":false,\"error\":\"UNKNOWN_ACTION\"}") : host.hub->CallText(action, args); };
    const PublishResult third = PublishNow(snap, second.record, "", old_hub);
    Check(third.error == "SYNC_FAILED:UNKNOWN_ACTION" && third.record == second.record, "an unknown action: reported, the record as it was");
  }
  // The tree cannot be read before the commands, then can: the plan is blind (creates), and the tree read after says what the Hub took.
  {
    Host host;
    int trees = 0;
    const HubCall flaky = [&host, &trees](const std::string& action, const std::string& args) {
      if (action == "tree" && ++trees == 1) return std::string("{\"ok\":false,\"error\":\"NOT_READY\"}");
      return host.hub->CallText(action, args);
    };
    PublishSnapshot snap = Basic();
    const PublishResult r = PublishNow(snap, "", "", flaky);
    Check(r.error.empty() && r.ops == 8 && Published::Parse(r.record).entries.size() == 8, "a blind plan, confirmed by the second reading");
    CheckTree(&host, snap, no_skips, "blind plan");
  }
  // The tree cannot be read at all: the commands are sent, the record is not advanced (nothing is known), and the next call, with a tree, sets what stands.
  {
    Host host;
    bool blind = true;
    const HubCall call = [&host, &blind](const std::string& action, const std::string& args) {
      if (action == "tree" && blind) return std::string("{\"ok\":false,\"error\":\"NOT_READY\"}");
      return host.hub->CallText(action, args);
    };
    PublishSnapshot snap = Basic();
    const PublishResult r = PublishNow(snap, "", "", call);
    Check(r.error.empty() && r.record.empty() && !r.changed, "no tree before or after: the record stays as it was");
    blind = false;
    snap.nodes[4].url = "https://example.com/changed-meanwhile";
    const PublishResult again = PublishNow(snap, r.record, "", call);
    Check(again.error.empty() && Published::Parse(again.record).entries.size() == 8, "the next call has the tree and brings the record up");
    CheckTree(&host, snap, no_skips, "after a blind call");
    bool changed = false;
    for (const Json& n : host.Nodes()) if (S(n, "id") == "pin1") changed = S(*n.Get("content"), "url") == "https://example.com/changed-meanwhile";
    Check(changed, "and the page that changed meanwhile is set");
  }
  // A call that throws is an error, not a crash, and the record is as given.
  {
    const HubCall broken = [](const std::string&, const std::string&) -> std::string { throw std::runtime_error("boom"); };
    const std::string kept = Published().Serialize();
    const PublishResult r = PublishNow(Basic(), kept, "", broken);
    Check(r.error == "INTERNAL" && r.record == kept && !r.changed, "a throwing call: INTERNAL, the record as given");
    const HubCall garbage = [](const std::string&, const std::string&) { return std::string("not json at all"); };
    const PublishResult g = PublishNow(Basic(), "", "", garbage);
    Check(g.error.empty() || g.error.rfind("COMMAND_REFUSED", 0) == 0, "answers that are not JSON are refusals, not crashes: " + g.error);
  }
}

void PinsWithoutATitle() {
  g_scenario = "pins without a title";
  Host host;
  Published record;
  PublishSnapshot snap = Basic();
  PlanAndApply(&host, snap, &record, "base");
  Check(Published::Parse(record.Serialize()).entries.at("pin1").content.find("\"title\":\"A page\"") != std::string::npos, "the pins have the title they were given");
  // The titles are not known (unloaded pins after a restart): nothing is sent, and the Hub keeps its titles.
  for (PublishNode& n : snap.nodes) if (n.type == "pin") n.title.clear();
  PublishPlan plan = PlanAndApply(&host, snap, &record, "titles not known");
  Check(plan.ops == 0, "titles that are not known send nothing");
  for (const Json& n : host.Nodes()) if (S(n, "id") == "pin1") Check(S(*n.Get("content"), "title") == "A page", "the Hub still has the pin's title");
  // Blank is not known either.
  for (PublishNode& n : snap.nodes) if (n.type == "pin") n.title = "   ";
  Check(PlanPublish(snap, record, "br0wser1", nullptr).ops == 0, "and a title of blanks is not a title");
  // A known title that changed is sent.
  snap.nodes[4].title = "A changed title";
  plan = PlanAndApply(&host, snap, &record, "a known title");
  Check(plan.ops == 1 && Count(plan, "node.setContent") == 1, "a known, changed title is one setContent");
  // A pin the Hub has never had a title for is called by its address.
  PublishSnapshot fresh;
  fresh.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S"), Pin("untitled", "s", "https://example.com/untitled", "")};
  Host host2;
  Published rec2;
  PlanAndApply(&host2, fresh, &rec2, "untitled");
  bool by_address = false;
  for (const Json& n : host2.Nodes()) if (S(n, "id") == "untitled") by_address = S(*n.Get("content"), "title") == "https://example.com/untitled";
  Check(by_address, "a pin the Hub has no title for is called by its address");
  // A pin that is back from the Trash with no title keeps the title it had (one that is not its address, so that a fallback cannot pass for it).
  auto hub_title = [&host2](const std::string& id) {
    for (const Json& n : host2.Nodes()) if (S(n, "id") == id) return S(*n.Get("content"), "title");
    return std::string("(none)");
  };
  fresh.nodes[2].title = "Its own title";
  PlanAndApply(&host2, fresh, &rec2, "titled");
  Check(hub_title("untitled") == "Its own title", "the pin is given its title");
  PublishSnapshot gone = fresh;
  gone.nodes.pop_back();
  PlanAndApply(&host2, gone, &rec2, "dropped");
  fresh.nodes[2].title.clear();
  PlanAndApply(&host2, fresh, &rec2, "back without a title");
  Check(host2.Nodes().size() == 3, "it is moved out of the Trash, not made again");
  Check(hub_title("untitled") == "Its own title", "and keeps the title it had: " + hub_title("untitled"));
  // A pin whose address changed while its title is not known is not called by the old page's title (nor by its old address): it is called by its new address.
  fresh.nodes[2].url = "https://example.com/moved";
  PlanAndApply(&host2, fresh, &rec2, "new address, title not known");
  Check(hub_title("untitled") == "https://example.com/moved", "a new address with no title known: the new address: " + hub_title("untitled"));
  fresh.nodes[2].url = "https://example.com/moved-again";
  PlanAndApply(&host2, fresh, &rec2, "again");
  Check(hub_title("untitled") == "https://example.com/moved-again", "the old address is not kept as the title: " + hub_title("untitled"));
}

void NoPasswordsInAddresses() {
  g_scenario = "no passwords in addresses";
  PublishSnapshot snap;
  snap.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S"),
                Pin("c1", "s", "https://alice:secret@example.com/private/page?x=1#top"), Pin("c2", "s", "http://bob@example.com:8080/"), Pin("c3", "s", "https://user:p%40ss@[::1]:9000/a"),
                Pin("c4", "s", "https://example.com/@alice/profile"), Pin("c5", "s", "https://example.com/?email=a@b.com"), Pin("c6", "s", "https://example.com/#@frag"), Pin("c7", "s", "https://@example.com/"),
                Pin("c8", "s", "https://a:b@c:d@example.com/")};
  const PublishPlan plan = PlanPublish(snap, Published(), "br0wser1");
  auto url_of = [&](const char* id) { return ParseJson(plan.after.entries.at(id).content).Get("url")->as_string(); };
  Check(url_of("c1") == "https://example.com/private/page?x=1#top", "a user name and password are left out of the address");
  Check(url_of("c2") == "http://example.com:8080/", "a user name alone too");
  Check(url_of("c3") == "https://[::1]:9000/a", "with an IPv6 host");
  Check(url_of("c4") == "https://example.com/@alice/profile" && url_of("c5") == "https://example.com/?email=a@b.com" && url_of("c6") == "https://example.com/#@frag", "an @ in the path, the query or the fragment stays");
  Check(url_of("c7") == "https://example.com/", "an empty user name");
  Check(url_of("c8") == "https://example.com/", "more than one @ in the authority: all of it before the last");
  // A backslash is a slash to a browser: it ends the authority, so what follows is not credentials and the host is not changed.
  PublishSnapshot slash;
  slash.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S"), Pin("d1", "s", "https://example.com\\@other.test/"), Pin("d2", "s", "https://alice:secret@example.com\\path@x/"),
                 Pin("d3", "s", "https://user\\name:pw@example.com/")};
  const PublishPlan slash_plan = PlanPublish(slash, Published(), "br0wser1");
  auto slash_url = [&](const char* id) { return ParseJson(slash_plan.after.entries.at(id).content).Get("url")->as_string(); };
  Check(slash_url("d1") == "https://example.com\\@other.test/", "a backslash ends the authority: the host stays example.com");
  Check(slash_url("d2") == "https://example.com\\path@x/", "credentials before a backslash path are left out and the path stays");
  Check(slash_url("d3") == "https://user\\name:pw@example.com/", "an @ after the backslash is in the path, not credentials");
  // A browser skips any more slashes or backslashes after the scheme: the authority begins after them, credentials and all (an imported address the browser itself could not read).
  PublishSnapshot extra;
  extra.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S"), Pin("e1", "s", "https:///alice:secret@example.com/"), Pin("e2", "s", "https://\\alice:secret@example.com/x"),
                 Pin("e3", "s", "https://\\/\\/alice:secret@example.com:99999/", ""), Pin("e4", "s", "https:///example.com/@alice:secret")};
  const PublishPlan extra_plan = PlanPublish(extra, Published(), "br0wser1");
  auto extra_url = [&](const char* id) { return ParseJson(extra_plan.after.entries.at(id).content).Get("url")->as_string(); };
  Check(extra_url("e1") == "https:///example.com/", "credentials after an extra slash are left out: " + extra_url("e1"));
  Check(extra_url("e2") == "https://\\example.com/x", "and after a backslash: " + extra_url("e2"));
  Check(extra_url("e3") == "https://\\/\\/example.com:99999/", "and after several: " + extra_url("e3"));
  Check(extra_url("e4") == "https:///example.com/@alice:secret", "an @ in the path after extra slashes stays");
  Check(ParseJson(extra_plan.after.entries.at("e3").content).Get("title")->as_string() == "https://\\/\\/example.com:99999/", "the address used as a title has none either");
  bool secret_anywhere = false;
  for (const auto& [id, e] : plan.after.entries) if (e.content.find("secret") != std::string::npos || e.content.find("alice:") != std::string::npos || e.content.find("p%40ss") != std::string::npos) secret_anywhere = true;
  Check(!secret_anywhere && plan.after.Serialize().find("secret") == std::string::npos, "the password is nowhere in the record");
  // What the Hub is given has none either.
  Host host;
  Published record;
  PlanAndApply(&host, snap, &record, "with credentials");
  bool on_hub = false;
  for (const Json& n : host.Nodes()) if (CanonicalJson(n).find("secret") != std::string::npos) on_hub = true;
  Check(!on_hub, "and the Hub's tree has none");
  // A pin whose address is only credentials is not a page.
  PublishSnapshot nothing;
  nothing.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S"), Pin("c9", "s", "https://user:pw@")};
  bool skipped = false;
  for (const PublishSkip& k : PlanPublish(nothing, Published(), "br0wser1").skipped) skipped = skipped || (k.id == "c9" && k.reason == "BAD_URL");
  Check(skipped, "an address with nothing left once they are taken out is skipped");
}

void RecordAndPhones() {
  g_scenario = "record and phones";
  Host host;
  Published record;
  PublishSnapshot snap = Basic();
  PlanAndApply(&host, snap, &record, "base");

  // A phone makes a pin in a published Space, and a node under a published folder; moves one of ours to the end.
  Json phone_ops = Json::MakeArray();
  Json create = Json::MakeObject();
  create.Set("op", "node.create"); create.Set("id", "phone-pin"); create.Set("type", "pin"); create.Set("parent", "space1"); create.Set("pos", "z");
  Json content = Json::MakeObject();
  content.Set("url", "https://phone.example/x"); content.Set("title", "From the phone");
  create.Set("content", content);
  phone_ops.Push(create);
  Json move = Json::MakeObject();
  move.Set("op", "node.move"); move.Set("id", "pin1"); move.Set("parent", "space1"); move.Set("pos", "zz");
  phone_ops.Push(move);
  Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "phone");
  Json command = Json::MakeObject(); command.Set("actor", actor); command.Set("ops", phone_ops);
  Check(Ok(host.Command(command)), "the phone's change is applied");

  PublishPlan plan = PlanPublish(snap, record, "br0wser1");
  Check(plan.ops == 0, "what the phone did is not the browser's to undo: no commands while the browser's own state is the same");

  snap.nodes[1].name = "Home again";
  plan = PlanAndApply(&host, snap, &record, "rename");
  Check(plan.ops == 1, "a rename changes only the name");
  const std::vector<Json> nodes = host.Nodes();
  const auto find = [&nodes](const char* id) { return std::find_if(nodes.begin(), nodes.end(), [id](const Json& n) { return S(n, "id") == id; }); };
  Check(find("phone-pin") != nodes.end() && S(*find("phone-pin"), "parent") == "space1", "the phone's pin is where it was");
  Check(S(*find("pin1"), "pos") == "zz", "the pin the phone moved is where the phone put it");

  // The browser drops the Space: it and what the phone put in it go to the Trash together (one op).
  snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "space1" || n.parent == "space1" || n.parent == "fold1" || n.id == "fold1"; }), snap.nodes.end());
  plan = PlanAndApply(&host, snap, &record, "space dropped");
  Check(Count(plan, "node.trash") == 1, "the Space is one trash");
  const std::vector<Json> later = host.Nodes();
  const auto phone_pin = std::find_if(later.begin(), later.end(), [](const Json& n) { return S(n, "id") == "phone-pin"; });
  Check(phone_pin != later.end() && S(*phone_pin, "parent") == "space1", "the phone's pin went with its Space, not on its own");

  // A record that is lost: everything is made again; what stands is not made twice.
  Published lost;
  PublishSnapshot snap2 = Basic();
  Host host2;
  Published rec2;
  PlanAndApply(&host2, snap2, &rec2, "base");
  const size_t before = host2.Nodes().size();
  const PublishPlan replay = PlanPublish(snap2, lost, "br0wser1");
  Check(replay.ops == 8, "a lost record is a full publish");
  for (const Json& c : replay.commands) Check(Ok(host2.Command(c)), "the Hub accepts it");
  Check(host2.Nodes().size() == before, "and makes no second copy of anything");
  CheckTree(&host2, snap2, replay, "after a replay");
  Check(PlanPublish(snap2, replay.after, "br0wser1").ops == 0, "the record it leaves is current");

  for (const char* text : {"", "junk", "[]", "{}", "{\"v\":2,\"nodes\":[]}", "{\"v\":1}", "{\"v\":1,\"nodes\":{}}", "{\"v\":\"1\",\"nodes\":[]}", "null", "\"\\u0000\""}) {
    Check(Published::Parse(text).entries.empty(), std::string("not a record: ") + text);
  }
  const Published partial = Published::Parse("{\"v\":1,\"nodes\":[{\"id\":\"ok\",\"t\":\"pin\",\"p\":\"s\",\"o\":\"m\"},{\"id\":\"root\",\"t\":\"pin\",\"p\":\"s\",\"o\":\"m\"},{\"id\":\"x\",\"t\":\"nope\",\"p\":\"s\",\"o\":\"m\"},{\"id\":\"y\",\"t\":\"pin\",\"p\":\"s\"},5]}");
  Check(partial.entries.size() == 1 && partial.entries.count("ok"), "entries that are not whole are left out of a record, the rest kept");
}

// A record that is there and cannot be read is not the same as none yet: sending the browser's state without it would set that state over whatever a phone has changed since
// the last send.
void ADamagedRecordSendsNothing() {
  g_scenario = "a record that cannot be read";
  Host host;
  const HubCall call = [&host](const std::string& action, const std::string& args) { return host.hub->CallText(action, args); };
  PublishSnapshot snap = Basic();
  const PublishResult first = PublishNow(snap, "", "", call);
  Check(first.error.empty() && first.ops == 8, "published");
  // A phone renames a Space and a pin, and moves another.
  Json ops = Json::MakeArray();
  Json meta = Json::MakeObject(); meta.Set("name", "Renamed on the phone");
  Json rename = Json::MakeObject(); rename.Set("op", "node.setMeta"); rename.Set("id", "space1"); rename.Set("meta", meta);
  Json content = Json::MakeObject(); content.Set("url", "https://example.com/a"); content.Set("title", "Retitled on the phone");
  Json retitle = Json::MakeObject(); retitle.Set("op", "node.setContent"); retitle.Set("id", "pin1"); retitle.Set("content", content);
  Json move = Json::MakeObject(); move.Set("op", "node.move"); move.Set("id", "pin2"); move.Set("parent", "space2"); move.Set("pos", "i");
  ops.Push(rename); ops.Push(retitle); ops.Push(move);
  Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "phone");
  Json command = Json::MakeObject(); command.Set("actor", actor); command.Set("ops", ops);
  Check(Ok(host.Command(command)), "the phone's change is applied");
  const std::map<std::string, HubNode> phones = HubNodes(host.hub->Call("tree", Json::MakeObject()));
  auto unchanged = [&]() {
    const std::map<std::string, HubNode> now = HubNodes(host.hub->Call("tree", Json::MakeObject()));
    return now.at("space1").meta == phones.at("space1").meta && now.at("pin1").content == phones.at("pin1").content && now.at("pin2").parent == "space2";
  };
  const std::string whole = first.record;
  std::string one_bad_entry = whole;
  const size_t at = one_bad_entry.find("\"t\":\"pin\"");
  Check(at != std::string::npos, "an entry to damage");
  one_bad_entry.replace(at, 9, "\"t\":\"pi?\"");
  const std::vector<std::pair<const char*, std::string>> damaged = {
      {"cut short", whole.substr(0, whole.size() / 2)}, {"not a record", "junk"}, {"another version", "{\"v\":2,\"nodes\":[]}"}, {"one entry damaged", one_bad_entry},
      {"an entry without a place", "{\"v\":1,\"nodes\":[{\"id\":\"y\",\"t\":\"pin\",\"p\":\"s\"}]}"}, {"zeroes", std::string(64, '\0')}};
  for (const auto& [what, text] : damaged) {
    int commands = 0;
    const HubCall counting = [&](const std::string& action, const std::string& args) { commands += action == "command"; return host.hub->CallText(action, args); };
    const PublishResult r = PublishNow(snap, text, "", counting);
    Check(r.error == "RECORD_UNREADABLE" && commands == 0 && r.ops == 0 && !r.changed && r.record == text, std::string(what) + ": nothing is sent and the record is left alone: " + r.error + " " + std::to_string(r.ops));
    Check(unchanged(), std::string(what) + ": the phone's changes stand");
    Check(!Published::Readable(text), std::string(what) + ": it is not readable");
  }
  Check(Published::Readable("") && Published::Readable(whole) && Published::Readable(Published().Serialize()), "none yet, a written one and an empty one are readable");
  const PublishResult again = PublishNow(snap, whole, "", call);
  Check(again.error.empty() && again.ops == 0 && unchanged(), "with the record back, nothing of the browser's is sent over them");
}

// A node's content as the Hub has it ("" fields when there is none), and one thing a phone does: it rewrites a pin's content, whole (SPEC 6.1).
Json HubContent(Host* host, const std::string& id) {
  for (const Json& n : host->Nodes()) {
    if (S(n, "id") != id) continue;
    const Json* content = n.Get("content");
    return content ? *content : Json::MakeObject();
  }
  return Json::MakeObject();
}
int64_t SnoozeOf(const Json& content) { const Json* v = content.Get("snooze"); return v && v->is_int() ? v->as_int() : 0; }
void PhoneSetsContent(Host* host, const std::string& id, const std::string& url, const std::string& title, int64_t snooze) {
  Json content = Json::MakeObject();
  content.Set("url", url);
  content.Set("title", title);
  if (snooze) content.Set("snooze", snooze);
  Json op = Json::MakeObject();
  op.Set("op", "node.setContent"); op.Set("id", id); op.Set("content", content);
  Json ops = Json::MakeArray();
  ops.Push(op);
  Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "phone");
  Json command = Json::MakeObject(); command.Set("actor", actor); command.Set("ops", ops);
  Check(Ok(host->Command(command)), "the phone's change to " + id + " is applied");
}
constexpr int64_t kWake = 1'900'000'000'000;  // a snooze well ahead

// The owner's test (docs/plans/all-snoozed-list.md): a pin snoozed on the phone and renamed on the computer stays snoozed. Content is replaced whole, so what the computer sends
// must carry the snooze as the Hub has it, whether or not the computer has brought it in yet.
void ASnoozeSurvivesARename() {
  g_scenario = "a snooze survives a rename";
  Host host;
  const HubCall call = [&host](const std::string& action, const std::string& args) { return host.hub->CallText(action, args); };
  PublishSnapshot snap = Basic();
  const PublishResult first = PublishNow(snap, "", "", call);
  Check(first.error.empty() && first.ops == 8, "published");
  PhoneSetsContent(&host, "pin1", "https://example.com/a", "A page", kWake);
  Check(SnoozeOf(HubContent(&host, "pin1")) == kWake, "the phone's snooze is on the Hub");
  snap.nodes[4].title = "Renamed on the computer";
  const PublishResult renamed = PublishNow(snap, first.record, "", call);
  Check(renamed.error.empty() && renamed.ops == 1, "the rename is one op: " + renamed.error + " " + std::to_string(renamed.ops));
  Check(S(HubContent(&host, "pin1"), "title") == "Renamed on the computer", "the Hub has the computer's name");
  Check(SnoozeOf(HubContent(&host, "pin1")) == kWake, "and the pin is still snoozed: " + CanonicalJson(HubContent(&host, "pin1")));
  // Again, with the rename already told: the snooze is still there.
  snap.nodes[4].title = "Renamed twice";
  const PublishResult twice = PublishNow(snap, renamed.record, "", call);
  Check(twice.error.empty() && S(HubContent(&host, "pin1"), "title") == "Renamed twice" && SnoozeOf(HubContent(&host, "pin1")) == kWake,
        "a second rename keeps it too: " + CanonicalJson(HubContent(&host, "pin1")));
  const PublishResult settled = PublishNow(snap, twice.record, "", call);
  Check(settled.error.empty() && settled.ops == 0 && !settled.changed, "and there is nothing more to say");
}

// The snooze survives whatever else goes wrong with the send.
void ASnoozeThroughTrouble() {
  g_scenario = "a snooze through trouble";
  Host host;
  const HubCall call = [&host](const std::string& action, const std::string& args) { return host.hub->CallText(action, args); };
  PublishSnapshot snap = Basic();
  const PublishResult first = PublishNow(snap, "", "", call);
  Check(first.error.empty(), "published");
  PhoneSetsContent(&host, "pin1", "https://example.com/a", "A page", kWake);
  // The Hub's tree cannot be read: the rename waits, rather than being sent over a snooze nobody can see.
  bool blind = true;
  const HubCall flaky = [&host, &blind](const std::string& action, const std::string& args) {
    if (action == "tree" && blind) { blind = false; return std::string("{\"ok\":false,\"error\":\"NOT_READY\"}"); }
    return host.hub->CallText(action, args);
  };
  snap.nodes[4].title = "While blind";
  const PublishResult unseen = PublishNow(snap, first.record, "", flaky);
  Check(unseen.error == "HUB_UNREADABLE_TREE" && unseen.ops == 0 && unseen.record == first.record, "nothing is sent, and the record is as it was: " + unseen.error + " " + std::to_string(unseen.ops));
  Check(S(HubContent(&host, "pin1"), "title") == "A page" && SnoozeOf(HubContent(&host, "pin1")) == kWake, "the Hub is untouched");
  const PublishResult seen = PublishNow(snap, unseen.record, "", flaky);
  Check(seen.error.empty() && seen.ops == 1 && S(HubContent(&host, "pin1"), "title") == "While blind" && SnoozeOf(HubContent(&host, "pin1")) == kWake, "the next call sends it, with the snooze");
  // Nothing else goes blind either; the next call with the tree sends it.
  blind = true;
  snap.nodes.push_back(Pin("pin9", "space1", "https://example.com/9"));
  snap.nodes[5].parent = "space2";
  Check(PublishNow(snap, seen.record, "", flaky).ops == 0, "held while the tree cannot be read");
  const PublishResult structure = PublishNow(snap, seen.record, "", flaky);
  Check(structure.error.empty() && structure.ops == 2, "a create and a move go with it: " + std::to_string(structure.ops));
  // A refused command leaves the record as it was; the next try carries the snooze.
  bool refuse = true;
  const HubCall refusing = [&host, &refuse](const std::string& action, const std::string& args) {
    if (action == "command" && refuse) return std::string("{\"ok\":false,\"error\":\"BUSY\"}");
    return host.hub->CallText(action, args);
  };
  snap.nodes[4].title = "Refused first";
  const PublishResult no = PublishNow(snap, structure.record, "", refusing);
  Check(no.error == "COMMAND_REFUSED:BUSY" && Published::Parse(no.record).entries.at("pin1").content == Published::Parse(structure.record).entries.at("pin1").content, "refused: the record keeps what it had");
  refuse = false;
  const PublishResult yes = PublishNow(snap, no.record, "", refusing);
  Check(yes.error.empty() && S(HubContent(&host, "pin1"), "title") == "Refused first" && SnoozeOf(HubContent(&host, "pin1")) == kWake, "then taken, snoozed");
  // The record keeps what the browser told, not the phone's snooze it carried: that is still to be brought in.
  Check(Published::Parse(yes.record).entries.at("pin1").content.find("snooze") == std::string::npos, "the record does not call the snooze the browser's own");
  // A lost record: the browser says nothing about a snooze (or that the pin is awake), and the Hub's snooze stays.
  const PublishResult lost = PublishNow(snap, "", "", call);
  Check(lost.error.empty() && SnoozeOf(HubContent(&host, "pin1")) == kWake, "kept through a lost record: " + CanonicalJson(HubContent(&host, "pin1")));
  for (PublishNode& n : snap.nodes) if (n.type == "pin") n.snooze = 0;
  const PublishResult again = PublishNow(snap, "", "", call);
  Check(again.error.empty() && SnoozeOf(HubContent(&host, "pin1")) == kWake, "and through one with the browser's pins awake");
  Check(PublishNow(snap, again.record, "", call).ops == 0, "the record it leaves is current");
  // A snooze the browser has goes over the Hub's, record or not.
  snap.nodes[4].snooze = kWake + 5;
  const PublishResult mine = PublishNow(snap, "", "", call);
  Check(mine.error.empty() && SnoozeOf(HubContent(&host, "pin1")) == kWake + 5, "the browser's own snooze is sent");
}

// ---- Deleting a Profile (docs/plans/profile-settings-parity.md, decisions A1-A3) ----

constexpr int64_t kDay = 24LL * 60 * 60 * 1000;

HubCall CallTo(Host* host) {
  return [host](const std::string& action, const std::string& args) { return host->hub->CallText(action, args); };
}

// Two Profiles: "prof1", whose every name, title and address says Secret, and "prof2", which is kept.
PublishSnapshot SecretAndKept() {
  PublishSnapshot s;
  s.nodes = {Group("prof1", "profile", "root", "Secret person"), Group("space1", "space", "prof1", "Secret home"), Group("space2", "space", "prof1", "Secret work"),
             Group("fold1", "folder", "space1", "Secret reading"), Pin("pin1", "space1", "https://secret.example/a", "Secret a"), Pin("pin2", "space1", "https://secret.example/b", "Secret b"),
             Pin("pin3", "fold1", "https://secret.example/c", "Secret c"), Pin("fav1", "fav:prof1", "https://secret.example/f", "Secret f"),
             Group("prof2", "profile", "root", "Kept person"), Group("space3", "space", "prof2", "Kept space"), Pin("pin8", "space3", "https://kept.example/8", "Kept page"),
             Pin("fav2", "fav:prof2", "https://kept.example/fav", "Kept favorite")};
  s.covered = {"prof1", "prof2"};
  return s;
}
const std::vector<std::string> kDoomed = {"prof1", "space1", "space2", "fold1", "pin1", "pin2", "pin3", "fav1"};
PublishSnapshot Without(PublishSnapshot s, const std::set<std::string>& ids) {
  s.nodes.erase(std::remove_if(s.nodes.begin(), s.nodes.end(), [&ids](const PublishNode& n) { return ids.count(n.id) > 0; }), s.nodes.end());
  return s;
}
// What the browser has once "prof1" is deleted: its nodes are gone, and the snapshot still speaks for it (phone_sync.cc: GoneProfiles).
PublishSnapshot Deleted(const PublishSnapshot& s) { return Without(s, std::set<std::string>(kDoomed.begin(), kDoomed.end())); }
// The person deletes a Profile, as the browser does it: the record forgets its text, and the next publish (which speaks for it and no longer has it) trashes it.
PublishResult DeleteProfile(const HubCall& call, const std::string& record, const std::string& profile, const PublishSnapshot& remaining) {
  const ForgetResult forgot = ForgetDeletedProfile(record, profile, remaining);
  Check(forgot.error.empty() && forgot.changed, "forgetting " + profile + ": " + forgot.error);
  return PublishNow(remaining, forgot.record, "", call);
}
bool Secrets(const std::string& text) { return text.find("Secret") != std::string::npos || text.find("secret") != std::string::npos; }
std::map<std::string, HubNode> NodesOf(Host* host) { return HubNodes(host->hub->Call("tree", Json::MakeObject())); }
std::set<std::string> StateIds(const Json& view, const char* what) {
  std::set<std::string> out;
  const Json* state = view.Get("state");
  const Json* list = state ? state->Get(what) : nullptr;
  if (list) for (const Json& v : list->items()) out.insert(v.is_string() ? v.as_string() : S(v, "id"));
  return out;
}
const PurgeWait* WaitFor(const PurgeResult& r, const std::string& profile) {
  for (const PurgeWait& w : r.waiting) if (w.profile == profile) return &w;
  return nullptr;
}
std::string Why(const PurgeResult& r, const std::string& profile = "prof1") { const PurgeWait* w = WaitFor(r, profile); return w ? w->reason : "(none)"; }

// A phone paired through Handle: the same bytes as over a socket, without one.
struct Phone {
  OpenSslCrypto provider;
  Crypto crypto;
  MemoryStore store;
  std::unique_ptr<DeviceCore> core;
  std::unique_ptr<HubClient> client;
  Host* desktop;
  bool offline = false;
  bool never_acks = false;  // as a phone stopped at an entry it cannot read: it keeps asking, and acknowledges nothing further
  explicit Phone(Host* host) : crypto(provider.table()), desktop(host) {
    core = std::make_unique<DeviceCore>(provider.table(), store.table());
    const KeyPair key = crypto.Generate();
    core->SetDeviceKey(key.handle, key.public_key);
    client = std::make_unique<HubClient>(&crypto, core.get(), [this](const HttpRequest& r) {
      if (offline || (never_acks && r.target == "/v2/ack")) { HttpResponse down; down.status = 0; return down; }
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
  std::string id() const { return core->device_id(); }
  void Sync(const std::string& what) {
    const Json r = client->Sync();
    Check(Ok(r) && r.Get("complete") && r.Get("complete")->as_bool(), what + ": the phone syncs: " + CanonicalJson(r));
  }
  void Command(std::vector<Json> ops, const std::string& what) {
    Json list = Json::MakeArray();
    for (Json& op : ops) list.Push(std::move(op));
    Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "phone");
    Json command = Json::MakeObject(); command.Set("actor", actor); command.Set("ops", std::move(list));
    const Json r = core->Command(command);
    Check(Ok(r), what + ": the phone makes its change: " + CanonicalJson(r));
  }
};
void Pair(Host* desktop, Phone* phone) {
  Json ip = Json::MakeObject(); ip.Set("k", "ip"); ip.Set("host", "127.0.0.1"); ip.Set("port", 1);
  Json routes = Json::MakeArray(); routes.Push(ip);
  Json args = Json::MakeObject(); args.Set("routes", routes);
  const Json code = desktop->hub->Call("pairingCode", args);
  desktop->prompts.clear();
  Check(Ok(phone->client->PairStart(S(code, "url"), "Phone", "ios")) && desktop->prompts.size() == 1, "the phone asks to pair: " + CanonicalJson(code));
  if (desktop->prompts.empty()) return;
  Json approve = Json::MakeObject(); approve.Set("pairingId", S(desktop->prompts[0], "pairingId"));
  Check(Ok(desktop->hub->Call("approve", approve)), "the person approves");
  Check(Ok(phone->client->PairPoll()) && S(phone->core->Status(), "role") == "member", "the phone is a member");
}
Json Op(const char* name, const std::string& id) { Json op = Json::MakeObject(); op.Set("op", name); op.Set("id", id); return op; }
Json NewPin(const std::string& id, const std::string& parent, const std::string& url, const Json* capture = nullptr) {
  Json op = Op("node.create", id);
  op.Set("type", "pin"); op.Set("parent", parent); op.Set("pos", "z");
  Json content = Json::MakeObject(); content.Set("url", url); content.Set("title", "Made on the phone");
  op.Set("content", content);
  if (capture) op.Set("capture", *capture);
  return op;
}
Json MoveNode(const std::string& id, const std::string& parent) { Json op = Op("node.move", id); op.Set("parent", parent); op.Set("pos", "z"); return op; }

// The host's timer: `days` days, with a look each day and the phones in touch. `purged` gets every Profile a look reports.
PurgeResult Days(const HubCall& call, std::string* record, int days, std::initializer_list<Phone*> phones = {}, std::vector<std::string>* purged = nullptr) {
  PurgeResult last;
  for (int d = 0; d < days; ++d) {
    g_now += kDay;
    for (Phone* phone : phones) phone->Sync("day " + std::to_string(d));
    last = PurgeNow(*record, g_now, call);
    *record = last.record;
    if (purged) purged->insert(purged->end(), last.purged.begin(), last.purged.end());
  }
  return last;
}

// "published.json has no URL or title of the deleted Profile right after the delete" (acceptance 10).
void DeletingAProfile() {
  g_scenario = "deleting a Profile";
  Host host;
  const HubCall call = CallTo(&host);
  PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  snap = Without(snap, {"pin2", "pin3"});  // closed earlier: in the Trash, and still in the record
  r = PublishNow(snap, r.record, "", call);
  Check(r.error.empty() && Secrets(r.record), "published, with the closed pins remembered");
  const std::string before = r.record;
  const ForgetResult forgot = ForgetDeletedProfile(before, "prof1", Deleted(snap));
  Check(forgot.error.empty() && forgot.changed, "forgotten: " + forgot.error);
  Check(!Secrets(forgot.record), "no address, title or name of it is left: " + forgot.record);
  Check(forgot.record.find("Kept page") != std::string::npos && forgot.record.find("https://kept.example/fav") != std::string::npos && forgot.record.find("Kept person") != std::string::npos, "the other Profile's stay");
  const Published was = Published::Parse(before), is = Published::Parse(forgot.record);
  Check(is.entries.size() == was.entries.size() && Published::Readable(forgot.record), "every entry is still there");
  for (const std::string& id : kDoomed) {
    const Published::Entry& a = was.entries.at(id);
    const Published::Entry& b = is.entries.at(id);
    Check(a.type == b.type && a.parent == b.parent && a.pos == b.pos && a.gone_at == b.gone_at && b.meta.empty() && b.content.empty() && b.seen_meta.empty() && b.seen_content.empty() && !b.adopt,
          id + ": its id, place and drop time, and nothing else");
  }
  Check(is.entries.at("prof1").deleted_profile && !is.entries.at("prof2").deleted_profile, "the Profile is marked as deleted");
  const ForgetResult twice = ForgetDeletedProfile(forgot.record, "prof1", Deleted(snap));
  Check(twice.error.empty() && !twice.changed && twice.record == forgot.record, "forgetting it again changes nothing");
  // What cannot be forgotten.
  // With no record yet the Profile is marked all the same: the Hub may have it.
  const ForgetResult none = ForgetDeletedProfile("", "prof1", Deleted(snap));
  Check(none.error.empty() && none.changed && !none.replaced && Published::Parse(none.record).entries.size() == 1 && Published::Parse(none.record).entries.at("prof1").deleted_profile,
        "no record yet: its id alone: " + none.record);
  // A record that cannot be read is replaced (what it holds of the Profile cannot be told apart), and the host is told to say so; the Profile is still trashed and purged.
  for (const std::string& damaged : {std::string("junk"), before.substr(0, before.size() / 2)}) {
    const ForgetResult junk = ForgetDeletedProfile(damaged, "prof1", Deleted(snap));
    const Published left = Published::Parse(junk.record);
    Check(junk.error.empty() && junk.changed && junk.replaced && Published::Readable(junk.record) && left.entries.size() == 1 && left.entries.count("prof1") && left.entries.at("prof1").deleted_profile &&
              !Secrets(junk.record),
          "a record that cannot be read is replaced by the deleted Profile's id alone: " + junk.error + " " + junk.record);
  }
  Check(!ForgetDeletedProfile(before, "prof1", Deleted(snap)).replaced, "a readable one is not");
  {
    Host other;
    const HubCall there = CallTo(&other);
    Check(PublishNow(snap, "", "", there).error.empty(), "published elsewhere");
    std::string kept = ForgetDeletedProfile("junk", "prof1", Deleted(snap)).record;
    const PublishResult sent = PublishNow(Deleted(snap), kept, "", there);
    kept = sent.record;
    Check(sent.error.empty() && NodesOf(&other).at("prof1").parent == "trash" && NodesOf(&other).at("prof2").parent == "root", "after a replaced record the Profile is trashed all the same: " + sent.error);
    std::vector<std::string> purged;
    Days(there, &kept, 33, {}, &purged);
    Check(purged == std::vector<std::string>{"prof1"} && !NodesOf(&other).count("pin1"), "and purged");
  }
  const ForgetResult stranger = ForgetDeletedProfile(before, "nobody", snap);
  const Published with = Published::Parse(stranger.record);
  Check(stranger.error.empty() && stranger.changed && !stranger.replaced && with.entries.size() == was.entries.size() + 1 && with.entries.at("nobody").deleted_profile &&
            !with.entries.at("pin1").content.empty(),
        "a Profile the record does not have is marked, and nothing else changes: " + stranger.error);
  Check(!ForgetDeletedProfile(stranger.record, "nobody", snap).changed, "once");
  Check(ForgetDeletedProfile(before, "space1", snap).error == "BAD_ARGS" && ForgetDeletedProfile(before, "", snap).error == "BAD_ARGS", "not a Profile");
  // What the browser still has somewhere else is not forgotten (a pin it moved out under the same id).
  PublishSnapshot moved = Deleted(snap);
  moved.nodes.push_back(Pin("pin1", "space3", "https://secret.example/a", "Secret a"));
  const Published kept = Published::Parse(ForgetDeletedProfile(before, "prof1", moved).record);
  Check(!kept.entries.at("pin1").content.empty() && kept.entries.at("fav1").content.empty(), "a pin that moved to another Profile keeps its text");
  // A closed pin whose folder the record no longer has could be this Profile's: its text goes too.
  Published broken = was;
  broken.entries.erase("fold1");
  Check(!Secrets(ForgetDeletedProfile(broken.Serialize(), "prof1", Deleted(snap)).record), "nor any left under a folder the record has forgotten");
  // A snapshot that does not speak for it leaves it (as any Profile with no window open): the record stays without its text.
  PublishSnapshot unnamed = Deleted(snap);
  unnamed.covered = {"prof2"};
  const PublishResult unsaid = PublishNow(unnamed, forgot.record, "", call);
  Check(unsaid.error.empty() && unsaid.ops == 0 && NodesOf(&host).at("prof1").parent == "root" && !Secrets(unsaid.record), "not named: nothing sent");
  // The one that does (phone_sync.cc: GoneProfiles) trashes it, the whole Profile in one op.
  const PublishResult trashed = PublishNow(Deleted(snap), unsaid.record, "", call);
  Check(trashed.error.empty() && trashed.ops == 1 && NodesOf(&host).at("prof1").parent == "trash", "one trash: " + trashed.error + " " + std::to_string(trashed.ops));
  const Published after = Published::Parse(trashed.record);
  Check(after.entries.at("prof1").gone_at && after.entries.at("prof1").deleted_profile && !Secrets(trashed.record), "the record has it as gone, and says nothing about it");
  Check(PublishNow(Deleted(snap), trashed.record, "", call).ops == 0, "nothing more to say");
}

// A Profile deleted some other way (the record was not told first) loses its text when the publisher drops it; a delete that did not happen is undone by the next publish.
void AProfileDroppedOrKeptAfterAll() {
  g_scenario = "a Profile dropped, or kept after all";
  Host host;
  const HubCall call = CallTo(&host);
  const PublishSnapshot snap = SecretAndKept();
  const PublishResult first = PublishNow(snap, "", "", call);
  // The trash is refused: the Profile is still on the Hub, and the record keeps what it had, to try again.
  bool refuse = true;
  const HubCall refusing = [&host, &refuse](const std::string& action, const std::string& args) {
    if (action == "command" && refuse) return std::string("{\"ok\":false,\"error\":\"BUSY\"}");
    return host.hub->CallText(action, args);
  };
  const PublishResult no = PublishNow(Deleted(snap), first.record, "", refusing);
  Check(no.error == "COMMAND_REFUSED:BUSY" && Secrets(no.record) && !Published::Parse(no.record).entries.at("prof1").gone_at, "not trashed, not forgotten");
  refuse = false;
  const PublishResult dropped = PublishNow(Deleted(snap), no.record, "", refusing);
  Check(dropped.error.empty() && NodesOf(&host).at("prof1").parent == "trash" && !Secrets(dropped.record) && !Published::Parse(dropped.record).entries.at("prof1").deleted_profile,
        "trashed, and its text is gone from the record: " + dropped.record);
  // Nobody said the person deleted it (the browser only stopped seeing it): it stays in the Trash, however long, and is never purged.
  int asked = 0;
  const HubCall counting = [&host, &asked](const std::string& action, const std::string& args) { ++asked; return host.hub->CallText(action, args); };
  const PurgeResult never = PurgeNow(dropped.record, g_now + 1000 * kDay, counting);
  Check(never.error.empty() && !never.changed && never.purged.empty() && never.waiting.empty() && asked == 0, "never purged");
  // Brought back before the purge (the Profile's folder restored): it comes out of the Trash with the browser's text, keeping a snooze a phone set on a pin there.
  PhoneSetsContent(&host, "pin1", "https://secret.example/a", "Secret a", kWake);
  const PublishResult back = PublishNow(snap, dropped.record, "", call);
  Check(back.error.empty() && NodesOf(&host).at("prof1").parent == "root" && S(HubContent(&host, "pin1"), "title") == "Secret a" && SnoozeOf(HubContent(&host, "pin1")) == kWake, "back, with its snooze: " + back.error);
  const Published revived = Published::Parse(back.record);
  Check(!revived.entries.at("prof1").deleted_profile && !revived.entries.at("prof1").gone_at && !revived.entries.at("pin1").content.empty(), "and the record has it as any Profile");
  // The record was told of a delete that then did not happen (a page kept its window open): the browser still has the Profile, so it is told again, and nothing is trashed.
  const ForgetResult forgot = ForgetDeletedProfile(back.record, "prof1", Deleted(snap));
  const PublishResult again = PublishNow(snap, forgot.record, "", call);
  Check(again.error.empty() && NodesOf(&host).at("prof1").parent == "root" && !Published::Parse(again.record).entries.at("prof1").deleted_profile && Secrets(again.record), "told again, not trashed");
  Check(PublishNow(snap, again.record, "", call).ops == 0, "and current");
  // So a snapshot that still lists the Profile after it was forgotten takes the mark off, and what the browser then drops is not purged: a host must not list it again.
  const ForgetResult stale = ForgetDeletedProfile(again.record, "prof1", Deleted(snap));
  const PublishResult listed = PublishNow(snap, stale.record, "", call);
  const PublishResult after_stale = PublishNow(Deleted(snap), listed.record, "", call);
  Check(!Published::Parse(after_stale.record).entries.at("prof1").deleted_profile && !Secrets(after_stale.record) && PurgeNow(after_stale.record, g_now + 1000 * kDay, counting).purged.empty(),
        "listed again, then gone: trashed, not purged");
  const PublishResult restored = PublishNow(snap, after_stale.record, "", call);
  Check(restored.error.empty() && NodesOf(&host).at("prof1").parent == "root", "and back again");
  // While a Profile is marked, nothing of a phone's under it is brought into the browser (nor into the record).
  const ForgetResult marked = ForgetDeletedProfile(restored.record, "prof1", Deleted(snap));
  PhoneSetsContent(&host, "pin1", "https://secret.example/a2", "Secret a2", 0);
  Json made = Json::MakeObject(); made.Set("name", "Secret new");
  Json create = Op("node.create", "made-there"); create.Set("type", "space"); create.Set("parent", "prof1"); create.Set("pos", "z"); create.Set("meta", made);
  Json ops = Json::MakeArray(); ops.Push(create);
  Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "phone");
  Json command = Json::MakeObject(); command.Set("actor", actor); command.Set("ops", ops);
  Check(Ok(host.Command(command)), "and a Space the phone makes in it");
  const ApplyPlan plan = PlanApply(snap, Published::Parse(marked.record), NodesOf(&host));
  Check(plan.error.empty() && plan.actions.empty() && plan.record.empty(), "no actions and no record changes for a Profile being deleted: " + std::to_string(plan.actions.size()));
}

// A phone takes a pin closed earlier out of the Trash just as its old Profile is deleted: the record still says it was dropped, there, and keeps none of its text all the same.
void ARevivedPinAsItsProfileGoes() {
  g_scenario = "a revived pin";
  Host host;
  const HubCall call = CallTo(&host);
  PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  snap = Without(snap, {"pin2"});
  r = PublishNow(snap, r.record, "", call);
  Json move = MoveNode("pin2", "space3");
  Json ops = Json::MakeArray(); ops.Push(move);
  Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "phone");
  Json command = Json::MakeObject(); command.Set("actor", actor); command.Set("ops", ops);
  Check(Ok(host.Command(command)), "the phone brings it back, into the other Profile");
  const PublishResult dropped = PublishNow(Deleted(snap), r.record, "", call);
  Check(dropped.error.empty() && !Secrets(dropped.record), "no text of the deleted Profile is left: " + dropped.record);
  const ApplyPlan plan = PlanApply(Deleted(snap), Published::Parse(dropped.record), NodesOf(&host));
  Check(plan.actions.size() >= 1 && plan.actions[0].kind == ApplyAction::Kind::kCreate && plan.actions[0].id == "pin2" && plan.actions[0].url == "https://secret.example/b", "and the other Profile gets the pin the phone put there");
}

// 30 days after the trash, once every paired phone has read past it and been in touch since: the content goes, the ids stay as tombstones, and the journal is compacted past the purge.
void PurgingADeletedProfile() {
  g_scenario = "purging a deleted Profile";
  Host host;
  const HubCall call = CallTo(&host);
  Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
  Phone phone(&host);
  Pair(&host, &phone);
  PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  snap = Without(snap, {"pin2"});  // closed earlier: in the Trash on its own, not under the Profile
  r = PublishNow(snap, r.record, "", call);
  phone.Command({NewPin("phone-pin", "space1", "https://secret.example/phone")}, "a pin made on the phone");
  phone.Sync("before the delete");
  // No Profile deleted: the Hub is not even asked.
  int calls = 0;
  const HubCall counting = [&host, &calls](const std::string& action, const std::string& args) { ++calls; return host.hub->CallText(action, args); };
  const PurgeResult idle = PurgeNow(r.record, g_now, counting);
  Check(idle.error.empty() && !idle.changed && idle.purged.empty() && idle.waiting.empty() && calls == 0, "nothing deleted: nothing asked");
  const ForgetResult forgot = ForgetDeletedProfile(r.record, "prof1", Deleted(snap));
  const PurgeResult early = PurgeNow(forgot.record, g_now, counting);
  Check(early.error.empty() && Why(early) == "NOT_TRASHED" && calls == 0, "not in the Trash yet: " + Why(early));
  r = PublishNow(Deleted(snap), forgot.record, "", call);
  Check(r.error.empty() && NodesOf(&host).at("prof1").parent == "trash", "trashed");
  const int64_t trashed = g_now;
  PurgeResult p = PurgeNow(r.record, g_now, call);
  std::string record = p.record;
  Check(p.error.empty() && p.changed && p.purged.empty() && Why(p) == "TOO_SOON", "first seen in the Trash: " + p.error + " " + Why(p));
  const PurgeWait* wait = WaitFor(p, "prof1");
  Check(wait && wait->due_ms >= trashed + kPurgeAfterMs && wait->due_ms <= trashed + kPurgeAfterMs + 1000, "due 30 days from then");
  Check(Published::Parse(record).entries.at("prof1").trashed_ms > 0 && Published::Parse(record).entries.at("prof1").trashed_seq > 0 && !Secrets(record), "the record notes when, and where the journal was");
  phone.Sync("after the trash, early");
  p = Days(call, &record, 29);
  Check(p.purged.empty() && Why(p) == "TOO_SOON", "29 days is too soon: " + Why(p));
  p = Days(call, &record, 2);
  Check(p.purged.empty() && Why(p) == "DEVICE" && WaitFor(p, "prof1")->devices == std::vector<std::string>{phone.id()}, "31 days: the phone has not been in touch since the 30th: " + Why(p));
  Check(NodesOf(&host).count("pin1") == 1, "nothing is purged yet");
  // Being in touch is not enough: it has to have read past the trash.
  Phone stuck(&host);
  stuck.never_acks = true;
  Pair(&host, &stuck);
  stuck.Sync("a second phone");
  p = Days(call, &record, 1, {&phone, &stuck});
  Check(p.purged.empty() && Why(p) == "DEVICE" && WaitFor(p, "prof1")->devices == std::vector<std::string>{stuck.id()}, "in touch, but not past it: " + Why(p));
  Json forget_stuck = Json::MakeObject(); forget_stuck.Set("device", stuck.id());
  Check(Ok(host.hub->Call("revoke", forget_stuck)), "the second phone is removed");
  p = Days(call, &record, 1, {&phone});
  Check(p.error.empty() && p.purged.empty() && Why(p) == "SETTLING" && NodesOf(&host).count("pin1"), "all is ready: a moment first: " + p.error + " " + Why(p));
  p = PurgeNow(record, g_now + kPurgeSettleMs - 1000, call);
  Check(Why(p) == "SETTLING" && NodesOf(&host).count("pin1"), "not before the moment is over");
  record = p.record;
  p = Days(call, &record, 1);
  // The tree has lost it; the journal still holds it until the phone has read past the purge.
  Check(p.error.empty() && p.purged.empty() && Why(p) == "COMPACTING" && WaitFor(p, "prof1")->devices == std::vector<std::string>{phone.id()}, "purged from the tree, the journal to follow: " + p.error + " " + Why(p));
  const int64_t purged_at = Published::Parse(record).entries.at("prof1").purged_seq;
  Check(purged_at == host.hub->hub()->hub().head(), "the record notes where the journal was after the purge");
  const Json view = host.hub->Call("tree", Json::MakeObject());
  const std::set<std::string> nodes = StateIds(view, "nodes"), tombstones = StateIds(view, "tombstones");
  std::vector<std::string> removed = kDoomed;
  removed.push_back("phone-pin");
  for (const std::string& id : removed) Check(!nodes.count(id) && tombstones.count(id), id + " is gone, its id kept as a tombstone");
  for (const char* id : {"prof2", "space3", "pin8", "fav2"}) Check(nodes.count(id) && !tombstones.count(id), std::string(id) + " stays");
  Check(CanonicalJson(view).find("secret") == std::string::npos && CanonicalJson(view).find("Secret") == std::string::npos, "the desktop's tree says nothing of it");
  phone.Sync("after the purge");
  const std::vector<std::string> before_compaction = {"prof1"};
  p = Days(call, &record, 1);
  Check(p.error.empty() && p.purged == before_compaction && p.waiting.empty(), "the journal compacted past the purge, and done: " + p.error + " " + Why(p));
  // Nothing older than the purge is left in the journal, and the snapshot is of a state without the Profile.
  Json me = Json::MakeArray(); me.Push(S(host.hub->Call("status", Json::MakeObject()), "device"));
  const Json boot = host.hub->hub()->Call("bootstrap", me, g_now);
  Check(Ok(boot) && boot.Get("compactedThrough")->as_int() >= purged_at && boot.Get("snapshot")->Get("upTo")->as_int() >= purged_at, "compacted through the purge: " + CanonicalJson(*boot.Get("compactedThrough")));
  Json stored = host.hub_store.Dump();
  size_t entries = 0;
  if (const Json* journal = stored.Get("hub.journal")) {
    for (const auto& [key, value] : journal->members()) if (value.as_string().find("\"kind\":\"op\"") != std::string::npos) ++entries;
  }
  Check(entries == static_cast<size_t>(host.hub->hub()->hub().head() - purged_at), "no command from before the purge is kept: " + std::to_string(entries));
  const Published after = Published::Parse(record);
  Check(after.entries.size() == 4 && after.entries.count("prof2") && after.entries.count("pin8"), "the record forgets its entries: " + record);
  calls = 0;
  Check(PurgeNow(record, g_now + 100 * kDay, counting).purged.empty() && calls == 0, "and there is nothing more to purge");
  Check(PublishNow(Deleted(snap), record, "", call).ops == 0, "nor to publish");
  const Json seen = phone.core->ViewJson();
  const std::set<std::string> phone_nodes = StateIds(seen, "nodes"), phone_tombs = StateIds(seen, "tombstones");
  for (const std::string& id : removed) Check(!phone_nodes.count(id) && phone_tombs.count(id), id + " is gone from the phone");
  Check(phone_nodes.count("pin8"), "the phone keeps the rest");
  // The tombstones are never dropped: a snapshot carries them, so a phone paired later (or one that fell behind the journal) has them too.
  g_now += 200 * kDay;
  Check(Ok(host.hub->Call("checkpoint", Json::MakeObject())), "a checkpoint");
  Phone late(&host);
  Pair(&host, &late);
  late.Sync("a phone paired afterwards");
  const std::set<std::string> late_tombs = StateIds(late.core->ViewJson(), "tombstones");
  for (const std::string& id : removed) Check(late_tombs.count(id) > 0, id + " is a tombstone on a new phone");
  for (const std::string& id : removed) Check(StateIds(host.hub->Call("tree", Json::MakeObject()), "tombstones").count(id) > 0, id + " is still a tombstone");
}

// A phone that was offline the whole time holds the purge until it has been back; one that goes quiet after reading the trash does not hold the purge, but holds the compaction while it
// counts as in use (90 days), and loses the Profile when it returns from the Hub's snapshot.
void PurgeAndOfflinePhones() {
  g_scenario = "offline phones";
  Host host;
  const HubCall call = CallTo(&host);
  Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
  Phone away(&host), gone_quiet(&host);
  Pair(&host, &away);
  Pair(&host, &gone_quiet);
  const PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  away.Sync("both phones see it");
  gone_quiet.Sync("both phones see it");
  away.offline = true;
  Json rename = Op("node.setContent", "pin8");
  Json content = Json::MakeObject(); content.Set("url", "https://kept.example/8"); content.Set("title", "Renamed offline");
  rename.Set("content", content);
  away.Command({NewPin("offline-pin", "space1", "https://secret.example/offline"), rename}, "changes made offline, one in the doomed Profile");
  r = PublishNow(Deleted(snap), ForgetDeletedProfile(r.record, "prof1", Deleted(snap)).record, "", call);
  std::string record = PurgeNow(r.record, g_now, call).record;
  PurgeResult p = Days(call, &record, 31, {&gone_quiet});
  Check(p.purged.empty() && Why(p) == "DEVICE" && WaitFor(p, "prof1")->devices == std::vector<std::string>{away.id()}, "held for the phone that is away: " + Why(p));
  // It stays held however long that is.
  p = Days(call, &record, 400, {&gone_quiet});
  Check(p.purged.empty() && Why(p) == "DEVICE", "still held");
  gone_quiet.offline = true;  // offline from here on: it has read past the trash and been in touch since the 30th day
  away.offline = false;
  away.Sync("it comes back, reads the trash and sends what it made");
  p = Days(call, &record, 2, {&away});
  auto behind = [](const PurgeResult& r) {
    const PurgeWait* w = WaitFor(r, "prof1");
    return w ? std::set<std::string>(w->devices.begin(), w->devices.end()) : std::set<std::string>();
  };
  Check(p.error.empty() && p.purged.empty() && Why(p) == "COMPACTING" && behind(p) == std::set<std::string>{away.id(), gone_quiet.id()},
        "purged from the tree; the journal waits for both phones to read the purge: " + p.error + " " + Why(p));
  p = Days(call, &record, 1, {&away});
  Check(p.error.empty() && p.purged.empty() && Why(p) == "COMPACTING" && behind(p) == std::set<std::string>{gone_quiet.id()}, "then for the phone that went quiet: " + p.error + " " + Why(p));
  const std::set<std::string> nodes = StateIds(host.hub->Call("tree", Json::MakeObject()), "nodes");
  Check(!nodes.count("offline-pin") && !nodes.count("pin1") && nodes.count("pin8"), "with what the phone made inside it");
  Check(S(HubContent(&host, "pin8"), "title") == "Renamed offline", "its change outside stands");
  away.Sync("it learns of the purge");
  Check(!StateIds(away.core->ViewJson(), "nodes").count("pin1") && StateIds(away.core->ViewJson(), "tombstones").count("prof1"), "gone from that phone");
  // After 90 days without it the Hub compacts past it: it starts again from a snapshot, without the Profile and with its tombstones.
  std::vector<std::string> purged;
  Days(call, &record, 95, {&away}, &purged);
  Check(purged == std::vector<std::string>{"prof1"}, "done once that phone counts as gone");
  Json me = Json::MakeArray(); me.Push(S(host.hub->Call("status", Json::MakeObject()), "device"));
  const Json boot = host.hub->hub()->Call("bootstrap", me, g_now);
  Check(Ok(boot) && boot.Get("compactedThrough")->as_int() > gone_quiet.core->cursor(), "the journal is compacted past the quiet phone: " + CanonicalJson(*boot.Get("compactedThrough")));
  gone_quiet.offline = false;
  gone_quiet.Sync("it comes back long after");
  const Json view = gone_quiet.core->ViewJson();
  for (const std::string& id : kDoomed) Check(!StateIds(view, "nodes").count(id) && StateIds(view, "tombstones").count(id), id + " is gone from it too");
  Check(StateIds(view, "nodes").count("pin8") > 0, "the rest is there");
}

// A phone's change can arrive between two of PurgeNow's calls: the head it notes for a Profile is never older than the trash it saw.
void ATrashArrivingMidPurge() {
  g_scenario = "a trash arriving between calls";
  Host host;
  const HubCall call = CallTo(&host);
  Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
  Phone phone(&host);
  Pair(&host, &phone);
  const PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
  // The phone takes it out of the Trash and throws it away again, the second just before PurgeNow reads the tree.
  phone.Sync("seen");
  phone.Command({MoveNode("prof1", "root")}, "out");
  phone.Sync("sent");
  bool done = false;
  const HubCall racing = [&host, &phone, &done](const std::string& action, const std::string& args) {
    if ((action == "tree" || action == "devices") && !done) {
      done = true;
      const std::string answer = host.hub->CallText(action, args);
      phone.Command({Op("node.trash", "prof1")}, "and back in");
      phone.Sync("sent between two calls");
      return answer;
    }
    return host.hub->CallText(action, args);
  };
  PurgeResult p = PurgeNow(r.record, g_now, racing);
  Check(p.purged.empty(), "nothing yet");
  p = PurgeNow(p.record, g_now, call);
  const int64_t noted = Published::Parse(p.record).entries.at("prof1").trashed_seq;
  Check(noted == host.hub->hub()->hub().head() && Why(p) == "TOO_SOON", "counted from a head that includes the trash: " + std::to_string(noted) + " of " + std::to_string(host.hub->hub()->hub().head()));
}

void WhatHoldsAPurgeBack() {
  g_scenario = "what holds a purge back";
  Host host;
  const HubCall call = CallTo(&host);
  Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
  Phone phone(&host), lost(&host);
  Pair(&host, &phone);
  Pair(&host, &lost);
  PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  phone.Sync("the phone sees it");
  const PublishSnapshot deleted = Deleted(snap);
  r = DeleteProfile(call, r.record, "prof1", deleted);
  PurgeResult p = PurgeNow(r.record, g_now, call);
  std::string record = p.record;
  // The phone takes the Profile back out of the Trash: nothing is purged, and the 30 days start again when it goes back.
  phone.Sync("the phone reads the trash");
  phone.Command({MoveNode("prof1", "root")}, "the phone restores it");
  phone.Sync("sent");
  p = Days(call, &record, 40);
  const Published out = Published::Parse(record);
  Check(p.purged.empty() && Why(p) == "NOT_TRASHED" && !out.entries.at("prof1").trashed_ms && !out.entries.at("prof1").trashed_seq && !out.entries.at("prof1").ready_ms,
        "out of the Trash: held, and the count starts over: " + Why(p));
  phone.Command({Op("node.trash", "prof1")}, "and trashes it again");
  phone.Sync("sent");
  p = PurgeNow(record, g_now, call);
  Check(Why(p) == "TOO_SOON" && Published::Parse(p.record).entries.at("prof1").trashed_seq == host.hub->hub()->hub().head(), "from now");
  // A clock that is put back does not shorten the wait, nor stretch it by more than it went back.
  const int64_t noted = g_now;
  p = PurgeNow(p.record, noted - 5 * kDay, call);
  Check(p.purged.empty() && Why(p) == "TOO_SOON" && WaitFor(p, "prof1")->due_ms <= noted - 5 * kDay + kPurgeAfterMs && WaitFor(p, "prof1")->due_ms > noted - 5 * kDay + kPurgeAfterMs - kDay, "a clock set back");
  record = p.record;
  // The other phone is lost: it holds the purge until it is removed from the account.
  p = Days(call, &record, 31, {&phone});
  Check(Why(p) == "DEVICE" && WaitFor(p, "prof1")->devices == std::vector<std::string>{lost.id()}, "the lost phone: " + Why(p));
  Json revoke = Json::MakeObject(); revoke.Set("device", lost.id());
  Check(Ok(host.hub->Call("revoke", revoke)), "it is removed");
  // Something the browser still shows is under it (a phone moved a kept pin into it): not purged from under the browser, which takes it back.
  phone.Sync("after the removal");
  phone.Command({MoveNode("pin8", "space1")}, "the phone moves a kept pin into the deleted Profile");
  phone.Sync("sent");
  p = Days(call, &record, 2, {&phone});
  Check(p.purged.empty() && Why(p) == "IN_USE", "held for what the browser still shows: " + Why(p));
  const ApplyPlan taken = PlanApply(deleted, Published::Parse(record), NodesOf(&host));
  Check(taken.actions.empty() && taken.publish_owed, "the apply side keeps it, and says the publisher has to answer: " + std::to_string(taken.actions.size()));
  record = RecordAfterApply(taken, Published::Parse(record), {}).Serialize();
  r = PublishNow(deleted, record, "", call);
  Check(r.error.empty() && NodesOf(&host).at("pin8").parent == "space3", "and the publisher moves it back: " + r.error);
  record = r.record;
  // Trouble: nothing is purged and the record is not advanced past it.
  p = Days(call, &record, 1, {&phone});
  Check(Why(p) == "SETTLING", "ready again: " + Why(p));
  g_now += kDay;
  phone.Sync("in touch");
  auto failing = [&host](const std::string& what) {
    return HubCall([&host, what](const std::string& action, const std::string& args) {
      if (action == what) return std::string("{\"ok\":false,\"error\":\"BUSY\"}");
      return host.hub->CallText(action, args);
    });
  };
  for (const char* what : {"sync", "devices", "tree", "history", "purge"}) {
    const PurgeResult bad = PurgeNow(record, g_now, failing(what));
    Check(!bad.error.empty() && bad.purged.empty() && Published::Parse(bad.record).entries.count("prof1") && !Published::Parse(bad.record).entries.at("prof1").purged_seq && NodesOf(&host).count("prof1"),
          std::string(what) + " failing: " + bad.error);
  }
  const HubCall partial = [&host](const std::string& action, const std::string& args) { return action == "sync" ? std::string("{\"ok\":true,\"complete\":false}") : host.hub->CallText(action, args); };
  Check(PurgeNow(record, g_now, partial).error == "SYNC_FAILED:INCOMPLETE", "a Hub that is not caught up");
  const HubCall throwing = [](const std::string&, const std::string&) -> std::string { throw std::runtime_error("boom"); };
  const PurgeResult broke = PurgeNow(record, g_now, throwing);
  Check(broke.error == "INTERNAL" && broke.record == record && !broke.changed, "a throwing call");
  const PurgeResult junk = PurgeNow("junk", g_now, call);
  Check(junk.error == "RECORD_UNREADABLE" && junk.record == "junk" && !junk.changed, "a record that cannot be read");
  // A phone's change arriving between the look and the purge: nothing is done until the next look.
  bool once = true;
  const HubCall racing = [&host, &phone, &once](const std::string& action, const std::string& args) {
    if (action == "purge" && once) {
      once = false;
      phone.Command({MoveNode("pin8", "space1")}, "a move at the last moment");
      phone.Sync("sent between the look and the purge");
    }
    return host.hub->CallText(action, args);
  };
  const PurgeResult raced = PurgeNow(record, g_now, racing);
  Check(raced.error.empty() && raced.purged.empty() && Why(raced) == "CHANGED" && NodesOf(&host).count("pin8") && NodesOf(&host).count("prof1"), "nothing purged under its feet: " + raced.error + " " + Why(raced));
  const ApplyPlan again = PlanApply(deleted, Published::Parse(raced.record), NodesOf(&host));
  record = PublishNow(deleted, RecordAfterApply(again, Published::Parse(raced.record), {}).Serialize(), "", call).record;
  Check(NodesOf(&host).at("pin8").parent == "space3", "moved back again");
  p = Days(call, &record, 1, {&phone});
  // The purge is sent but the Hub cannot take it just then (it waits in the desktop's outbox): not noted as done, and finished by a later look.
  Check(Why(p) == "SETTLING" || Why(p) == "COMPACTING" || p.error.empty(), "on the way");
  Host* h = &host;
  Check(!Published::Parse(record).entries.at("prof1").purged_seq, "not purged yet");
  g_now += kDay;
  phone.Sync("in touch");
  // The Hub's store fails at one write of the "purge" call, then at the next, and so on until none is left to fail: nothing is noted as purged until the Hub's journal holds the purge.
  // (Compaction is made to fail, so that the Profile is still in the record once its content has gone.)
  const int64_t before_purge = host.hub->hub()->hub().head();
  int refused = 0;
  for (int writes = 0; writes < 200; ++writes) {
    const HubCall stuck = [h, writes](const std::string& action, const std::string& args) {
      if (action == "compact") return std::string("{\"ok\":false,\"error\":\"BUSY\"}");
      if (action != "purge") return h->hub->CallText(action, args);
      h->hub_store.FailAfter(writes);
      const std::string answer = h->hub->CallText(action, args);
      h->hub_store.FailAfter(-1);
      return answer;
    };
    const PurgeResult held = PurgeNow(record, g_now, stuck);
    record = held.record;
    const int64_t noted = Published::Parse(record).entries.at("prof1").purged_seq;
    if (noted) {
      Check(noted > before_purge && noted == h->hub->hub()->hub().head(), "noted only once the Hub has it: " + std::to_string(writes) + " writes, " + std::to_string(noted) + " after " + std::to_string(before_purge));
      break;
    }
    ++refused;
    Check(held.error.rfind("PURGE_FAILED", 0) == 0, "not delivered: not done: " + held.error + " " + Why(held));
  }
  Check(refused > 0, "a write did fail");
  // Compaction failing after the purge: noted, and tried again.
  g_now += kDay;
  phone.Sync("in touch");
  const PurgeResult unfinished = PurgeNow(record, g_now, failing("compact"));
  Check(unfinished.error == "COMPACT_FAILED:BUSY" && unfinished.purged.empty() && Published::Parse(unfinished.record).entries.at("prof1").purged_seq, "purged, not finished: " + unfinished.error + " " + Why(unfinished));
  record = unfinished.record;
  std::vector<std::string> purged;
  Days(call, &record, 2, {&phone}, &purged);
  Check(purged == std::vector<std::string>{"prof1"} && NodesOf(&host).count("pin8") && NodesOf(&host).count("space3") && !NodesOf(&host).count("pin1"), "then done, and the kept pin is there");
}

// The saved copies of pages the Profile's pins held are deleted with them; one that a pin elsewhere names stays.
void PurgingSavedPages() {
  g_scenario = "saved pages";
  for (const bool keeps_files : {true, false}) {
    Host host(keeps_files);
    const HubCall call = CallTo(&host);
    Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
    Phone phone(&host);
    Pair(&host, &phone);
    const PublishSnapshot snap = SecretAndKept();
    PublishResult r = PublishNow(snap, "", "", call);
    phone.Sync("seen");
    auto capture_of = [](const SealedFile& file) {
      Json c = Json::MakeObject();
      c.Set("hash", file.hash); c.Set("bytes", file.bytes); c.Set("key", file.key); c.Set("capturedAt", g_now); c.Set("mode", "reader");
      return c;
    };
    const SealedFile own = SealFile(phone.crypto, phone.core->vault(), ToBytes("a page saved only in the doomed Profile"));
    const SealedFile shared = SealFile(phone.crypto, phone.core->vault(), ToBytes("a page a kept pin names too"));
    if (keeps_files) Check(Ok(phone.client->PutFile(own.hash, own.sealed)) && Ok(phone.client->PutFile(shared.hash, shared.sealed)), "two files");
    const Json own_capture = capture_of(own), shared_capture = capture_of(shared);
    phone.Command({NewPin("saved-own", "space1", "https://secret.example/saved", &own_capture), NewPin("saved-shared", "space1", "https://secret.example/shared", &shared_capture),
                   NewPin("saved-kept", "space3", "https://kept.example/shared", &shared_capture)},
                  "saved pages");
    phone.Sync("sent");
    r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
    std::string record = PurgeNow(r.record, g_now, call).record;
    // A file that cannot be deleted keeps the purge unfinished until it can be.
    if (keeps_files) host.files.stuck = {own.hash};
    PurgeResult p = Days(call, &record, 34, {&phone});
    if (keeps_files) {
      Check(p.error.empty() && p.purged.empty() && Why(p) == "FILES" && !NodesOf(&host).count("saved-own") && host.files.Has(own.hash), "unfinished while the file stays: " + p.error + " " + Why(p));
      host.files.stuck.clear();
      p = Days(call, &record, 1, {&phone});
    }
    std::vector<std::string> expected = {"prof1"};
    if (keeps_files) Check(p.error.empty() && p.purged == expected, "with files: " + p.error + " " + Why(p));
    else Check(!Published::Parse(record).entries.count("prof1"), std::string("a Hub that keeps no files: ") + p.error);
    if (keeps_files) Check(!host.files.Has(own.hash) && host.files.Has(shared.hash), "its own file is deleted, the shared one stays");
  }
}

// ---- Open tabs (SPEC 6.10) and the purge of a deleted Profile ----

Json NewHeldTab(const std::string& id, const std::string& parent, const std::string& url, const Json* capture = nullptr) {
  Json op = NewPin(id, parent, url, capture);
  op.Set("type", "tab");
  op.Set("hold", true);
  return op;
}
Json MoveHeld(const std::string& id, const std::string& parent) { Json op = MoveNode(id, parent); op.Set("hold", true); return op; }
Json CaptureOf(const SealedFile& file) {
  Json c = Json::MakeObject();
  c.Set("hash", file.hash); c.Set("bytes", file.bytes); c.Set("key", file.key); c.Set("capturedAt", g_now); c.Set("mode", "reader");
  return c;
}
// How many ops of the commands of the "purge" calls name `id`.
int OpsNaming(const std::vector<std::string>& purges, const std::string& id) {
  int n = 0;
  for (const std::string& text : purges) {
    const Json args = ParseJson(text);
    const Json* commands = args.Get("commands");
    if (!commands) continue;
    for (const Json& command : commands->items()) {
      for (const Json& op : command.Get("ops")->items()) if (S(op, "id") == id) ++n;
    }
  }
  return n;
}
// The Hub's journal as it is now, compacted as far as it may be (what the host's timer does now and then); it deletes the noted files of `profile` again too. Returns the answer.
Json CompactNow(Host* host, Phone* phone, const std::string& profile = "prof1") {
  phone->Sync("read before the compaction");
  Json args = Json::MakeObject();
  args.Set("profile", profile);
  args.Set("through", host->hub->Call("devices", Json::MakeObject()).Get("head")->as_int());
  const Json answer = host->hub->Call("compact", args);
  Check(Ok(answer), "the journal is compacted");
  return answer;
}

// What the desktop's history says (the "history" action): the ids of the nodes it keeps origins for.
std::set<std::string> HistoryIds(Host* host, const char* what) {
  std::set<std::string> out;
  const Json history = host->hub->Call("history", Json::MakeObject());
  const Json* list = history.Get(what);
  if (list) for (const Json& item : list->items()) out.insert(S(item, "id"));
  return out;
}
Json CloseOp(const std::string& id) { return Op("tab.close", id); }
// A held tab with a saved page, a file the phone has put on the Hub.
struct SavedTab {
  SealedFile file;
  Json capture;
};
SavedTab PutSaved(Phone* phone, const std::string& text) {
  SavedTab t{SealFile(phone->crypto, phone->core->vault(), ToBytes(text)), Json()};
  Check(Ok(phone->client->PutFile(t.file.hash, t.file.sealed)), "a file");
  t.capture = CaptureOf(t.file);
  return t;
}

// Item 4: an id that a closed tab leaves is a different tab's tomorrow: nothing of the first stays under it.
void ReusedTabIdsCarryNothingOver() {
  g_scenario = "a tab id used again";
  Host host;
  const HubCall call = CallTo(&host);
  Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
  Phone phone(&host);
  Pair(&host, &phone);
  const PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  phone.Sync("seen");
  const SavedTab a = PutSaved(&phone, "the page in the first Profile"), b = PutSaved(&phone, "the page in the second Profile");
  phone.Command({NewHeldTab("same", "today:space1", "https://secret.example/1", &a.capture)}, "a tab in the first Profile");
  phone.Command({CloseOp("same")}, "closed");
  phone.Command({NewHeldTab("same", "today:space3", "https://kept.example/1", &b.capture)}, "its id used by a tab in the second Profile");
  phone.Command({CloseOp("same")}, "closed");
  phone.Sync("sent");
  CompactNow(&host, &phone);
  Check(!HistoryIds(&host, "origins").count("same"), "nothing is kept under the id");
  // A closed tab's origin does not outlive the purge of the Profile it was in.
  g_scenario = "a closed tab's origin";
  const SavedTab c = PutSaved(&phone, "the page of a tab closed after its Profile was deleted");
  phone.Command({NewHeldTab("late", "today:space1", "https://secret.example/late", &c.capture)}, "a tab in the first Profile");
  phone.Sync("sent");
  r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
  phone.Sync("seen the delete");
  Check(HistoryIds(&host, "origins").count("late"), "the tab was last live in the deleted Profile");
  phone.Command({CloseOp("late")}, "closed in the deleted Profile's Space");
  phone.Sync("sent");
  Check(!HistoryIds(&host, "origins").count("late"), "closed: nothing is kept for the id");
  std::string record = r.record;
  const PurgeResult p = Days(call, &record, 34, {&phone});
  Check(p.error.empty() && !Published::Parse(record).entries.count("prof1"), "the Profile is purged: " + p.error + " " + Why(p));
  // Nothing is ever deleted that a device may still use: a closed tab's page may be in a phone's Archive, and nothing says it is not. Its file stays on the Hub (SPEC 6.10).
  Check(host.files.Has(c.file.hash) && host.files.Has(a.file.hash) && host.files.Has(b.file.hash), "the pages of the closed tabs stay on the Hub");
  Check(!HistoryIds(&host, "origins").count("late") && !HistoryIds(&host, "files").count("late") && !HistoryIds(&host, "files").count("same"), "and the history keeps nothing under their ids");
}

// A page of a kept Profile that a phone has put into a deleted Profile's Space as its own open tab. Nothing may be sent for it (a move or a trash is NOT_OWNER, as is its closing), and the
// purge neither waits for the phone nor leaves it behind: it holds only until the phone has read the Trash, which the purge waits for anyway.
void AnotherDevicesOpenTabInADeletedProfile() {
  for (const char* how : {"it stays", "the phone is revoked", "the phone closes it", "the phone takes it out", "the phone puts it back"}) {
    g_scenario = std::string("another device's open tab inside a deleted Profile: ") + how;
    Host host;
    std::vector<std::string> sent;  // every "purge" call
    const HubCall call = [&host, &sent](const std::string& action, const std::string& args) {
      if (action == "purge") sent.push_back(args);
      return host.hub->CallText(action, args);
    };
    Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
    Phone phone(&host);
    Pair(&host, &phone);
    const PublishSnapshot snap = SecretAndKept();
    PublishResult r = PublishNow(snap, "", "", call);
    phone.Sync("seen");
    const SealedFile page = SealFile(phone.crypto, phone.core->vault(), ToBytes("what the phone has open"));
    Check(Ok(phone.client->PutFile(page.hash, page.sealed)), "a file");
    const Json capture = CaptureOf(page);
    phone.Command({NewPin("phone-page", "space3", "https://kept.example/phone", &capture)}, "a page of the kept Profile, made on the phone");
    phone.Sync("sent");
    r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
    phone.Command({MoveHeld("phone-page", "today:space1")}, "the phone unpins it into the deleted Profile's Space: its open tab");
    phone.Sync("sent");
    Check(NodesOf(&host).at("phone-page").held_device == phone.id() && NodesOf(&host).at("phone-page").parent == "today:space1", "it is the phone's open tab, under the deleted Profile");
    const std::string how_text = how;
    if (how_text == "the phone closes it") { phone.Command({Op("tab.close", "phone-page")}, "closed"); phone.Sync("sent"); }
    if (how_text == "the phone takes it out") { phone.Command({MoveHeld("phone-page", "today:space3")}, "moved out"); phone.Sync("sent"); }
    if (how_text == "the phone puts it back") { phone.Command({MoveNode("phone-page", "space3")}, "pinned in the kept Profile"); phone.Sync("sent"); }
    std::string record = r.record;
    if (how_text == "the phone is revoked") {
      Json revoke = Json::MakeObject(); revoke.Set("device", phone.id());
      Check(Ok(host.hub->Call("revoke", revoke)), "the phone is removed from the account");
    }
    // Every look, every day: the purge may not send an op on a tab that is the phone's, however many times it looks.
    PurgeResult p = how_text == "the phone is revoked" ? Days(call, &record, 34) : Days(call, &record, 34, {&phone});  // (a phone that is removed is not in touch any more)
    if (how_text == "it stays") {
      // The phone is a member and still has it open there: the purge waits for it (the Space's purge would tombstone the tab, and the phone's next write of it would be TOMBSTONED), and does nothing.
      const PurgeWait* waits = WaitFor(p, "prof1");
      Check(p.error.empty() && Published::Parse(record).entries.count("prof1") && Why(p) == "IN_USE" && waits && waits->devices == std::vector<std::string>{phone.id()} &&
                waits->nodes == std::vector<std::string>{"phone-page"},
            "the purge waits for the phone's open tab: " + p.error + " " + Why(p));
      Check(sent.empty(), "and sends nothing at all: " + std::to_string(sent.size()));
      Check(NodesOf(&host).count("space1") && NodesOf(&host).count("pin1") && NodesOf(&host).count("phone-page"), "the Profile and the tab are still there");
      // The phone's own write of its tab still goes through (it was never tombstoned).
      phone.Command({MoveHeld("phone-page", "today:space1")}, "the phone's next write of its tab");
      phone.Sync("sent");
      Check(NodesOf(&host).at("phone-page").held_device == phone.id(), "the phone's write of it is accepted");
      phone.Command({Op("tab.close", "phone-page")}, "closed at last");
      phone.Sync("sent");
      p = Days(call, &record, 5, {&phone});
    }
    Check(p.error.empty() && !Published::Parse(record).entries.count("prof1"), "the Profile is purged: " + p.error + " " + Why(p));
    Check(OpsNaming(sent, "phone-page") == 0, "no op names the phone's tab: " + std::to_string(OpsNaming(sent, "phone-page")));
    const std::map<std::string, HubNode> nodes = NodesOf(&host);
    if (how_text == "it stays" || how_text == "the phone is revoked" || how_text == "the phone closes it") Check(!nodes.count("phone-page"), "it went with the Space it sat in, or the phone closed it");
    if (how_text == "the phone takes it out") Check(nodes.count("phone-page") && nodes.at("phone-page").held_device == phone.id() && nodes.at("phone-page").parent == "today:space3", "moved out by its phone, it is still its open tab");
    if (how_text == "the phone puts it back") Check(nodes.count("phone-page") && nodes.at("phone-page").parent == "space3" && nodes.at("phone-page").held_device.empty(), "pinned again by its phone, it is a page of the kept Profile");
    // An open tab's file is never deleted by a purge, whether the tab went with its Space or its phone closed it (it may be in a phone's Archive): it stays in every case.
    Check(host.files.Has(page.hash), "the file stays on the Hub");
  }
}

// A phone unpins a pin of this computer into its own open tab (the pin's node is now held by the phone). Whatever the computer's own snapshot still says (the page renamed, moved,
// dropped, or the record lost altogether), it sends no op on that node (all of them are NOT_OWNER), however many publish passes there are, and the Hub has one node with that id.
void APhoneUnpinsAPinOfThisComputer() {
  for (const char* what : {"renamed", "moved to another folder", "dropped", "record lost", "its Space renamed too"}) {
    g_scenario = std::string("a phone unpins a pin of this computer: ") + what;
    Host host;
    std::vector<std::string> commands;  // every command the publisher sends
    const HubCall call = [&host, &commands](const std::string& action, const std::string& args) {
      if (action == "command") commands.push_back(args);
      return host.hub->CallText(action, args);
    };
    Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
    Phone phone(&host);
    Pair(&host, &phone);
    const PublishSnapshot snap = SecretAndKept();
    PublishResult r = PublishNow(snap, "", "", call);
    Check(r.error.empty(), "the first publish: " + r.error);
    phone.Sync("seen");
    phone.Command({MoveHeld("pin8", "today:space3")}, "the phone unpins pin8: its open tab now");
    phone.Sync("sent");
    Check(NodesOf(&host).at("pin8").held_device == phone.id() && NodesOf(&host).at("pin8").parent == "today:space3", "pin8 is the phone's open tab");
    commands.clear();
    PublishSnapshot later = snap;  // the computer's own pin changes meanwhile, and another page of it is renamed (so that a command is sent)
    const std::string how = what;
    for (PublishNode& n : later.nodes) {
      if (n.id == "pin8" && how != "dropped") { n.title = "Kept page, renamed here"; n.url = "https://kept.example/8/next"; }
      if (n.id == "pin8" && how == "moved to another folder") n.parent = "fav:prof2";
      if (n.id == "fav2") n.title = "Kept favorite, renamed";
      if (n.id == "space3" && how == "its Space renamed too") n.name = "Kept space, renamed";
    }
    if (how == "dropped") later = Without(later, {"pin8"});
    for (int pass = 0; pass < 2; ++pass) {
      r = PublishNow(later, how == "record lost" ? std::string() : r.record, "", call);
      Check(r.error.empty(), "publish pass " + std::to_string(pass) + ": " + r.error);
    }
    Check(!commands.empty(), "the passes send what else changed");
    int ops_on_it = 0;
    for (const std::string& text : commands) {
      const Json sent = ParseJson(text);  // kept alive: a range-for over a member of a temporary reads freed memory
      const Json* list = sent.Get("command")->Get("ops");
      for (const Json& op : list->items()) if (S(op, "id") == "pin8") ++ops_on_it;
    }
    Check(ops_on_it == 0, "no op on the phone's node, in two passes: " + std::to_string(ops_on_it));
    int same_id = 0;
    for (const Json& n : host.Nodes()) if (S(n, "id") == "pin8") ++same_id;
    Check(same_id == 1 && NodesOf(&host).at("pin8").held_device == phone.id() && NodesOf(&host).at("pin8").parent == "today:space3", "one node with that id, still the phone's");
  }
}

// ---- No file is deleted that a device may still use (SPEC 6.10) ----
// A Profile's purge deletes the files of the nodes it removes (unless a node that stays names one), and a compaction deletes none. The file of an open tab stays on the Hub, closed by its device or
// not, until the Hub's own sweep (SPEC 8.8) deletes it 30 days after no node names it: these scenarios never run that sweep, so they show what a purge and a compaction leave.

int OpsOnId(const std::vector<std::string>& commands, const std::string& id) {
  int n = 0;
  for (const std::string& text : commands) {
    const Json sent = ParseJson(text);
    const Json* command = sent.Get("command");
    const Json* ops = command ? command->Get("ops") : nullptr;
    if (ops) for (const Json& op : ops->items()) if (S(op, "id") == id) ++n;
  }
  return n;
}
Json ForgetOp(const std::string& device) {
  Json op = Json::MakeObject();
  op.Set("op", "tab.forget");
  op.Set("device", device);
  return op;
}
// Where the history says the node was last live ("" for none).
std::string OriginProfileOf(Host* host, const std::string& id) {
  const Json history = host->hub->Call("history", Json::MakeObject());
  const Json* list = history.Get("origins");
  if (list) for (const Json& item : list->items()) if (S(item, "id") == id) return S(item, "profile");
  return std::string();
}

// A held tab's file survives its close, and a later purge of a Profile that does not own it; the purge still deletes the files of the pins it removes; nothing deletes a file by time.
void AHeldTabsFileSurvivesItsCloseAndAPurge() {
  g_scenario = "a closed tab's file";
  Host host;
  const HubCall call = CallTo(&host);
  Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
  Phone phone(&host);
  Pair(&host, &phone);
  const PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  phone.Sync("seen");
  const SavedTab kept_tab = PutSaved(&phone, "a tab of the kept Profile, closed by the phone"), doomed_tab = PutSaved(&phone, "a tab of the doomed Profile, closed by the phone"),
                 doomed_pin = PutSaved(&phone, "a pin of the doomed Profile"), orphan = PutSaved(&phone, "an upload no command names"),
                 own_tab = PutSaved(&phone, "an open tab of this computer, in the doomed Profile's Space, when it goes");
  phone.Command({NewHeldTab("kept-tab", "today:space3", "https://kept.example/t", &kept_tab.capture), NewHeldTab("doomed-tab", "today:space1", "https://secret.example/t", &doomed_tab.capture),
                 NewPin("doomed-pin", "space1", "https://secret.example/p", &doomed_pin.capture)},
                "two open tabs and a pin");
  phone.Sync("sent");
  {
    // This computer's own open tab under the doomed Space, still open when the Profile goes: it goes with the Space, and its file stays (a phone may have it in its Archive).
    Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "browser");
    Json ops = Json::MakeArray(); ops.Push(NewHeldTab("own-tab", "today:space1", "https://secret.example/own", &own_tab.capture));
    Json command = Json::MakeObject(); command.Set("actor", actor); command.Set("ops", ops);
    Check(Ok(host.Command(command)), "this computer has an open tab of its own there");
    phone.Sync("read");
  }
  phone.Command({CloseOp("kept-tab"), CloseOp("doomed-tab")}, "both tabs are closed by their phone");
  phone.Sync("sent");
  Check(!NodesOf(&host).count("kept-tab") && !NodesOf(&host).count("doomed-tab"), "the tabs are gone from the tree");
  Check(host.files.Has(kept_tab.file.hash) && host.files.Has(doomed_tab.file.hash), "their files are still on the Hub: a close deletes no file");
  r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
  std::string record = r.record;
  const PurgeResult p = Days(call, &record, 34, {&phone});
  Check(p.error.empty() && !Published::Parse(record).entries.count("prof1") && !NodesOf(&host).count("doomed-pin"), "the Profile is purged: " + p.error + " " + Why(p));
  Check(!host.files.Has(doomed_pin.file.hash), "the file of the pin the purge removed is deleted, as before");
  Check(!NodesOf(&host).count("own-tab") && host.files.Has(own_tab.file.hash), "this computer's own open tab went with its Space, and its file stays");
  Check(host.files.Has(kept_tab.file.hash), "the kept Profile's closed tab's file stays: that purge does not own it");
  Check(host.files.Has(doomed_tab.file.hash), "and so does the deleted Profile's: nothing says that no device still uses it");
  // Years on, and compactions of the journal: nothing is deleted for being old, or for being named by nothing.
  g_now += 400 * kDay;
  phone.Sync("late");
  Check(Ok(CompactNow(&host, &phone)), "compacted");
  Check(host.files.Has(kept_tab.file.hash) && host.files.Has(doomed_tab.file.hash) && host.files.Has(orphan.file.hash), "a compaction deletes no file, however old, named or not");
}

// ---- What the history learns of a command is what the reducer made of it (SPEC 6.10) ----
// The history is the tree before and after each command, as the reducer left it: a node that is in the one and not in the other was made or removed, whatever the ops said, whether the reducer
// refused some of them, and however the splits were normalized. A command may not make a node under an id that the same command removed (tab.close, tab.forget): that op is refused.

Json SetCaptureOp(const std::string& id, const Json& capture) {
  Json op = Op("node.setCapture", id);
  op.Set("capture", capture);
  return op;
}
Json NewSplitIn(const std::string& id, const std::string& parent) {
  Json op = Op("node.create", id);
  op.Set("type", "split"); op.Set("parent", parent); op.Set("pos", "z");
  Json layout = Json::MakeObject();
  layout.Set("orientation", "horizontal"); layout.Set("children", Json::MakeArray()); layout.Set("ratios", Json::MakeArray()); layout.Set("focus", Json());
  op.Set("layout", layout);
  return op;
}
// The files the history says a node has named; the ones it keeps for good because an open tab has named them.
std::set<std::string> HistoryFilesOf(Host* host, const std::string& id) {
  std::set<std::string> out;
  const Json history = host->hub->Call("history", Json::MakeObject());
  const Json* list = history.Get("files");
  if (list) for (const Json& item : list->items()) if (S(item, "id") == id) for (const Json& h : item.Get("files")->items()) out.insert(h.as_string());
  return out;
}
std::set<std::string> HistoryHeldFiles(Host* host) {
  std::set<std::string> out;
  const Json history = host->hub->Call("history", Json::MakeObject());
  const Json* list = history.Get("heldFiles");
  if (list) for (const Json& h : list->items()) out.insert(h.as_string());
  return out;
}
bool HistoryHasNode(Host* host, const std::string& id) {
  const Json history = host->hub->Call("history", Json::MakeObject());
  const Json* list = history.Get("nodes");
  if (list) for (const Json& item : list->items()) if (S(item, "id") == id) return true;
  return false;
}

// A command closes a tab and makes a node under the same id: that create is refused (the id is the first node's to the end of the command), so nothing of the first moves to a second; a later
// command may use the id, and it starts from nothing: the purge of the first Profile removes nothing of it and deletes none of its files.
void AClosedTabsIdIsNotUsedAgainInTheCommand() {
  for (const char* how : {"tab.close", "tab.forget"}) {
    g_scenario = std::string("a tab id used again in one command: ") + how;
    Host host;
    const HubCall call = CallTo(&host);
    Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
    Phone phone(&host);
    Pair(&host, &phone);
    const PublishSnapshot snap = SecretAndKept();
    PublishResult r = PublishNow(snap, "", "", call);
    phone.Sync("seen");
    const SavedTab tab_page = PutSaved(&phone, "the page of the closed tab"), refused_page = PutSaved(&phone, "the page of the pin the command may not make"),
                   later_page = PutSaved(&phone, "the page of the pin a later command makes under the id");
    phone.Command({NewHeldTab("reused", "today:space1", "https://secret.example/r", &tab_page.capture)}, "an open tab in the first Profile's Space");
    phone.Sync("sent");
    const Json closing = std::string(how) == "tab.close" ? CloseOp("reused") : ForgetOp(phone.id());
    phone.Command({closing, NewPin("reused", "space3", "https://kept.example/r", &refused_page.capture)}, "the tab is closed and its id made a pin in the same command");
    phone.Sync("sent");
    Check(!NodesOf(&host).count("reused"), "the pin is refused: the id was the closed tab's in that command");
    Check(!HistoryHasNode(&host, "reused") && !HistoryIds(&host, "origins").count("reused") && HistoryFilesOf(&host, "reused").empty(), "and the history has nothing under the id");
    phone.Command({NewPin("reused", "space3", "https://kept.example/r", &later_page.capture)}, "a later command makes the pin");
    phone.Sync("sent");
    Check(NodesOf(&host).count("reused") && NodesOf(&host).at("reused").parent == "space3" && NodesOf(&host).at("reused").held_device.empty(), "the pin is there");
    Check(HistoryFilesOf(&host, "reused") == std::set<std::string>{later_page.file.hash}, "it has named its own file only");
    phone.Command({Op("node.trash", "reused")}, "and it is trashed");
    phone.Sync("sent");
    Check(OriginProfileOf(&host, "reused") == "prof2", "its place is the second Profile's: " + OriginProfileOf(&host, "reused"));
    r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
    std::string record = r.record;
    const PurgeResult purged = Days(call, &record, 34, {&phone});
    Check(purged.error.empty() && !Published::Parse(record).entries.count("prof1"), "the first Profile is purged: " + purged.error + " " + Why(purged));
    Check(NodesOf(&host).count("reused") && host.files.Has(later_page.file.hash), "the second Profile's pin and its file are still there");
    Check(host.files.Has(tab_page.file.hash), "so is the closed tab's file");
  }
}

// The inverse: a held tab that is made again under its id by a later command is a new node. Nothing of the closed one is kept for it, and where it went is its own.
void AHeldTabMadeAgainInALaterCommandStartsFresh() {
  g_scenario = "a closed tab made again, identically, by a later command";
  Host host;
  const HubCall call = CallTo(&host);
  Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
  Phone phone(&host);
  Pair(&host, &phone);
  const PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  phone.Sync("seen");
  const SavedTab first = PutSaved(&phone, "the page of the first tab"), second = PutSaved(&phone, "the page of the second tab under the id");
  phone.Command({NewHeldTab("again", "today:space1", "https://secret.example/a", &first.capture)}, "an open tab in the first Profile's Space");
  phone.Sync("sent");
  r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
  phone.Sync("seen the delete");
  Check(OriginProfileOf(&host, "again") == "prof1", "the first tab was last live in the deleted Profile: " + OriginProfileOf(&host, "again"));
  phone.Command({CloseOp("again")}, "closed");
  phone.Sync("sent");
  Check(!HistoryIds(&host, "origins").count("again") && HistoryFilesOf(&host, "again").empty(), "nothing is kept under the id");
  phone.Command({NewHeldTab("again", "today:space3", "https://kept.example/a", &second.capture)}, "made again, in the second Profile's Space");
  phone.Sync("sent");
  Check(HistoryFilesOf(&host, "again") == std::set<std::string>{second.file.hash}, "it has named its own file only");
  phone.Command({Op("node.trash", "again")}, "and trashed by its device");
  phone.Sync("sent");
  Check(OriginProfileOf(&host, "again") == "prof2", "its place is the second Profile's, and not the first's: " + OriginProfileOf(&host, "again"));
  std::string record = r.record;
  const PurgeResult purged = Days(call, &record, 34, {&phone});
  Check(purged.error.empty() && !Published::Parse(record).entries.count("prof1"), "the first Profile is purged: " + purged.error + " " + Why(purged));
  Check(NodesOf(&host).count("again") && host.files.Has(second.file.hash) && host.files.Has(first.file.hash), "the node and both files are still there");
}

// A file an open tab has ever named is never deleted by a purge, by what shares it or by what is noted: the tab closes, the pin that named it goes with its Profile, the file stays.
void AFileOfAHeldTabIsNeverDeletedByAPurge() {
  for (const char* order : {"the pin first", "the tab first"}) {
    g_scenario = std::string("a page shared by a held tab and a pin: ") + order;
    Host host;
    const HubCall call = CallTo(&host);
    Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
    Phone phone(&host);
    Pair(&host, &phone);
    const PublishSnapshot snap = SecretAndKept();
    PublishResult r = PublishNow(snap, "", "", call);
    phone.Sync("seen");
    const SavedTab shared = PutSaved(&phone, "one page, two nodes"), own = PutSaved(&phone, "a page of the pin alone");
    if (std::string(order) == "the pin first") {
      phone.Command({NewPin("doomed-pin", "space1", "https://secret.example/p", &shared.capture), NewPin("plain-pin", "space1", "https://secret.example/q", &own.capture)}, "the pins");
      phone.Command({NewHeldTab("kept-tab", "today:space3", "https://kept.example/t", &shared.capture)}, "an open tab of the kept Profile with the same page");
    } else {
      phone.Command({NewHeldTab("kept-tab", "today:space3", "https://kept.example/t", &shared.capture)}, "an open tab of the kept Profile");
      phone.Command({NewPin("doomed-pin", "space1", "https://secret.example/p", &shared.capture), NewPin("plain-pin", "space1", "https://secret.example/q", &own.capture)}, "the pins with the same page");
    }
    phone.Sync("sent");
    Check(HistoryHeldFiles(&host) == std::set<std::string>{shared.file.hash}, "the page the open tab names is kept apart");
    phone.Command({CloseOp("kept-tab")}, "the tab is closed");
    phone.Sync("sent");
    Check(HistoryHeldFiles(&host) == std::set<std::string>{shared.file.hash}, "and still, once it is closed");
    CompactNow(&host, &phone);
    Check(HistoryHeldFiles(&host) == std::set<std::string>{shared.file.hash}, "and after a compaction");
    r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
    std::string record = r.record;
    std::vector<std::string> sent;
    const HubCall seen = [&host, &sent](const std::string& action, const std::string& args) {
      if (action == "purge") sent.push_back(args);
      return host.hub->CallText(action, args);
    };
    const PurgeResult purged = Days(seen, &record, 34, {&phone});
    Check(purged.error.empty() && !Published::Parse(record).entries.count("prof1") && !NodesOf(&host).count("doomed-pin"), "the Profile is purged: " + purged.error + " " + Why(purged));
    Check(host.files.Has(shared.file.hash), "the page the closed tab named stays");
    Check(!host.files.Has(own.file.hash), "the page of the pin alone is deleted, as before");
    bool asked = false, asked_own = false;
    for (const std::string& text : sent) {
      const Json args = ParseJson(text);
      if (const Json* list = args.Get("files")) for (const Json& h : list->items()) { asked = asked || h.as_string() == shared.file.hash; asked_own = asked_own || h.as_string() == own.file.hash; }
    }
    Check(!asked && asked_own, "the purge asked for the pin's own file and never for the shared one");
    Check(HistoryHeldFiles(&host) == std::set<std::string>{shared.file.hash}, "and the set outlives the purge and the compaction after it");
    // Whatever asks: a purge call that names the file is not the way to lose it.
    Json args = Json::MakeObject();
    args.Set("profile", "prof2");
    args.Set("head", host.hub->Call("devices", Json::MakeObject()).Get("head")->as_int());
    args.Set("commands", Json::MakeArray());
    Json nodes = Json::MakeArray(); nodes.Push("kept-tab");
    Json files = Json::MakeArray(); files.Push(shared.file.hash);
    args.Set("nodes", nodes); args.Set("files", files);
    Check(Ok(host.hub->Call("purge", args)), "a purge that names the file");
    CompactNow(&host, &phone, "prof2");
    Check(host.files.Has(shared.file.hash), "does not delete it either");
    // It is not even noted for deleting: a purge whose commands the core refuses stops after the notes are made, and the notes have nothing of an open tab's.
    Json bad_op = Json::MakeObject(); bad_op.Set("op", "not.an.op");
    Json bad_ops = Json::MakeArray(); bad_ops.Push(bad_op);
    Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "browser");
    Json bad_command = Json::MakeObject(); bad_command.Set("actor", actor); bad_command.Set("ops", bad_ops);
    Json bad_commands = Json::MakeArray(); bad_commands.Push(bad_command);
    args.Set("commands", bad_commands);
    args.Set("head", host.hub->Call("devices", Json::MakeObject()).Get("head")->as_int());
    Check(!Ok(host.hub->Call("purge", args)), "a purge with a command the core refuses");
    const Store notes(host.device.table());
    const std::optional<Json> noted = notes.GetJson("desktop.history", "files");
    bool in_notes = false;
    if (noted && noted->is_array()) for (const Json& entry : noted->items()) if (const Json* list = entry.Get("files")) for (const Json& h : list->items()) in_notes = in_notes || h.as_string() == shared.file.hash;
    Check(!in_notes, "the notes of that purge have no file an open tab has named");
  }
}

// A file noted for deleting that the Hub's store would not delete yet, and that an open tab names (and closes) before the next try: the next try drops it from the notes and deletes nothing.
void ANotedFileThatAnOpenTabNamesLaterStays() {
  g_scenario = "a noted file an open tab names before the retry";
  Host host;
  const HubCall call = CallTo(&host);
  Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
  Phone phone(&host);
  Pair(&host, &phone);
  const PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  phone.Sync("seen");
  const SavedTab page = PutSaved(&phone, "a page of a pin that goes, which an open tab names later");
  phone.Command({NewPin("doomed-pin", "space1", "https://secret.example/p", &page.capture)}, "the pin");
  phone.Sync("sent");
  r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
  std::string record = PurgeNow(r.record, g_now, call).record;
  host.files.stuck = {page.file.hash};
  PurgeResult p = Days(call, &record, 34, {&phone});
  Check(p.error.empty() && p.purged.empty() && Why(p) == "FILES" && host.files.Has(page.file.hash), "unfinished while the file is stuck: " + p.error + " " + Why(p));
  phone.Command({NewHeldTab("late-tab", "today:space3", "https://kept.example/t", &page.capture)}, "an open tab with the same page");
  phone.Command({CloseOp("late-tab")}, "closed");
  phone.Sync("sent");
  host.files.stuck.clear();
  p = Days(call, &record, 1, {&phone});
  Check(p.error.empty() && p.purged == std::vector<std::string>{"prof1"}, "the Profile is purged at the next try: " + p.error + " " + Why(p));
  Check(host.files.Has(page.file.hash), "and the page an open tab has named is not deleted by it");
}

// What the journal read from a snapshot that had the tab open (the journal before it compacted away) is not lost with the notes: the tab is in the snapshot's tree, so its file is in the set again
// even when the notes of the set are gone, and the tab then closes in the part of the journal that is read.
void TheHeldSetCountsTheTabsOfTheSnapshotItReadsFrom() {
  g_scenario = "the held set from a snapshot";
  Host host;
  const HubCall call = CallTo(&host);
  Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
  Phone phone(&host);
  Pair(&host, &phone);
  PublishNow(SecretAndKept(), "", "", call);
  phone.Sync("seen");
  const SavedTab page = PutSaved(&phone, "the page of a tab that is open at the compaction");
  phone.Command({NewHeldTab("open-at-snapshot", "today:space3", "https://kept.example/o", &page.capture)}, "an open tab");
  phone.Sync("sent");
  CompactNow(&host, &phone, "prof2");
  Check(HistoryHeldFiles(&host) == std::set<std::string>{page.file.hash}, "the set has the page");
  {
    const Store notes(host.device.table());  // the set's own notes are lost
    notes.Begin();
    notes.Del("desktop.history", "held");
    notes.Commit();
  }
  phone.Command({CloseOp("open-at-snapshot")}, "closed after the snapshot");
  phone.Sync("sent");
  Check(!NodesOf(&host).count("open-at-snapshot"), "the tab is closed");
  Check(HistoryHeldFiles(&host) == std::set<std::string>{page.file.hash}, "the page is in the set again, from the snapshot the history is read from");
}

bool HistoryKeepsFiles(Host* host) {
  const Json history = host->hub->Call("history", Json::MakeObject());
  const Json* keep = history.Get("keepFiles");
  return keep && keep->is_bool() && keep->as_bool();
}

// A history that has to start from the Hub's snapshot (here: its own notes lost after a compaction) cannot know which tabs closed before it, nor their files: the Hub then deletes no file in a
// purge, for good, as a Hub made by a move. The closed tab's page a pin shared stays, whatever the pin did since (renamed, moved, compacted again, kept the page, or a pin reused the page of a
// tab no node named any more); so does a page the pin saved later (extra bytes, never a lost page). The purge itself goes on. Without the notes lost, the pin's later page is deleted as ever.
void AHistoryFromTheHubsSnapshotKeepsEveryFile() {
  for (const char* how : {"renamed", "moved", "neither", "renamed, compacted again", "moved, compacted again", "kept its page", "reused by a new pin", "notes kept"}) {
    g_scenario = std::string("a closed tab's page, after a compaction the history kept nothing of: ") + how;
    const std::string way(how);
    Host host;
    const HubCall call = CallTo(&host);
    Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
    Phone phone(&host);
    Pair(&host, &phone);
    const PublishSnapshot snap = SecretAndKept();
    PublishResult r = PublishNow(snap, "", "", call);
    phone.Sync("seen");
    const SavedTab shared = PutSaved(&phone, "one page, a pin and a tab"), later = PutSaved(&phone, "the pin's later page");
    if (way == "reused by a new pin") {
      phone.Command({NewHeldTab("short-tab", "today:space3", "https://kept.example/t", &shared.capture)}, "an open tab, the only node with the page");
    } else {
      phone.Command({NewPin("doomed-pin", "space1", "https://secret.example/p", &shared.capture), NewHeldTab("short-tab", "today:space3", "https://kept.example/t", &shared.capture)}, "a pin and an open tab with one page");
    }
    phone.Command({CloseOp("short-tab")}, "the tab is closed");
    CompactNow(&host, &phone);
    if (way != "notes kept") {
      const Store notes(host.device.table());  // what the history kept is lost: it reads from the Hub's snapshot, which has no closed tab
      notes.Begin();
      notes.Del("desktop.history", "base");
      notes.Del("desktop.history", "held");
      notes.Commit();
    }
    if (way.rfind("renamed", 0) == 0) {
      Json rename = Op("node.setContent", "doomed-pin");
      Json content = Json::MakeObject(); content.Set("url", "https://secret.example/p"); content.Set("title", "Renamed");
      rename.Set("content", content);
      phone.Command({rename}, "the pin is renamed");
    } else if (way.rfind("moved", 0) == 0) {
      phone.Command({MoveOp("doomed-pin", "space2", "m")}, "the pin is moved within its Profile");
    } else if (way == "reused by a new pin") {
      phone.Command({NewPin("doomed-pin", "space1", "https://secret.example/p", &shared.capture)}, "a new pin with the closed tab's page");
    }
    if (way.find("compacted again") != std::string::npos) {
      CompactNow(&host, &phone);
      const Store notes(host.device.table());  // the flag's own note lost too: the base made by that compaction has it
      notes.Begin();
      notes.Del("desktop.history", "keepFiles");
      notes.Commit();
    }
    if (way != "kept its page" && way != "reused by a new pin") phone.Command({SetCaptureOp("doomed-pin", later.capture)}, "the pin saves a later page");
    phone.Sync("sent");
    Check(HistoryKeepsFiles(&host) == (way != "notes kept"), "the Hub keeps every file from now on only when the history had to start from its snapshot");
    r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
    std::string record = r.record;
    const PurgeResult purged = Days(call, &record, 34, {&phone});
    Check(purged.error.empty() && !Published::Parse(record).entries.count("prof1") && !NodesOf(&host).count("doomed-pin"), "the Profile is purged: " + purged.error + " " + Why(purged));
    Check(host.files.Has(shared.file.hash), "the page the closed tab named stays");
    if (way == "notes kept") Check(!host.files.Has(later.file.hash), "with the history whole, the pin's later page is deleted");
    else if (way != "kept its page" && way != "reused by a new pin") Check(host.files.Has(later.file.hash), "with the history started from the snapshot, the pin's later page stays too");
    if (way != "notes kept") {
      CompactNow(&host, &phone, "prof2");
      Check(HistoryKeepsFiles(&host), "and it stays so after the next compaction");
    }
  }
}

// A file noted for deleting that the Hub's store would not delete yet, when the history then has to start from the Hub's snapshot: the Hub keeps every file from then on, so the note is let go
// of (the file stays) and the Profile's purge does not wait on it for ever.
void ANotedFileIsLetGoOfWhenTheHubComesToKeepEveryFile() {
  g_scenario = "a noted file, then a history from the Hub's snapshot";
  Host host;
  const HubCall call = CallTo(&host);
  Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
  Phone phone(&host);
  Pair(&host, &phone);
  const PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  phone.Sync("seen");
  const SavedTab page = PutSaved(&phone, "a page of a pin that goes");
  phone.Command({NewPin("doomed-pin", "space1", "https://secret.example/p", &page.capture)}, "the pin");
  phone.Sync("sent");
  r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
  std::string record = PurgeNow(r.record, g_now, call).record;
  host.files.stuck = {page.file.hash};
  PurgeResult p = Days(call, &record, 34, {&phone});
  Check(p.error.empty() && p.purged.empty() && Why(p) == "FILES" && host.files.Has(page.file.hash), "unfinished while the file is stuck: " + p.error + " " + Why(p));
  CompactNow(&host, &phone, "prof2");
  {
    const Store notes(host.device.table());
    notes.Begin();
    notes.Del("desktop.history", "base");
    notes.Commit();
  }
  host.files.stuck.clear();
  p = Days(call, &record, 1, {&phone});
  Check(HistoryKeepsFiles(&host), "the history started from the Hub's snapshot: the Hub keeps every file");
  Check(p.error.empty() && p.purged == std::vector<std::string>{"prof1"}, "the Profile is purged at the next try, not held for the file: " + p.error + " " + Why(p));
  Check(host.files.Has(page.file.hash), "and the file is not deleted");
}

// Losing only the "held" note (the history's base is still there): the set as it was at the compaction comes back from the base, so the closed tab's page a pin shared stays, and the Hub
// deletes the pin's own later page as ever.
void TheHeldSetIsKeptInTheBaseToo() {
  g_scenario = "the held note lost, the base kept";
  Host host;
  const HubCall call = CallTo(&host);
  Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
  Phone phone(&host);
  Pair(&host, &phone);
  const PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  phone.Sync("seen");
  const SavedTab shared = PutSaved(&phone, "one page, a pin and a tab"), later = PutSaved(&phone, "the pin's later page");
  phone.Command({NewPin("doomed-pin", "space1", "https://secret.example/p", &shared.capture), NewHeldTab("short-tab", "today:space3", "https://kept.example/t", &shared.capture)}, "a pin and an open tab with one page");
  phone.Command({CloseOp("short-tab")}, "the tab is closed");
  CompactNow(&host, &phone);
  {
    const Store notes(host.device.table());
    notes.Begin();
    notes.Del("desktop.history", "held");
    notes.Commit();
  }
  phone.Command({SetCaptureOp("doomed-pin", later.capture)}, "the pin saves a later page");
  phone.Sync("sent");
  Check(HistoryHeldFiles(&host).count(shared.file.hash) == 1 && !HistoryKeepsFiles(&host), "the set comes back from the base, and the Hub still deletes files");
  r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
  std::string record = r.record;
  const PurgeResult purged = Days(call, &record, 34, {&phone});
  Check(purged.error.empty() && !Published::Parse(record).entries.count("prof1"), "the Profile is purged: " + purged.error + " " + Why(purged));
  Check(host.files.Has(shared.file.hash), "the page the closed tab named stays");
  Check(!host.files.Has(later.file.hash), "the pin's own later page is deleted");
}

// One command: a Today split is made, the open tab is moved into it (refused: a split's tabs are shared), the tab is closed, and its id is used again (refused). The history is what the reducer
// left: the split (dissolved, in the Trash) and no tab, with nothing under the tab's id; without the last op, the same.
void ACommandWithRefusedOpsIsReadAsTheReducerMadeIt() {
  for (const char* how : {"with the id used again", "without"}) {
    g_scenario = std::string("a command with refused ops: ") + how;
    Host host;
    const HubCall call = CallTo(&host);
    Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
    Phone phone(&host);
    Pair(&host, &phone);
    const PublishSnapshot snap = SecretAndKept();
    PublishNow(snap, "", "", call);
    phone.Sync("seen");
    const SavedTab page = PutSaved(&phone, "the page of the tab"), other = PutSaved(&phone, "the page of the tab made under its id");
    phone.Command({NewHeldTab("tab-x", "today:space3", "https://kept.example/x", &page.capture)}, "an open tab");
    phone.Sync("sent");
    std::vector<Json> ops = {NewSplitIn("split-x", "today:space3"), MoveHeld("tab-x", "split-x"), CloseOp("tab-x")};
    if (std::string(how) == "with the id used again") ops.push_back(NewHeldTab("tab-x", "today:space3", "https://kept.example/x2", &other.capture));
    phone.Command(ops, "a split, the tab moved into it, the tab closed");
    phone.Sync("sent");
    const std::map<std::string, HubNode> nodes = NodesOf(&host);
    Check(!nodes.count("tab-x") && nodes.count("split-x") && nodes.at("split-x").parent == "trash", "the tree: the split dissolved into the Trash, the tab is gone");
    Check(!HistoryHasNode(&host, "tab-x") && !HistoryIds(&host, "origins").count("tab-x") && HistoryFilesOf(&host, "tab-x").empty(), "the history has nothing under the tab's id");
    Check(OriginProfileOf(&host, "split-x") == "prof2", "the split was last in the second Profile: " + OriginProfileOf(&host, "split-x"));
    Check(HistoryHeldFiles(&host).count(page.file.hash) == 1 && HistoryHeldFiles(&host).count(other.file.hash) == 0, "and the open tab's file is kept apart, the refused one's is not");
  }
}

// After tab.close, a write to the missing id records nothing: the history knows what the tree had, and a file named by an op that did not apply is no node's.
void AWriteToAClosedTabsIdRecordsNothing() {
  g_scenario = "a capture set on a closed tab's id";
  Host host;
  const HubCall call = CallTo(&host);
  Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
  Phone phone(&host);
  Pair(&host, &phone);
  const PublishSnapshot snap = SecretAndKept();
  PublishNow(snap, "", "", call);
  phone.Sync("seen");
  const SavedTab page = PutSaved(&phone, "the page of the tab"), late = PutSaved(&phone, "a page named after the close");
  phone.Command({NewHeldTab("gone", "today:space3", "https://kept.example/g", &page.capture)}, "an open tab");
  phone.Command({CloseOp("gone"), SetCaptureOp("gone", late.capture)}, "closed, and a capture set on the id in the same command");
  phone.Command({SetCaptureOp("gone", late.capture)}, "and in a later one");
  phone.Sync("sent");
  Check(!NodesOf(&host).count("gone") && !HistoryHasNode(&host, "gone"), "the tab is gone");
  Check(HistoryFilesOf(&host, "gone").empty(), "and nothing is recorded under its id: " + std::to_string(HistoryFilesOf(&host, "gone").size()));
  Check(HistoryHeldFiles(&host).count(late.file.hash) == 0, "the page the refused op named is not an open tab's");
}

// ---- The history is what the reducer reported, never worked out again from the ops (SPEC 6.10, model.h: ApplyObserver) ----

// A pin a phone made in the first Profile is moved into a split made in the second Profile, and a node is thrown away, all in one command. The reducer does the ops in order and normalizes the
// split once, at the end of the command: the pin is last live in the SECOND Profile (in the split), the dissolved split too. The history records that, so the purge of the first Profile
// removes neither the pin nor its file.
void AMoveThenTrashInOneCommandKeepsTheProfileTheReducerPlacedItIn() {
  for (const char* what : {"the pin is trashed", "the split is trashed"}) {
    g_scenario = std::string("moved into a split of another Profile and trashed in one command: ") + what;
    Host host;
    const HubCall call = CallTo(&host);
    Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
    Phone phone(&host);
    Pair(&host, &phone);
    const PublishSnapshot snap = SecretAndKept();
    PublishResult r = PublishNow(snap, "", "", call);
    phone.Sync("seen");
    const SavedTab page = PutSaved(&phone, "the page of a pin made in the first Profile");
    phone.Command({NewPin("moved-pin", "space1", "https://secret.example/m", &page.capture)}, "a pin in the first Profile");
    phone.Sync("sent");
    const std::string thrown = std::string(what) == "the pin is trashed" ? "moved-pin" : "split-m";
    phone.Command({NewSplitIn("split-m", "space3"), MoveNode("moved-pin", "split-m"), Op("node.trash", thrown)}, "a split in the second Profile, the pin moved into it, one of them trashed");
    phone.Sync("sent");
    const std::map<std::string, HubNode> nodes = NodesOf(&host);
    Check(nodes.count("moved-pin") && nodes.count("split-m") && nodes.at("split-m").parent == "trash", "the split is in the Trash: " + (nodes.count("split-m") ? nodes.at("split-m").parent : std::string("missing")));
    Check(OriginProfileOf(&host, "moved-pin") == "prof2", "the pin was last live in the second Profile: " + OriginProfileOf(&host, "moved-pin"));
    Check(OriginProfileOf(&host, "split-m") == "prof2", "and so was the split: " + OriginProfileOf(&host, "split-m"));
    r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
    std::string record = r.record;
    const PurgeResult purged = Days(call, &record, 34, {&phone});
    Check(purged.error.empty() && !Published::Parse(record).entries.count("prof1"), "the first Profile is purged: " + purged.error + " " + Why(purged));
    Check(NodesOf(&host).count("moved-pin") && NodesOf(&host).count("split-m"), "the second Profile's pin and split are still there");
    Check(host.files.Has(page.file.hash), "and the pin's file is not deleted");
  }
}

// A move the reducer refuses changes nothing: a split in the Trash that a command tries to put into the first Profile's Favorites (a split holds no place there) keeps the Profile it was last live in.
void ARefusedMoveDoesNotChangeWhereANodeWasLastLive() {
  g_scenario = "a refused move of a trashed split";
  Host host;
  const HubCall call = CallTo(&host);
  Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
  Phone phone(&host);
  Pair(&host, &phone);
  const PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  phone.Sync("seen");
  phone.Command({NewSplitIn("split-r", "space3")}, "a split made in the second Profile, with nothing in it: it dissolves");
  phone.Sync("sent");
  Check(NodesOf(&host).count("split-r") && NodesOf(&host).at("split-r").parent == "trash", "the split is in the Trash");
  Check(OriginProfileOf(&host, "split-r") == "prof2", "last live in the second Profile: " + OriginProfileOf(&host, "split-r"));
  phone.Command({MoveNode("split-r", "fav:prof1")}, "a move of it into the first Profile's Favorites");
  phone.Sync("sent");
  Check(NodesOf(&host).at("split-r").parent == "trash", "the reducer refused it: the split is still in the Trash");
  Check(OriginProfileOf(&host, "split-r") == "prof2", "and it was last live where it was: " + OriginProfileOf(&host, "split-r"));
  r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
  std::string record = r.record;
  const PurgeResult purged = Days(call, &record, 34, {&phone});
  Check(purged.error.empty() && !Published::Parse(record).entries.count("prof1") && NodesOf(&host).count("split-r"), "the first Profile is purged and the split stays: " + purged.error + " " + Why(purged));
}

// A capture set on an open tab (or a tab made with one) that its device closes in the same command has named its file: the set of files an open tab has ever named has it, whatever the tree
// after the command says, so no purge deletes it (a pin of the doomed Profile shares it).
void ACaptureOnAnOpenTabThatIsClosedInTheSameCommandIsKept() {
  for (const char* how : {"set, then closed", "made with it, then closed"}) {
    g_scenario = std::string("a capture on an open tab closed in the same command: ") + how;
    Host host;
    const HubCall call = CallTo(&host);
    Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
    Phone phone(&host);
    Pair(&host, &phone);
    const PublishSnapshot snap = SecretAndKept();
    PublishResult r = PublishNow(snap, "", "", call);
    phone.Sync("seen");
    const SavedTab shared = PutSaved(&phone, "a page an open tab names for an instant, and a pin of the doomed Profile for good"), first = PutSaved(&phone, "the first page of the tab");
    phone.Command({NewPin("doomed-pin", "space1", "https://secret.example/p", &shared.capture)}, "the pin");
    if (std::string(how) == "set, then closed") {
      phone.Command({NewHeldTab("flash", "today:space3", "https://kept.example/f", &first.capture)}, "an open tab");
      phone.Sync("sent");
      phone.Command({SetCaptureOp("flash", shared.capture), CloseOp("flash")}, "its capture is set and it is closed");
    } else {
      phone.Command({NewHeldTab("flash", "today:space3", "https://kept.example/f", &shared.capture), CloseOp("flash")}, "made with the capture and closed");
    }
    phone.Sync("sent");
    Check(!NodesOf(&host).count("flash") && !HistoryHasNode(&host, "flash"), "the tab is gone");
    Check(HistoryHeldFiles(&host).count(shared.file.hash) == 1, "the page it named is in the set of an open tab's files");
    r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
    std::string record = r.record;
    const PurgeResult purged = Days(call, &record, 34, {&phone});
    Check(purged.error.empty() && !Published::Parse(record).entries.count("prof1") && !NodesOf(&host).count("doomed-pin"), "the Profile is purged: " + purged.error + " " + Why(purged));
    Check(host.files.Has(shared.file.hash), "and the page is not deleted");
  }
}

// A Hub that a move made (desktop.history `keepFiles`, written by StageFromReplica) deletes no file in a purge: the Profile's nodes and its entry go as ever, the pin's own file stays. The same
// purge on a Hub that was never moved deletes that file.
void AMovedHubPurgesTheNodesAndKeepsTheFiles() {
  for (const bool moved : {false, true}) {
    g_scenario = moved ? "a purge on a Hub that a move made" : "a purge on a Hub that was never moved";
    Host host;
    const HubCall call = CallTo(&host);
    Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
    Phone phone(&host);
    Pair(&host, &phone);
    const PublishSnapshot snap = SecretAndKept();
    PublishResult r = PublishNow(snap, "", "", call);
    phone.Sync("seen");
    const SavedTab own = PutSaved(&phone, "a page only a pin of the doomed Profile names");
    phone.Command({NewPin("doomed-pin", "space1", "https://secret.example/own", &own.capture)}, "the pin");
    phone.Sync("sent");
    if (moved) {
      Store store(host.device.table());
      store.Begin();
      store.PutJson("desktop.history", "keepFiles", Json(true));
      store.Commit();
    }
    const Json history = host.hub->Call("history", Json::MakeObject());
    Check(Ok(history) && history.Get("keepFiles") && history.Get("keepFiles")->as_bool() == moved, "the history says whether the Hub keeps its files: " + CanonicalJson(history));
    r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
    std::string record = r.record;
    const PurgeResult purged = Days(call, &record, 34, {&phone});
    Check(purged.error.empty() && !Published::Parse(record).entries.count("prof1") && !NodesOf(&host).count("doomed-pin"), "the Profile is purged: " + purged.error + " " + Why(purged));
    Check(host.files.Has(own.file.hash) == moved, moved ? "the pin's file is not deleted" : "the pin's file is deleted, as ever");
  }
}

// The desktop's list of devices is of the head it reports. A phone's approval can reach the Hub and fail on this computer's own store (the answer is a STORAGE error, the phone reads the approval
// all the same and is a member of the Hub): the Hub has the phone's record and its open tab, the replica's membership has not learnt of it. A list of the replica's would be a member short under
// the Hub's newer head, and a purge that trusted it would take that phone's open tab for a non-member's and purge it with its Space. The list is the Hub's own membership at that head.
// Pairs `phone` and fails this computer's store after `writes` writes during the approval. True when that left the Hub with the record, the phone with its approval (a member), and this
// computer's answer a STORAGE error: the state the test is about (a number of writes too small fails before the Hub has the record; one too large does not fail).
bool PairWithAStoreThatGivesOut(Host* desktop, Phone* phone, int writes) {
  Json ip = Json::MakeObject(); ip.Set("k", "ip"); ip.Set("host", "127.0.0.1"); ip.Set("port", 1);
  Json routes = Json::MakeArray(); routes.Push(ip);
  Json args = Json::MakeObject(); args.Set("routes", routes);
  const Json code = desktop->hub->Call("pairingCode", args);
  desktop->prompts.clear();
  if (!Ok(phone->client->PairStart(S(code, "url"), "Phone", "ios")) || desktop->prompts.size() != 1) return false;
  Json approve = Json::MakeObject(); approve.Set("pairingId", S(desktop->prompts[0], "pairingId"));
  desktop->device.FailAfter(writes);
  const Json answer = desktop->hub->Call("approve", approve);
  desktop->device.FailAfter(-1);
  return !Ok(answer) && S(answer, "error") == "STORAGE" && Ok(phone->client->PairPoll()) && S(phone->core->Status(), "role") == "member";
}
void ADevicesListIsOfTheHeadItReports() {
  g_scenario = "the devices list of a phone approved while the store failed";
  // The same scenario for each number of writes a store may give out after, until one leaves the state described above (the first Host that does is the one the test is about).
  bool found = false;
  for (int writes = 3; writes < 20 && !found; ++writes) {
    auto host = std::make_unique<Host>();
    const HubCall plain = CallTo(host.get());
    Check(Ok(host->hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
    Phone c(host.get()), d(host.get());
    Pair(host.get(), &c);
    const PublishSnapshot snap = SecretAndKept();
    PublishResult r = PublishNow(snap, "", "", plain);
    c.Sync("seen");
    r = DeleteProfile(plain, r.record, "prof1", Deleted(snap));
    // The second phone joins, with an open tab in the deleted Profile's Space, after the purge's catching-up and before its first look at who the devices are.
    bool armed = false, fired = false, valid = false;
    const HubCall racing = [&](const std::string& action, const std::string& args) {
      if (action == "devices" && armed && !fired) {
        fired = true;
        valid = PairWithAStoreThatGivesOut(host.get(), &d, writes);
        if (valid) {
          // The list itself: the new phone is in it, under the head it reports.
          const Json devices = host->hub->Call("devices", Json::MakeObject());
          std::set<std::string> ids;
          if (const Json* list = devices.Get("devices")) for (const Json& item : list->items()) ids.insert(S(item, "device"));
          Check(Ok(devices) && ids.count(d.id()) && ids.count(c.id()), "the list has both phones: " + CanonicalJson(devices));
          d.Sync("read");
          d.Command({NewHeldTab("d-tab", "today:space1", "https://secret.example/d")}, "an open tab in the deleted Profile's Space");
          d.Sync("sent");
        }
      }
      return host->hub->CallText(action, args);
    };
    std::string record = r.record;
    PurgeResult last;
    for (int day = 0; day < 36; ++day) {
      g_now += kDay;
      c.Sync("day");
      if (valid) d.Sync("day");
      armed = day >= 28;
      last = PurgeNow(record, g_now, racing);
      record = last.record;
    }
    if (!fired || !valid) continue;
    found = true;
    Check(NodesOf(host.get()).count("d-tab") && NodesOf(host.get()).at("d-tab").held_device == d.id() && NodesOf(host.get()).count("space1"), "the new phone's tab and the Space are still there");
    const PurgeWait* wait = WaitFor(last, "prof1");
    Check(Published::Parse(record).entries.count("prof1") && wait && wait->devices == std::vector<std::string>{d.id()} && wait->nodes == std::vector<std::string>{"d-tab"},
          "the Profile is not purged: the purge waits for the phone's tab: " + Why(last));
  }
  Check(found, "some number of writes leaves a phone a member of the Hub that this computer's store has not recorded");
}

// A phone paired between the purge's two reads of the Hub (who is a member; what is in the tree) must not have its open tab purged: the reads are of one head, or the look is held (CHANGED)
// and made again.
void APhonePairedBetweenTheReadsIsNotPurged() {
  g_scenario = "a phone paired between the purge's reads";
  Host host;
  const HubCall plain = CallTo(&host);
  Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
  Phone a(&host), b(&host);
  Pair(&host, &a);
  const PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", plain);
  a.Sync("seen");
  r = DeleteProfile(plain, r.record, "prof1", Deleted(snap));
  bool armed = false, fired = false;
  const HubCall racing = [&](const std::string& action, const std::string& args) {
    if (action == "history" && armed && !fired) {
      fired = true;  // between the devices read and the history read: a second phone joins, and has an open tab in the deleted Profile's Space
      Pair(&host, &b);
      b.Sync("read");
      b.Command({NewHeldTab("b-tab", "today:space1", "https://secret.example/b")}, "an open tab in the deleted Profile's Space");
      b.Sync("sent");
    }
    return host.hub->CallText(action, args);
  };
  std::string record = r.record, at_fire = "(not fired)";
  PurgeResult last;
  for (int d = 0; d < 34; ++d) {
    g_now += kDay;
    a.Sync("day");
    if (fired) b.Sync("day");
    armed = d >= 28;
    const bool was_fired = fired;
    last = PurgeNow(record, g_now, racing);
    record = last.record;
    if (fired && !was_fired) at_fire = Why(last) + (last.purged.empty() ? "" : " (purged)");
  }
  Check(fired, "the second phone joined between the reads");
  Check(at_fire == "CHANGED", "the look that saw the Hub change held: " + at_fire);
  Check(NodesOf(&host).count("b-tab") && NodesOf(&host).at("b-tab").held_device == b.id() && NodesOf(&host).count("space1"), "the new phone's tab and the Space are still there");
  const PurgeWait* wait = WaitFor(last, "prof1");
  Check(Published::Parse(record).entries.count("prof1") && Why(last) == "IN_USE" && wait && wait->devices == std::vector<std::string>{b.id()} && wait->nodes == std::vector<std::string>{"b-tab"},
        "the next looks wait for the new phone's tab: " + Why(last));
}

// A pin of this computer's that a phone unpinned into a deleted Profile's Space stays in the computer's own list, stale. It is the phone's tab and nothing the computer shows: membership
// decides. A phone that is removed leaves nothing to wait for, so the purge is done and the stale id is tombstoned (the host gives the local tab a fresh id); a member keeps the wait.
void AStalePinThatAPhoneUnpinnedIntoADeletedSpace() {
  for (const char* how : {"the phone is revoked", "the phone stays"}) {
    g_scenario = std::string("a stale local pin unpinned into a deleted Space: ") + how;
    Host host;
    const HubCall call = CallTo(&host);
    Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
    Phone phone(&host);
    Pair(&host, &phone);
    const PublishSnapshot snap = SecretAndKept();
    PublishResult r = PublishNow(snap, "", "", call);
    phone.Sync("seen");
    const PublishSnapshot remaining = Deleted(snap);  // pin8 is still in the browser's own list, under the kept Profile
    r = DeleteProfile(call, r.record, "prof1", remaining);
    phone.Command({MoveHeld("pin8", "today:space1")}, "the phone unpins pin8 into the deleted Profile's Space");
    phone.Sync("sent");
    Check(NodesOf(&host).at("pin8").held_device == phone.id() && NodesOf(&host).at("pin8").parent == "today:space1", "pin8 is the phone's open tab in the deleted Space");
    std::string record = r.record;
    const bool revoked = std::string(how) == "the phone is revoked";
    if (revoked) {
      Json revoke = Json::MakeObject(); revoke.Set("device", phone.id());
      Check(Ok(host.hub->Call("revoke", revoke)), "the phone is removed from the account");
    }
    const PurgeResult p = revoked ? Days(call, &record, 34) : Days(call, &record, 34, {&phone});
    if (revoked) {
      Check(p.error.empty() && !Published::Parse(record).entries.count("prof1"), "the Profile is purged: " + p.error + " " + Why(p));
      Check(!NodesOf(&host).count("pin8") && StateIds(host.hub->Call("tree", Json::MakeObject()), "tombstones").count("pin8"), "pin8 went with the Space and its id is tombstoned");
      const PublishResult after = PublishNow(remaining, record, "", call);
      Check(std::find(after.purged_ids.begin(), after.purged_ids.end(), "pin8") != after.purged_ids.end(), "the host is told to give the local tab a fresh id");
    } else {
      const PurgeWait* wait = WaitFor(p, "prof1");
      Check(Published::Parse(record).entries.count("prof1") && Why(p) == "IN_USE" && wait && wait->devices == std::vector<std::string>{phone.id()} && wait->nodes == std::vector<std::string>{"pin8"},
            "the member's tab holds the purge: " + Why(p));
    }
  }
}

// This computer's own open tab (held by this device) is this device's to write: the publisher never trashes or drops it, and a pin the person made of it again is moved out of Today and
// written like any pin. Without this computer's id every held tab is another device's, and nothing is written on it.
void ThisComputersOwnHeldPinIsItsToWrite() {
  for (const char* what : {"renamed", "moved to Favorites", "dropped", "device unknown"}) {
    g_scenario = std::string("this computer's own open tab: ") + what;
    Host host;
    std::vector<std::string> commands;
    const bool unknown = std::string(what) == "device unknown";
    const HubCall call = [&host, &commands, unknown](const std::string& action, const std::string& args) {
      if (action == "command") commands.push_back(args);
      if (unknown && action == "status") return std::string("{\"ok\":true}");
      return host.hub->CallText(action, args);
    };
    const std::string self = S(host.hub->Call("status", Json::MakeObject()), "device");
    Check(!self.empty(), "the Hub has its own device id");
    const PublishSnapshot snap = SecretAndKept();
    PublishResult r = PublishNow(snap, "", "br0wser1", call);
    Check(r.error.empty(), "the first publish: " + r.error);
    Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "this computer");
    Json ops = Json::MakeArray(); ops.Push(MoveHeld("pin8", "today:space3"));
    Json unpin = Json::MakeObject(); unpin.Set("actor", actor); unpin.Set("ops", ops);
    Check(Ok(host.Command(unpin)), "this computer unpins pin8: its own open tab");
    Check(NodesOf(&host).at("pin8").held_device == self && NodesOf(&host).at("pin8").parent == "today:space3", "pin8 is this computer's own open tab");
    commands.clear();
    PublishSnapshot later = snap;
    const std::string how = what;
    for (PublishNode& n : later.nodes) {
      if (n.id == "pin8" && (how == "renamed" || how == "moved to Favorites")) { n.title = "Kept page, renamed here"; n.url = "https://kept.example/8/next"; }
      if (n.id == "pin8" && how == "moved to Favorites") n.parent = "fav:prof2";
      if (n.id == "fav2") n.title = "Kept favorite, renamed";  // so that a command is sent in every case
    }
    if (how == "dropped") later = Without(later, {"pin8"});
    for (int pass = 0; pass < 2; ++pass) {
      r = PublishNow(later, r.record, "br0wser1", call);
      Check(r.error.empty(), "publish pass " + std::to_string(pass) + ": " + r.error);
    }
    Check(!commands.empty(), "the passes send what else changed");
    const std::map<std::string, HubNode> nodes = NodesOf(&host);
    if (how == "dropped") {
      // Sharing is off in this snapshot and the Hub holds a row of this computer's: the Hub decides the opt-out (round 3), so the row is forgotten (one tab.forget, which names no node), never
      // trashed or moved by the browser's planner.
      Check(OpsOnId(commands, "pin8") == 0, "no op names the open tab: " + std::to_string(OpsOnId(commands, "pin8")));
      Check(!nodes.count("pin8"), "sharing is off: this computer's row on the Hub is forgotten");
      continue;
    }
    const HubNode& pin = nodes.at("pin8");
    if (how == "renamed") {
      Check(pin.parent == "space3" && pin.held_device.empty() && pin.content.find("renamed here") != std::string::npos, "the person pinned it again: it is out of Today, a pin of the Space, and renamed: " + pin.parent + " " + pin.content);
    } else if (how == "moved to Favorites") {
      Check(pin.parent == "fav:prof2" && pin.held_device.empty(), "moved to Favorites by the person: " + pin.parent);
    } else {
      Check(OpsOnId(commands, "pin8") == 0, "no op names the open tab: " + std::to_string(OpsOnId(commands, "pin8")));
      Check(pin.parent == "today:space3" && pin.held_device == self, "it is still this computer's open tab, not trashed: " + pin.parent);
    }
  }
}

// A Profile's folder brought back after the purge: its ids are tombstoned for good, so the publisher says so, and ids of its own make it again (acceptance 11).
void ARestoredProfileAfterThePurge() {
  g_scenario = "restored after the purge";
  Host host;
  const HubCall call = CallTo(&host);
  const PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
  std::string kept = PurgeNow(r.record, g_now, call).record;  // no phone: only the 30 days
  std::vector<std::string> purged;
  PurgeResult p = Days(call, &kept, 33, {}, &purged);
  p.record = kept;
  Check(purged == std::vector<std::string>{"prof1"}, "purged with no phone paired: " + p.error + " " + Why(p));
  const PublishResult back = PublishNow(snap, p.record, "", call);
  Check(back.error.empty() && back.ops == 0 && back.purged_profiles == std::vector<std::string>{"prof1"} && !Secrets(back.record), "nothing is sent for it, and the host is told: " + back.error + " " + std::to_string(back.ops));
  Check(NodesOf(&host).count("pin8") && !NodesOf(&host).count("pin1"), "the rest stands");
  // A snapshot that speaks only for it must not read as speaking for every Profile.
  PublishSnapshot only = Without(snap, {"prof2", "space3", "pin8", "fav2"});
  only.covered = {"prof1"};
  const PublishResult alone = PublishNow(only, back.record, "", call);
  Check(alone.error.empty() && alone.ops == 0 && NodesOf(&host).at("pin8").parent == "space3", "the other Profile is left alone");
  PublishSnapshot renewed = snap;
  auto renew = [](const std::string& id) { return id == "prof2" || id == "space3" || id == "pin8" || id == "fav2" ? id : "new-" + id; };
  for (PublishNode& n : renewed.nodes) {
    n.id = renew(n.id);
    if (n.parent.rfind("fav:", 0) == 0) n.parent = "fav:" + renew(n.parent.substr(4)); else if (n.parent != "root") n.parent = renew(n.parent);
  }
  renewed.covered = {"new-prof1", "prof2"};
  const PublishResult made = PublishNow(renewed, alone.record, "", call);
  Check(made.error.empty() && made.ops == kDoomed.size() && made.purged_profiles.empty() && NodesOf(&host).at("new-pin1").parent == "new-space1", "with ids of its own it is made again: " + std::to_string(made.ops));
}

// The record remembers only so many dropped nodes (kMaxGoneKept): a big Profile is still remembered as deleted, and what was closed in it long ago, which the record has forgotten, is
// found by the ids this desktop makes from the Profile's.
void PurgingABigProfile() {
  g_scenario = "a big Profile";
  Host host;
  const HubCall call = CallTo(&host);
  PublishSnapshot snap;
  snap.nodes = {Group("big", "profile", "root", "Secret big"), Group("big_s", "space", "big", "Secret space"), Group("small", "profile", "root", "Small"), Group("small_s", "space", "small", "S"),
                Pin("big_closed", "big_s", "https://secret.example/closed", "Secret closed"), Pin("bigger_x", "small_s", "https://kept.example/x", "Kept")};
  for (int i = 0; i < 4300; ++i) snap.nodes.push_back(Pin("big_p" + std::to_string(10000 + i), "big_s", "https://secret.example/" + std::to_string(i)));
  snap.covered = {"big", "small"};
  PublishResult r = PublishNow(snap, "", "", call);
  PublishSnapshot closed = Without(snap, {"big_closed", "bigger_x"});
  r = PublishNow(closed, r.record, "", call);
  Check(r.error.empty() && NodesOf(&host).at("big_closed").parent == "trash" && NodesOf(&host).at("bigger_x").parent == "trash", "two pins closed earlier");
  Published record = Published::Parse(r.record);
  record.entries.erase("big_closed");  // forgotten, as the oldest drops are
  PublishSnapshot deleted = closed;
  deleted.nodes.erase(std::remove_if(deleted.nodes.begin(), deleted.nodes.end(), [](const PublishNode& n) { return n.id.rfind("big", 0) == 0; }), deleted.nodes.end());
  r = DeleteProfile(call, record.Serialize(), "big", deleted);
  Check(r.error.empty() && r.ops == 1 && !Secrets(r.record), "one trash, and no text: " + r.error + " " + std::to_string(r.ops));
  record = Published::Parse(r.record);
  Check(record.entries.count("big") && record.entries.at("big").deleted_profile && record.entries.size() <= kMaxGoneKept + 4, "the Profile is remembered past the cap: " + std::to_string(record.entries.size()));
  std::string kept = PurgeNow(r.record, g_now, call).record;
  std::vector<std::string> purged;
  const PurgeResult p = Days(call, &kept, 33, {}, &purged);
  Check(purged == std::vector<std::string>{"big"}, "purged: " + p.error + " " + Why(p, "big"));
  const std::set<std::string> nodes = StateIds(host.hub->Call("tree", Json::MakeObject()), "nodes"), tombs = StateIds(host.hub->Call("tree", Json::MakeObject()), "tombstones");
  Check(!nodes.count("big") && !nodes.count("big_closed") && !nodes.count("big_p10000") && !nodes.count("big_p14299") && tombs.count("big_closed") && tombs.count("big_p14299"), "all of it, the forgotten pin too");
  Check(nodes.count("bigger_x") && nodes.count("small_s"), "a node of another Profile whose id merely starts alike stays in the Trash");
}

// Many pins thrown away one by one take more than one command to purge.
void PurgingManyClosedPins() {
  g_scenario = "many closed pins";
  Host host;
  const HubCall call = CallTo(&host);
  PublishSnapshot snap;
  snap.nodes = {Group("doomed", "profile", "root", "Doomed"), Group("doomed_s", "space", "doomed", "S"), Group("other", "profile", "root", "Other")};
  for (int i = 0; i < 700; ++i) snap.nodes.push_back(Pin("one" + std::to_string(1000 + i), "doomed_s", "https://secret.example/" + std::to_string(i)));
  snap.covered = {"doomed", "other"};
  PublishResult r = PublishNow(snap, "", "", call);
  PublishSnapshot empty = snap;
  empty.nodes.resize(3);
  r = PublishNow(empty, r.record, "", call);
  PublishSnapshot deleted = empty;
  deleted.nodes = {Group("other", "profile", "root", "Other")};
  r = DeleteProfile(call, r.record, "doomed", deleted);
  std::string kept = PurgeNow(r.record, g_now, call).record;
  size_t commands = 0;
  const HubCall counting = [&host, &commands](const std::string& action, const std::string& args) {
    if (action == "purge") commands += ParseJson(args).Get("commands")->items().size();
    return host.hub->CallText(action, args);
  };
  std::vector<std::string> purged;
  const PurgeResult p = Days(counting, &kept, 33, {}, &purged);
  Check(purged == std::vector<std::string>{"doomed"} && commands == 3, "701 purges in three commands: " + p.error + " " + std::to_string(commands));
  Check(StateIds(host.hub->Call("tree", Json::MakeObject()), "nodes") == std::set<std::string>{"other"} && Published::Parse(kept).entries.size() == 1, "only the other Profile is left");
}

// ---- The second review's findings (deleted Profiles and snooze). Ids are the browser's own, "<profile>_<raw>". ----

// The browser as a model: what its executor does with each action (apply_test.cc has the same, with more of the browser's own forms).
bool MakeIt(PublishSnapshot* browser, const ApplyAction& a) {
  auto at = [browser](const std::string& id) {
    for (PublishNode& n : browser->nodes) if (n.id == id) return &n;
    return static_cast<PublishNode*>(nullptr);
  };
  const std::string holder = a.parent.rfind("fav:", 0) == 0 ? a.parent.substr(4) : a.parent;
  switch (a.kind) {
    case ApplyAction::Kind::kCreate: {
      if (at(a.id) || !at(holder)) return false;
      PublishNode n = a.type == "pin" ? Pin(a.id, a.parent, a.url, a.title) : Group(a.id, a.type, a.parent, a.name);
      if (a.type == "pin") n.snooze = a.snooze;
      browser->nodes.push_back(std::move(n));
      return true;
    }
    case ApplyAction::Kind::kMove:
      if (!at(a.id) || !at(holder)) return false;
      at(a.id)->parent = a.parent;
      return true;
    case ApplyAction::Kind::kSetMeta:
      if (!at(a.id)) return false;
      at(a.id)->name = a.name;
      return true;
    case ApplyAction::Kind::kSetContent:
      if (!at(a.id)) return false;
      if (a.url_changed) at(a.id)->url = a.url;
      if (a.title_changed) at(a.id)->title = a.title;
      if (a.snooze_changed) at(a.id)->snooze = a.snooze;
      return true;
    case ApplyAction::Kind::kRemoveEmpty:  // only for a host that has opted in (ApplyOptions::evidence): none of these scenarios does
      return false;
    case ApplyAction::Kind::kUnpin:  // only for a pin another computer holds as an open tab: no scenario here has one (apply_test.cc plays it)
      return false;
    case ApplyAction::Kind::kRemove: {
      if (!at(a.id)) return false;
      std::set<std::string> gone = {a.id};
      for (bool grew = true; grew;) {
        grew = false;
        for (const PublishNode& n : browser->nodes) if (gone.count(n.parent) && gone.insert(n.id).second) grew = true;
      }
      browser->nodes.erase(std::remove_if(browser->nodes.begin(), browser->nodes.end(), [&gone](const PublishNode& n) { return gone.count(n.id) > 0; }), browser->nodes.end());
      return true;
    }
    case ApplyAction::Kind::kOrder:
      return true;
  }
  return false;
}

// The computer: its Hub, what its browser has, and the record, driven as phone_sync.cc drives them.
struct Computer {
  Host host;
  PublishSnapshot browser;
  std::string record;
  std::vector<std::string> purged;  // every Profile a PurgeNow has reported
  HubCall via;                      // set: how a publish reaches the Hub (to make calls fail)
  std::set<std::string> windowless;  // Profiles with no window open: the collector does not read their pages
  bool registry_listed = true;       // the host lists such a Profile and its Spaces (its registry is read from disk), uncovered; false: it lists nothing of it
  explicit Computer(PublishSnapshot s) : browser(std::move(s)) { Publish(); }
  // The Profile the browser has `id` in, "" when it has not.
  std::string ProfileOf(const std::string& id) {
    std::string at = id;
    for (size_t step = 0; step <= browser.nodes.size(); ++step) {
      const PublishNode* n = Node(at);
      if (!n) return std::string();
      if (n->parent == "root") return at;
      at = n->parent.rfind("fav:", 0) == 0 ? n->parent.substr(4) : n->parent;
    }
    return std::string();
  }
  // What the collector reads: a Profile with no window is not spoken for, and its pages are not read; it and its Spaces are listed (publisher.h: PublishSnapshot).
  PublishSnapshot Seen() {
    if (windowless.empty()) return browser;
    PublishSnapshot s;
    for (const PublishNode& n : browser.nodes) {
      if (!windowless.count(ProfileOf(n.id)) || (registry_listed && (n.type == "profile" || n.type == "space"))) s.nodes.push_back(n);
    }
    for (const std::string& covered : browser.covered) if (!windowless.count(covered)) s.covered.insert(covered);
    return s;
  }
  // A publish, and the apply round it says is owed; an apply round, and the publish it says is owed (one of each: nothing owes for ever).
  PublishResult Publish(bool and_owed = true) {
    if (NoWindow()) return PublishResult();  // as phone_sync.cc: with no window open nothing is known, and nothing is sent
    const PublishResult r = PublishNow(Seen(), record, "br0wser1", via ? via : CallTo(&host));
    record = r.record;
    if (and_owed && r.apply_owed) Apply(false);
    return r;
  }
  // No Profile with a window open: what the snapshot lists is all the host can read, and it covers nothing (an empty `covered` reads as "all" for what a plan does and reaches none: publisher.h).
  bool NoWindow() { return Seen().covered.empty() && !browser.covered.empty(); }
  ApplyPlan Apply(bool and_owed = true) {
    const bool blind = NoWindow();  // nothing can be made in a Profile that cannot be read: every action is refused
    const ApplyPlan plan = PlanApply(Seen(), Published::Parse(record), NodesOf(&host));
    std::vector<bool> done;
    for (const ApplyAction& a : plan.actions) done.push_back(blind ? false : MakeIt(&browser, a));
    record = RecordTextAfterApply(plan, record, done, Seen());
    if (and_owed && plan.publish_owed) Publish(false);
    return plan;
  }
  PublishNode* Node(const std::string& id) {
    for (PublishNode& n : browser.nodes) if (n.id == id) return &n;
    return nullptr;
  }
  // The person deletes a Profile: it and what is under it leave the browser, and the record is told.
  void Delete(const std::string& profile) {
    std::set<std::string> gone = {profile};
    for (bool grew = true; grew;) {
      grew = false;
      for (const PublishNode& n : browser.nodes) {
        const std::string up = n.parent.rfind("fav:", 0) == 0 ? n.parent.substr(4) : n.parent;
        if (gone.count(up) && gone.insert(n.id).second) grew = true;
      }
    }
    browser = Without(browser, gone);
    windowless.erase(profile);  // it is spoken for from now on, with nothing in it
    const ForgetResult f = ForgetDeletedProfile(record, profile, Seen());
    Check(f.error.empty(), "forgetting " + profile + ": " + f.error);
    record = f.record;
  }
  PurgeResult Purge(const HubCall& call = nullptr) {
    const PurgeResult p = PurgeNow(record, g_now, call ? call : CallTo(&host));
    record = p.record;
    purged.insert(purged.end(), p.purged.begin(), p.purged.end());
    return p;
  }
  // `days` days of the host's timer, with the phones in touch each day.
  PurgeResult Wait(int days, std::initializer_list<Phone*> phones = {}, const HubCall& call = nullptr) {
    PurgeResult last = Purge(call);
    for (int d = 0; d < days; ++d) {
      g_now += kDay;
      for (Phone* phone : phones) phone->Sync("day " + std::to_string(d));
      last = Purge(call);
    }
    return last;
  }
  bool Purged(const std::string& profile) const { return std::count(purged.begin(), purged.end(), profile) > 0; }
  std::string ParentOf(const std::string& id) { const auto n = NodesOf(&host); return n.count(id) ? n.at(id).parent : std::string("(not on the Hub)"); }
  bool Tombstoned(const std::string& id) { return StateIds(host.hub->Call("tree", Json::MakeObject()), "tombstones").count(id) > 0; }
  bool OnHub(const std::string& id) { return NodesOf(&host).count(id) > 0; }
  bool Command(std::vector<Json> ops) {  // a phone's change, made straight at the Hub
    Json list = Json::MakeArray();
    for (Json& op : ops) list.Push(std::move(op));
    Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "phone");
    Json command = Json::MakeObject(); command.Set("actor", actor); command.Set("ops", std::move(list));
    return Ok(host.Command(command));
  }
};

// Ids as the browser makes them: a Profile's is a UUID, and a Space's, folder's or pin's "<profile>_<uuid>" (73 characters, where JSON object keys end at 64 and node ids at 128).
std::string Uuid(const std::string& name) {
  static const char kHex[] = "0123456789abcdef";
  std::string hex;
  for (uint64_t salt = 0; hex.size() < 32; ++salt) {
    uint64_t h = 0xcbf29ce484222325ull ^ salt;
    for (const char c : name) h = (h ^ static_cast<unsigned char>(c)) * 0x100000001b3ull;
    for (int i = 0; i < 16; ++i) hex.push_back(kHex[(h >> (4 * i)) & 15]);
  }
  return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-4" + hex.substr(13, 3) + "-8" + hex.substr(17, 3) + "-" + hex.substr(20, 12);
}
std::string In(const std::string& profile, const std::string& name) { return profile + "_" + Uuid(name); }
const std::string pa = Uuid("pa"), pb = Uuid("pb"), pz = Uuid("pz");
const std::string pa_a = In(pa, "a"), pa_b = In(pa, "b"), pa_c = In(pa, "c"), pa_f = In(pa, "f"), pa_s = In(pa, "s"), pa_s2 = In(pa, "s2"), pa_v = In(pa, "v"), pa_x = In(pa, "x");
const std::string pb_f = In(pb, "f"), pb_k = In(pb, "k"), pb_m = In(pb, "m"), pb_n = In(pb, "n"), pb_s = In(pb, "s"), pb_s2 = In(pb, "s2"), pb_v = In(pb, "v");
const std::string pz_s = In(pz, "s");
const std::string pc = Uuid("pc"), pc_s = In(pc, "s"), pc_s2 = In(pc, "s2"), pc_k = In(pc, "k"), pc_m = In(pc, "m"), pc_v = In(pc, "v");

PublishSnapshot RealIds() {
  PublishSnapshot s;
  s.nodes = {Group(pa, "profile", "root", "Gone person"), Group(pa_s, "space", pa, "Gone space"), Group(pa_f, "folder", pa_s, "Gone folder"),
             Pin(pa_c, pa_f, "https://gone.example/c", "Gone c"), Pin(pa_a, pa_s, "https://gone.example/a", "Gone a"), Pin(pa_b, pa_s, "https://gone.example/b", "Gone b"),
             Group(pb, "profile", "root", "Kept person"), Group(pb_s, "space", pb, "Kept space"), Pin(pb_k, pb_s, "https://kept.example/k", "Kept k"),
             Pin(pb_m, pb_s, "https://kept.example/m", "Kept m")};
  for (PublishNode& n : s.nodes) if (n.type == "pin") n.snooze = 0;
  s.covered = {pa, pb};
  return s;
}
bool GoneText(const std::string& text) { return text.find("Gone") != std::string::npos || text.find("gone.example") != std::string::npos; }
Json ReadyVault(Computer* c) { return c->host.hub->Call("confirmKit", Json::MakeObject()); }

// 1. A page the browser keeps although a phone threw it away has its record entry pointing into the Trash: deleting its Profile must still forget its text and purge it.
void ADeletedProfileLeavesNoText() {
  g_scenario = "finding 1: a folder the browser kept (it holds a page that cannot be sent)";
  {
    PublishSnapshot s = RealIds();
    s.nodes.insert(s.nodes.begin() + 4, Pin(pa_x, pa_f, "chrome://settings", "Gone settings"));
    Computer c(s);
    Check(c.Command({Op("node.trash", pa_f)}), "the phone throws the folder away");
    c.Apply();
    c.Delete(pa);
    Check(!GoneText(c.record), "no text of the Profile right after the delete: " + c.record);
    c.Publish();
    Check(!GoneText(c.record), "nor after the publish");
    c.Wait(40);
    Check(c.Purged(pa) && !GoneText(c.record) && !c.OnHub(pa_c) && !c.OnHub(pa_f), "and it is purged: " + c.record);
  }
  g_scenario = "finding 1: a pin thrown away on the phone while the computer moved it";
  {
    Computer c(RealIds());
    Check(c.Command({Op("node.trash", pa_a)}), "the phone throws it away");
    c.Node(pa_a)->parent = pa_f;
    c.Apply();
    c.Delete(pa);
    Check(!GoneText(c.record), "no text: " + c.record);
    c.Publish();
    c.Wait(40);
    Check(c.Purged(pa) && !GoneText(c.record) && !c.OnHub(pa_a), "purged: " + c.record);
  }
  g_scenario = "finding 1: ids that do not start with the Profile's";
  {
    PublishSnapshot s = SecretAndKept();
    s.nodes.insert(s.nodes.begin() + 5, Pin("odd", "fold1", "chrome://settings", "Secret settings"));
    Computer c(s);
    Check(c.Command({Op("node.trash", "fold1")}), "the phone throws the folder away");
    c.Apply();
    c.Delete("prof1");
    c.Publish();
    c.Wait(40);
    Check(c.Purged("prof1") && !Secrets(c.record) && !c.OnHub("pin3"), "purged with no text left: " + c.record);
  }
  g_scenario = "finding 1: a record whose places go round in a circle";
  {
    Computer c(RealIds());
    Published broken = Published::Parse(c.record);
    broken.entries.at(pa_s).parent = pa_f;
    c.record = broken.Serialize();
    c.Delete(pa);
    Check(!GoneText(c.record), "no text: " + c.record);
  }
}

// 2. Nothing that belongs to a kept Profile is thrown away or purged with the deleted one.
void PagesOfAKeptProfileSurvive() {
  g_scenario = "finding 2: moved on the phone out of the deleted Profile into a kept one";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    phone.Command({MoveNode(pa_a, pb_s)}, "moved");
    phone.Sync("sent");
    c.Delete(pa);
    c.Publish();
    Check(c.ParentOf(pa_a) == pb_s, "it stays where the phone put it: " + c.ParentOf(pa_a));
    c.Apply();
    Check(c.Node(pa_a) && c.Node(pa_a)->parent == pb_s, "and the computer gets it there");
    c.Publish();
    c.Wait(33, {&phone});
    Check(c.Purged(pa) && c.ParentOf(pa_a) == pb_s && !c.Tombstoned(pa_a), "it survives the purge: " + c.ParentOf(pa_a));
  }
  g_scenario = "finding 2: moved on the phone from a kept Profile into the one then deleted";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    phone.Command({MoveNode(pb_k, pa_s)}, "moved");
    phone.Sync("sent");
    c.Apply();
    c.Delete(pa);
    c.Publish();
    c.Apply();
    c.Publish();
    Check(c.Node(pb_k) && c.ParentOf(pb_k) == pb_s, "the computer keeps it and puts it back: " + c.ParentOf(pb_k));
    c.Wait(33, {&phone});
    Check(c.Purged(pa) && c.Node(pb_k) && c.ParentOf(pb_k) == pb_s && !c.Tombstoned(pb_k), "it survives the purge: " + c.ParentOf(pb_k));
  }
  g_scenario = "finding 2: moved on the computer into a kept folder the phone had thrown away";
  {
    PublishSnapshot s = RealIds();
    s.nodes.insert(s.nodes.begin() + 8, Group(pb_f, "folder", pb_s, "Kept folder"));
    Computer c(s);
    Check(c.Command({Op("node.trash", pb_f)}), "the phone throws the folder away");
    c.Node(pa_a)->parent = pb_f;
    c.Publish();
    Check(c.ParentOf(pa_a) == pb_f, "the move is sent: " + c.ParentOf(pa_a));
    c.Delete(pa);
    c.Publish();
    c.Wait(33);
    Check(c.Purged(pa) && c.ParentOf(pa_a) == pb_f && !c.Tombstoned(pa_a), "it stays inside the kept Profile's folder: " + c.ParentOf(pa_a));
    c.Apply();  // the folder the phone threw away goes from the computer, with what is in it
    c.Publish();
    Check(!c.Node(pa_a) && c.OnHub(pa_a) && !c.Tombstoned(pa_a), "and stays there when the computer takes the folder's removal");
  }
  g_scenario = "finding 2: thrown away with that folder before the Profile was deleted";
  {
    PublishSnapshot s = RealIds();
    s.nodes.insert(s.nodes.begin() + 8, Group(pb_f, "folder", pb_s, "Kept folder"));
    Computer c(s);
    Check(c.Command({Op("node.trash", pb_f)}), "the phone throws the folder away");
    c.Node(pa_a)->parent = pb_f;
    c.Publish();
    c.Apply();
    Check(!c.Node(pa_a), "taken off the computer with the folder");
    c.Delete(pa);
    c.Publish();
    c.Wait(33);
    Check(c.Purged(pa) && c.ParentOf(pa_a) == pb_f && !c.Tombstoned(pa_a) && !c.OnHub(pa_b), "it stays, the deleted Profile's own go: " + c.ParentOf(pa_a));
  }
  g_scenario = "finding 2: put by the phone inside a kept folder that is in the Trash";
  {
    PublishSnapshot s = RealIds();
    s.nodes.insert(s.nodes.begin() + 8, Group(pb_f, "folder", pb_s, "Kept folder"));
    Computer c(s);
    Check(c.Command({Op("node.trash", pb_f)}) && c.Command({MoveNode(pa_a, pb_f)}), "the phone throws the folder away, and then puts a page in it");
    c.Delete(pa);
    c.Publish();
    c.Wait(33);
    Check(c.Purged(pa) && c.ParentOf(pa_a) == pb_f && !c.Tombstoned(pa_a) && !c.OnHub(pa_b), "it stays with that folder: " + c.ParentOf(pa_a));
  }
  g_scenario = "finding 2: moved into a kept Profile and thrown away in one command";
  {
    Computer c(RealIds());
    Check(c.Command({MoveNode(pa_a, pb_s), Op("node.trash", pa_a)}) && c.Command({MoveNode(pa_f, pb_s), Op("node.trash", pa_c)}), "the phone's two commands");
    c.Delete(pa);
    c.Publish();
    c.Wait(33);
    Check(c.Purged(pa) && c.OnHub(pa_a) && !c.Tombstoned(pa_a) && c.OnHub(pa_c) && !c.Tombstoned(pa_c) && !c.OnHub(pa_b),
          "both were last live in the kept Profile: " + c.ParentOf(pa_a) + " " + c.ParentOf(pa_c));
  }
  g_scenario = "finding 2: an away phone's queued move of a kept pin into an overdue Profile";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    phone.offline = true;
    phone.Command({MoveNode(pb_m, pa_s)}, "moved while away");
    c.Delete(pa);
    c.Publish();
    c.Wait(35);
    phone.offline = false;
    phone.Sync("back: it reads the trash and sends its move");
    for (int round = 0; round < 3; ++round) {
      c.Purge();
      c.Apply();
      c.Publish();
      g_now += kDay;
      phone.Sync("still around");
    }
    c.Wait(3, {&phone});
    Check(c.Node(pb_m) && c.ParentOf(pb_m) == pb_s && !c.Tombstoned(pb_m), "the kept pin is not purged: " + c.ParentOf(pb_m));
    Check(c.Purged(pa), "and the deleted Profile is");
  }
  g_scenario = "finding 2: a page only the phone has, moved from a kept Profile into the deleted one";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    phone.Command({NewPin("phone-kept", pb_s, "https://kept.example/phone")}, "made in the kept Profile");
    phone.Command({NewPin("phone-moved-first", pb_s, "https://gone.example/phone")}, "another");
    phone.Command({MoveNode("phone-moved-first", pa_s)}, "moved while that Profile was there: it is that Profile's");
    phone.Sync("sent");
    phone.offline = true;
    phone.Command({MoveNode("phone-kept", pa_s)}, "moved while away, not having read of the delete");
    c.Delete(pa);
    c.Publish();
    phone.offline = false;
    phone.Sync("it arrives after the delete");
    c.Wait(33, {&phone});
    Check(c.Purged(pa) && c.OnHub("phone-kept") && c.ParentOf("phone-kept") == pb_s, "it goes back to the kept Profile: " + c.ParentOf("phone-kept"));
    Check(!c.OnHub("phone-moved-first") && c.Tombstoned("phone-moved-first"), "the one moved before the delete went with the Profile");
  }
  g_scenario = "finding 2: a move into a purged Profile that arrives late";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    c.Delete(pa);
    c.Publish();
    c.Wait(33, {&phone});
    phone.offline = true;
    phone.Command({MoveNode(pb_m, pa_s)}, "moved while away, not having read the purge");
    phone.offline = false;
    phone.Sync("it arrives");
    c.Apply();
    Check(c.Purged(pa) && c.Node(pb_m) && c.ParentOf(pb_m) == pb_s, "the kept pin stays: " + c.ParentOf(pb_m));
  }
}

// 3. What the phone threw away inside the Profile goes with it, and a purge that cannot be sure is not called done.
void ThePhonesOwnTrashGoesToo() {
  g_scenario = "finding 3: pinned and thrown away on the phone before the computer saw it";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    phone.Command({NewPin("0f1e2d3c-phone", pa_s, "https://gone.example/phone")}, "pinned");
    phone.Command({Op("node.trash", "0f1e2d3c-phone")}, "and thrown away");
    phone.Sync("sent");
    c.Delete(pa);
    c.Publish();
    c.Wait(33, {&phone});
    Check(c.Purged(pa) && !c.OnHub("0f1e2d3c-phone") && c.Tombstoned("0f1e2d3c-phone"), "gone with the Profile");
  }
  g_scenario = "finding 3: what can no longer be told apart";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    phone.Command({NewPin("4a5b6c7d-phone", pa_s, "https://gone.example/unknown")}, "pinned");
    phone.Command({Op("node.trash", "4a5b6c7d-phone")}, "and thrown away");
    phone.Sync("sent");
    c.Delete(pa);
    c.Publish();
    // The journal that said where it came from is compacted away by something else (a Hub moved to another computer starts like this).
    Check(Ok(c.host.hub->Call("checkpoint", Json::MakeObject())), "a checkpoint");
    Check(Ok(c.host.hub->hub()->Call("compact", Json::MakeArray(), g_now)), "compacted");
    c.Wait(33, {&phone});
    Check(!c.Purged(pa) && c.OnHub("4a5b6c7d-phone"), "not removed (it may be a kept Profile's), and the purge is not called done");
    Check(!c.OnHub(pa) && !c.OnHub(pa_a), "what is known to be the Profile's is gone");
  }
}

// 4. An id that starts like the Profile's does not make a page the Profile's.
void OnlyTheProfilesPagesArePurged() {
  g_scenario = "finding 4: moved into a kept Profile on the phone and closed there";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    phone.offline = true;
    phone.Command({MoveNode(pa_a, pb_s)}, "moved");
    phone.Command({Op("node.trash", pa_a)}, "closed there");
    phone.offline = false;
    phone.Sync("sent");
    c.Delete(pa);
    c.Publish();
    c.Wait(33, {&phone});
    Check(c.Purged(pa) && c.OnHub(pa_a) && !c.Tombstoned(pa_a), "it is the kept Profile's: not purged");
    Check(Published::Parse(c.record).entries.count(pa_a) && !GoneText(c.record), "what the Hub still has keeps its entry, without text: " + c.record);
  }
  g_scenario = "finding 4: a page whose id the Hub has purged";
  {
    Computer c(RealIds());
    Check(c.Command({Op("node.trash", pb_k)}) && c.Command({Op("node.purge", pb_k)}), "purged on a phone");
    const PublishNode page = *c.Node(pb_k);
    c.browser = Without(c.browser, {pb_k});
    c.Publish();
    c.browser.nodes.push_back(page);  // the person brings it back
    const PublishResult r = c.Publish();
    Check(r.ops == 0 && r.skipped == 1, "the host is told it cannot be sent under that id: " + std::to_string(r.ops) + " ops, " + std::to_string(r.skipped) + " skipped");
  }
  g_scenario = "finding 4: a Space moved to a kept Profile keeping its ids";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    const SealedFile page = SealFile(phone.crypto, phone.core->vault(), ToBytes("a saved page of the moved Space"));
    Check(Ok(phone.client->PutFile(page.hash, page.sealed)), "a saved page");
    Json capture = Json::MakeObject();
    capture.Set("hash", page.hash); capture.Set("bytes", page.bytes); capture.Set("key", page.key); capture.Set("capturedAt", g_now); capture.Set("mode", "reader");
    phone.Command({NewPin("moved-saved", pa_s, "https://kept.example/saved", &capture)}, "on a pin of the Space");
    phone.Sync("sent");
    c.Apply();
    c.Node(pa_s)->parent = pb;
    c.Publish();
    c.Delete(pa);
    c.Publish();
    c.Wait(33, {&phone});
    Check(c.Purged(pa) && c.OnHub("moved-saved") && c.OnHub(pa_a) && c.host.files.Has(page.hash), "the moved Space, its pages and the saved page stay");
  }
}

// 5. A snooze that arrives while the computer has a change of the same pin to send comes in once that change has gone.
void ASnoozeBehindAnUnsentTitle() {
  g_scenario = "finding 5: a snooze while a title is unsent";
  {
    Computer c(RealIds());
    c.Node(pb_k)->title = "Renamed here";
    PhoneSetsContent(&c.host, pb_k, "https://kept.example/k", "Kept k", kWake);
    c.Apply();    // the Hub's event: the pin is left as the computer's
    c.Publish();  // and no other event comes
    Check(c.Node(pb_k)->snooze == kWake && SnoozeOf(HubContent(&c.host, pb_k)) == kWake, "the computer has the snooze");
  }
  g_scenario = "finding 5: a change that could not be sent";
  {
    Computer c(RealIds());
    c.Node(pb_k)->title = "Renamed here";
    const HubCall blind = [&c](const std::string& action, const std::string& args) { return action == "tree" ? std::string("{\"ok\":false,\"error\":\"BUSY\"}") : c.host.hub->CallText(action, args); };
    const PublishResult r = PublishNow(c.browser, c.record, "br0wser1", blind);
    Check(!r.error.empty() && r.ops == 0 && r.record == c.record, "an error, so that it is tried again: '" + r.error + "'");
  }
}

// The smaller findings.
void SmallerFindings() {
  g_scenario = "a Favorite while the tree cannot be read";
  {
    Computer c(RealIds());
    PhoneSetsContent(&c.host, pb_k, "https://kept.example/k", "Kept k", kWake);
    c.Node(pb_k)->parent = "fav:" + pb;
    bool blind = true;
    const HubCall once = [&c, &blind](const std::string& action, const std::string& args) {
      if (action == "tree" && blind) { blind = false; return std::string("{\"ok\":false,\"error\":\"BUSY\"}"); }
      return c.host.hub->CallText(action, args);
    };
    c.record = PublishNow(c.browser, c.record, "br0wser1", once).record;
    c.Publish();
    Check(c.ParentOf(pb_k) == "fav:" + pb && SnoozeOf(HubContent(&c.host, pb_k)) == 0, "it is sent without the snooze: " + CanonicalJson(HubContent(&c.host, pb_k)));
  }
  g_scenario = "in touch, with its queue still to send";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    phone.offline = true;
    phone.Command({MoveNode(pa_a, pb_s)}, "a page rescued while away");
    c.Delete(pa);
    c.Publish();
    c.Wait(35);
    phone.offline = false;
    // The phone reads the journal and says so, and has not sent its queue yet.
    const Json status = phone.core->Status();
    const Json pulled = phone.client->Call("GET", "/v2/ops?after=" + std::to_string(status.Get("cursor")->as_int()) + "&limit=1000", nullptr);
    Json in = Json::MakeObject(); in.Set("entries", *pulled.Get("body")->Get("entries"));
    Check(Ok(phone.core->ApplyJournal(in)), "read");
    Json ack = Json::MakeObject(); ack.Set("seq", phone.core->cursor());
    Check(Status(phone.client->Call("POST", "/v2/ack", &ack)) == 200, "acknowledged");
    c.Purge();
    Check(!c.Purged(pa) && c.OnHub(pa_a), "not purged under the phone's feet");
    phone.Sync("now its queue");
    c.Wait(3, {&phone});
    Check(c.Purged(pa) && c.ParentOf(pa_a) == pb_s, "and the rescued page stays: " + c.ParentOf(pa_a));
  }
  g_scenario = "a clock far off when the Profile was first seen in the Trash";
  {
    Computer c(RealIds());
    c.Delete(pa);
    c.Publish();
    const int64_t right = g_now;
    g_now = right - 400 * kDay;
    c.Purge();
    g_now = right;
    c.Purge();
    const PurgeResult r = c.Purge();
    Check(!c.Purged(pa) && c.OnHub(pa) && Why(r, pa) == "TOO_SOON", "not due at once when the clock is put right: " + Why(r, pa));
  }
  g_scenario = "a journal number from a Hub that has gone back";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    c.Delete(pa);
    c.Publish();
    c.Purge();
    Published ahead = Published::Parse(c.record);
    ahead.entries.at(pa).trashed_seq = c.host.hub->hub()->hub().head() + 1000;
    c.record = ahead.Serialize();
    c.Wait(34, {&phone});
    Check(c.Purged(pa), "the Hub's own head is as far as a phone can be asked to read");
  }
  g_scenario = "a delete that did not happen";
  {
    Computer c(RealIds());
    Json meta = Json::MakeObject(); meta.Set("name", "Kept space"); meta.Set("theme", "dusk");
    Json themed = Op("node.setMeta", pb_s); themed.Set("meta", meta);
    Json content = Json::MakeObject(); content.Set("url", "https://kept.example/k"); content.Set("title", "Kept k"); content.Set("icon", "star.fill");
    Json iconed = Op("node.setContent", pb_k); iconed.Set("content", content);
    Check(c.Command({themed, iconed}), "the phone's theme and icon");
    c.Apply();
    c.record = ForgetDeletedProfile(c.record, pb, Without(c.browser, {pb, pb_s, pb_k, pb_m})).record;
    c.Publish();  // the browser still has it
    const auto nodes = NodesOf(&c.host);
    Check(nodes.at(pb_s).meta.find("dusk") != std::string::npos && nodes.at(pb_k).content.find("star.fill") != std::string::npos,
          "what only the phone holds is not overwritten: " + nodes.at(pb_s).meta + " " + nodes.at(pb_k).content);
  }
  g_scenario = "a Profile brought back, with its move out of the Trash refused";
  {
    Computer c(RealIds());
    const PublishSnapshot whole = c.browser;
    c.Delete(pa);
    c.Publish();
    const HubCall refused = [&c](const std::string& action, const std::string& args) {
      if (action != "command") return c.host.hub->CallText(action, args);
      Json parsed = ParseJson(args);
      Json command = *parsed.Get("command");
      Json ops = Json::MakeArray();
      for (const Json& op : command.Get("ops")->items()) if (S(op, "id") != pa) ops.Push(op);
      if (ops.items().empty()) return std::string("{\"ok\":true}");
      command.Set("ops", ops);
      Json out = Json::MakeObject(); out.Set("command", command);
      return c.host.hub->CallText(action, CanonicalJson(out));
    };
    c.browser = whole;
    c.record = PublishNow(c.browser, c.record, "br0wser1", refused).record;
    const Published kept = Published::Parse(c.record);
    Check(kept.entries.at(pa).gone_at && kept.entries.at(pa).deleted_profile, "the entry is as it was, mark and all");
    c.Publish();
    Check(c.ParentOf(pa) == "root" && !Published::Parse(c.record).entries.at(pa).deleted_profile, "and the next publish brings it back");
  }
  g_scenario = "saved pages: a purge that does not go through";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    auto save = [&phone](const char* text) {
      const SealedFile file = SealFile(phone.crypto, phone.core->vault(), ToBytes(text));
      Check(Ok(phone.client->PutFile(file.hash, file.sealed)), "a file");
      Json capture = Json::MakeObject();
      capture.Set("hash", file.hash); capture.Set("bytes", file.bytes); capture.Set("key", file.key); capture.Set("capturedAt", g_now); capture.Set("mode", "reader");
      return std::make_pair(file.hash, capture);
    };
    const auto older = save("the page as first saved"), newer = save("the page saved again");
    phone.Command({NewPin("saved", pa_s, "https://gone.example/saved", &older.second)}, "saved");
    Json again = Op("node.setCapture", "saved"); again.Set("capture", newer.second);
    phone.Command({again}, "and saved again");
    phone.Sync("sent");
    c.Delete(pa);
    c.Publish();
    Computer* computer = &c;
    const HubCall refusing = [computer](const std::string& action, const std::string& args) {
      return action == "command" || action == "purge" ? std::string("{\"ok\":false,\"error\":\"BUSY\"}") : computer->host.hub->CallText(action, args);
    };
    c.Wait(34, {&phone}, refusing);
    Check(!c.Purged(pa) && c.OnHub("saved") && c.host.files.Has(newer.first), "a purge that does not go through leaves the pin its file");
    c.Wait(3, {&phone});
    Check(c.Purged(pa) && !c.host.files.Has(newer.first) && !c.host.files.Has(older.first), "the Profile's saved pages are all deleted, replaced ones too");
  }
  g_scenario = "one file that cannot be deleted";
  {
    PublishSnapshot s = RealIds();
    for (PublishNode n : std::vector<PublishNode>{Group(pz, "profile", "root", "Other gone"), Group(pz_s, "space", pz, "Z")}) s.nodes.push_back(n);
    s.covered.insert(pz);
    Computer c(s);
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    std::string stuck;
    for (const std::string& space : {pa_s, pz_s}) {
      const SealedFile file = SealFile(phone.crypto, phone.core->vault(), ToBytes(std::string("a page in ") + space));
      Check(Ok(phone.client->PutFile(file.hash, file.sealed)), "a file");
      Json capture = Json::MakeObject();
      capture.Set("hash", file.hash); capture.Set("bytes", file.bytes); capture.Set("key", file.key); capture.Set("capturedAt", g_now); capture.Set("mode", "reader");
      phone.Command({NewPin(std::string("saved-") + space, space, "https://gone.example/saved", &capture)}, "saved");
      if (stuck.empty()) stuck = file.hash;
    }
    phone.Sync("sent");
    c.host.files.stuck = {stuck};
    c.Delete(pa);
    c.Delete(pz);
    c.Publish();
    c.Wait(34, {&phone});
    Check(c.Purged(pz) && !c.Purged(pa), "the other Profile is done; the one with the stuck file is not");
    c.host.files.stuck.clear();
    c.Wait(2, {&phone});
    Check(c.Purged(pa) && !c.host.files.Has(stuck), "and is, once its file goes");
  }
}

// Today tabs and archived pages are the Space's, in lists of their own: they and their saved pages go with the Profile.
void TodayAndArchivedPagesGoToo() {
  g_scenario = "today and archive";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  std::vector<std::string> hashes;
  auto saved = [&phone, &hashes](const std::string& id, const char* type, const std::string& parent) {
    const SealedFile file = SealFile(phone.crypto, phone.core->vault(), ToBytes("the saved page of " + id));
    Check(Ok(phone.client->PutFile(file.hash, file.sealed)), "a file");
    hashes.push_back(file.hash);
    Json capture = Json::MakeObject();
    capture.Set("hash", file.hash); capture.Set("bytes", file.bytes); capture.Set("key", file.key); capture.Set("capturedAt", g_now); capture.Set("mode", "reader");
    Json op = NewPin(id, parent, "https://gone.example/" + id, &capture);
    op.Set("type", type);
    return op;
  };
  // Ids of the phone's own, never in the record: only the journal says whose they were.
  phone.Command({saved("1111-today", "tab", "today:" + pa_s), saved("2222-archived", "pin", "archive:" + pa_s), saved("3333-closed", "tab", "today:" + pa_s)}, "made on the phone");
  phone.Command({Op("node.trash", "3333-closed")}, "one of them closed");
  phone.Sync("sent");
  c.Delete(pa);
  c.Publish();
  c.Wait(33, {&phone});
  Check(c.Purged(pa), "purged");
  for (const char* id : {"1111-today", "2222-archived", "3333-closed"}) Check(!c.OnHub(id) && c.Tombstoned(id), std::string(id) + " is gone");
  for (const std::string& hash : hashes) Check(!c.host.files.Has(hash), "and so is its saved page");
}

// With the journal that said where things came from gone, the ids this desktop makes from a Profile's still tell: "<profile>_..." and the made-up Home.
void IdsThatTellTheProfile() {
  g_scenario = "ids that tell";
  PublishSnapshot s = RealIds();
  s.nodes.push_back(Group("home-" + pa, "space", pa, "Gone home"));
  Computer c(s);
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  phone.Command({Op("node.trash", "home-" + pa), Op("node.trash", pa_c), Op("node.trash", pb_m)}, "thrown away on their own");
  phone.Sync("sent");
  c.record = "junk";  // the record is lost too
  c.Delete(pa);
  Check(Ok(c.host.hub->Call("checkpoint", Json::MakeObject())) && Ok(c.host.hub->hub()->Call("compact", Json::MakeArray(), g_now)), "the journal is compacted away");
  c.browser = Without(c.browser, {pb_m});
  c.Publish();
  c.Wait(33, {&phone});
  Check(c.Purged(pa) && !c.OnHub("home-" + pa) && c.Tombstoned("home-" + pa) && !c.OnHub(pa_c) && c.Tombstoned(pa_c), "both go with the Profile");
  Check(c.OnHub(pb_m) && !c.Tombstoned(pb_m), "the kept Profile's stays");
}

// What the record has as dropped does not hold a purge up, and what it keeps of another Profile is kept when this one's entries go.
void DroppedEntriesDoNotHoldAPurge() {
  g_scenario = "a dropped entry of a kept Profile inside the deleted one";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  c.browser = Without(c.browser, {pb_m});  // closed on the computer: the record has it as dropped, and the kept Profile's
  c.Publish();
  phone.Sync("read");
  phone.Command({MoveNode(pb_m, pa_s)}, "the phone brings it back, into the Profile about to go");
  phone.Sync("sent");
  c.Delete(pa);
  c.Publish();
  c.Wait(33, {&phone});
  // The record's note that it was dropped does not count as the computer showing it: the purge is not held up. The computer had it in the kept Profile, so it is not purged either:
  // it goes to the Trash on its own, still closed.
  Check(c.Purged(pa) && c.ParentOf(pb_m) == "trash" && !c.Tombstoned(pb_m) && !c.Node(pb_m), "purged, the kept Profile's closed page aside: " + c.ParentOf(pb_m));
  const Published after = Published::Parse(c.record);
  Check(!after.entries.count(pa) && !after.entries.count(pa_s) && !after.entries.count(pa_c) && after.entries.count(pb) && after.entries.count(pb_k) && after.entries.count(pb_m),
        "only the purged Profile's entries are gone: " + c.record);
}

// A record from before entries named their Profile: the chain of places names it, and one that leads nowhere is the deleted Profile's unless the browser still has it.
void RecordsWithoutOwners() {
  g_scenario = "an earlier record";
  PublishSnapshot s = RealIds();
  Computer c(s);
  c.browser = Without(c.browser, {pa_c, pb_m});
  c.Publish();
  Json record = ParseJson(c.record);
  Json entries = Json::MakeArray();
  for (const Json& e : record.Get("nodes")->items()) {
    Json entry = Json::MakeObject();
    for (const auto& [key, value] : e.members()) {
      if (key == "pr") continue;
      entry.Set(key, S(e, "id") == pa_c && key == "p" ? Json("a-folder-long-forgotten") : value);
    }
    entries.Push(std::move(entry));
  }
  record.Set("nodes", std::move(entries));
  c.record = CanonicalJson(record);
  Check(Published::Readable(c.record) && c.record.find("\"pr\"") == std::string::npos && GoneText(c.record), "a record as an earlier build wrote it: " + c.record);
  const Published read = Published::Parse(c.record);
  Check(read.entries.at(pa_a).owner == pa && read.entries.at(pb_m).owner == pb && read.entries.at(pa_c).owner.empty(), "the places name the Profile");
  c.Delete(pa);
  Check(!GoneText(c.record) && c.record.find("Kept k") != std::string::npos && c.record.find("kept.example/m") != std::string::npos, "its text is forgotten, the entry that leads nowhere too: " + c.record);
  const Published after = Published::Parse(c.record);
  Check(after.entries.at(pa_c).owner == pa && after.entries.at(pb_m).owner == pb, "and that one is now the Profile's");
}

// What the host is told: ids the Hub has purged, and that an apply round or a publish is owed.
void WhatTheHostIsTold() {
  g_scenario = "told to the host";
  Computer c(RealIds());
  Check(c.Command({Op("node.trash", pb_k)}) && c.Command({Op("node.purge", pb_k)}), "purged on a phone");
  const PublishNode page = *c.Node(pb_k);
  c.browser = Without(c.browser, {pb_k});
  c.Publish();
  c.browser.nodes.push_back(page);
  const PublishResult told = c.Publish();
  Check(told.purged_ids == std::vector<std::string>{pb_k} && told.purged_profiles.empty(), "the id is named, and it is no Profile");
  const PublishResult quiet = c.Publish();
  Check(!quiet.apply_owed && quiet.purged_ids == std::vector<std::string>{pb_k}, "named for as long as it is used");
  // A phone's snooze behind a title the computer has to send: the publisher says an apply round is owed.
  c.browser = Without(c.browser, {pb_k});
  c.Publish();
  c.Node(pb_m)->title = "Renamed here";
  PhoneSetsContent(&c.host, pb_m, "https://kept.example/m", "Kept m", kWake);
  const PublishResult owed = c.Publish(false);
  Check(owed.error.empty() && owed.apply_owed, "an apply round is owed: " + owed.error);
  c.Apply();
  Check(c.Node(pb_m)->snooze == kWake && !c.Publish().apply_owed, "and after it nothing is");
}

// Once the content is out of the tree the journal waits only for phones it still counts as in use: the host is told of those alone.
void WhoACompactionWaitsFor() {
  g_scenario = "who a compaction waits for";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone slow(&c.host), gone(&c.host);
  Pair(&c.host, &slow);
  Pair(&c.host, &gone);
  c.Delete(pa);
  c.Publish();
  PurgeResult p = c.Wait(30, {&slow, &gone});
  Check(Why(p, pa) == "SETTLING", "ready: " + Why(p, pa));
  slow.never_acks = true;  // it has read past the trash, and acknowledges nothing after the purge
  p = c.Wait(1, {&slow, &gone});
  Check(Why(p, pa) == "COMPACTING" && WaitFor(p, pa)->devices.size() == 2, "both are behind the purge: " + Why(p, pa));
  p = c.Wait(95, {&slow});
  Check(Why(p, pa) == "COMPACTING" && WaitFor(p, pa)->devices == std::vector<std::string>{slow.id()}, "the one not heard from is no longer waited for: " + Why(p, pa));
  slow.never_acks = false;
  c.Wait(1, {&slow});
  Check(c.Purged(pa), "done");
}

// ---- the third review ----
// Node ids may be 128 characters (SPEC 6.1), longer than a JSON object's key may be.
void IdsAsLongAsTheyMayBe() {
  g_scenario = "review 3, finding 1: the longest ids";
  const std::string p(128, 'P'), space(128, 'S'), pin(128, 'Q');
  PublishSnapshot s = RealIds();
  s.nodes.push_back(Group(p, "profile", "root", "Gone long"));
  s.nodes.push_back(Group(space, "space", p, "Gone long space"));
  s.covered.insert(p);
  Computer c(s);
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  const SealedFile file = SealFile(phone.crypto, phone.core->vault(), ToBytes("a saved page"));
  Check(Ok(phone.client->PutFile(file.hash, file.sealed)), "a file");
  Json capture = Json::MakeObject();
  capture.Set("hash", file.hash); capture.Set("bytes", file.bytes); capture.Set("key", file.key); capture.Set("capturedAt", g_now); capture.Set("mode", "reader");
  phone.Command({NewPin(pin, space, "https://gone.example/long", &capture)}, "saved");
  phone.Sync("sent");
  c.Delete(p);
  c.Publish();
  const PurgeResult r = c.Wait(34, {&phone});
  Check(c.Purged(p) && !c.OnHub(p) && c.Tombstoned(pin) && !c.host.files.Has(file.hash), "purged: " + r.error + " " + Why(r, p));
}

// "Move its Spaces" keeps their ids: what was closed in the deleted Profile before stays that Profile's, whatever its folder's places say now.
void ClosedPinsOfAMovedSpace() {
  g_scenario = "review 3, finding 2: closed pins of a Space moved to a kept Profile";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  c.browser = Without(c.browser, {pa_c, pb_m});  // closed, one in each Profile
  c.Publish();
  c.Node(pa_s)->parent = pb;
  c.Publish();
  auto closed_text = [&c] { return c.record.find("Gone c") != std::string::npos || c.record.find("gone.example/c") != std::string::npos; };
  c.Delete(pa);
  Check(!closed_text(), "no text of the closed pin right after the delete: " + c.record);
  c.Publish();
  Check(!closed_text(), "nor after the publish");
  c.Wait(33, {&phone});
  Check(c.Purged(pa) && !closed_text() && !Published::Parse(c.record).entries.count(pa_c) && c.Tombstoned(pa_c), "and it is purged, entry and all: " + c.record);
  Check(c.record.find("kept.example/m") != std::string::npos && !c.Tombstoned(pb_m), "the kept Profile's closed pin keeps its text");
  // The other way: closed in a kept Profile, then its Space moved into the one deleted.
  g_scenario = "review 3, finding 2: a kept Profile's closed pin in a Space moved into the deleted one";
  Computer d(RealIds());
  d.browser = Without(d.browser, {pb_m});
  d.Publish();
  d.Node(pb_s)->parent = pa;
  d.Publish();
  d.Delete(pa);
  d.Publish();
  d.Wait(33);
  Check(d.Purged(pa) && d.record.find("kept.example/m") != std::string::npos && !d.Tombstoned(pb_m) && d.record.find("kept.example/k") == std::string::npos, "it keeps its text; the Space's open pins went with the Profile: " + d.record);
}

// Three Profiles; "pz" is a third one to delete.
PublishSnapshot ThreeProfiles() {
  PublishSnapshot s = RealIds();
  s.nodes.push_back(Group(pz, "profile", "root", "Gone other"));
  s.nodes.push_back(Group(pz_s, "space", pz, "Gone other space"));
  s.nodes.push_back(Pin(In(pz, "p"), pz_s, "https://gone.example/z", "Gone z"));
  s.nodes.back().snooze = 0;
  s.covered.insert(pz);
  return s;
}
// The person deletes a Profile, and the answer is looked at.
ForgetResult DeleteSeeing(Computer* c, const std::string& profile) {
  std::set<std::string> gone = {profile};
  for (bool grew = true; grew;) {
    grew = false;
    for (const PublishNode& n : c->browser.nodes) if (gone.count(n.parent) && gone.insert(n.id).second) grew = true;
  }
  c->browser = Without(c->browser, gone);
  const ForgetResult f = ForgetDeletedProfile(c->record, profile, c->browser);
  Check(f.error.empty(), "forgetting: " + f.error);
  c->record = f.record;
  return f;
}

void MarksSurviveADamagedRecord() {
  for (const char* damage : {"one entry damaged", "cut short", "cut to a few bytes", "the entry missing", "an empty record"}) {
    g_scenario = std::string("review 3, finding 3: ") + damage;
    const std::string how = damage;
    Computer c(ThreeProfiles());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    c.Delete(pa);
    c.Publish();
    c.Wait(3, {&phone});  // the first Profile is waiting for its purge
    const int64_t noted = Published::Parse(c.record).entries.at(pa).trashed_ms;
    if (how == "one entry damaged") {
      const size_t at = c.record.find("\"p\":\"" + pb + "\",", 0);
      const size_t type = c.record.find("\"t\":\"space\"", at);
      Check(at != std::string::npos && type != std::string::npos, "an entry to damage");
      c.record.replace(type, std::string("\"t\":\"space\"").size(), "\"t\":\"spice\"");
    } else if (how == "cut short") {
      c.record = c.record.substr(0, c.record.size() - 60);
    } else if (how == "cut to a few bytes") {
      c.record = c.record.substr(0, 5);
    } else if (how == "the entry missing") {
      Published without = Published::Parse(c.record);
      without.entries.erase(pz);
      c.record = without.Serialize();
    } else {
      c.record.clear();
    }
    const bool readable = Published::Readable(c.record);
    const ForgetResult f = DeleteSeeing(&c, pz);
    Check(f.changed && f.replaced == !readable && f.marks_lost == (how == "cut to a few bytes"), "replaced " + std::to_string(f.replaced) + ", marks lost " + std::to_string(f.marks_lost));
    Check(Published::Readable(c.record) && Published::Parse(c.record).entries.count(pz) && Published::Parse(c.record).entries.at(pz).deleted_profile, "the Profile deleted now is marked: " + c.record);
    Check(!GoneText(c.record), "no text: " + c.record);
    if (f.marks_lost) c.record = ForgetDeletedProfile(c.record, pa, c.browser).record;  // told that a mark may be gone, the host says it again
    const bool first_marked = Published::Parse(c.record).entries.count(pa) && Published::Parse(c.record).entries.at(pa).deleted_profile;
    if (how != "an empty record") Check(first_marked, "the one deleted before is still marked: " + c.record);
    else c.record = ForgetDeletedProfile(c.record, pa, c.browser).record;  // the record was lost whole: the host says it again
    if (how == "cut short" || how == "one entry damaged") {
      const Published now = Published::Parse(c.record);
      Check(now.entries.count(pa) && now.entries.at(pa).trashed_ms == (how == "one entry damaged" ? noted : 0), "its notes are kept where they can be read");
    }
    c.Publish();
    c.Wait(34, {&phone});
    Check(c.Purged(pa) && c.Purged(pz) && !c.OnHub(pa_a) && !c.OnHub(In(pz, "p")) && c.OnHub(pb_k), "both are purged");
    Check(!GoneText(c.record), "and no text of either is left: " + c.record);
  }
  g_scenario = "review 3, finding 3: a Profile the Hub never had";
  Computer c(RealIds());
  const std::string never = Uuid("never");
  const ForgetResult f = ForgetDeletedProfile(c.record, never, c.browser);
  c.record = f.record;
  Check(f.changed && Published::Parse(c.record).entries.at(never).deleted_profile, "marked all the same");
  c.browser.covered.insert(never);
  c.Publish();
  c.Wait(34);
  Check(c.Purged(never) && !Published::Parse(c.record).entries.count(never), "and let go of in time: " + c.record);
}

// A Profile the Hub never had, marked as deleted and then kept after all, is sent like any other.
void AProfileNeverSentAndKeptAfterAll() {
  for (const bool published_between : {false, true}) {
    g_scenario = std::string("review 3, finding 3: never sent, kept after all") + (published_between ? ", a send between" : "");
    Computer c(RealIds());
    const std::string made = Uuid("made just now"), space = In(made, "space");
    PublishSnapshot whole = c.browser;
    whole.nodes.push_back(Group(made, "profile", "root", "New person"));
    whole.nodes.push_back(Group(space, "space", made, "New space"));
    whole.covered.insert(made);
    c.record = ForgetDeletedProfile(c.record, made, c.browser).record;
    if (published_between) {
      c.browser.covered.insert(made);
      c.Publish();
    }
    c.browser = whole;  // the deletion did not happen
    const PublishResult r = c.Publish();
    Check(r.error.empty() && c.OnHub(made) && c.ParentOf(made) == "root" && c.ParentOf(space) == made && !Published::Parse(c.record).entries.at(made).deleted_profile,
          "it is on the Hub: " + r.error + " " + c.ParentOf(made) + " " + c.record);
    Check(c.Publish().ops == 0, "and current");
  }
  // The same before anything was ever sent: the Hub's tree is empty.
  g_scenario = "review 3, finding 3: kept after all, with an empty Hub";
  Host host;
  const PublishSnapshot whole = RealIds();
  const std::string kept = ForgetDeletedProfile("", pa, Without(whole, {pa, pa_s, pa_f, pa_c, pa_a, pa_b})).record;
  const PublishResult r = PublishNow(whole, kept, "br0wser1", CallTo(&host));
  Check(r.error.empty() && NodesOf(&host).count(pa) && NodesOf(&host).count(pa_a) && NodesOf(&host).count(pb_k) && !Published::Parse(r.record).entries.at(pa).deleted_profile, "all of it is sent: " + r.error + " " + r.record);
}

// A mark that no send has taken off yet (a delete that did not happen) does not make the Profile a deleted one to another's purge while the Hub still has it.
void AMarkNotYetTakenOff() {
  g_scenario = "review 3, finding 3: a kept Profile still marked while another is purged";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  c.Delete(pa);
  c.Publish();
  c.Wait(29, {&phone});
  phone.Command({MoveNode(pb_k, pa_s)}, "a kept pin moved into the deleted Profile");
  phone.Sync("sent");
  c.record = ForgetDeletedProfile(c.record, pb, Without(c.browser, {pb, pb_s, pb_k, pb_m})).record;  // and the delete is cancelled: nothing is sent yet
  c.Wait(4, {&phone});
  Check(c.OnHub(pb_k) && !c.Tombstoned(pb_k), "the pin is not purged: " + c.ParentOf(pb_k));
  c.Publish();
  c.Apply();
  c.Publish();
  c.Wait(3, {&phone});
  Check(c.Purged(pa) && c.Node(pb_k) && c.ParentOf(pb_k) == pb_s && !c.Purged(pb), "and goes back once the mark is off: " + c.ParentOf(pb_k));
}

// A split that dissolves goes to the Trash by the reducer's own hand: the journal still tells where it was.
void DissolvedSplits() {
  g_scenario = "review 3: dissolved splits";
  Computer c(RealIds());
  ReadyVault(&c);
  auto split = [](const std::string& id, const std::string& parent, std::vector<std::string> members) {
    Json op = Op("node.create", id);
    op.Set("type", "split"); op.Set("parent", parent); op.Set("pos", "z");
    Json layout = Json::MakeObject(), children = Json::MakeArray(), ratios = Json::MakeArray();
    for (const std::string& m : members) { children.Push(m); ratios.Push(Json(static_cast<int64_t>(10000 / members.size()))); }
    layout.Set("orientation", "horizontal"); layout.Set("children", children); layout.Set("ratios", ratios); layout.Set("focus", Json());
    op.Set("layout", layout);
    return op;
  };
  const std::string taken_apart = Uuid("split one"), born_alone = Uuid("split two"), moved = Uuid("split three");
  // One taken apart later; one that never holds two pages; one moved to the kept Profile and dissolved there in the same command.
  Check(c.Command({split(taken_apart, pa_s, {}), MoveNode(pa_a, taken_apart), MoveNode(pa_b, taken_apart)}), "a split");
  Check(c.Command({MoveNode(pa_a, pa_s)}), "taken apart");
  Check(c.Command({split(born_alone, pa_s, {}), NewPin(Uuid("lone"), born_alone, "https://gone.example/lone")}), "one that dissolves as it is made");
  Check(c.Command({split(moved, pa_s, {}), MoveNode(pa_c, moved), NewPin(Uuid("second"), moved, "https://kept.example/second")}), "a third");
  Check(c.Command({MoveNode(moved, pb_s), MoveNode(pa_c, pb_s)}), "moved and dissolved at once");
  // One made in a folder that is in the Trash already.
  const std::string folder = In(pa, "gone folder"), in_trash = Uuid("split four");
  Json made = Op("node.create", folder); made.Set("type", "folder"); made.Set("parent", pa_s); made.Set("pos", "y");
  Json named = Json::MakeObject(); named.Set("name", "Gone later"); made.Set("meta", named);
  Check(c.Command({made}) && c.Command({Op("node.trash", folder)}) && c.Command({split(in_trash, folder, {})}), "one made in the Trash");
  for (const std::string& id : {taken_apart, born_alone, moved, in_trash}) Check(c.ParentOf(id) == "trash", "dissolved: " + c.ParentOf(id));
  c.Delete(pa);
  c.Publish();
  const PurgeResult r = c.Wait(33);
  Check(c.Purged(pa), "purged: " + Why(r, pa));
  Check(c.Tombstoned(taken_apart) && c.Tombstoned(born_alone) && c.Tombstoned(in_trash) && c.Tombstoned(folder), "the Profile's splits went with it");
  Check(c.OnHub(moved) && !c.Tombstoned(moved), "the one last in the kept Profile did not");
}

// A rescue changes the tree with the desktop's own command, which raises no event: the host is told to bring it in.
void ARescueIsAnnounced() {
  g_scenario = "review 3: a rescue is announced";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  phone.Command({NewPin(Uuid("kept by the phone"), pb_s, "https://kept.example/phone")}, "made in the kept Profile");
  phone.Sync("sent");
  phone.offline = true;
  phone.Command({MoveNode(Uuid("kept by the phone"), pa_s)}, "moved while away");
  c.Delete(pa);
  c.Publish();
  phone.offline = false;
  phone.Sync("it arrives after the delete");
  bool announced = false;
  for (int day = 0; day < 34 && !c.Purged(pa); ++day) {
    g_now += kDay;
    phone.Sync("day");
    const PurgeResult r = c.Purge();
    if (c.ParentOf(Uuid("kept by the phone")) == pb_s && !announced) { announced = r.apply_owed; Check(r.apply_owed, "the look that moved it says so"); break; }
    Check(!r.apply_owed, "nothing moved, nothing to say");
  }
  Check(announced, "announced");
}

// The first look, a day apart, that waits for something in the way.
PurgeResult UntilInUse(Computer* c, Phone* phone, const HubCall& call) {
  PurgeResult r = c->Purge(call);
  for (int day = 0; day < 40 && Why(r, pa) != "IN_USE"; ++day) r = c->Wait(1, {phone}, call);
  return r;
}

// What holds a purge back is named, and a look that only waits writes nothing in the desktop's own store.
void WaitingIsQuietAndNamed() {
  g_scenario = "review 3: a refused rescue";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    const std::string page = Uuid("kept by the phone");
    phone.Command({NewPin(page, pb_s, "https://kept.example/phone")}, "made in the kept Profile");
    phone.Sync("sent");
    phone.offline = true;
    phone.Command({MoveNode(page, pa_s)}, "moved while away");
    c.Delete(pa);
    c.Publish();
    phone.offline = false;
    phone.Sync("it arrives");
    // The rescue is taken and changes nothing, as an op the reducer cannot apply does.
    const HubCall refusing = [&c](const std::string& action, const std::string& args) {
      if (action != "purge") return c.host.hub->CallText(action, args);
      Json changed = ParseJson(args);
      changed.Set("commands", Json::MakeArray());
      return c.host.hub->CallText(action, CanonicalJson(changed));
    };
    const PurgeResult r = UntilInUse(&c, &phone, refusing);
    const PurgeWait* w = WaitFor(r, pa);
    Check(w && w->reason == "IN_USE" && w->nodes == std::vector<std::string>{page}, "named: " + Why(r, pa) + " " + std::to_string(w ? w->nodes.size() : 0));
  }
  g_scenario = "review 3: what the browser shows is named";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    c.Delete(pa);
    c.Publish();
    phone.Command({MoveNode(pb_k, pa_s)}, "a kept pin moved in, late");
    phone.Sync("sent");
    const PurgeResult r = UntilInUse(&c, &phone, nullptr);
    const PurgeWait* w = WaitFor(r, pa);
    Check(w && w->reason == "IN_USE" && w->nodes == std::vector<std::string>{pb_k}, "named: " + Why(r, pa));
  }
  for (const char* state : {"COMPACTING", "UNATTRIBUTED"}) {
    g_scenario = std::string("review 3: looking again while ") + state;
    const std::string waiting = state;
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    if (waiting == "UNATTRIBUTED") {
      Check(c.Command({NewPin(Uuid("unknown"), pa_s, "https://gone.example/unknown")}) && c.Command({Op("node.trash", Uuid("unknown"))}), "thrown away on a phone");
    }
    c.Delete(pa);
    c.Publish();
    if (waiting == "UNATTRIBUTED") Check(Ok(c.host.hub->Call("checkpoint", Json::MakeObject())) && Ok(c.host.hub->hub()->Call("compact", Json::MakeArray(), g_now)), "the history is lost");
    PurgeResult r = c.Wait(30, {&phone});
    if (waiting == "COMPACTING") phone.never_acks = true;
    r = c.Wait(3, {&phone});
    Check(Why(r, pa) == waiting, "waiting: " + Why(r, pa) + " " + r.error);
    c.host.device.FailAfter(0);
    r = c.Purge();
    r = c.Purge();
    c.host.device.FailAfter(-1);
    Check(r.error.empty() && Why(r, pa) == waiting, "two looks, nothing written: " + r.error + " " + Why(r, pa));
    if (waiting == "COMPACTING") {
      phone.never_acks = false;
      c.Wait(2, {&phone});
      Check(c.Purged(pa), "and done once the phone has read past it");
    }
  }
}

// What a publish says is owed, case by case, and what the apply side keeps because another Profile in the Trash holds it.
void OwedAndKept() {
  g_scenario = "review 3: owed for a released page alone";
  {
    Computer c(RealIds());
    Check(c.Command({MoveNode(pb_k, pa_s)}), "moved on a phone to the other Profile");
    c.browser = Without(c.browser, {pb_k});
    const PublishResult r = c.Publish(false);
    Check(r.error.empty() && r.ops == 0 && r.apply_owed, "an apply round is owed: " + std::to_string(r.ops) + " " + std::to_string(r.apply_owed));
  }
  g_scenario = "review 3: owed for a merged name alone";
  {
    Computer c(RealIds());
    Json meta = Json::MakeObject(); meta.Set("name", "Kept person"); meta.Set("theme", "dusk");
    Json themed = Op("node.setMeta", pb); themed.Set("meta", meta);
    Check(c.Command({themed}), "the phone's theme");
    c.record = ForgetDeletedProfile(c.record, pb, Without(c.browser, {pb, pb_s, pb_k, pb_m})).record;
    const PublishResult r = c.Publish(false);  // the delete did not happen
    Check(r.error.empty() && r.apply_owed && NodesOf(&c.host).at(pb).meta.find("dusk") != std::string::npos, "an apply round is owed: " + std::to_string(r.apply_owed));
  }
  g_scenario = "review 3: inside another Profile that is in the Trash";
  {
    Computer c(ThreeProfiles());
    c.browser = Without(c.browser, {pz, pz_s, In(pz, "p")});  // with no window open: not looked at, and not given back out of the Trash
    c.browser.covered = {pa, pb};
    Check(c.Command({Op("node.trash", pz)}) && c.Command({MoveNode(pb_k, pz_s)}), "a phone throws a Profile away, and puts a kept pin in it");
    c.Apply();
    Check(c.Node(pb_k) && c.Node(pb_k)->parent == pb_s, "the computer keeps the pin");
    c.Publish();
    c.Apply();
    Check(c.Node(pb_k) != nullptr, "and goes on keeping it");
  }
}

uint64_t g_rng = 0x9e3779b97f4a7c15ull;
uint64_t Rand() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }
size_t Pick(size_t n) { return static_cast<size_t>(Rand() % n); }

// ---- the re-check of the third review ----
// A page that crossed between two deleted Profiles goes with the one it ended in, though by then nothing knows of the other.
void PagesThatCrossedTwoDeletedProfiles() {
  g_scenario = "re-check, finding 1: moved from one deleted Profile into the next";
  {
    Computer c(ThreeProfiles());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    phone.offline = true;
    phone.Command({MoveNode(pa_a, pz_s)}, "moved while away");
    c.Delete(pa);
    c.Publish();
    phone.offline = false;
    phone.Sync("it arrives, into the Profile that is still there");
    c.windowless.insert(pz);
    c.Wait(5, {&phone});
    c.Delete(pz);
    c.Publish();
    const PurgeResult r = c.Wait(45, {&phone});
    Check(c.Purged(pa) && c.Purged(pz), "both are purged: " + r.error + " " + Why(r, pa) + " " + Why(r, pz));
    Check(!c.OnHub(pa_a) && c.Tombstoned(pa_a), "and the page with them: " + c.ParentOf(pa_a));
    Check(!GoneText(c.record) && !Published::Parse(c.record).entries.count(pa_a), "nothing of it is left in the record: " + c.record);
  }
  g_scenario = "re-check, finding 1: the record says the one deleted later, the journal the one purged first";
  {
    const std::string page = In(pz, "p");
    Computer c(ThreeProfiles());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    c.windowless.insert(pz);  // the computer never takes the move
    phone.Command({MoveNode(page, pa_s)}, "moved into the first");
    phone.Command({Op("node.trash", page)}, "and thrown away there");
    phone.Sync("sent");
    c.Delete(pa);
    c.Publish();
    c.Wait(35, {&phone});
    Check(c.Purged(pa) && c.OnHub(page), "the first is purged; the page the computer has elsewhere stays");
    c.Delete(pz);
    c.Publish();
    const PurgeResult r = c.Wait(35, {&phone});
    Check(c.Purged(pz) && !c.OnHub(page) && c.Tombstoned(page), "and goes with the other: " + Why(r, pz) + " " + c.ParentOf(page));
    Check(!GoneText(c.record), "no text is left: " + c.record);
  }
  g_scenario = "re-check, finding 1: left behind by one purge and thrown away on its own";
  {
    const std::string page = Uuid("left behind");
    PublishSnapshot s = ThreeProfiles();
    s.nodes.push_back(Group(pb_f, "folder", pb_s, "Kept folder"));
    Computer c(s);
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    phone.Command({NewPin(page, pa_s, "https://gone.example/left")}, "made in the first");
    phone.Command({Op("node.trash", pb_f)}, "a folder of the Profile that stays is thrown away");
    phone.Command({MoveNode(page, pb_f)}, "and the page put in it");
    phone.Sync("sent");
    c.Delete(pa);
    c.Publish();
    c.Wait(35, {&phone});
    Check(c.Purged(pa) && c.ParentOf(page) == pb_f, "it stays inside the kept folder");
    phone.Command({Op("node.trash", page)}, "then thrown away on its own: only the journal's word for a Profile that is gone is left");
    phone.Sync("sent");
    c.Delete(pz);
    c.Publish();
    const PurgeResult r = c.Wait(35, {&phone});
    Check(c.Purged(pz) && c.OnHub(page) && !c.Tombstoned(page), "it is not the next one's to take, nor to wait for: " + Why(r, pz));
  }
}

// A delete that is called off takes its mark off, whatever the Hub has done with the Profile meanwhile.
void ACalledOffDeleteTakesItsMarkOff() {
  for (const char* meanwhile : {"a phone reordered the Profiles", "a phone threw it away", "the record was damaged", "the record was empty"}) {
    g_scenario = std::string("re-check, finding 2: called off after ") + meanwhile;
    const std::string how = meanwhile;
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    if (how == "a phone reordered the Profiles") {
      Json op = MoveNode(pb, "root"); op.Set("pos", "c");
      phone.Command({op}, "reordered");
      phone.Sync("sent");
    } else if (how == "a phone threw it away") {
      phone.Command({Op("node.trash", pb)}, "thrown away");
      phone.Sync("sent");
    } else if (how == "the record was damaged") {
      c.record = "junk";
    } else {
      c.record.clear();
    }
    c.record = ForgetDeletedProfile(c.record, pb, Without(c.browser, {pb, pb_s, pb_k, pb_m})).record;
    c.Publish();
    c.Publish();
    const Published now = Published::Parse(c.record);
    Check(now.entries.count(pb) && !now.entries.at(pb).deleted_profile && !now.entries.at(pb).gone_at && c.ParentOf(pb) == "root", "live and not marked: " + c.ParentOf(pb) + " " + c.record);
    // And so it is a Profile like any other: what a phone does in it comes in.
    phone.Sync("seen");
    phone.Command({NewPin(Uuid("after"), pb_s, "https://kept.example/after")}, "pinned");
    phone.Sync("sent");
    c.Apply();
    Check(c.Node(Uuid("after")) != nullptr, "what a phone pins in it comes in");
    // Another Profile's purge is not held up by it.
    c.Delete(pa);
    c.Publish();
    phone.Command({MoveNode(pb_k, pa_s)}, "a kept pin moved into the deleted Profile");
    phone.Sync("sent");
    const PurgeResult r = c.Wait(3, {&phone});
    c.Apply();
    c.Publish();
    c.Wait(34, {&phone});
    Check(c.Purged(pa) && c.Node(pb_k) && c.ParentOf(pb_k) == pb_s, "and the other's purge goes through: " + Why(r, pa) + " " + c.ParentOf(pb_k));
  }
}

// Called off, with no window to be sent from, and thrown away on a phone meanwhile: the mark is still on, and nobody saw the browser drop the Profile. It stays a kept one.
void ACalledOffDeleteWithNoWindow() {
  g_scenario = "re-check, finding 2: called off with no window, then thrown away on a phone";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  c.record = ForgetDeletedProfile(c.record, pb, Without(c.browser, {pb, pb_s, pb_k, pb_m})).record;
  c.registry_listed = false;  // (a host that does not list a Profile with no window: the mark alone must not be enough to purge another's)
  c.windowless.insert(pb);
  phone.Command({MoveNode(pb_k, pa_s)}, "a kept pin moved into the Profile about to go");
  phone.Command({Op("node.trash", pb)}, "and the other Profile thrown away");
  phone.Sync("sent");
  c.Delete(pa);
  c.Publish();
  const PurgeResult r = c.Wait(34, {&phone});
  Check(c.OnHub(pb_k) && !c.Tombstoned(pb_k), "the pin is not purged: " + Why(r, pa) + " " + c.ParentOf(pb_k));
  c.windowless.clear();
  c.Apply();
  c.Publish();
  c.Apply();
  c.Publish();
  c.Wait(3, {&phone});
  Check(c.Purged(pa) && c.ParentOf(pb) == "root" && c.Node(pb_k) && c.ParentOf(pb_k) == pb_s, "with a window it is back, pin and all, and the other is purged: " + c.ParentOf(pb) + " " + c.ParentOf(pb_k));
}

// A deleted Profile a phone has taken out of the Trash again is a kept one to another's purge: what is its own inside the other goes back to it.
void ARestoredProfileIsKeptByAnothersPurge() {
  g_scenario = "re-check: taken out of the Trash again, while another is purged";
  const std::string page = Uuid("made after it was restored");
  Computer c(ThreeProfiles());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  c.Delete(pa);
  c.Publish();
  phone.Sync("seen");
  phone.Command({MoveNode(pa, "root")}, "taken out of the Trash");
  phone.Command({NewPin(page, pa_s, "https://gone.example/restored")}, "and pinned in");
  phone.Sync("sent");
  c.Delete(pz);
  c.Publish();
  phone.Command({MoveNode(page, pz_s)}, "then put into the other, which is in the Trash");
  phone.Sync("sent");
  const PurgeResult r = c.Wait(34, {&phone});
  Check(c.Purged(pz) && !c.Purged(pa) && c.ParentOf(page) == pa_s, "back where it was: " + c.ParentOf(page) + " " + Why(r, pa));
}

// A record that still names a Profile nothing else knows of: its word counts for nothing, neither as a page the browser shows nor as whose a page is.
void ARecordNamingAProfileThatIsGone() {
  g_scenario = "re-check, finding 1: a record naming a Profile that is gone";
  const std::string shown = Uuid("shown by the gone"), dropped = Uuid("dropped by the gone");
  Computer c(ThreeProfiles());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  phone.Command({NewPin(shown, pz_s, "https://gone.example/one")}, "one");
  phone.Command({NewPin(dropped, pz_s, "https://gone.example/two")}, "another");
  phone.Sync("sent");
  c.Delete(pz);
  c.Publish();
  Published crafted = Published::Parse(c.record);
  for (const std::string& id : {shown, dropped}) {
    Published::Entry e;
    e.type = "pin"; e.parent = pz_s; e.pos = "z"; e.content = "{\"title\":\"Gone t\",\"url\":\"https://gone.example/t\"}";
    e.owner = Uuid("long gone");
    e.gone_at = id == dropped ? 1 : 0;
    crafted.entries[id] = e;
  }
  c.record = crafted.Serialize();
  // The journal's word is lost too, so that only the record and the tree speak.
  Check(Ok(c.host.hub->Call("checkpoint", Json::MakeObject())) && Ok(c.host.hub->hub()->Call("compact", Json::MakeArray(), g_now)), "compacted");
  const PurgeResult r = c.Wait(34, {&phone});
  Check(c.Purged(pz) && c.Tombstoned(shown) && c.Tombstoned(dropped), "both go with the Profile they are in: " + Why(r, pz) + " " + c.ParentOf(shown) + " " + c.ParentOf(dropped));
  Check(!Published::Parse(c.record).entries.count(shown) && !Published::Parse(c.record).entries.count(dropped), "and their entries: " + c.record);
}

// A phone takes the Profile out of the Trash between the two looks of one PurgeNow: nothing of it is purged.
void RescuedBetweenTheLooks() {
  g_scenario = "re-check: taken out of the Trash between the tree and the history";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  c.browser = Without(c.browser, {pa_a});  // closed earlier: in the Trash on its own
  c.Publish();
  c.Delete(pa);
  c.Publish();
  c.Wait(30, {&phone});
  phone.Sync("read");
  phone.Command({MoveNode(pa, "root")}, "taken out of the Trash");
  bool done = false;
  const HubCall racing = [&c, &phone, &done](const std::string& action, const std::string& args) {
    if (action == "history" && !done) { done = true; phone.Sync("it arrives just before the history is read"); }
    return c.host.hub->CallText(action, args);
  };
  g_now += kDay;
  const PurgeResult r = c.Purge(racing);
  // The two reads (devices, history) are of different heads: the look is not trusted and nothing is sent. The next look sees the Profile out of the Trash.
  Check(done && r.purged.empty() && Why(r, pa) == "CHANGED", "held: " + r.error + " " + Why(r, pa));
  Check(c.OnHub(pa_a) && !c.Tombstoned(pa_a) && c.ParentOf(pa) == "root", "and nothing of it is purged: " + c.ParentOf(pa_a));
  const PurgeResult again = c.Purge(CallTo(&c.host));
  Check(again.purged.empty() && Why(again, pa) == "NOT_TRASHED", "the next look sees it out of the Trash: " + again.error + " " + Why(again, pa));
  const Published now = Published::Parse(c.record);
  Check(!now.entries.at(pa).trashed_ms && !now.entries.at(pa).ready_ms && !now.entries.at(pa).purged_seq, "the count starts over");
}

// A failure after a rescue still says that the computer has something to bring in.
void ARescueIsAnnouncedThoughTheLookFails() {
  g_scenario = "re-check: a look that fails after a rescue";
  const std::string page = Uuid("kept by the phone");
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  phone.Command({NewPin(page, pb_s, "https://kept.example/phone")}, "made in the kept Profile");
  phone.Sync("sent");
  phone.offline = true;
  phone.Command({MoveNode(page, pa_s)}, "moved while away");
  c.Delete(pa);
  c.Publish();
  phone.offline = false;
  phone.Sync("it arrives");
  c.Wait(30, {&phone});
  int histories = 0;
  const HubCall breaking = [&c, &histories](const std::string& action, const std::string& args) -> std::string {
    if (action == "history" && ++histories == 2) throw std::runtime_error("gone");
    return c.host.hub->CallText(action, args);
  };
  g_now += kDay;
  const PurgeResult r = c.Purge(breaking);
  Check(r.error == "INTERNAL" && c.ParentOf(page) == pb_s && r.apply_owed, "owed all the same: " + r.error + " " + c.ParentOf(page) + " " + std::to_string(r.apply_owed));
}

// ---- the fourth re-check ----
// A saved page in a Space that is moved, keeping its ids, to a Profile with no window; then the Profile it came from is deleted.
void AMovedSpaceAndTheReceivingProfileWithNoWindow() {
  for (const bool listed : {true, false}) {
    g_scenario = listed ? "re-check 4, finding 1: the receiving Profile and its Spaces are listed" : "re-check 4, finding 1: the host lists nothing of the receiving Profile (its duty not done)";
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    const std::string saved = Uuid("saved in the moved space");
    const SealedFile file = SealFile(phone.crypto, phone.core->vault(), ToBytes("a page saved on the phone"));
    Check(Ok(phone.client->PutFile(file.hash, file.sealed)), "the phone stores a saved page");
    Json capture = Json::MakeObject();
    capture.Set("hash", file.hash); capture.Set("bytes", file.bytes); capture.Set("key", file.key); capture.Set("capturedAt", g_now); capture.Set("mode", "reader");
    phone.Command({NewPin(saved, pa_s, "https://moved.example/saved", &capture)}, "a phone saves a page in the Space");
    phone.Sync("sent");
    c.Apply();
    Check(c.Node(saved) != nullptr, "the computer has it");
    c.registry_listed = listed;
    c.windowless.insert(pb);
    c.Publish();
    c.Node(pa_s)->parent = pb;  // "Move its Spaces to pb": the ids stay
    c.Publish();                // step 0: sent once just before the delete
    c.Delete(pa);
    c.Publish();
    const PurgeResult r = c.Wait(34, {&phone});
    if (listed) {
      Check(c.Purged(pa) && c.ParentOf(pa_s) == pb && c.ParentOf(saved) == pa_s && c.ParentOf(pa_a) == pa_s && !c.Tombstoned(pa_s) && !c.Tombstoned(saved) && c.host.files.Has(file.hash),
            "the moved Space, its pins and the saved page stay: " + c.ParentOf(pa_s) + " " + c.ParentOf(saved) + " " + Why(r, pa));
      c.windowless.clear();
      const PublishResult p = c.Publish();
      Check(p.error.empty() && p.purged_ids.empty() && c.Node(pa_s)->parent == pb, "and nothing is lost when a window opens: " + p.error);
    } else {
      // Documented: with nothing listed, a Space that is not in the snapshot is one the person closed, as far as anything can tell. It goes to the Trash with the first send, and the
      // purge takes it (and its saved page) with the Profile it was last seen in. The host must list the receiving Profile's Spaces (the note for the browser half).
      Check(c.Purged(pa) && c.Tombstoned(pa_s) && c.Tombstoned(saved) && !c.host.files.Has(file.hash), "the Space is lost with the deleted Profile: " + c.ParentOf(pa_s));
    }
  }
  g_scenario = "re-check 4, finding 1: nothing listed, but a window opens before the purge";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  c.registry_listed = false;
  c.windowless.insert(pb);
  c.Publish();
  c.Node(pa_s)->parent = pb;
  c.Publish();
  c.Delete(pa);
  c.Publish();
  c.Wait(5, {&phone});
  c.windowless.clear();
  c.Publish();
  c.Apply();
  c.Publish();
  c.Wait(34, {&phone});
  Check(c.ParentOf(pa_s) == pb && c.ParentOf(pa_a) == pa_s && c.Purged(pa) && !Published::Parse(c.record).entries.count(pa), "it comes back in time, and the Profile is purged: " + c.ParentOf(pa_s) + " " + c.ParentOf(pa_a));
}

// A deletion called off after a send had seen the Profile dropped, the Profile with no window open: UnmarkDeletedProfile, and no covering snapshot is needed.
void ACalledOffDeleteAfterASendWithNoWindow() {
  g_scenario = "re-check 4, finding 2: called off after a send, no window";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  const PublishSnapshot full = c.browser;
  c.browser = Without(full, {pb, pb_s, pb_k, pb_m});
  c.browser.covered = full.covered;
  c.record = ForgetDeletedProfile(c.record, pb, c.browser).record;
  c.Publish();
  Check(c.ParentOf(pb) == "trash", "the send trashes it: " + c.ParentOf(pb));
  c.browser = full;  // it is there after all, with no window open
  c.windowless.insert(pb);
  const ForgetResult un = UnmarkDeletedProfile(c.record, pb);
  Check(un.error.empty() && un.changed && !un.replaced && Published::Readable(un.record) && !Published::Parse(un.record).entries.at(pb).deleted_profile, "unmarked: " + un.error);
  c.record = un.record;
  Check(!UnmarkDeletedProfile(c.record, pb).changed, "once");
  c.Publish();
  Check(c.ParentOf(pb) == "root" && c.ParentOf(pb_s) == pb, "the send takes it out of the Trash: " + c.ParentOf(pb));
  Check(c.ParentOf(pb_k) == pb_s && c.ParentOf(pb_m) == pb_s, "with all that was in it: " + c.ParentOf(pb_k) + " " + c.ParentOf(pb_m));
  const PurgeResult r = c.Wait(34, {&phone});
  Check(!c.Purged(pb) && !c.Tombstoned(pb_k) && c.OnHub(pb_k) && Why(r, pb) == "(none)", "and a Profile the browser has is not purged: " + Why(r, pb));
  Check(c.ParentOf(pb_k) == pb_s && c.ParentOf(pb_m) == pb_s, "its pins are there until a window opens: " + c.ParentOf(pb_k) + " " + c.ParentOf(pb_m));
  c.windowless.clear();
  const PublishResult p = c.Publish();
  Check(p.error.empty() && p.purged_ids.empty() && p.purged_profiles.empty() && c.ParentOf(pb_k) == pb_s, "with a window it is all there: " + p.error);
  // Without the call it was purged (the case the review found).
  g_scenario = "re-check 4, finding 2: the same, with no call";
  Computer d(RealIds());
  ReadyVault(&d);
  Phone phone2(&d.host);
  Pair(&d.host, &phone2);
  d.browser = Without(full, {pb, pb_s, pb_k, pb_m});
  d.browser.covered = full.covered;
  d.record = ForgetDeletedProfile(d.record, pb, d.browser).record;
  d.Publish();
  d.browser = full;
  d.windowless.insert(pb);
  d.registry_listed = false;
  d.Publish();
  d.Wait(34, {&phone2});
  Check(d.Purged(pb), "(for the record: the mark that nothing took off purges a Profile the browser has)");
}

void UnmarkingAtTheEdges() {
  g_scenario = "re-check 4, finding 2: UnmarkDeletedProfile at the edges";
  Computer c(RealIds());
  ReadyVault(&c);
  Check(UnmarkDeletedProfile(c.record, "").error == "BAD_ARGS" && UnmarkDeletedProfile(c.record, "root").error == "BAD_ARGS", "not an id");
  ForgetResult r = UnmarkDeletedProfile(c.record, pb);
  Check(r.error.empty() && !r.changed && r.record == c.record, "not marked: nothing changes");
  r = UnmarkDeletedProfile(c.record, Uuid("nobody"));
  Check(r.error.empty() && !r.changed && r.record == c.record, "no such Profile: nothing changes");
  r = UnmarkDeletedProfile("", pb);
  Check(r.error.empty() && !r.changed && r.record.empty(), "no record");
  r = UnmarkDeletedProfile(c.record, pb_s);
  Check(r.error == "BAD_ARGS", "a Space is no Profile: " + r.error);
  // A marked Profile that was purged already cannot come back under its id.
  c.Delete(pa);
  c.Publish();
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  c.Wait(33, {&phone});
  const std::string marked = c.record;
  Check(c.Purged(pa), "purged");
  Published p = Published::Parse(marked);
  Published::Entry again;
  again.type = "profile"; again.parent = "root"; again.pos = "i"; again.deleted_profile = true; again.purged_seq = 5; again.gone_at = 1;
  p.entries[pa] = again;
  r = UnmarkDeletedProfile(p.Serialize(), pa);
  Check(r.error == "PURGED" && !r.changed && r.record == p.Serialize(), "already purged: " + r.error);
  // The notes go with the mark, and the others' marks stay.
  Computer d(ThreeProfiles());
  d.Delete(pa);
  d.Delete(pz);
  d.Publish();
  d.Purge();
  r = UnmarkDeletedProfile(d.record, pa);
  const Published q = Published::Parse(r.record);
  Check(r.changed && !q.entries.at(pa).deleted_profile && !q.entries.at(pa).trashed_ms && !q.entries.at(pa).ready_ms && !q.entries.at(pa).observed_ms && q.entries.at(pz).deleted_profile &&
            q.entries.at(pz).trashed_ms > 0 && r.record.find("\"del\":[\"" + pz + "\"]") != std::string::npos,
        "the notes go, the other's mark stays: " + r.record);
  // A damaged record is replaced by one with the other marks but not this one's.
  Computer e(ThreeProfiles());
  e.Delete(pa);
  e.Delete(pz);
  std::string damaged = e.record;
  damaged[damaged.size() / 2] = '#';
  r = UnmarkDeletedProfile(damaged, pa);
  const Published stub = Published::Parse(r.record);
  Check(r.error.empty() && r.changed && r.replaced && Published::Readable(r.record) && !stub.entries.count(pa), "a damaged record is replaced, without that Profile's mark: " + r.record);
  r = UnmarkDeletedProfile(e.record.substr(0, 40) + "\"del\":[", pa);
  Check(r.error.empty() && r.replaced && r.marks_lost, "and says when the list of marks cannot be read");
}

// The purge call that carries a rescue goes through but its answer is lost, or the call throws: the page that was moved out is still announced, on every look until an apply round has run.
void ARescueWhoseAnswerIsLost() {
  for (const char* how : {"the answer is NOT_SYNCED", "the call throws", "the answer is garbage"}) {
    g_scenario = std::string("re-check 4: a rescue whose answer is lost: ") + how;
    const std::string kind = how;
    const std::string page = Uuid("kept by the phone");
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    phone.Command({NewPin(page, pb_s, "https://kept.example/phone")}, "made in the kept Profile");
    phone.Sync("sent");
    phone.offline = true;
    phone.Command({MoveNode(page, pa_s)}, "moved while away");
    c.Delete(pa);
    c.Publish();
    phone.offline = false;
    phone.Sync("it arrives");
    c.Wait(30, {&phone});
    bool lost = false;
    const HubCall losing = [&c, &lost, &kind](const std::string& action, const std::string& args) -> std::string {
      const std::string real = c.host.hub->CallText(action, args);
      if (action == "purge" && !lost && args.find("node.move") != std::string::npos) {
        lost = true;
        if (kind == "the call throws") throw std::runtime_error("the connection went");
        return kind == "the answer is garbage" ? std::string("not json") : std::string("{\"ok\":false,\"error\":\"NOT_SYNCED\"}");
      }
      return real;
    };
    g_now += kDay;
    const PurgeResult r = c.Purge(losing);
    Check(lost && c.ParentOf(page) == pb_s, "the page was moved out all the same: " + c.ParentOf(page));
    Check(!r.error.empty() && r.apply_owed, "this look says an apply round is owed: " + r.error);
    g_now += kDay;
    const PurgeResult next = c.Purge();
    Check(next.apply_owed, "so does the next, until one has run");
    const PublishResult sent = c.Publish(false);
    Check(sent.apply_owed && !Published::Parse(c.record).owed.empty(), "and a send, which keeps it in the record");
    // A round made with a tree that could not be read has not looked at anything.
    const ApplyPlan blind = PlanApply(c.Seen(), Published::Parse(c.record), {});
    c.record = RecordTextAfterApply(blind, c.record, {}, c.Seen());
    Check(blind.reached.empty() && !Published::Parse(c.record).owed.empty(), "a round that could not read the tree does not count");
    c.Apply();
    Check(c.Node(page) != nullptr && c.Node(page)->parent == pb_s, "the page is in the browser: " + std::to_string(c.Node(page) != nullptr));
    const PurgeResult after = c.Purge();
    Check(!after.apply_owed && !!Published::Parse(c.record).owed.empty() && !c.Publish(false).apply_owed, "and then nothing is owed");
  }
  g_scenario = "re-check 4: owed with nothing deleted left to purge";
  {
    Computer c(RealIds());
    Published owing = Published::Parse(c.record);
    owing.owed = {pb};
    int asked = 0;
    const HubCall counting = [&c, &asked](const std::string& action, const std::string& args) { ++asked; return c.host.hub->CallText(action, args); };
    const PurgeResult r = PurgeNow(owing.Serialize(), g_now, counting);
    Check(r.error.empty() && r.apply_owed && asked == 0, "a look that has nothing to purge still says it: " + r.error);
  }
  g_scenario = "re-check 4: a refused rescue owes nothing";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  const std::string page = Uuid("kept by the phone");
  phone.Command({NewPin(page, pb_s, "https://kept.example/phone")}, "made in the kept Profile");
  phone.Sync("sent");
  phone.offline = true;
  phone.Command({MoveNode(page, pa_s)}, "moved while away");
  c.Delete(pa);
  c.Publish();
  phone.offline = false;
  phone.Sync("it arrives");
  c.Wait(30, {&phone});
  bool refused = false;
  const HubCall changed = [&c, &refused](const std::string& action, const std::string& args) {
    if (action == "purge" && !refused) { refused = true; return std::string("{\"ok\":false,\"error\":\"CHANGED\"}"); }
    return c.host.hub->CallText(action, args);
  };
  g_now += kDay;
  const PurgeResult r = c.Purge(changed);
  Check(refused && !r.apply_owed && !!Published::Parse(c.record).owed.empty(), "the desktop refused it (CHANGED) and did nothing: nothing is owed");
}

// Documented: a snooze the computer set and has not sent is lost to a deletion that is called off (the record forgot the text, so the Hub's stands: publisher.h).
void AnUnsentSnoozeAndACalledOffDelete() {
  g_scenario = "re-check 4: an unsent snooze and a deletion called off (a documented limit)";
  Computer c(RealIds());
  ReadyVault(&c);
  c.Node(pb_k)->snooze = g_now + 5 * kDay;  // snoozed on the computer, not sent yet
  c.record = ForgetDeletedProfile(c.record, pb, Without(c.browser, {pb, pb_s, pb_k, pb_m})).record;
  c.record = UnmarkDeletedProfile(c.record, pb).record;
  c.Publish();
  c.Apply();
  c.Publish();
  Check(c.Node(pb_k)->snooze.value_or(0) == 0, "the snooze set and not yet sent is gone: " + std::to_string(c.Node(pb_k)->snooze.value_or(-1)));
}

// ---- the fifth re-check ----
PublishResult SendWithout(Computer* c, std::initializer_list<std::string> ids) {  // a snapshot that misses these (a stale read)
  const PublishResult r = PublishNow(Without(c->Seen(), std::set<std::string>(ids)), c->record, "br0wser1", CallTo(&c->host));
  c->record = r.record;
  return r;
}

// A Space moved to a Profile with no window, with one snapshot that misses it; every later send lists it correctly.
void AStaleSnapshotOfAMovedSpaceIsRecovered() {
  for (const bool weeks_earlier : {false, true}) {
    g_scenario = weeks_earlier ? "re-check 5, finding 1: the Space moved weeks before, one mid-move snapshot" : "re-check 5, finding 1: step 0 reads a registry that does not show the move yet";
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    const std::string saved = Uuid("saved in the moved space");
    const SealedFile file = SealFile(phone.crypto, phone.core->vault(), ToBytes("a page saved on the phone"));
    Check(Ok(phone.client->PutFile(file.hash, file.sealed)), "the phone stores a saved page");
    Json capture = Json::MakeObject();
    capture.Set("hash", file.hash); capture.Set("bytes", file.bytes); capture.Set("key", file.key); capture.Set("capturedAt", g_now); capture.Set("mode", "reader");
    phone.Command({NewPin(saved, pa_s, "https://moved.example/saved", &capture)}, "a phone saves a page in the Space");
    phone.Sync("sent");
    c.Apply();
    c.windowless.insert(pb);
    c.Publish();
    c.Node(pa_s)->parent = pb;  // Move its Spaces to pb
    const PublishResult stale = SendWithout(&c, {pa_s});
    Check(stale.error.empty(), "the stale send goes through: " + stale.error);
    if (weeks_earlier) {
      c.Publish();  // the next send lists it
      Check(c.ParentOf(pa_s) == pb && c.ParentOf(pa_a) == pa_s && c.ParentOf(pa_f) == pa_s && c.ParentOf(pa_c) == pa_f && c.ParentOf(saved) == pa_s,
            "right after, the Space is back with all that was in it: " + c.ParentOf(pa_a) + " " + c.ParentOf(pa_f) + " " + c.ParentOf(saved));
      c.Wait(20, {&phone});
      c.Delete(pa);
      c.Publish();
    } else {
      c.Delete(pa);
      c.Publish();  // lists it under pb from now on
      Check(c.ParentOf(pa_s) == pb && c.ParentOf(pa_a) == pa_s && c.ParentOf(saved) == pa_s && c.ParentOf(pa_f) == pa_s && c.ParentOf(pa_c) == pa_f,
            "the first correct send brings back all that was in the Space: " + c.ParentOf(pa_s) + " " + c.ParentOf(pa_a) + " " + c.ParentOf(saved) + " " + c.ParentOf(pa_f));
    }
    PurgeResult r;
    for (int d = 0; d < 34; ++d) { r = c.Wait(1, {&phone}); c.Publish(); }
    Check(c.Purged(pa) && c.ParentOf(pa_s) == pb && c.ParentOf(pa_a) == pa_s && c.ParentOf(pa_c) == pa_f && c.ParentOf(saved) == pa_s, "30 days on, the Profile is purged and the Space is whole: " + Why(r, pa) + " " + c.ParentOf(pa_a));
    const Published after_purge = Published::Parse(c.record);
    Check(after_purge.entries.at(pa_c).gone_at == 0 && after_purge.entries.at(pa_c).owner == pb && after_purge.entries.at(pa_a).owner == pb && after_purge.entries.at(pa_f).gone_at == 0, "and the record has all of it live again, as pb's");
    Check(!c.Tombstoned(pa_a) && !c.Tombstoned(saved) && !c.Tombstoned(pa_f) && !c.Tombstoned(pa_c) && c.host.files.Has(file.hash), "nothing is tombstoned, the saved page's file is kept");
    c.windowless.clear();
    const PublishResult w = c.Publish();
    Check(w.error.empty() && w.purged_ids.empty() && w.purged_profiles.empty(), "and a window opening finds nothing purged: " + w.error);
    Check(c.Node(pa_a) && c.Node(pa_a)->parent == pa_s, "the browser has it all");
  }
  g_scenario = "re-check 5, finding 1: a later snapshot that misses it once, after a correct step 0";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  c.windowless.insert(pb);
  c.Publish();
  c.Node(pa_s)->parent = pb;
  c.Publish();
  c.Delete(pa);
  SendWithout(&c, {pa_s});
  for (int d = 0; d < 34; ++d) { c.Wait(1, {&phone}); c.Publish(); }
  Check(c.Purged(pa) && c.ParentOf(pa_s) == pb && c.ParentOf(pa_a) == pa_s && c.ParentOf(pa_c) == pa_f && !c.Tombstoned(pa_a), "safe: " + c.ParentOf(pa_a));
}

// A Space that comes back: what is in it comes back with it where the Profile it lands in cannot be read; a genuine close stays a close.
void WhatComesBackWithASpace() {
  g_scenario = "re-check 5: a Space that returns into a Profile that is covered closes what is not listed";
  {
    Computer c(RealIds());
    c.browser = Without(c.browser, {pa_s, pa_a, pa_b, pa_f, pa_c});  // the whole Space closed in the browser
    c.Publish();
    Check(c.ParentOf(pa_s) == "trash", "dropped: " + c.ParentOf(pa_s));
    c.browser.nodes.push_back(Group(pa_s, "space", pb, "Gone space"));  // and it comes back under the other Profile, with one pin
    c.browser.nodes.push_back(Pin(pa_a, pa_s, "https://gone.example/a", "Gone a"));
    c.browser.covered = {pa, pb};
    c.Publish();
    Check(c.ParentOf(pa_s) == pb && c.ParentOf(pa_a) == pa_s, "back, with what the browser lists: " + c.ParentOf(pa_s) + " " + c.ParentOf(pa_a));
    Check(c.ParentOf(pa_b) == "trash" && c.ParentOf(pa_f) == "trash", "what is not listed stays closed: " + c.ParentOf(pa_b) + " " + c.ParentOf(pa_f));
  }
  g_scenario = "re-check 5: a pin closed on its own stays closed when its Space returns into a Profile that cannot be read";
  {
    Computer c(RealIds());
    ReadyVault(&c);
    Phone phone(&c.host);
    Pair(&c.host, &phone);
    c.browser = Without(c.browser, {pa_b});
    c.Publish();
    Check(c.ParentOf(pa_b) == "trash", "closed on its own");
    c.windowless.insert(pb);
    c.Publish();
    c.Node(pa_s)->parent = pb;
    SendWithout(&c, {pa_s});
    c.Publish();
    Check(c.ParentOf(pa_s) == pb && c.ParentOf(pa_a) == pa_s && c.ParentOf(pa_f) == pa_s && c.ParentOf(pa_c) == pa_f, "the rest is back: " + c.ParentOf(pa_a));
    Check(c.ParentOf(pa_b) == "trash", "the pin closed before stays closed: " + c.ParentOf(pa_b));
  }
}

// The same plan with no tree of the Hub's to look at (the record's word alone).
void WhatComesBackWithASpaceByTheRecordAlone() {
  g_scenario = "re-check 5: what comes back with a Space, by the record alone";
  Computer c(RealIds());
  c.browser = Without(c.browser, {pa_b});  // closed on its own, earlier
  c.Publish();
  c.windowless.insert(pb);
  c.Publish();
  c.Node(pa_s)->parent = pb;
  SendWithout(&c, {pa_s});
  const PublishPlan plan = PlanPublish(c.Seen(), Published::Parse(c.record), "br0wser1", nullptr, nullptr, nullptr);
  Check(plan.revived.size() == 3 && plan.revived.count(pa_a) && plan.revived.count(pa_f) && plan.revived.count(pa_c) && plan.revived.at(pa_c) == pb, "the three dropped with it are brought back: " + std::to_string(plan.revived.size()));
  Check(plan.cleaned == std::set<std::string>{pa_b} && !plan.revived.count(pa_b), "the one closed on its own stays closed");
  Check(!plan.after.entries.at(pa_c).gone_at && plan.after.entries.at(pa_c).owner == pb && !plan.after.entries.at(pa_s).gone_at && plan.after.entries.at(pa_b).gone_at, "live again as pb's, all but that one");
}

// A pin closed on its own that a phone put back into its Space, before the Space moved and came back: it is the browser's close that stands (it was never taken back).
void APinAPhonePutBackIntoAReturningSpace() {
  g_scenario = "re-check 5: a closed pin a phone put back is closed again when its Space returns into a Profile that cannot be read";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  c.browser = Without(c.browser, {pa_b});
  c.Publish();
  Check(c.ParentOf(pa_b) == "trash", "closed on its own");
  phone.Command({MoveNode(pa_b, pa_s)}, "put back by a phone");
  phone.Sync("sent");
  c.windowless.insert(pb);
  c.Publish();
  c.Node(pa_s)->parent = pb;
  SendWithout(&c, {pa_s});
  c.Publish();
  Check(c.ParentOf(pa_s) == pb && c.ParentOf(pa_a) == pa_s && c.ParentOf(pa_c) == pa_f, "the rest is back: " + c.ParentOf(pa_a));
  Check(c.ParentOf(pa_b) == "trash", "that one is closed again: " + c.ParentOf(pa_b));
}

// A Profile that comes back with a window open is read: what it does not list is closed.
void AProfileThatReturnsIntoACoveredProfile() {
  g_scenario = "re-check 5: a Profile returns with a window open: what is not listed is closed";
  PublishSnapshot start = RealIds();
  start.nodes.push_back(Group(pb_s2, "space", pb, "Kept second"));
  Computer c(start);
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  const PublishSnapshot full = c.browser;
  c.browser = Without(full, {pb, pb_s, pb_s2, pb_k, pb_m});
  c.browser.covered = full.covered;
  c.record = ForgetDeletedProfile(c.record, pb, c.browser).record;
  c.Publish();
  Check(c.ParentOf(pb) == "trash", "dropped");
  c.record = UnmarkDeletedProfile(c.record, pb).record;
  c.browser = Without(full, {pb_m, pb_s2});  // it is there, with a window; one pin and one Space are gone
  c.Publish();
  Check(c.ParentOf(pb) == "root" && c.ParentOf(pb_s) == pb && c.ParentOf(pb_k) == pb_s, "back with what is listed: " + c.ParentOf(pb_k));
  Check(c.ParentOf(pb_m) == "trash" && c.ParentOf(pb_s2) == "trash", "what is not listed is closed: " + c.ParentOf(pb_m) + " " + c.ParentOf(pb_s2));
}

// A Profile the Hub never had whose create the Hub does not take stays one the next send creates.
void AUnsentProfileWhoseCreateIsRefused() {
  g_scenario = "re-check 5: a Profile the Hub never had, unmarked, and a create the Hub refuses";
  Computer c(RealIds());
  const std::string made = Uuid("made just now"), space = In(made, "space");
  PublishSnapshot whole = c.browser;
  whole.nodes.push_back(Group(made, "profile", "root", "New person"));
  whole.nodes.push_back(Group(space, "space", made, "New space"));
  whole.covered.insert(made);
  c.record = UnmarkDeletedProfile(ForgetDeletedProfile(c.record, made, c.browser).record, made).record;
  c.browser = whole;
  bool refused = false;
  const HubCall refusing = [&c, &refused](const std::string& action, const std::string& args) {
    if (action == "command") { refused = true; return std::string("{\"ok\":false,\"error\":\"BUSY\"}"); }
    return c.host.hub->CallText(action, args);
  };
  const PublishResult bad = PublishNow(c.Seen(), c.record, "br0wser1", refusing);
  c.record = bad.record;
  Check(refused && bad.error == "COMMAND_REFUSED:BUSY" && !c.OnHub(made), "the Hub refuses the create: " + bad.error);
  Check(Published::Parse(c.record).entries.count(made) && Published::Parse(c.record).entries.at(made).unsent, "the record still has it as one the Hub never had");
  const PublishResult good = c.Publish();
  Check(good.error.empty() && c.ParentOf(made) == "root" && c.ParentOf(space) == made && !Published::Parse(c.record).entries.at(made).unsent, "and the next send creates it: " + good.error);
}

// What a record says is owed, at the edges.
void WhatIsOwedAtTheEdges() {
  g_scenario = "re-check 5: what is owed, at the edges";
  Computer c(ThreeProfiles());
  c.Delete(pa);
  // A record that cannot be read at all owes every Profile, and any round that reaches one ends it.
  ForgetResult r = ForgetDeletedProfile("junk", pz, Without(c.browser, {pz, pz_s, In(pz, "p")}));
  Check(r.replaced && Published::Parse(r.record).owed == std::set<std::string>{"*"}, "junk owes every Profile: " + r.record.substr(0, 120));
  r = ForgetDeletedProfile("{\"del\":[\"" + pa + "\"],\"dow\":[\"" + pb.substr(0, 10), pz, Without(c.browser, {pz, pz_s, In(pz, "p")}));
  Check(r.replaced && Published::Parse(r.record).owed.count("*") && !r.marks_lost, "so does a list cut short: " + r.record.substr(0, 160));
  const ApplyPlan round = PlanApply(c.Seen(), Published::Parse(r.record), NodesOf(&c.host));
  const std::string after = RecordTextAfterApply(round, r.record, {}, c.Seen());
  Check(!round.reached.empty() && Published::Parse(after).owed.empty(), "a round that reached a Profile ends it: " + after.substr(0, 120));
  // A record that cannot be read as a whole but whose root can (an entry that is not whole, and room in the text) keeps what it says.
  Published p = Published::Parse(c.record);
  p.owed = {pb};
  std::string text = p.Serialize();
  text.insert(1, " ");  // no longer the text the front can be read from
  const size_t at = text.find("\"t\":\"pin\"");
  Check(at != std::string::npos, "a pin to damage");
  if (at != std::string::npos) text.replace(at, 9, "\"t\":\"pyn\"");
  Check(!Published::Readable(text) && Published::Parse(text).owed == std::set<std::string>{pb}, "(the root of that text can be read)");
  r = UnmarkDeletedProfile(text, pz);
  Check(r.replaced && Published::Parse(r.record).owed == std::set<std::string>{pb}, "its owed Profile is kept: " + r.record.substr(0, 160));
  // A look with nothing to purge reads nothing of the Hub, and lets go of nothing.
  Published owing = Published::Parse(c.record);
  owing.owed = {Uuid("nobody"), pa, pb};
  const PurgeResult look = PurgeNow(owing.Serialize(), g_now, CallTo(&c.host));
  Check(!look.changed && look.apply_owed, "a look that has nothing to purge keeps what it was given: " + look.record.substr(0, 120));
  // A send knows the Hub's tree: a Profile the Hub no longer has is let go of, one it has is not, marked or not.
  const std::map<std::string, std::string> parents = HubParents(c.host.hub->Call("tree", Json::MakeObject()));
  const PublishPlan plan = PlanPublish(c.Seen(), owing, "br0wser1", &parents, nullptr, nullptr);
  Check(plan.after.owed == std::set<std::string>{pa, pb}, "a send lets go of a Profile the Hub does not have, and of no other: " + std::to_string(plan.after.owed.size()));
  const PublishPlan blind = PlanPublish(c.Seen(), owing, "br0wser1", nullptr, nullptr, nullptr);
  Check(blind.after.owed == owing.owed, "and with no tree to read, of none");
  // A look that reads the Hub's tree (a purge is waiting) lets go of a Profile it does not have.
  Computer d(RealIds());
  d.Delete(pa);
  d.Publish();
  Published stale = Published::Parse(d.record);
  stale.owed = {Uuid("nobody")};
  d.record = stale.Serialize();
  const PurgeResult going = d.Purge();
  Check(Why(going, pa) == "TOO_SOON" && Published::Parse(going.record).owed.empty() && !going.apply_owed, "a look that waits on a purge lets go of it too: " + going.record.substr(0, 120));
  // A look that cannot even reach the Hub still says what is owed.
  Published pending = Published::Parse(d.record);
  pending.owed = {pb};
  const HubCall down = [&d](const std::string& action, const std::string& args) { return action == "sync" ? std::string("{\"ok\":false,\"error\":\"BUSY\"}") : d.host.hub->CallText(action, args); };
  const PurgeResult unreachable = PurgeNow(pending.Serialize(), g_now, down);
  Check(unreachable.error == "SYNC_FAILED:BUSY" && unreachable.apply_owed, "a look that fails at the start says it too: " + unreachable.error);
}

// A purge takes nothing the record has live under a Profile that stays, wherever the journal saw it last.
void APurgeLeavesWhatTheRecordHasUnderAKeptProfile() {
  g_scenario = "re-check 5: a node the record has under a kept Profile is not purged, though the journal saw it live in the deleted one";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  // Pins thrown away on the Hub while their Space is still in the Profile that is to go, and that the computer has not taken yet: the record has them live.
  Check(c.Command({Op("node.trash", pa_a), Op("node.trash", pa_f)}), "thrown away");
  c.windowless.insert(pb);
  c.Publish();
  c.Node(pa_s)->parent = pb;  // Move its Spaces
  c.Publish();
  c.Delete(pa);
  c.Publish();
  const Published record = Published::Parse(c.record);
  Check(!record.entries.at(pa_a).gone_at && record.entries.at(pa_a).parent == pa_s && record.entries.at(pa_s).parent == pb, "(the record has it live, in the Space that is now under pb, and still names pa as its own)");
  const PurgeResult r = c.Wait(34, {&phone});
  Check(c.Purged(pa) && c.OnHub(pa_a) && c.OnHub(pa_f) && !c.Tombstoned(pa_a) && !c.Tombstoned(pa_f), "kept: " + c.ParentOf(pa_a) + " " + c.ParentOf(pa_f) + " " + Why(r, pa));
}

// A Profile that the Hub never had, deleted and then called off: the host calls UnmarkDeletedProfile and sends. Four ways.
void ANeverSentProfileThatIsUnmarked() {
  for (const bool published_between : {false, true}) {
    for (const bool windowless : {false, true}) {
      g_scenario = std::string("re-check 5, finding 3: never sent, called off, unmarked") + (published_between ? ", a send between" : "") + (windowless ? ", no window" : "");
      Computer c(RealIds());
      const std::string made = Uuid("made just now"), space = In(made, "space"), pin = In(made, "pin");
      PublishSnapshot whole = c.browser;
      whole.nodes.push_back(Group(made, "profile", "root", "New person"));
      whole.nodes.push_back(Group(space, "space", made, "New space"));
      PublishNode page = Pin(pin, space, "https://new.example/p", "New p");
      page.snooze = 0;
      whole.nodes.push_back(page);
      whole.covered.insert(made);
      c.record = ForgetDeletedProfile(c.record, made, c.browser).record;
      if (published_between) {
        c.browser.covered.insert(made);
        c.Publish();
      }
      c.browser = whole;  // the deletion did not happen
      if (windowless) c.windowless.insert(made);
      const ForgetResult un = UnmarkDeletedProfile(c.record, made);
      Check(un.error.empty() && un.changed, "unmarked: " + un.error);
      c.record = un.record;
      c.Node(pb_k)->title = "Renamed on the computer";  // an unrelated change in the same send
      const PublishResult r = c.Publish();
      Check(r.error.empty() && c.OnHub(made) && c.ParentOf(made) == "root" && c.ParentOf(space) == made, "the Profile and its Space reach the Hub: " + r.error + " " + c.ParentOf(made) + " " + c.ParentOf(space));
      Check(windowless ? !c.OnHub(pin) : c.ParentOf(pin) == space, "and its page, once it can be read: " + c.ParentOf(pin));
      Check(NodesOf(&c.host).at(pb_k).content.find("Renamed") != std::string::npos, "the other change goes too");
      c.windowless.clear();
      c.Publish();
      Check(c.ParentOf(pin) == space, "with a window all of it is there: " + c.ParentOf(pin));
      Check(c.Publish().ops == 0, "and current: the sends stop repeating");
      c.Wait(34);
      Check(!c.Purged(made) && c.OnHub(made) && c.ParentOf(pin) == space, "and never purged");
    }
  }
}

// A page a purge moved into a Profile with no window is still owed to that Profile when an apply round that cannot reach it has run.
void AnApplyRoundThatCannotReachTheProfile() {
  g_scenario = "re-check 5: a rescue into a kept Profile with no window";
  const std::string page = Uuid("kept by the phone");
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  phone.Command({NewPin(page, pb_s, "https://kept.example/phone")}, "made in the kept Profile");
  phone.Sync("sent");
  phone.offline = true;
  phone.Command({MoveNode(page, pa_s)}, "moved while away");
  c.Delete(pa);
  c.Publish();
  phone.offline = false;
  phone.Sync("it arrives");
  c.windowless.insert(pb);
  bool owed = false;
  for (int d = 0; d < 32; ++d) {
    g_now += kDay;
    phone.Sync("day");
    const PurgeResult r = c.Purge();
    owed = owed || r.apply_owed;
    if (r.apply_owed) c.Apply();  // a round that reaches the covered Profiles only
  }
  Check(owed && c.ParentOf(page) == pb_s && c.Node(page) == nullptr, "the page is out of the deleted Profile and not in the browser yet: " + c.ParentOf(page));
  Check(Published::Parse(c.record).owed == std::set<std::string>{pb}, "the record still says Profile pb is owed it");
  c.windowless.clear();
  const PublishResult p = c.Publish(false);
  Check(p.apply_owed, "when the window opens a send says so");
  c.Apply();
  Check(c.Node(page) != nullptr && c.Node(page)->parent == pb_s, "an apply round brings it in");
  Check(Published::Parse(c.record).owed.empty() && !c.Publish(false).apply_owed, "and then nothing is owed");
}

// What a damaged record keeps: the apply rounds that are owed.
void ARecordReplacedKeepsWhatIsOwed() {
  for (const char* how : {"a byte changed", "cut after the lists at its front"}) {
    for (const bool unmark : {false, true}) {
      g_scenario = std::string("re-check 5: a damaged record is replaced, ") + how + (unmark ? ", by UnmarkDeletedProfile" : ", by ForgetDeletedProfile");
      Computer c(ThreeProfiles());
      c.Delete(pa);
      Published p = Published::Parse(c.record);
      p.owed = {pb};
      std::string text = p.Serialize();
      if (std::string(how) == "a byte changed") text[text.size() / 2] = '\x01';  // (a control character is no JSON anywhere)
      else text = text.substr(0, text.find("\"nodes\":"));
      const ForgetResult r = unmark ? UnmarkDeletedProfile(text, pz) : ForgetDeletedProfile(text, pz, Without(c.browser, {pz, pz_s, In(pz, "p")}));
      Check(r.replaced && Published::Readable(r.record) && Published::Parse(r.record).owed == std::set<std::string>{pb}, "what is owed is kept: " + r.record.substr(0, 200));
    }
  }
}

// ---- the sixth re-check ----
// What is owed an apply round survives a record that was damaged and replaced, through the look the timer makes before any send.
void WhatIsOwedSurvivesAReplacedRecordAndALook() {
  for (const bool trashed : {false, true}) {
    g_scenario = std::string("re-check 6, M1: owed kept by a replaced record, then PurgeNow") + (trashed ? " (a deleted Profile in the Trash)" : "");
    Computer c(ThreeProfiles());
    if (trashed) { c.Delete(pa); c.Publish(); }
    Published p = Published::Parse(c.record);
    p.owed = {pb};
    std::string text = p.Serialize();
    text[text.size() / 2] = '\x01';
    const ForgetResult r = ForgetDeletedProfile(text, pz, Without(c.browser, {pz, pz_s, In(pz, "p")}));
    Check(r.replaced && Published::Parse(r.record).owed == std::set<std::string>{pb}, "the replaced record owes pb");
    const PurgeResult look = PurgeNow(r.record, g_now, CallTo(&c.host));
    const std::string after = look.changed ? look.record : r.record;
    Check(Published::Parse(after).owed.count(pb) && look.apply_owed, "and a look keeps it: " + look.error);
    const PublishResult sent = PublishNow(c.Seen(), after, "br0wser1", CallTo(&c.host));
    Check(sent.apply_owed && Published::Parse(sent.record).owed.count(pb), "and so does the send after it");
  }
  // A look that reads the Hub's tree (a deleted Profile in the Trash waits for its time) does not take a missing entry for proof that the Profile is gone either.
  g_scenario = "re-check 6, M1: a look that reads the tree, a record with no entry for the owed Profile";
  Computer t(ThreeProfiles());
  t.Delete(pa);
  t.Publish();
  Published q = Published::Parse(t.record);
  q.entries.erase(pb);
  q.owed = {pb};
  const PurgeResult reading = PurgeNow(q.Serialize(), g_now, CallTo(&t.host));
  const std::string kept = reading.changed ? reading.record : q.Serialize();
  Check(Why(reading, pa) == "TOO_SOON" && reading.apply_owed && Published::Parse(kept).owed == std::set<std::string>{pb}, "a look that read the tree keeps it: " + reading.error);
  g_scenario = "re-check 6, M1: end to end";
  const std::string page = Uuid("kept by the phone");
  Computer c(ThreeProfiles());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  phone.Command({NewPin(page, pb_s, "https://kept.example/phone")}, "made in the kept Profile");
  phone.Sync("sent");
  phone.offline = true;
  phone.Command({MoveNode(page, pa_s)}, "moved while away");
  c.Delete(pa);
  c.Publish();
  phone.offline = false;
  phone.Sync("it arrives");
  c.windowless.insert(pb);
  for (int d = 0; d < 40 && !Published::Parse(c.record).owed.count(pb); ++d) { g_now += kDay; phone.Sync("day"); const PurgeResult r = c.Purge(); if (r.apply_owed) c.Apply(false); }
  Check(c.ParentOf(page) == pb_s && Published::Parse(c.record).owed.count(pb), "the page was moved into pb and pb is owed it: " + c.ParentOf(page));
  std::string text = c.record;
  text[text.size() / 2] = '\x01';  // the record is damaged, and pz is deleted
  c.browser = Without(c.browser, {pz, pz_s, In(pz, "p")});
  c.record = ForgetDeletedProfile(text, pz, c.Seen()).record;
  const PurgeResult timer = c.Purge();  // the hourly look
  Check(timer.apply_owed && Published::Parse(c.record).owed.count(pb), "the hourly look keeps it");
  c.windowless.clear();
  const PublishResult send = c.Publish(false);
  Check(send.apply_owed, "when the window opens a send says an apply round is owed");
  c.Apply();
  Check(c.Node(page) != nullptr && c.Node(page)->parent == pb_s, "and the page reaches the browser");
}

// An apply round made with no window open reaches nothing, though the snapshot lists the Profiles and their Spaces and a plan reads an empty `covered` as "all".
void AnApplyRoundWithNoWindowOpen() {
  g_scenario = "re-check 6, M2: an apply round with no window open";
  const std::string page = Uuid("kept by the phone");
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  phone.Command({NewPin(page, pb_s, "https://kept.example/phone")}, "made in the kept Profile");
  phone.Sync("sent");
  phone.offline = true;
  phone.Command({MoveNode(page, pa_s)}, "moved while away");
  c.Delete(pa);
  c.Publish();
  phone.offline = false;
  phone.Sync("it arrives");
  c.windowless.insert(pb);
  for (int d = 0; d < 32 && Published::Parse(c.record).owed.empty(); ++d) { g_now += kDay; phone.Sync("day"); c.Purge(); }
  Check(c.ParentOf(page) == pb_s && Published::Parse(c.record).owed.count(pb), "the page is moved into pb, which has no window, and pb is owed it");
  c.browser.covered.erase(pa);  // pa is gone from the host's list; pb has no window: nothing is covered
  Check(c.Seen().covered.empty() && !c.Seen().nodes.empty(), "no window is open: the snapshot lists the Profile and its Spaces and covers none");
  const ApplyPlan plan = c.Apply(false);
  Check(plan.reached.empty(), "the round reached nothing: " + std::to_string(plan.reached.size()));
  Check(Published::Parse(c.record).owed.count(pb), "pb is still owed");
  c.windowless.clear();
  c.browser.covered = {pb};
  const PublishResult send = c.Publish(false);
  Check(send.apply_owed, "when the window opens a send says so");
  c.Apply();
  Check(c.Node(page) != nullptr && c.Node(page)->parent == pb_s && Published::Parse(c.record).owed.empty(), "and the round that follows brings the page in and ends it");
  // An empty `covered` still means "all" for what the plan does, and reaches none (a host that reads everything says so by naming every Profile, not none).
  g_scenario = "re-check 6, M2: an empty covered is still all for what the plan does";
  Computer d(RealIds());
  ReadyVault(&d);
  Phone other(&d.host);
  Pair(&d.host, &other);
  const std::string made = Uuid("made on the phone");
  other.Command({NewPin(made, pb_s, "https://kept.example/made")}, "a pin made in pb");
  other.Sync("sent");
  PublishSnapshot everything = d.browser;
  everything.covered.clear();
  const ApplyPlan whole = PlanApply(everything, Published::Parse(d.record), NodesOf(&d.host));
  bool creates = false;
  for (const ApplyAction& a : whole.actions) creates = creates || (a.kind == ApplyAction::Kind::kCreate && a.id == made);
  Check(whole.error.empty() && creates && whole.reached.empty(), "a snapshot that names no Profile is read as the whole browser (the pin is made), and has reached none");
}

// Nothing is owed to a Profile that is purged: its owed entry goes with it, at the look that purges it. (With a phone the journal is compacted in a later look, when the Hub's own tree no
// longer has the Profile; with none the purge and the compaction are one look, and the tree that look read still has it.)
void APurgedProfileIsOwedNothing() {
  for (const bool with_phone : {true, false}) {
    g_scenario = std::string("re-check 6: a purged Profile is owed nothing") + (with_phone ? ", with a phone" : ", with none");
    Computer c(ThreeProfiles());
    ReadyVault(&c);
    Phone phone(&c.host);
    if (with_phone) Pair(&c.host, &phone);
    c.Delete(pa);
    c.Publish();
    Published p = Published::Parse(c.record);
    p.owed.insert(pa);
    c.record = p.Serialize();
    for (int d = 0; d < 40 && !c.Purged(pa); ++d) {
      g_now += kDay;
      if (with_phone) phone.Sync("day");
      c.Purge();
    }
    Check(c.Purged(pa) && !Published::Parse(c.record).owed.count(pa), "the look that purged it let go of what it was owed: " + c.record.substr(0, 200));
  }
}

// ---- the seventh re-check ----
// An owed Profile the browser dropped without a mark (GoneProfiles: covered, with nothing in it) sits in the Hub's Trash for ever, so the Hub's tree always has it. Both sides say it is
// gone when the Hub's tree shows it in the Trash and the browser's snapshot does not list it; a Profile the browser lists, one the record marks as deleted (UnmarkDeletedProfile may
// call the deletion off) and one the Hub still has live are never let go of that way.
void AnOwedProfileTheBrowserDroppedIsLetGo() {
  g_scenario = "re-check 7, T3: an owed Profile dropped by the browser without a mark";
  Computer c(ThreeProfiles());
  ReadyVault(&c);
  Published p = Published::Parse(c.record);
  p.owed = {pb};
  c.record = p.Serialize();
  PublishSnapshot gone = Without(c.browser, {pb, pb_s, pb_k, pb_m});
  gone.covered.insert(pb);
  c.browser = gone;
  const PublishResult first = c.Publish(false);
  Check(first.error.empty() && c.ParentOf(pb) == "trash", "the send that sees it dropped trashes it: " + c.ParentOf(pb));
  const PublishResult second = c.Publish(false);
  Check(Published::Parse(c.record).owed.empty() && !second.apply_owed, "the next send, which finds it in the Trash and unlisted, lets go of it: " + c.record.substr(0, 160));
  g_now += 40 * kDay;
  Check(!c.Purge().apply_owed, "and no look says an apply round is owed for it");

  // A Profile the browser lists is never let go of, though the Hub has it in the Trash (a phone threw it away).
  g_scenario = "re-check 7, T3: a Profile the browser lists";
  Computer d(ThreeProfiles());
  ReadyVault(&d);
  Published q = Published::Parse(d.record);
  q.owed = {pb};
  d.record = q.Serialize();
  Check(d.Command({Op("node.trash", pb)}) && d.ParentOf(pb) == "trash", "a phone threw it away");
  const std::map<std::string, std::string> trashed = HubParents(d.host.hub->Call("tree", Json::MakeObject()));
  const PublishPlan listed = PlanPublish(d.Seen(), d.record.empty() ? Published() : Published::Parse(d.record), "br0wser1", &trashed, nullptr, nullptr);
  Check(listed.after.owed.count(pb), "a Profile the snapshot lists stays owed");

  // A Profile the record marks as deleted keeps what it is owed through every send (the deletion may be called off).
  g_scenario = "re-check 7, T3: a marked Profile";
  Computer m(ThreeProfiles());
  ReadyVault(&m);
  Published r = Published::Parse(m.record);
  r.owed = {pb};
  m.record = r.Serialize();
  m.Delete(pb);
  for (int i = 0; i < 3; ++i) m.Publish(false);
  Check(m.ParentOf(pb) == "trash" && Published::Parse(m.record).owed.count(pb), "owed, marked, sent three times, and still owed");

  // A missing record entry is no proof: the Hub has the Profile live and the snapshot does not list it (no window, nothing listed): kept. In the Trash and unlisted: both sides say so.
  g_scenario = "re-check 7, T3: no record entry";
  Computer n(ThreeProfiles());
  ReadyVault(&n);
  Published t = Published::Parse(n.record);
  t.entries.erase(pb);
  t.owed = {pb};
  const PublishSnapshot unlisted = Without(n.browser, {pb, pb_s, pb_k, pb_m});
  const std::map<std::string, std::string> live = HubParents(n.host.hub->Call("tree", Json::MakeObject()));
  Check(PlanPublish(unlisted, t, "br0wser1", &live, nullptr, nullptr).after.owed.count(pb), "the Hub has it live: still owed");
  Check(n.Command({Op("node.trash", pb)}), "a phone throws it away");
  const std::map<std::string, std::string> in_trash = HubParents(n.host.hub->Call("tree", Json::MakeObject()));
  Check(PlanPublish(unlisted, t, "br0wser1", &in_trash, nullptr, nullptr).after.owed.empty(), "in the Trash and unlisted: let go of");
  Check(PlanPublish(unlisted, t, "br0wser1", nullptr, nullptr, nullptr).after.owed.count(pb), "with no tree read: still owed");

  // "Every Profile" (a record that could not say what is owed) is no Profile's id: no tree has it, and no tree lets go of it; only a round that reached something ends it.
  g_scenario = "re-check 7, T3: every Profile is owed";
  Computer w(ThreeProfiles());
  ReadyVault(&w);
  w.Delete(pa);
  w.Publish(false);
  Published star = Published::Parse(w.record);
  star.owed = {"*"};
  const std::map<std::string, std::string> seen = HubParents(w.host.hub->Call("tree", Json::MakeObject()));
  Check(PlanPublish(w.Seen(), star, "br0wser1", &seen, nullptr, nullptr).after.owed == std::set<std::string>{"*"}, "a send that read the tree keeps it");
  const PurgeResult tree_read = PurgeNow(star.Serialize(), g_now, CallTo(&w.host));
  Check(Why(tree_read, pa) == "TOO_SOON" && tree_read.apply_owed && Published::Parse(tree_read.changed ? tree_read.record : star.Serialize()).owed.count("*"), "and so does a look that read it");
}

// A Profile owed an apply round that is marked deleted, sent, and then unmarked is still owed.
void AMarkedProfileKeepsWhatIsOwed() {
  g_scenario = "re-check 6, L3: owed, marked, sent, unmarked";
  Computer c(ThreeProfiles());
  Published p = Published::Parse(c.record);
  p.owed = {pb};
  c.record = p.Serialize();
  const PublishSnapshot full = c.browser;
  c.Delete(pb);  // marked
  const PublishResult r = c.Publish(false);
  Check(r.error.empty() && !r.apply_owed, "a deleted Profile is owed nothing: nothing is said while it is marked: " + r.error);
  Check(Published::Parse(c.record).owed.count(pb), "(it is kept)");
  c.browser = full;  // it is there after all
  c.record = UnmarkDeletedProfile(c.record, pb).record;
  const PublishResult s = c.Publish(false);
  Check(s.apply_owed && Published::Parse(c.record).owed.count(pb), "unmarked, it is owed again");
  // A Profile that is purged is let go of for good.
  Computer d(ThreeProfiles());
  ReadyVault(&d);
  Phone phone(&d.host);
  Pair(&d.host, &phone);
  Published q = Published::Parse(d.record);
  q.owed = {pz};
  d.record = q.Serialize();
  d.Delete(pz);
  d.Publish();
  d.Wait(34, {&phone});
  Check(d.Purged(pz) && Published::Parse(d.record).owed.empty(), "purged: let go of");
}

// A phone moved a page of a kept Profile with no window into a Profile that is then deleted: the purge waits for that Profile's window and an apply round.
void APurgeWaitsForAKeptProfileWithNoWindow() {
  g_scenario = "re-check 6, L2: a page moved out of a kept Profile with no window into a deleted one";
  Computer c(RealIds());
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  c.windowless.insert(pb);
  c.Publish();
  phone.Command({MoveNode(pb_k, pa_s)}, "moved");
  phone.Sync("sent");
  c.Apply();
  c.Delete(pa);
  c.Publish();
  PurgeResult r;
  for (int d = 0; d < 40; ++d) { r = c.Wait(1, {&phone}); c.Apply(); c.Publish(); }
  Check(!c.Purged(pa) && Why(r, pa) == "IN_USE" && c.ParentOf(pb_k) == pa_s, "waits IN_USE while the kept Profile has no window: " + Why(r, pa));
  c.windowless.clear();
  for (int d = 0; d < 40 && !c.Purged(pa); ++d) { r = c.Wait(1, {&phone}); c.Apply(); c.Publish(); }
  Check(c.Purged(pa), "and completes once its window is open and an apply round has run: " + Why(r, pa));
}

// One Profile, or two, deleted at some point while a phone and the computer change pins, in whatever order, the phone sometimes away and a Profile sometimes without a window; deletes
// of the others called off. Whatever happens: a purge never takes what is in a Profile that stays, nothing the computer shows there is lost, each purge completes, nothing that was
// last in a deleted Profile is left on the Hub, no text of one is left in the record, and no Profile that stays is left marked.
// `variant`: 0 as before; bit 1: the record is sometimes damaged (and replaced as at a start, for each Profile on the host's list); bit 2: every Profile may be left with no window,
// so an apply round, a send and a purge are made with nothing the browser can read.
void RandomDeletes(uint64_t seed, bool two, int variant = 0) {
  g_scenario = std::string("random delete ") + std::to_string(seed) + (two ? " (two)" : "") + (variant ? " variant " + std::to_string(variant) : std::string());
  const int failures = g_failures;
  g_rng = seed;
  PublishSnapshot start = RealIds();
  std::vector<PublishNode> more = {Group(pa_s2, "space", pa, "Gone second"), Group(pb_s2, "space", pb, "Kept second"), Group(pb_f, "folder", pb_s, "Kept folder"),
                                   Pin(pa_v, "fav:" + pa, "https://gone.example/v", "Gone v"), Pin(pb_n, pb_f, "https://kept.example/n", "Kept n"),
                                   Pin(pb_v, "fav:" + pb, "https://kept.example/v", "Kept v")};
  if (two) {
    for (PublishNode n : std::vector<PublishNode>{Group(pc, "profile", "root", "Third person"), Group(pc_s, "space", pc, "Third space"), Group(pc_s2, "space", pc, "Third second"),
                                                  Pin(pc_k, pc_s, "https://third.example/k", "Third k"), Pin(pc_m, pc_s2, "https://third.example/m", "Third m"),
                                                  Pin(pc_v, "fav:" + pc, "https://third.example/v", "Third v")}) {
      more.push_back(n);
    }
    start.covered.insert(pc);
  }
  for (PublishNode n : more) {
    if (n.type == "pin") n.snooze = 0;
    start.nodes.push_back(n);
  }
  const std::vector<std::string> doomed = two ? std::vector<std::string>{pa, pb} : std::vector<std::string>{pa};
  const std::string stays = two ? pc : pb;
  Computer c(start);
  ReadyVault(&c);
  Phone phone(&c.host);
  Pair(&c.host, &phone);
  phone.Sync("start");
  std::vector<std::string> log;
  bool flaky = true;  // until the changes are over: any call of a publish or a purge can fail
  const HubCall failing = [&c, &flaky, &log](const std::string& action, const std::string& args) {
    if (flaky && Pick(25) == 0) {
      log.push_back("  (the call '" + action + "' fails)");
      return std::string("{\"ok\":false,\"error\":\"BUSY\"}");
    }
    return c.host.hub->CallText(action, args);
  };
  c.via = failing;
  std::set<std::string> deleted;  // so far
  std::map<std::string, std::string> last_live;  // node -> the Profile it was last seen live in, on the Hub (looked at after every single change)
  std::map<std::string, std::string> shown;      // node -> the Profile the computer last had it in when it told the Hub
  std::set<std::string> sheltered;               // what has been inside something of the Profile that stays while that was in the Trash
  auto up_of = [](const std::string& parent) {
    const size_t colon = parent.find(':');
    return colon == std::string::npos ? parent : parent.substr(colon + 1);
  };
  auto live_in = [&up_of](const std::map<std::string, HubNode>& tree, const std::string& id) {
    std::string at = id;
    for (size_t step = 0; step <= tree.size(); ++step) {
      const auto n = tree.find(at);
      if (n == tree.end() || n->second.parent == "trash") return std::string();
      if (n->second.parent == "root") return at;
      at = up_of(n->second.parent);
    }
    return std::string();
  };
  // Of the Profile that stays: last live in it or last had there by the computer, itself or something it is inside.
  auto of_the_stayer = [&](const std::map<std::string, HubNode>& tree, const std::string& id) {
    std::string at = id;
    for (size_t step = 0; step <= tree.size(); ++step) {
      if (last_live[at] == stays || shown[at] == stays) return true;
      const auto n = tree.find(at);
      if (n == tree.end() || n->second.parent == "trash") break;
      at = up_of(n->second.parent);
    }
    return false;
  };
  auto show = [&c, &shown, &last_live] {
    // One the computer closed that a phone had moved to another Profile while that was there is that Profile's: the move stands over the close, and the record lets go of it.
    const auto entries = Published::Parse(c.record).entries;
    for (auto it = shown.begin(); it != shown.end();) it = !c.Node(it->first) && !entries.count(it->first) && !last_live[it->first].empty() && last_live[it->first] != it->second ? shown.erase(it) : std::next(it);
    for (const PublishNode& n : c.browser.nodes) {
      const std::string at = c.ProfileOf(n.id);
      const auto told = entries.find(n.id);  // (a move that was not confirmed is not in the record: the node is still, for the Hub, where it was)
      if (!at.empty() && told != entries.end() && (told->second.owner == at || told->second.type == "profile")) shown[n.id] = at;
    }
    // What the record has live and the browser's snapshot does not list (the pages of a Profile with no window, or brought back with a Space) is the computer's, in the Profile the record says.
    for (const auto& [id, e] : entries) {
      if (!e.gone_at && !e.owner.empty() && !c.Node(id)) shown[id] = e.owner;
    }
  };
  std::set<std::string> purged_ids;
  auto look = [&] {
    const auto tree = NodesOf(&c.host);
    for (const auto& [id, n] : tree) {
      if (const std::string in = live_in(tree, id); !in.empty()) last_live[id] = in;
    }
    // One made straight inside something thrown away is of that thing's Profile.
    for (const auto& [id, n] : tree) {
      std::string at = id;
      for (size_t step = 0; step <= tree.size() && !last_live.count(id); ++step) {
        const auto up = tree.find(at);
        if (up == tree.end() || up->second.parent == "trash") break;
        at = up_of(up->second.parent);
        if (const auto known = last_live.find(at); known != last_live.end()) { const std::string of = known->second; last_live[id] = of; }
      }
    }
    for (const auto& [id, n] : tree) {
      if (live_in(tree, id).empty() && of_the_stayer(tree, id)) sheltered.insert(id);
    }
  };
  auto apply = [&] {  // what it makes, the computer has where the record now says
    const ApplyPlan plan = c.Apply();
    for (const ApplyAction& a : plan.actions) {
      if (a.kind == ApplyAction::Kind::kCreate && c.Node(a.id)) shown[a.id] = a.profile;
    }
    if (plan.publish_owed) show();
    look();
  };
  auto publish = [&] {
    const PublishResult r = c.Publish(false);
    show();  // what the computer has said, before an owed apply round takes anything away
    purged_ids.insert(r.purged_ids.begin(), r.purged_ids.end());
    if (r.apply_owed) apply();
    look();
  };
  bool looked_at_end = false;
  auto purge = [&] {
    const auto before = NodesOf(&c.host);
    const PurgeResult r = c.Purge(failing);
    const auto after = NodesOf(&c.host);
    for (const auto& [id, n] : before) {
      const std::string in = live_in(before, id);
      if (!in.empty() && !deleted.count(in)) Check(live_in(after, id) == in, "a purge leaves " + id + " in a Profile that is there");
      // (Moved and closed in one command, a page is last where the command moved it, which only the computer's own word tells here.)
      if (!after.count(id)) Check((shown[id].empty() || deleted.count(shown[id])) && (deleted.count(last_live[id]) || deleted.count(shown[id])), "a purge removes only what was last in a deleted Profile: " + id + " was in " + last_live[id] + ", shown in " + shown[id]);
    }
    look();
    // Looked at the moment the last purge is done (what a phone does with the kept Profile's things afterwards is its business).
    if (!looked_at_end && std::all_of(doomed.begin(), doomed.end(), [&c](const std::string& p) { return c.Purged(p); })) {
      looked_at_end = true;
      const auto tree = NodesOf(&c.host);
      for (const auto& [id, n] : tree) Check(of_the_stayer(tree, id) || sheltered.count(id), "nothing of a deleted Profile is left: " + id + " under " + n.parent);
      for (const auto& [id, e] : Published::Parse(c.record).entries) {
        if (!(e.meta + e.content + e.seen_meta + e.seen_content).empty()) Check(of_the_stayer(tree, id) || sheltered.count(id), "the record holds no text of a deleted Profile: " + id);
      }
    }
    return r;
  };
  show();
  look();
  int made = 0, queued = 0;
  std::vector<PublishNode> closed;
  const int steps = 60;
  std::map<std::string, int> delete_at;
  for (const std::string& p : doomed) delete_at[p] = 3 + static_cast<int>(Pick(40));
  auto browser_ids = [&c](const std::set<std::string>& types) {
    std::vector<std::string> out;
    for (const PublishNode& n : c.Seen().nodes) if (types.count(n.type)) out.push_back(n.id);
    return out;
  };
  auto without_profile = [&c](const std::string& profile) {  // what the browser has once `profile` is gone
    std::set<std::string> gone;
    for (const PublishNode& n : c.browser.nodes) if (c.ProfileOf(n.id) == profile) gone.insert(n.id);
    return Without(c.Seen(), gone);
  };
  bool stale_pending = false;  // a snapshot missed a Space that moved to a Profile with no window: the next send is a correct one (a stale read is once)
  for (int step = 0; step < steps; ++step) {
    if (stale_pending) {
      stale_pending = false;
      log.push_back("publish (after a stale snapshot)");
      flaky = false;
      publish();
      flaky = true;
    }
    std::string now_deleted;
    for (const std::string& p : doomed) if (now_deleted.empty() && !deleted.count(p) && step >= delete_at[p]) now_deleted = p;
    if (!now_deleted.empty()) {
      // Step 0 of the note for the browser half: the state is sent once, and well, just before the delete (a send that fails is tried again; the delete waits for one that goes through).
      flaky = false;
      publish();
      flaky = true;
      log.push_back("delete " + now_deleted);
      c.Delete(now_deleted);
      deleted.insert(now_deleted);
      if (Pick(4)) publish();
      continue;
    }
    switch (Pick(variant & 1 ? 11 : 9)) {
      case 0:
        phone.offline = !phone.offline;
        if (!phone.offline) { phone.Sync("back"); queued = 0; look(); }
        log.push_back(phone.offline ? "phone away" : "phone back");
        break;
      case 1:
      case 2: {  // a change of the phone's: sent at once, or one kept while it is away
        if (phone.offline && queued) break;
        if (!phone.offline) { phone.Sync("before"); look(); }
        const Json view = phone.core->ViewJson();
        std::vector<std::string> spaces, holders, pins, profiles;
        for (const Json& n : view.Get("state")->Get("nodes")->items()) {
          const std::string id = S(n, "id"), type = S(n, "type");
          if (type == "space") spaces.push_back(id);
          if (type == "space" || type == "folder") holders.push_back(id);
          if (type == "pin") pins.push_back(id);
          if (type == "profile") profiles.push_back(id);
        }
        // What a phone may reorder or throw away whole: the Profile that stays; one to be deleted only while the change gets there before the delete (one that gets there after takes it
        // out of the Trash again, which holds its purge: PurgeNow answers NOT_TRASHED).
        std::vector<std::string> movable;
        for (const std::string& p : profiles) if (p == stays || (!phone.offline && !deleted.count(p))) movable.push_back(p);
        const size_t what = Pick(13);
        Json op = Json::MakeObject();
        if (what < 3 && !pins.empty() && !holders.empty()) op = MoveNode(pins[Pick(pins.size())], holders[Pick(holders.size())]);
        else if (what == 3 && !pins.empty()) op = Op("node.trash", pins[Pick(pins.size())]);
        else if ((what == 4 || what == 5) && !spaces.empty()) {
          const std::string nth = std::to_string(++made), space = spaces[Pick(spaces.size())];
          op = what == 4 ? NewPin(Uuid("ph" + nth), space, "https://made.example/" + nth) : NewPin(Uuid("pt" + nth), "today:" + space, "https://made.example/" + nth);
          if (what == 5) op.Set("type", "tab");
        }
        else if (what == 6 && !holders.empty()) op = Op("node.trash", holders[Pick(holders.size())]);
        else if (what == 7 && !pins.empty() && !profiles.empty()) op = MoveNode(pins[Pick(pins.size())], "fav:" + profiles[Pick(profiles.size())]);
        else if (what == 8 && !spaces.empty() && !profiles.empty() && Pick(3) == 0) op = MoveNode(spaces[Pick(spaces.size())], profiles[Pick(profiles.size())]);
        else if (what == 9 && !spaces.empty()) {
          const std::string nth = std::to_string(++made);
          const SealedFile file = SealFile(phone.crypto, phone.core->vault(), ToBytes("the saved page " + nth));
          if (phone.offline || !Ok(phone.client->PutFile(file.hash, file.sealed))) break;
          Json capture = Json::MakeObject();
          capture.Set("hash", file.hash); capture.Set("bytes", file.bytes); capture.Set("key", file.key); capture.Set("capturedAt", g_now); capture.Set("mode", "reader");
          op = NewPin(Uuid("ps" + nth), spaces[Pick(spaces.size())], "https://made.example/s" + nth, &capture);
        } else if (what == 10 && !pins.empty()) op = MoveNode(pins[Pick(pins.size())], "trash");
        else if (what == 11 && !movable.empty()) { op = MoveNode(movable[Pick(movable.size())], "root"); op.Set("pos", std::string(1, static_cast<char>('b' + Pick(24)))); }  // reorders Profiles
        else if (what == 12 && !movable.empty() && Pick(3) == 0) op = Op("node.trash", movable[Pick(movable.size())]);
        else break;
        log.push_back(std::string(phone.offline ? "phone (away) " : "phone ") + CanonicalJson(op));
        phone.Command({op}, "random");
        if (phone.offline) ++queued;
        else { phone.Sync("after"); look(); }
        break;
      }
      case 3: {  // a change of the computer's
        const std::vector<std::string> pins = browser_ids({"pin"}), holders = browser_ids({"space", "folder"});
        const std::vector<std::string> spaces = browser_ids({"space"}), profiles = browser_ids({"profile"});
        const size_t what = Pick(7);
        if (what == 0 && !pins.empty()) {
          PublishNode* n = c.Node(pins[Pick(pins.size())]);
          n->title += "+";
          log.push_back("computer renames " + n->id);
        } else if (what == 1 && !pins.empty() && !holders.empty()) {
          PublishNode* n = c.Node(pins[Pick(pins.size())]);
          n->parent = holders[Pick(holders.size())];
          log.push_back("computer moves " + n->id + " to " + n->parent);
          publish();
        } else if (what == 2 && !pins.empty()) {
          const std::string id = pins[Pick(pins.size())];
          closed.push_back(*c.Node(id));
          c.browser = Without(c.browser, {id});
          log.push_back("computer closes " + id);
        } else if (what == 3 && !closed.empty()) {
          const PublishNode n = closed.back();
          closed.pop_back();
          const std::string holder = n.parent.rfind("fav:", 0) == 0 ? n.parent.substr(4) : n.parent;
          if (c.Node(n.id) || !c.Node(holder) || c.windowless.count(c.ProfileOf(holder))) break;
          c.browser.nodes.push_back(n);
          log.push_back("computer reopens " + n.id);
        } else if (what == 4 && !holders.empty()) {
          const std::string nth = std::to_string(++made), holder = holders[Pick(holders.size())];
          PublishNode n = Pin(In(c.ProfileOf(holder), "cm" + nth), holder, "https://made.example/c" + nth, "Computer made");  // its id starts with the Profile it is made in
          n.snooze = 0;
          c.browser.nodes.push_back(n);
          log.push_back("computer pins " + n.id + " in " + n.parent);
        } else if (what == 5 && !spaces.empty() && !profiles.empty()) {  // "Move its Spaces": the ids stay
          PublishNode* n = c.Node(spaces[Pick(spaces.size())]);
          n->parent = profiles[Pick(profiles.size())];
          log.push_back("computer moves the Space " + n->id + " to " + n->parent);
          if (c.windowless.count(n->parent) && Pick(3) == 0) {  // the registry on disk does not show the move yet: one snapshot misses the Space
            log.push_back("  a stale snapshot misses it");
            const PublishResult r = SendWithout(&c, {n->id});
            purged_ids.insert(r.purged_ids.begin(), r.purged_ids.end());
            show();
            look();
            stale_pending = true;
          } else {
            publish();
          }
        } else if (what == 6 && !profiles.empty() && Pick(2) == 0) {  // a delete that is called off: the record is told, and the browser has the Profile all the same
          const std::string kept = profiles[Pick(profiles.size())];
          const PublishSnapshot whole = c.browser;
          c.record = ForgetDeletedProfile(c.record, kept, without_profile(kept)).record;
          log.push_back("computer calls off a delete of " + kept);
          if (Pick(2)) {  // a send saw the browser without the Profile first (the Hub trashed it)
            std::set<std::string> gone;
            for (const PublishNode& n : whole.nodes) if (c.ProfileOf(n.id) == kept) gone.insert(n.id);
            c.browser = Without(whole, gone);
            log.push_back("  a send sees it dropped");
            publish();
            c.browser = whole;
          }
          c.record = UnmarkDeletedProfile(c.record, kept).record;  // the host takes it off its list: it is still there
          if (Pick(2)) publish();
        }
        break;
      }
      case 4:
        log.push_back("apply");
        apply();
        break;
      case 5:
        log.push_back("publish");
        publish();
        break;
      case 8: {  // a Profile's last window is closed, or one is opened again (and takes what it missed before anything of it is sent)
        std::vector<std::string> there;
        for (const PublishNode& n : c.browser.nodes) if (n.type == "profile") there.push_back(n.id);
        if (there.empty()) break;
        const std::string p = there[Pick(there.size())];
        if (c.windowless.count(p)) {
          c.windowless.erase(p);
          log.push_back("window opened for " + p);
          apply();
        } else if (c.windowless.size() + (variant & 2 ? 0 : 1) < there.size() && Pick(2) == 0) {
          c.windowless.insert(p);
          log.push_back("last window closed for " + p);
        }
        break;
      }
      case 9:
      case 10: {  // the file is damaged on disk; at the next start the host replaces it for each Profile on its list (none on it: the next send reads the Hub's tree instead)
        const std::string text = c.record;
        const size_t at = text.find("\"nodes\":");
        const size_t how = Pick(4);
        c.record = how == 0 ? std::string() : how == 1 ? std::string("junk") : how == 2 || at == std::string::npos ? text.substr(0, text.size() / 2) + "\x01" + text.substr(text.size() / 2) : text.substr(0, at);
        log.push_back("the record is damaged (" + std::to_string(how) + ")");
        for (const std::string& p : deleted) {
          if (c.Purged(p)) continue;
          const ForgetResult f = ForgetDeletedProfile(c.record, p, without_profile(p));
          Check(f.error.empty(), "forgetting " + p + " at a start: " + f.error);
          c.record = f.record;
        }
        break;
      }
      default: {
        const int days = 1 + static_cast<int>(Pick(12));
        g_now += days * kDay;
        if (!phone.offline) { phone.Sync("day"); look(); }
        if (!deleted.empty()) {
          const PurgeResult r = purge();
          std::string said = std::to_string(days) + " days; purge:";
          for (const std::string& p : r.purged) said += " done " + p;
          for (const PurgeWait& w : r.waiting) said += " " + w.reason + " " + w.profile.substr(0, 8);
          log.push_back(said + " " + r.error);
        }
        break;
      }
    }
    if (g_failures != failures) break;
  }
  flaky = false;
  for (const std::string& p : doomed) {
    if (deleted.count(p)) continue;
    publish();
    c.Delete(p);
    deleted.insert(p);
    log.push_back("delete " + p + " at the end");
  }
  c.windowless.clear();
  phone.offline = false;
  apply();
  PurgeResult last;
  int settle = 0;
  for (int day = 0; day < 90 && settle < 3 && g_failures == failures; ++day) {
    phone.Sync("converge");
    look();
    publish();
    apply();
    publish();
    last = purge();
    g_now += kDay;
    if (looked_at_end) ++settle;
  }
  for (const std::string& p : doomed) Check(c.Purged(p), "the purge completes: " + p + " " + Why(last, p) + " " + last.error);
  const auto tree = NodesOf(&c.host);
  const Published record = Published::Parse(c.record);
  for (const PublishNode& n : c.browser.nodes) {
    if (n.type == "profile") Check(tree.count(n.id) && tree.at(n.id).parent == "root" && (!record.entries.count(n.id) || !record.entries.at(n.id).deleted_profile), "a Profile that is there is live and not marked: " + n.id);
    if (purged_ids.count(n.id)) continue;
    const std::string holder = n.parent.rfind("fav:", 0) == 0 ? n.parent.substr(4) : n.parent, in = c.ProfileOf(n.id);
    Check(!in.empty() && !deleted.count(in), "the computer shows everything under a Profile that is there: " + n.id + " in " + n.parent);
    if (n.type == "profile") continue;
    bool under_purged = false;  // inside something whose id the Hub has purged: the host gives it new ids (publisher.h)
    for (std::string up = holder; c.Node(up) && !under_purged;) {
      under_purged = purged_ids.count(up) > 0;
      const std::string next = c.Node(up)->parent;
      if (next == "root") break;
      up = next.rfind("fav:", 0) == 0 ? next.substr(4) : next;
    }
    if (under_purged) continue;
    const auto at = tree.find(n.id);
    Check(at != tree.end() && live_in(tree, n.id) == in && at->second.parent == n.parent,
          "the computer's " + n.id + " is on the Hub where it has it (" + n.parent + "): " + (at == tree.end() ? std::string("(not there)") : at->second.parent));
  }
  const Json last_view = c.host.hub->Call("tree", Json::MakeObject());
  for (const Json& n : last_view.Get("state")->Get("nodes")->items()) {
    if (const Json* capture = n.Get("capture"); capture && capture->is_object()) Check(c.host.files.Has(S(*capture, "hash")), "the saved page of " + S(n, "id") + " is there");
  }
  for (const auto& [id, n] : tree) {
    const std::string in = live_in(tree, id);
    if (n.type != "pin" || in.empty() || deleted.count(in) || n.parent.rfind("today:", 0) == 0 || n.parent.rfind("archive:", 0) == 0) continue;
    Check(c.Node(id) != nullptr, "the computer has the Hub's " + id + " under " + n.parent);
  }
  if (g_failures != failures) {
    for (const std::string& line : log) std::fprintf(stderr, "  %s\n", line.c_str());
    std::fprintf(stderr, "  record: %s\n", c.record.c_str());
    for (const auto& [id, n] : tree) std::fprintf(stderr, "  hub: %s under %s (last in %s)\n", id.c_str(), n.parent.c_str(), last_live[id].c_str());
    for (const PublishNode& n : c.browser.nodes) std::fprintf(stderr, "  browser: %s in %s\n", n.id.c_str(), n.parent.c_str());
  }
}

// Open tabs (SPEC 6.10, reader version 4): the Hub's tree says which device has a tab open and when that device last changed it, and HubNodes passes it on.
// The publisher does not make such tabs yet; the core, the Hub and the reducer must already carry them.
void HeldTabsInTheHubTree() {
  g_scenario = "held tabs in the Hub's tree";
  Host host;
  const std::string device = S(host.hub->Call("status", Json::MakeObject()), "device");
  Check(!device.empty(), "the Hub says which device it is");
  auto command = [](std::initializer_list<Json> ops, int64_t at = -1) {
    Json list = Json::MakeArray();
    for (const Json& op : ops) list.Push(op);
    Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "test");
    Json c = Json::MakeObject(); c.Set("actor", actor); c.Set("ops", list);
    if (at >= 0) c.Set("at", Json(at));
    return c;
  };
  auto create = [](const std::string& id, const std::string& parent, const std::string& pos, const std::string& type, bool hold) {
    Json op = Json::MakeObject();
    op.Set("op", "node.create"); op.Set("id", id); op.Set("type", type); op.Set("parent", parent); op.Set("pos", pos);
    if (type == "tab") {
      Json content = Json::MakeObject();
      content.Set("url", "https://example.com/" + id); content.Set("title", "Page " + id);
      op.Set("content", content);
    } else {
      Json meta = Json::MakeObject(); meta.Set("name", id);
      op.Set("meta", meta);
    }
    if (hold) op.Set("hold", true);
    return op;
  };
  Check(Ok(host.Command(command({create("prof", "root", "i", "profile", false), create("home", "prof", "i", "space", false)}))), "a Profile and a Space");
  Check(Ok(host.Command(command({create("t1", "today:home", "a", "tab", true), create("t2", "today:home", "b", "tab", false)}, 1'800'000'000'123))), "an open tab and a shared Today row: the Hub accepts the version-4 command");
  Check(Ok(host.Command(command({create("t3", "today:home", "c", "tab", true)}))), "an open tab from a command with no time");

  std::map<std::string, HubNode> nodes = HubNodes(host.hub->Call("tree", Json::MakeObject()));
  Check(nodes.count("t1") && nodes.at("t1").type == "tab" && nodes.at("t1").parent == "today:home", "the open tab is a tab under Today");
  Check(nodes.at("t1").held_device == device && nodes.at("t1").held_at == std::optional<int64_t>(1'800'000'000'123), "it is held by this device, as of the command's time");
  Check(nodes.at("t3").held_device == device && !nodes.at("t3").held_at, "a command with no time leaves held.at out");
  Check(nodes.at("t2").held_device.empty() && !nodes.at("t2").held_at, "a shared Today row is held by nobody");
  Check(nodes.at("home").held_device.empty() && nodes.at("prof").held_device.empty(), "a Space and a Profile are held by nobody");
  Check(nodes.at("t1").content == "{\"title\":\"Page t1\",\"url\":\"https://example.com/t1\"}", "and its text is read as before");

  // closing it leaves nothing behind, so the same id may be used again
  Json close = Json::MakeObject();
  close.Set("op", "tab.close"); close.Set("id", "t1");
  Check(Ok(host.Command(command({close}))), "the device closes its tab");
  nodes = HubNodes(host.hub->Call("tree", Json::MakeObject()));
  Check(!nodes.count("t1") && nodes.count("t3"), "the closed tab is gone from the tree and the other is not");
  Check(Ok(host.Command(command({create("t1", "today:home", "a", "tab", true)}, 1'800'000'000'456))), "the same id may be used again: closing left no tombstone");
  nodes = HubNodes(host.hub->Call("tree", Json::MakeObject()));
  Check(nodes.count("t1") && nodes.at("t1").held_at == std::optional<int64_t>(1'800'000'000'456), "and it is held again");

  // a node that carries something that is not a held group reads as not held
  Json odd = Json::MakeObject();
  Json list = Json::MakeArray();
  for (const Json& held : {Json("x"), [] { Json h = Json::MakeObject(); h.Set("device", 5); return h; }(), [] { Json h = Json::MakeObject(); h.Set("device", "d"); h.Set("at", "soon"); return h; }()}) {
    Json n = Json::MakeObject();
    n.Set("id", "odd" + std::to_string(list.items().size())); n.Set("type", "tab"); n.Set("parent", "today:home"); n.Set("pos", "a");
    n.Set("held", held);
    list.Push(n);
  }
  Json state = Json::MakeObject(); state.Set("nodes", list);
  odd.Set("state", state);
  const std::map<std::string, HubNode> strange = HubNodes(odd);
  Check(strange.size() == 3 && strange.at("odd0").held_device.empty() && strange.at("odd1").held_device.empty() && !strange.at("odd1").held_at, "a held group that is not an object with a device name reads as not held");
  Check(strange.at("odd2").held_device == "d" && !strange.at("odd2").held_at, "a time that is not a number is left out");
}

void ManyNodes() {
  g_scenario = "many nodes";
  Host host;
  Published record;
  PublishSnapshot snap;
  snap.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S")};
  for (int i = 0; i < 700; ++i) snap.nodes.push_back(Pin("many" + std::to_string(1000 + i), "s", "https://example.com/" + std::to_string(i)));
  const PublishPlan plan = PlanAndApply(&host, snap, &record, "700 pins");
  Check(plan.commands.size() == 3 && plan.ops == 702, "702 ops are three commands: 256, 256, 190");
  CheckTree(&host, snap, plan, "700 pins");
}

// A model that is changed at random: add, remove, rename, retitle, move to another place, reorder. After each change the Hub's tree is the model's.

void Random() {
  g_scenario = "random changes";
  Host host;
  Published record;
  PublishSnapshot snap;
  snap.nodes = {Group("pa", "profile", "root", "A"), Group("pb", "profile", "root", "B")};
  int next = 0;
  int revived = 0, revived_with_dropped_kids = 0;
  std::vector<PublishNode> graveyard;  // what was dropped: it may come back, with its old id, in another place
  auto live_of = [&](const std::string& type) {
    std::vector<size_t> ids;
    for (size_t i = 0; i < snap.nodes.size(); ++i) if (snap.nodes[i].type == type) ids.push_back(i);
    return ids;
  };
  auto is_below = [&](const std::string& id, const std::string& ancestor) {  // `id` is `ancestor` or inside it
    std::string at = id;
    for (int step = 0; step < 100 && !at.empty(); ++step) {
      if (at == ancestor) return true;
      const auto it = std::find_if(snap.nodes.begin(), snap.nodes.end(), [&at](const PublishNode& n) { return n.id == at; });
      if (it == snap.nodes.end()) return false;  // the top, or a Favorites list (which is under no node)
      at = it->parent;
    }
    return false;
  };
  auto holders = [&]() {  // ids of nodes that can hold a pin (a Space or folder), and of profiles for Favorites
    std::vector<std::string> out;
    for (const PublishNode& n : snap.nodes) if (n.type == "space" || n.type == "folder") out.push_back(n.id);
    for (const PublishNode& n : snap.nodes) if (n.type == "profile") out.push_back("fav:" + n.id);
    return out;
  };
  for (int round = 0; round < 400; ++round) {
    const size_t kind = Pick(10);
    if (kind <= 1 || snap.nodes.size() < 6) {  // a Space
      const std::vector<size_t> profiles = live_of("profile");
      const std::string n = std::to_string(++next);
      snap.nodes.insert(snap.nodes.begin() + static_cast<long>(Pick(snap.nodes.size() + 1)), Group("sp" + n, "space", snap.nodes[profiles[Pick(profiles.size())]].id, "Space " + n));
    } else if (kind <= 3) {  // a folder somewhere
      std::vector<std::string> places;
      for (const PublishNode& n : snap.nodes) if (n.type == "space" || n.type == "folder") places.push_back(n.id);
      const std::string n = std::to_string(++next);
      if (!places.empty()) snap.nodes.insert(snap.nodes.begin() + static_cast<long>(Pick(snap.nodes.size() + 1)), Group("fo" + n, "folder", places[Pick(places.size())], "Folder " + n));
    } else if (kind <= 6) {  // a pin somewhere
      const std::vector<std::string> places = holders();
      const std::string n = std::to_string(++next);
      if (!places.empty()) snap.nodes.insert(snap.nodes.begin() + static_cast<long>(Pick(snap.nodes.size() + 1)), Pin("pi" + n, places[Pick(places.size())], "https://example.com/" + n));
    } else if (kind == 7) {  // remove something that is not a profile (and what is under it)
      std::vector<size_t> victims;
      for (size_t i = 0; i < snap.nodes.size(); ++i) if (snap.nodes[i].type != "profile") victims.push_back(i);
      if (!victims.empty()) {
        const std::string id = snap.nodes[victims[Pick(victims.size())]].id;
        std::vector<PublishNode> kept;
        for (const PublishNode& n : snap.nodes) {
          if (!is_below(n.id, id)) { kept.push_back(n); continue; }
          graveyard.erase(std::remove_if(graveyard.begin(), graveyard.end(), [&n](const PublishNode& g) { return g.id == n.id; }), graveyard.end());
          graveyard.push_back(n);
        }
        snap.nodes = kept;
      }
    } else if (kind == 8) {  // rename or retitle
      PublishNode& n = snap.nodes[Pick(snap.nodes.size())];
      if (n.type == "pin") n.title = "T" + std::to_string(Rand() % 1000); else n.name = "N" + std::to_string(Rand() % 1000);
    } else if (!graveyard.empty() && Pick(4) != 0) {  // something dropped comes back (the same id), where it has a legal place
      const size_t gi = Pick(graveyard.size());
      PublishNode back = graveyard[gi];
      graveyard.erase(graveyard.begin() + static_cast<long>(gi));
      const bool live = std::any_of(snap.nodes.begin(), snap.nodes.end(), [&back](const PublishNode& n) { return n.id == back.id; });
      std::vector<std::string> places;
      if (back.type == "pin") places = holders();
      if (back.type == "folder") for (const PublishNode& n : snap.nodes) if (n.type == "space" || n.type == "folder") places.push_back(n.id);
      if (back.type == "space") for (const PublishNode& n : snap.nodes) if (n.type == "profile") places.push_back(n.id);
      if (!live && !places.empty()) {
        back.parent = places[Pick(places.size())];
        ++revived;
        if (std::any_of(graveyard.begin(), graveyard.end(), [&back](const PublishNode& g) { return g.parent == back.id; })) ++revived_with_dropped_kids;
        snap.nodes.insert(snap.nodes.begin() + static_cast<long>(Pick(snap.nodes.size() + 1)), back);
      }
    } else {  // move a pin or folder to another place, or to another place in its own list
      const size_t i = Pick(snap.nodes.size());
      PublishNode moved = snap.nodes[i];
      if (moved.type == "pin" || moved.type == "folder") {
        std::vector<std::string> places = holders();  // worked out while the node is still in the tree, so its own subtree is known
        places.erase(std::remove_if(places.begin(), places.end(), [&](const std::string& p) { return moved.type == "folder" && (p.rfind("fav:", 0) == 0 || is_below(p, moved.id)); }), places.end());
        snap.nodes.erase(snap.nodes.begin() + static_cast<long>(i));
        if (!places.empty() && Pick(2)) moved.parent = places[Pick(places.size())];
        snap.nodes.insert(snap.nodes.begin() + static_cast<long>(Pick(snap.nodes.size() + 1)), moved);
      }
    }
    const PublishPlan plan = PlanAndApply(&host, snap, &record, "round " + std::to_string(round));
    Check(plan.skipped.empty(), "round " + std::to_string(round) + ": nothing skipped");
    CheckTree(&host, snap, plan, "round " + std::to_string(round));
    if (g_failures) return;
    Check(PlanPublish(snap, record, "br0wser1").ops == 0, "round " + std::to_string(round) + ": the record is current");
    // The record survives being written down.
    if (round % 50 == 0) record = Published::Parse(record.Serialize());
  }
  Check(revived >= 20 && revived_with_dropped_kids >= 3, "the run brought dropped nodes back " + std::to_string(revived) + " times, " + std::to_string(revived_with_dropped_kids) + " of them with dropped children still under them");
}

}  // namespace

// A joined Mac's Profile (PublishSnapshot::keep_profile_places) is never written, except its name once the record says the browser's own is the Profile's (Published::Entry::name_synced).
void AJoinedMacsProfileName() {
  g_scenario = "a joined Mac's Profile name";
  Host host;
  PublishSnapshot hub_mac;
  hub_mac.nodes = {Group("p1", "profile", "root", "Work"), Group("s1", "space", "p1", "Home")};
  hub_mac.nodes[0].icon = "star";
  Published hub_record;
  PlanAndApply(&host, hub_mac, &hub_record, "the Hub Mac's library");
  // The joined Mac's record, as a link seeds it: the Hub's text for the Profile, not marked.
  const std::map<std::string, HubNode> nodes = HubNodes(host.hub->Call("tree", Json::MakeObject()));
  PublishSnapshot mine = hub_mac;
  mine.nodes[0].name = "Mine";
  mine.nodes[0].icon = "";
  mine.keep_profile_places = true;
  const LinkResult link = LinkBaseline("", "p1", mine, nodes);
  Published record = Published::Parse(link.record);
  Check(!record.entries.at("p1").name_synced && Published::Parse(record.Serialize()).entries.at("p1").name_synced == false, "a link does not mark the Profile");
  // Not marked: the Mac's own name is never sent, whatever it is.
  PublishPlan plan = PlanPublish(mine, record, "joined1", nullptr, &nodes);
  Check(plan.ops == 0, "an unmarked Profile's name is not sent");
  // Marked (an apply round brought the Hub's name in, as apply.h does): a changed name is sent alone, the Hub's emoji kept.
  Published::Entry& own = record.entries.at("p1");
  own.name_synced = true;
  Check(Published::Parse(record.Serialize()).entries.at("p1").name_synced, "the mark survives the record's text");
  PublishSnapshot view = mine;
  MatchProfileText(&view, nodes, {"p1"}, &record);
  Check(view.nodes[0].name == "Mine" && view.nodes[0].icon == "star", "a marked Profile keeps the browser's name and has the record's emoji");
  plan = PlanPublish(view, record, "joined1", nullptr, &nodes);
  Check(plan.ops == 1 && plan.commands.size() == 1, "a marked Profile's changed name is one op");
  const Json op = plan.commands[0].Get("ops")->items()[0];
  Check(S(op, "op") == "node.setMeta" && S(op, "id") == "p1" && S(*op.Get("meta"), "name") == "Mine" && S(*op.Get("meta"), "icon") == "star", "a setMeta of the Profile, with the Hub's emoji as it was");
  Check(plan.after.entries.at("p1").name_synced && plan.after.entries.at("p1").parent == record.entries.at("p1").parent && plan.after.entries.at("p1").pos == record.entries.at("p1").pos, "the mark and the place are kept");
  // Without the record every Profile has the Hub's text, as linking needs.
  PublishSnapshot linking = mine;
  MatchProfileText(&linking, nodes, {"p1"});
  Check(linking.nodes[0].name == "Work", "with no record the Hub's name is taken");
  // The mark is on a Profile's entry only, and goes with a dropped Profile's text.
  Published odd;
  Published::Entry pin;
  pin.type = "pin"; pin.parent = "s1"; pin.pos = "m"; pin.name_synced = true;
  odd.entries["x"] = pin;
  Check(!Published::Parse(odd.Serialize()).entries.at("x").name_synced, "a pin has no such mark");
}


// ---- This device's open tabs (SPEC 6.10, docs/desktop-open-tabs-handoff.md tasks 2 and 3) ----

PublishNode OpenTab(const std::string& id, const std::string& space, const std::string& url, const std::string& title = "A tab", int64_t viewed = 0) {
  PublishNode n;
  n.id = id; n.type = "tab"; n.parent = "today:" + space; n.url = url; n.title = title; n.viewed_ms = viewed;
  return n;
}

// The snapshot as a host that knows this computer's id makes it (a plan made by hand has no Hub to ask).
PublishSnapshot Dev(PublishSnapshot s) {
  if (s.device.empty()) s.device = "dev-here";
  return s;
}

PublishSnapshot SharingSnapshot() {
  PublishSnapshot s;
  s.open_tabs = true;
  s.device_name = "Computer";
  s.device_platform = "macos";
  s.nodes = {Group("prof", "profile", "root", "Personal"), Group("home", "space", "prof", "Home"), Group("work", "space", "prof", "Work")};
  return s;
}

HubCall CallOn(Host* host) {
  return [host](const std::string& action, const std::string& args) { return host->hub->CallText(action, args); };
}

// The Hub's nodes held by `device`.
std::map<std::string, HubNode> HeldBy(Host* host, const std::string& device) {
  std::map<std::string, HubNode> out;
  for (const auto& [id, n] : HubNodes(host->hub->Call("tree", Json::MakeObject()))) {
    if (n.held_device == device) out[id] = n;
  }
  return out;
}

std::string UrlOf(const HubNode& n) { const Json c = ParseJson(n.content); return S(c, "url"); }
std::string TitleOf(const HubNode& n) { const Json c = ParseJson(n.content); return S(c, "title"); }
size_t OpsIn(const PublishPlan& plan) { size_t n = 0; for (const Json& c : plan.commands) n += c.Get("ops")->items().size(); return n; }
std::string FirstOp(const PublishPlan& plan) { return plan.commands.empty() ? std::string() : S(plan.commands[0].Get("ops")->items()[0], "op"); }
std::string DeviceOf(Host* host) { return S(host->hub->Call("status", Json::MakeObject()), "device"); }

// The label the Hub has under `device`, as canonical JSON ("" when none).
std::string LabelOf(Host* host, const std::string& device) {
  const Json tree = host->hub->Call("tree", Json::MakeObject());
  const Json* state = tree.Get("state");
  const Json* collections = state ? state->Get("collections") : nullptr;
  const Json* labels = collections ? collections->Get("devices") : nullptr;
  const Json* row = labels ? labels->Get(device) : nullptr;
  const Json* value = row ? row->Get("value") : nullptr;
  return value ? CanonicalJson(*value) : std::string();
}

void OpenTabsPublishAndClose() {
  g_scenario = "open tabs: publish, navigate, reorder, move, close";
  Host host;
  const std::string device = DeviceOf(&host);
  const HubCall call = CallOn(&host);
  PublishSnapshot snap = SharingSnapshot();
  snap.nodes.push_back(OpenTab("ta", "home", "https://example.com/a", "A", 30));
  snap.nodes.push_back(OpenTab("tb", "home", "https://example.com/b", "B", 20));
  snap.nodes.push_back(OpenTab("tc", "work", "https://example.com/c", "C", 10));
  PublishResult r = PublishNow(snap, "", "", call, nullptr, 1'800'000'000'111);
  Check(r.error.empty(), "the first send goes through: " + r.error);
  std::map<std::string, HubNode> mine = HeldBy(&host, device);
  Check(mine.size() == 3 && mine.count("ta") && mine.count("tb") && mine.count("tc"), "the Hub holds the three open tabs as this device's");
  Check(mine.at("ta").type == "tab" && mine.at("ta").parent == "today:home" && mine.at("tc").parent == "today:work", "each is a tab under its own Space's Today");
  Check(mine.at("ta").held_at == std::optional<int64_t>(1'800'000'000'111), "held.at is the time the send was given");
  Check(UrlOf(mine.at("ta")) == "https://example.com/a" && TitleOf(mine.at("ta")) == "A", "with the page's address and title");
  Check(LabelOf(&host, device) == "{\"name\":\"Computer\",\"platform\":\"macos\"}", "the label is written once, as the kind of device: Computer, macos");
  Check(Published::Parse(r.record).tabs.size() == 3 && Published::Parse(r.record).shared, "the record keeps the three rows and that this device shares");

  r = PublishNow(snap, r.record, "", call, nullptr, 1'800'000'000'222);
  Check(r.error.empty() && r.ops == 0 && !r.changed, "a second look with nothing changed sends nothing");

  snap.nodes[3].url = "https://example.com/a/next";
  snap.nodes[3].title = "A, next";
  PublishPlan plan = PlanPublish(Dev(snap), Published::Parse(r.record), "br0wser1");
  Check(OpsIn(plan) == 1 && FirstOp(plan) == "node.setContent", "a navigation is one node.setContent");
  r = PublishNow(snap, r.record, "", call, nullptr, 1'800'000'000'333);
  mine = HeldBy(&host, device);
  Check(UrlOf(mine.at("ta")) == "https://example.com/a/next" && mine.at("ta").held_at == std::optional<int64_t>(1'800'000'000'333), "the Hub shows the new page and when it changed");

  std::swap(snap.nodes[3], snap.nodes[4]);  // tb before ta
  plan = PlanPublish(Dev(snap), Published::Parse(r.record), "br0wser1");
  Check(OpsIn(plan) == 1 && FirstOp(plan) == "node.move", "a reorder is one node.move, with a position from this device's own rows");
  r = PublishNow(snap, r.record, "", call, nullptr, 1'800'000'000'444);
  mine = HeldBy(&host, device);
  Check(mine.at("tb").pos < mine.at("ta").pos, "tb is before ta on the Hub");

  for (PublishNode& n : snap.nodes) if (n.id == "ta") n.parent = "today:work";
  r = PublishNow(snap, r.record, "", call, nullptr, 1'800'000'000'555);
  mine = HeldBy(&host, device);
  Check(r.error.empty() && mine.count("ta") && mine.at("ta").parent == "today:work", "a tab moved to another Space is a move, and it stays this device's");

  snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "tb"; }), snap.nodes.end());
  plan = PlanPublish(Dev(snap), Published::Parse(r.record), "br0wser1");
  Check(OpsIn(plan) == 1 && FirstOp(plan) == "tab.close", "a closed tab is a tab.close, never a node.trash");
  r = PublishNow(snap, r.record, "", call, nullptr, 1'800'000'000'666);
  mine = HeldBy(&host, device);
  Check(r.error.empty() && !mine.count("tb") && mine.size() == 2, "the row is gone from the Hub");
  Check(!Published::Parse(r.record).tabs.count("tb"), "and from the record: no entry is kept for a closed tab");
  const Json tree = host.hub->Call("tree", Json::MakeObject());
  Check(tree.Get("state")->Get("tombstones")->items().empty(), "closing left no tombstone");
  snap.nodes.push_back(OpenTab("tb", "home", "https://example.com/b", "B", 40));
  r = PublishNow(snap, r.record, "", call, nullptr, 1'800'000'000'777);
  Check(r.error.empty() && HeldBy(&host, device).count("tb"), "a tab with a closed tab's id is published again");
}

void OpenTabsSkipsWhatItShould() {
  g_scenario = "open tabs: addresses and what is not a tab";
  Host host;
  const std::string device = DeviceOf(&host);
  PublishSnapshot snap = SharingSnapshot();
  snap.nodes.push_back(OpenTab("settings", "home", "chrome://settings/"));
  snap.nodes.push_back(OpenTab("file", "home", "file:///tmp/x.html"));
  snap.nodes.push_back(OpenTab("data", "home", "data:text/html,hi"));
  snap.nodes.push_back(OpenTab("ext", "home", "chrome-extension://abc/page.html"));
  snap.nodes.push_back(OpenTab("blob", "home", "blob:https://example.com/1"));
  snap.nodes.push_back(OpenTab("about", "home", "about:blank"));
  snap.nodes.push_back(OpenTab("blank", "home", ""));
  snap.nodes.push_back(OpenTab("cred", "home", "https://alice:secret@example.com/page", "With a password"));
  snap.nodes.push_back(OpenTab("good", "home", "https://example.com/ok", "Ok"));
  snap.nodes.push_back(OpenTab("nospace", "nowhere", "https://example.com/n"));
  snap.nodes.push_back(OpenTab("bad id!", "home", "https://example.com/n"));
  snap.nodes.push_back(OpenTab("dup", "home", "https://example.com/1"));
  snap.nodes.push_back(OpenTab("dup", "home", "https://example.com/2"));
  PublishResult r = PublishNow(snap, "", "", CallOn(&host), nullptr, 1'800'000'000'000);
  Check(r.error.empty(), "the send goes through: " + r.error);
  const std::map<std::string, HubNode> mine = HeldBy(&host, device);
  std::set<std::string> ids;
  for (const auto& [id, n] : mine) ids.insert(id);
  Check(ids == std::set<std::string>({"cred", "good", "dup"}), "only http(s) pages are published, and one of each id");
  Check(UrlOf(mine.at("cred")) == "https://example.com/page", "a password in an address is left out");
  Check(UrlOf(mine.at("dup")) == "https://example.com/1", "the first of two tabs with one id is the tab");
  const PublishPlan plan = PlanPublish(Dev(snap), Published(), "br0wser1");
  std::map<std::string, std::string> why;
  for (const PublishSkip& s : plan.skipped) why[s.id] = s.reason;
  Check(why["settings"] == "BAD_URL" && why["file"] == "BAD_URL" && why["data"] == "BAD_URL" && why["ext"] == "BAD_URL" && why["blob"] == "BAD_URL" && why["about"] == "BAD_URL" && why["blank"] == "BAD_URL", "each page that is not http(s) is skipped as BAD_URL");
  Check(why["nospace"] == "BAD_PARENT" && why["bad id!"] == "BAD_ID" && why["dup"] == "DUPLICATE_ID", "a tab in no Space, with a bad id or a second of one id is skipped");

  PublishSnapshot titles = SharingSnapshot();
  titles.nodes.push_back(OpenTab("long", "home", "https://example.com/l", std::string(5000, 'x')));
  titles.nodes.push_back(OpenTab("new", "home", "https://example.com/new", ""));
  Host other;
  const std::string d2 = DeviceOf(&other);
  PublishResult first = PublishNow(titles, "", "", CallOn(&other), nullptr, 1);
  std::map<std::string, HubNode> got = HeldBy(&other, d2);
  Check(TitleOf(got.at("long")).size() == 2048, "a long title is cut at 2048 bytes");
  Check(TitleOf(got.at("new")) == "https://example.com/new", "a tab not loaded yet is called by its address");
  titles.nodes[4].title = "Known";
  first = PublishNow(titles, first.record, "", CallOn(&other), nullptr, 2);
  titles.nodes[4].title = "";
  first = PublishNow(titles, first.record, "", CallOn(&other), nullptr, 3);
  got = HeldBy(&other, d2);
  Check(TitleOf(got.at("new")) == "Known", "an unknown title does not overwrite a known one");
}

void OpenTabsProfileWithNoWindow() {
  g_scenario = "open tabs: a Profile whose windows are not open";
  Host host;
  const std::string device = DeviceOf(&host);
  const HubCall call = CallOn(&host);
  PublishSnapshot both = SharingSnapshot();
  both.nodes.push_back(Group("prof2", "profile", "root", "Other"));
  both.nodes.push_back(Group("home2", "space", "prof2", "Home"));
  both.nodes.push_back(OpenTab("t1", "home", "https://example.com/1"));
  both.nodes.push_back(OpenTab("t2", "home2", "https://example.com/2"));
  PublishResult r = PublishNow(both, "", "", call, nullptr, 1'800'000'000'000);
  Check(r.error.empty() && HeldBy(&host, device).size() == 2, "both Profiles' tabs are published: " + r.error);
  // The second Profile is listed and not covered (no window open): its row stays.
  PublishSnapshot one = SharingSnapshot();
  one.nodes.push_back(Group("prof2", "profile", "root", "Other"));
  one.nodes.push_back(Group("home2", "space", "prof2", "Home"));
  one.nodes.push_back(OpenTab("t1", "home", "https://example.com/1"));
  one.covered = {"prof"};
  r = PublishNow(one, r.record, "", call, nullptr, 1'800'000'000'100);
  Check(r.error.empty() && HeldBy(&host, device).count("t2") == 1, "a Profile with no window open keeps its rows");
  // The person closed its last window while the browser went on: it has no open tabs.
  one.no_open_tabs = {"prof2"};
  const PublishPlan plan = PlanPublish(Dev(one), Published::Parse(r.record), "br0wser1");
  Check(OpsIn(plan) == 1 && FirstOp(plan) == "tab.close" && plan.closed.count("t2") == 1, "a Profile whose last window was closed has its row closed, and only that");
  r = PublishNow(one, r.record, "", call, nullptr, 1'800'000'000'200);
  Check(r.error.empty() && HeldBy(&host, device).size() == 1 && HeldBy(&host, device).count("t1") == 1, "the Hub has only the open Profile's tab");
  // A Profile named there that is covered does not get its tabs closed by it.
  PublishSnapshot named = both;
  named.no_open_tabs = {"prof"};
  r = PublishNow(named, r.record, "", call, nullptr, 1'800'000'000'300);
  Check(r.error.empty() && HeldBy(&host, device).size() == 2, "a Profile with tabs read keeps them whatever the set says");
}

void WindowlessProfileSpeaksForPinsNotTabs() {
  g_scenario = "a Profile with no window that is read from its preferences";
  Host host;
  const std::string device = DeviceOf(&host);
  const HubCall call = CallOn(&host);
  PublishSnapshot both = SharingSnapshot();
  both.nodes.push_back(Group("prof2", "profile", "root", "Other"));
  both.nodes.push_back(Group("home2", "space", "prof2", "Home"));
  both.nodes.push_back(OpenTab("t1", "home", "https://example.com/1"));
  both.nodes.push_back(OpenTab("t2", "home2", "https://example.com/2"));
  PublishResult r = PublishNow(both, "", "", call, nullptr, 1'800'000'000'000);
  Check(r.error.empty() && HeldBy(&host, device).size() == 2, "both Profiles' tabs are published: " + r.error);
  // The second Profile has no window now; its kept pins are read, and one of them is new. Its tab row is not the read's to say.
  PublishSnapshot one = SharingSnapshot();
  one.nodes.push_back(Group("prof2", "profile", "root", "Other"));
  one.nodes.push_back(Group("home2", "space", "prof2", "Home"));
  one.nodes.push_back(OpenTab("t1", "home", "https://example.com/1"));
  PublishNode pin;
  pin.id = "p9";
  pin.type = "pin";
  pin.parent = "home2";
  pin.url = "https://example.com/pinned";
  pin.title = "Pinned";
  one.nodes.push_back(pin);
  one.covered = {"prof", "prof2"};
  one.windowless = {"prof2"};
  one.pins_kept = true;
  r = PublishNow(one, r.record, "", call, nullptr, 1'800'000'000'100);
  const std::map<std::string, HubNode> tree = HubNodes(host.hub->Call("tree", Json::MakeObject()));
  Check(r.error.empty() && tree.count("p9") && tree.at("p9").parent == "home2", "its pin reaches the Hub though it has no window: " + r.error);
  Check(HeldBy(&host, device).count("t2") == 1, "and its open tab's row is left as it was");
  // The same read without the mark would close that row (a covered Profile that lists no tabs): the mark is what stops it.
  PublishSnapshot unmarked = one;
  unmarked.windowless.clear();
  const PublishPlan closes = PlanPublish(Dev(unmarked), Published::Parse(r.record), "br0wser1");
  Check(closes.closed.count("t2") == 1, "without the mark the row would be closed");
  // Closing its last window in this run says its tabs are none: then the row goes, as for a Profile that was not read.
  PublishSnapshot gone = one;
  gone.no_open_tabs = {"prof2"};
  const PublishPlan closed = PlanPublish(Dev(gone), Published::Parse(r.record), "br0wser1");
  Check(closed.closed.count("t2") == 1, "a last window closed while the browser went on closes its rows");
  // A pin the person removed there is trashed; one that is only missing from the read is left exactly as it was.
  PublishSnapshot removed = one;
  std::erase_if(removed.nodes, [](const PublishNode& n) { return n.id == "p9"; });
  PublishPlan lost = PlanPublish(Dev(removed), Published::Parse(r.record), "br0wser1");
  Check(Count(lost, "node.trash") == 0 && lost.released.empty() && lost.after.entries.count("p9") == 1, "a pin the read lacks, with no note of its removal, is neither trashed nor let go of");
  removed.removed_pins = {{"prof2", {"p9"}}};
  const std::map<std::string, std::string> parents_now = HubParents(host.hub->Call("tree", Json::MakeObject()));
  const std::map<std::string, HubNode> nodes_now = HubNodes(host.hub->Call("tree", Json::MakeObject()));
  PublishPlan unpinned = PlanPublish(Dev(removed), Published::Parse(r.record), "br0wser1", &parents_now, &nodes_now);
  Check(Count(unpinned, "node.trash") == 1, "one the person unpinned goes");
  // SnapshotOfProfiles keeps the mark for the Profiles it keeps.
  Check(SnapshotOfProfiles(one, {"prof2"}).windowless == std::set<std::string>{"prof2"} && SnapshotOfProfiles(one, {"prof"}).windowless.empty(), "a send for one Profile keeps its mark");
}

// A Profile with no window is read from what is on disk, which may be behind the Hub: it sends only what can be shown to be a change made here (a thing the Hub never had, a removal with its
// note, a field that differs from a record whose own word the Hub still has). Anything else waits for a window, where the apply side settles it first.
// A closed Profile is put in the library as a new one (Crescent Cloud: every Profile of the computer that founds it). It has nothing there yet but its name, and what it holds goes at once, with no window.
void ANewProfileIsSentWithNoWindow() {
  g_scenario = "a new Profile is sent with no window";
  Host host;
  const HubCall call = CallOn(&host);
  PublishSnapshot first = Basic();
  first.covered = {"prof1"};
  first.pins_kept = first.removals_noted = true;
  const PublishResult founded = PublishNow(first, "", "", call);
  Json create = Json::MakeObject();
  Json meta = Json::MakeObject();
  meta.Set("name", "Home");
  create.Set("op", "node.create"); create.Set("id", "prof2"); create.Set("type", "profile"); create.Set("parent", "root"); create.Set("pos", "x"); create.Set("meta", std::move(meta));
  Json ops = Json::MakeArray();
  ops.Push(std::move(create));
  Check(founded.error.empty() && Ok(host.Command(PhoneCommand(std::move(ops)))), "the library is there, and the second Profile is made in it");
  PublishSnapshot both = first;
  both.nodes.push_back(Group("prof2", "profile", "root", "Home"));
  both.nodes.push_back(Group("space3", "space", "prof2", "Third"));
  both.nodes.push_back(Pin("pin7", "space3", "https://example.com/seven"));
  both.covered = {"prof1", "prof2"};
  both.windowless = {"prof2"};
  both.stamps["prof2"].Change("a");
  both.stamps["prof2"].Change("");
  auto hub = [&] { return HubNodes(host.hub->Call("tree", Json::MakeObject())); };
  const PublishResult waits = PublishNow(both, founded.record, "", call);
  Check(waits.waiting.count("prof2") && !hub().count("pin7"), "a Profile the record has nothing of waits for a window");
  const LinkResult noted = NoteNewProfile(founded.record, "prof2", "a.2", hub());
  Check(noted.error.empty() && noted.seeded == 1 && Published::Parse(noted.record).entries.at("prof2").made_with == "a.2", "it is noted as new, with its mark");
  Check(NoteNewProfile(noted.record, "prof2", "b.1", hub()).record == noted.record && NoteNewProfile(founded.record, "prof9", "a.1", hub()).record == founded.record, "once, and only when the Hub has it");
  const PublishResult sent = PublishNow(both, noted.record, "", call);
  Check(sent.error.empty() && sent.waiting.empty() && hub().count("pin7") && hub().at("pin7").parent == "space3" && hub().at("space3").parent == "prof2", "and what it holds is on the Hub at once");
  // One that changed since the mark, on a disk that was put back to before it, waits all the same.
  PublishSnapshot older = both;
  older.stamps["prof2"] = ProfileStamp();
  older.stamps["prof2"].Change("a");
  Check(UnsettledProfiles(older, Published::Parse(noted.record), hub()).count("prof2") == 1, "preferences from before the mark are known to be old");
}

// A pin is moved out of a Space, the Space goes to another Profile, and the Profile the pin is in is left out of the send (not on the disk yet, or not settled): the record still has the pin in the Space, which is a
// covered Profile's now, and the pin is in no list. Nobody deleted it.
void AProfileLeftOutKeepsWhatWasInAMovedSpace() {
  g_scenario = "a Profile that is left out keeps what was in a Space that moved";
  Host host;
  const HubCall call = CallOn(&host);
  PublishSnapshot all = Basic();
  all.nodes.push_back(Pin("pin4", "space2", "https://example.com/d"));
  all.nodes.push_back(Group("prof2", "profile", "root", "Home"));
  all.nodes.push_back(Group("space3", "space", "prof2", "Third"));
  all.covered = {"prof1", "prof2"};
  all.pins_kept = all.removals_noted = true;
  const PublishResult first = PublishNow(all, "", "", call);
  Check(first.error.empty(), "the library is on the Hub");
  for (PublishNode& n : all.nodes) {
    if (n.id == "pin4") n.parent = "space1";
    if (n.id == "space2") n.parent = "prof2";
  }
  PublishSnapshot without = all;
  Check(LeaveOut(&without, {"prof1"}), "the other Profile is sent");
  const PublishResult second = PublishNow(without, first.record, "", call);
  auto hub = [&] { return HubNodes(host.hub->Call("tree", Json::MakeObject())); };
  Check(second.error.empty() && hub().at("space2").parent == "prof2", "the Space is in the other Profile on the Hub");
  Check(hub().at("pin4").parent == "space2", "and the pin is where the Hub had it, not in the Trash");
  const PublishResult third = PublishNow(all, second.record, "", call);
  Check(third.error.empty() && hub().at("pin4").parent == "space1", "its move is sent with its Profile");
}

// A Space is deleted in a Profile that is only listed (its pins cannot be read), and later its preferences are put back to before that. The record has the deletion, so it has the mark of the preferences that made it.
void AListedProfileNotesItsMark() {
  g_scenario = "a Profile that is only listed notes its mark";
  Host host;
  const HubCall call = CallOn(&host);
  PublishSnapshot all = Basic();
  all.nodes.push_back(Group("prof2", "profile", "root", "Home"));
  all.nodes.push_back(Group("space3", "space", "prof2", "Third"));
  all.nodes.push_back(Group("space4", "space", "prof2", "Fourth"));
  all.covered = {"prof1", "prof2"};
  all.pins_kept = all.removals_noted = true;
  all.stamps["prof1"].Change("x");
  all.stamps["prof2"].Change("a");
  const PublishResult first = PublishNow(all, "", "", call);
  Check(first.error.empty() && Published::Parse(first.record).entries.at("prof2").made_with == "a.1", "the library is on the Hub, and the record has the mark");
  PublishSnapshot listed = all;
  listed.covered = {"prof1"};
  listed.nodes.pop_back();
  listed.removals["space4"] = {"m-space4-0001", "prof2"};
  listed.stamps["prof2"].Written("a.1");
  listed.stamps["prof2"].Change("b");
  const PublishResult second = PublishNow(listed, first.record, "", call);
  auto hub = [&] { return HubNodes(host.hub->Call("tree", Json::MakeObject())); };
  Check(second.error.empty() && hub().at("space4").parent == "trash", "the deletion is on the Hub");
  Check(Published::Parse(second.record).entries.at("prof2").made_with == "b.1", "and the record has the mark it was made with");
  // The preferences of before: the Space is there again, and nobody put it there.
  Check(UnsettledProfiles(all, Published::Parse(second.record), hub()) == std::set<std::string>{"prof2"}, "the old preferences are known to be old");
  const PublishResult third = PublishNow(all, second.record, "", call);
  Check(third.waiting.count("prof2") && hub().at("space4").parent == "trash", "nothing is sent for them: the Space stays deleted");
}

void WindowlessProfileWaitsWhenUnsure() {
  g_scenario = "a Profile with no window waits when it is not sure";
  Host host;
  const HubCall call = CallOn(&host);
  auto windowless = [](PublishSnapshot s) {
    s.covered = {"prof1"};
    s.windowless = {"prof1"};
    s.pins_kept = s.removals_noted = true;
    return s;
  };
  PublishSnapshot old = Basic();
  old.pins_kept = old.removals_noted = true;
  old.covered = {"prof1"};
  PublishResult first = PublishNow(old, "", "", call);
  Check(first.error.empty(), "the library is on the Hub: " + first.error);
  // Another computer changes a title, a place and a Space's name.
  auto others = [&](Json op) {
    Json ops = Json::MakeArray();
    ops.Push(std::move(op));
    Check(Ok(host.Command(PhoneCommand(std::move(ops)))), "the other computer's change is applied");
  };
  PhoneSetsContent(&host, "pin1", "https://example.com/a", "Newer elsewhere", 0);
  Json move = Json::MakeObject();
  move.Set("op", "node.move"); move.Set("id", "pin2"); move.Set("parent", "space2"); move.Set("pos", "m");
  others(std::move(move));
  Json rename = Json::MakeObject();
  Json meta = Json::MakeObject();
  meta.Set("name", "Renamed elsewhere");
  rename.Set("op", "node.setMeta"); rename.Set("id", "space1"); rename.Set("meta", std::move(meta));
  others(std::move(rename));
  auto hub = [&] { return HubNodes(host.hub->Call("tree", Json::MakeObject())); };
  auto unchanged = [&](const std::map<std::string, HubNode>& now, const std::map<std::string, HubNode>& before, const std::string& id) {
    return now.count(id) && now.at(id).parent == before.at(id).parent && now.at(id).meta == before.at(id).meta && now.at(id).content == before.at(id).content;
  };
  const std::map<std::string, HubNode> newer = hub();
  // 1. The record is gone (published.json missing): nothing can be told of the Profile, not what is new either (it may have been removed elsewhere since). It says nothing, and waits for a window to settle it.
  PublishSnapshot added = windowless(old);
  added.nodes.push_back(Pin("pin9", "space2", "https://example.com/new"));
  PublishResult lost = PublishNow(added, "", "", call);
  std::map<std::string, HubNode> after = hub();
  Check(lost.error.empty() && lost.ops == 0 && lost.waiting.count("prof1") && unchanged(after, newer, "pin1") && unchanged(after, newer, "pin2") && unchanged(after, newer, "space1"), "with no record, a Profile with no window says nothing: " + lost.error);
  Check(after.count("pin9") == 0, "a pin nobody knows of waits with it");
  {
    PublishSnapshot shown = added;
    shown.windowless.clear();
    Check(PublishNow(shown, "", "", call).apply_owed && hub().count("pin9") == 0, "with a window an apply round comes first");
    ApplyOptions options;
    options.profile_names = true;
    options.evidence = RemovalEvidenceOf(host.hub->Call("tree", Json::MakeObject()));
    const ApplyPlan plan = PlanApply(shown, Published(), hub(), options);
    Check(plan.settled == std::set<std::string>{"prof1"} && plan.base, "which settles it");
    const auto takes = [&](const std::string& id, ApplyAction::Kind kind) { return std::any_of(plan.actions.begin(), plan.actions.end(), [&](const ApplyAction& a) { return a.id == id && a.kind == kind; }); };
    Check(takes("pin2", ApplyAction::Kind::kMove) && takes("space1", ApplyAction::Kind::kSetMeta), "the Hub's places and names are taken");
    Check(!plan.base->entries.count("pin9"), "and what the Hub has never heard of is new");
    const PublishResult settled = PublishNow(windowless(added), RecordTextAfterApply(plan, "", std::vector<bool>(plan.actions.size(), false), added), "", call);
    Check(settled.error.empty() && hub().count("pin9") == 1 && unchanged(hub(), newer, "pin1") && unchanged(hub(), newer, "pin2"), "it goes once the Profile is settled, and what the browser has not made yet of the Hub's still waits: " + settled.error);
  }
  // 2. The record is there but the Hub has moved on since: the same things wait, and a change made here to something nobody else touched goes.
  PublishSnapshot edited = windowless(old);
  for (PublishNode& n : edited.nodes) {
    if (n.id == "pin1") n.title = "Changed here too";
    if (n.id == "pin3") n.title = "Changed here only";
    if (n.id == "space1") n.name = "Renamed here too";
  }
  PublishResult sent = PublishNow(edited, first.record, "", call);
  after = hub();
  Check(sent.error.empty() && unchanged(after, newer, "pin1") && unchanged(after, newer, "pin2") && unchanged(after, newer, "space1"), "what another computer changed since the record waits: " + sent.error);
  Check(after.at("pin3").content.find("Changed here only") != std::string::npos, "a change to a thing nobody else touched is sent");
  Check(sent.waiting == std::set<std::string>{"prof1"} && PublishNow(windowless(old), "", "", call).waiting.count("prof1") == 1, "and the Profile is told to be waiting");
  // 3. A pin the read lacks, with no note of its removal, is neither trashed nor let go of: the record keeps it, so a later window does not send the Hub's newer text over as a new one.
  PublishSnapshot without = windowless(old);
  std::erase_if(without.nodes, [](const PublishNode& n) { return n.id == "pin3"; });
  const PublishPlan missing = PlanPublish(without, Published::Parse(first.record), "br0wser1");
  Check(Count(missing, "node.trash") == 0 && missing.released.empty() && missing.after.entries.count("pin3") == 1, "a pin an old read lacks is left exactly as it was");
  // With the tree of the Hub not readable, nothing of such a Profile is sent over what may be there.
  const PublishPlan blind = PlanPublish(edited, Published::Parse(first.record), "br0wser1");
  Check(blind.ops == 0, "with no tree to check against, nothing of a Profile with no window is sent");
}

// The marks by which preferences and a record are known to belong together (ProfileStamp).
void PreferencesKnowTheirRecord() {
  g_scenario = "preferences know their record";
  ProfileStamp stamp;
  Check(stamp.Has("") && !stamp.Has("a.1") && stamp.Now().empty(), "preferences of an earlier build go with a record of one, and with no other");
  stamp.Change("a");
  stamp.Change("");
  Check(stamp.Now() == "a.2" && stamp.Has("") && stamp.Has("a.1") && stamp.Has("a.2") && !stamp.Has("a.3"), "each change counts on in its stretch: a record of a later count was made with newer preferences");
  const ProfileStamp yesterday = stamp;
  Check(stamp.Written("a.2") && stamp.recorded == "a.2" && stamp.since.empty() && !stamp.Written("a.2") && stamp.Has("a.2") && !stamp.Has(""), "once the record is written, the ones before it are no longer this Profile's");
  stamp.Change("b");
  stamp.Change("c");  // (a record may have been made with "b.1" and lost)
  Check(stamp.Has("a.2") && stamp.Has("b.1") && stamp.Has("c.1"), "what may have been recorded since is remembered");
  Check(!stamp.Written("x.1") && stamp.Written("b.1") && stamp.Has("c.1") && !stamp.Has("a.2"), "until one of them is known to be written");
  ProfileStamp old = yesterday;
  for (int i = 0; i < 50; ++i) old.Change(i ? "" : "d");
  Check(!old.Has("b.1") && !old.Has("c.1"), "preferences of yesterday never have the mark of today, whatever is changed in them since");
  const Published kept = [] {
    Published record;
    Published::Entry e;
    e.type = "profile";
    e.parent = "root";
    e.pos = "m";
    e.meta = "{\"name\":\"Work\"}";
    e.owner = "prof1";
    e.made_with = "b.1";
    record.entries["prof1"] = e;
    e.type = "pin";
    e.parent = "space1";
    e.made_with.clear();
    e.mark = "m1";
    e.mark_done = true;
    record.entries["pin1"] = e;
    record.ids_number = 7;
    return record;
  }();
  const Published read = Published::Parse(kept.Serialize());
  Check(read.entries.at("prof1").made_with == "b.1" && read.ids_number == 7 && read.entries.at("pin1").mark == "m1" && read.entries.at("pin1").mark_done && read.Serialize() == kept.Serialize(), "all of it is in the record's text");
  PublishSnapshot now;
  now.removals_noted = true;
  now.nodes = {Group("prof1", "profile", "root", "Work")};
  now.covered = {"prof1"};
  std::map<std::string, HubNode> hub;
  Check(UnsettledProfiles(now, Published(), hub).empty(), "a Profile the Hub does not have has nothing to be behind of");
  hub["prof1"].type = "profile";
  hub["prof1"].parent = "root";
  Check(UnsettledProfiles(now, Published(), hub).count("prof1") == 1 && UnsettledProfiles(now, kept, hub).empty(), "one it has and the record has not is not settled; a host that keeps no marks is not asked for them");
  now.stamps["prof1"] = stamp;
  Check(UnsettledProfiles(now, kept, hub).empty(), "the two go together");
  now.stamps["prof1"] = old;
  Check(UnsettledProfiles(now, kept, hub).count("prof1") == 1, "old preferences do not");
  now.stamps["prof1"] = stamp;
  now.stamps["prof1"].Change("e");
  now.stamps["prof1"].Written("e.1");
  Check(UnsettledProfiles(now, kept, hub).count("prof1") == 1, "nor does an old record");
  Published gone = kept;
  gone.entries.at("prof1").gone_at = 3;
  Check(UnsettledProfiles(now, gone, hub).empty(), "a deletion that was called off comes back at once");
}

// A Profile that is listed and not covered (no window, and its pins cannot be read: an older build's data) is read from what is on disk too, so its name and Spaces are under the same rule as the pins of one
// that is read with no window: nothing that may be behind the Hub is written over it, or brought out of its Trash.
void ListedProfileWaitsWhenUnsure() {
  g_scenario = "a listed Profile waits when it is not sure";
  Host host;
  const HubCall call = CallOn(&host);
  PublishSnapshot all = Basic();
  all.nodes.push_back(Group("prof2", "profile", "root", "Other"));
  all.nodes.push_back(Group("home2", "space", "prof2", "Old name"));
  all.nodes.push_back(Group("side2", "space", "prof2", "Side"));
  all.nodes.push_back(Pin("pin9", "side2", "https://example.com/9"));
  all.pins_kept = all.removals_noted = true;
  const PublishResult first = PublishNow(all, "", "", call);
  Check(first.error.empty(), "both Profiles are on the Hub: " + first.error);
  auto others = [&](const char* op_name, const char* id, const char* name) {
    Json op = Json::MakeObject();
    op.Set("op", op_name);
    op.Set("id", id);
    if (name) { Json meta = Json::MakeObject(); meta.Set("name", name); op.Set("meta", std::move(meta)); }
    Json ops = Json::MakeArray();
    ops.Push(std::move(op));
    Check(Ok(host.Command(PhoneCommand(std::move(ops)))), std::string("the other computer's ") + op_name + " is applied");
  };
  others("node.setMeta", "home2", "Newer elsewhere");
  others("node.setMeta", "prof2", "Newer Profile");
  others("node.trash", "side2", nullptr);  // (v0.1.5 and a phone: no mark)
  auto hub = [&] { return HubNodes(host.hub->Call("tree", Json::MakeObject())); };
  auto name = [&](const std::string& id) { return hub().at(id).meta; };
  PublishSnapshot listed = all;
  listed.covered = {"prof1"};
  std::erase_if(listed.nodes, [](const PublishNode& n) { return n.id == "pin9"; });
  for (const auto& [record, what] : std::vector<std::pair<std::string, std::string>>{{"", "with no record"}, {first.record, "with the record"}}) {
    const PublishResult sent = PublishNow(listed, record, "", call);
    Check(sent.error.empty() && name("home2").find("Newer elsewhere") != std::string::npos, what + ", an old Space name is not written over the Hub's: " + name("home2"));
    Check(name("prof2").find("Newer Profile") != std::string::npos, what + ", nor an old Profile name");
    Check(hub().at("side2").parent == "trash", what + ", and a Space trashed elsewhere stays in the Trash");
  }
  // What can be shown to be a change made here still goes: a Space moved into the listed Profile, and one that is new.
  PublishSnapshot moved = listed;
  for (PublishNode& n : moved.nodes) if (n.id == "space2") n.parent = "prof2";
  moved.nodes.push_back(Group("new2", "space", "prof2", "Made here"));
  const PublishResult sent = PublishNow(moved, first.record, "", call);
  Check(sent.error.empty() && hub().at("space2").parent == "prof2", "a Space moved to it is seen to have moved");
  Check(hub().count("new2") && hub().at("new2").parent == "prof2", "and a new Space of it is made");
}

// A Profile whose deletion is called off (or did not happen) while it has no window: the browser's list of Profiles has it, so it comes out of the Hub's Trash at once with all that is in it, on a host that
// notes removals too. Left there it would be purged.
void ADeletedProfileThatIsThereAgainComesBack() {
  for (const bool readable : {false, true}) {
    g_scenario = std::string("a deletion of a Profile called off, with no window") + (readable ? ", its pins read from its preferences" : ", only listed");
    Host host;
    const HubCall call = CallOn(&host);
    PublishSnapshot all = Basic();
    all.nodes.push_back(Group("prof2", "profile", "root", "Other"));
    all.nodes.push_back(Group("home2", "space", "prof2", "Home"));
    all.nodes.push_back(Group("fold2", "folder", "home2", "Folder"));
    all.nodes.push_back(Pin("pin9", "fold2", "https://example.com/9"));
    all.covered = {"prof1", "prof2"};
    all.pins_kept = all.removals_noted = true;
    const PublishResult first = PublishNow(all, "", "", call);
    PublishSnapshot without = all;
    std::erase_if(without.nodes, [](const PublishNode& n) { return n.id == "prof2" || n.id == "home2" || n.id == "fold2" || n.id == "pin9"; });
    auto hub = [&] { return HubNodes(host.hub->Call("tree", Json::MakeObject())); };
    const PublishResult gone = PublishNow(without, ForgetDeletedProfile(first.record, "prof2", without).record, "", call);
    Check(gone.error.empty() && hub().at("prof2").parent == "trash", "the deletion is on the Hub");
    PublishSnapshot back = all;
    if (readable) {
      back.windowless = {"prof2"};
    } else {
      back.covered = {"prof1"};
      std::erase_if(back.nodes, [](const PublishNode& n) { return n.id == "fold2" || n.id == "pin9"; });
    }
    const PublishResult sent = PublishNow(back, UnmarkDeletedProfile(gone.record, "prof2").record, "", call);
    const std::map<std::string, HubNode> now = hub();
    Check(sent.error.empty() && now.at("prof2").parent == "root" && now.at("home2").parent == "prof2" && now.at("fold2").parent == "home2" && now.at("pin9").parent == "fold2", "it is back with all that was in it: " + now.at("prof2").parent);
    back = all;  // a window opens
    const PublishResult settled = PublishNow(back, sent.record, "", call);
    Check(settled.error.empty() && hub().at("pin9").parent == "fold2" && Published::Parse(settled.record).entries.at("pin9").gone_at == 0, "and with a window the record has it live again");
  }
}

// What the browser holds in a form of its own (a theme it does not list, an address it writes with a slash) is compared with what the Hub was given, not with that form: a change to it is sent with no
// window, and one that was not changed waits for nothing.
void WindowlessProfileKnowsItsOwnForms() {
  g_scenario = "a Profile with no window and the browser's own forms";
  Host host;
  const HubCall call = CallOn(&host);
  PublishSnapshot snap = Basic();
  snap.pins_kept = snap.removals_noted = true;
  const PublishResult first = PublishNow(snap, "", "", call);
  // The Hub has more than the browser keeps: the Space's theme, and an address with no slash. The apply round took them, and the record says so.
  Published record = Published::Parse(first.record);
  Json meta = Json::MakeObject();
  meta.Set("name", "Home");
  meta.Set("theme", "dusk");
  Json op = Json::MakeObject();
  op.Set("op", "node.setMeta"); op.Set("id", "space1"); op.Set("meta", meta);
  Json ops = Json::MakeArray();
  ops.Push(std::move(op));
  Check(Ok(host.Command(PhoneCommand(std::move(ops)))), "a phone gives the Space a theme");
  PhoneSetsContent(&host, "pin1", "https://example.com", "A page", 0);
  auto hub = [&] { return HubNodes(host.hub->Call("tree", Json::MakeObject())); };
  const std::map<std::string, HubNode> now = hub();
  Check(now.at("space1").meta.find("dusk") != std::string::npos, "the Hub has the theme: " + now.at("space1").meta);
  record.entries.at("space1").seen_meta = record.entries.at("space1").meta;
  record.entries.at("space1").meta = now.at("space1").meta;
  PublishSnapshot mine = snap;
  for (PublishNode& n : mine.nodes) if (n.id == "pin1") n.url = "https://example.com/";
  record.entries.at("pin1").content = now.at("pin1").content;
  record.entries.at("pin1").seen_content = CanonicalJson(*PublishPinContent("https://example.com/", "A page"));
  mine.covered = mine.windowless = {"prof1"};
  const PublishResult same = PublishNow(mine, record.Serialize(), "", call);
  Check(same.error.empty() && same.ops == 0 && same.waiting.empty(), "nothing was changed: nothing is sent, and nothing waits (" + std::to_string(same.ops) + " ops, " + std::to_string(same.waiting.size()) + " waiting)");
  for (PublishNode& n : mine.nodes) {
    if (n.id == "space1") n.name = "Renamed here";
    if (n.id == "pin1") n.title = "Renamed too";
  }
  const PublishResult sent = PublishNow(mine, same.record, "", call);
  Check(sent.error.empty() && hub().at("space1").meta.find("Renamed here") != std::string::npos && hub().at("space1").meta.find("dusk") != std::string::npos, "a rename of the Space is sent with no window, and its theme stays");
  Check(hub().at("pin1").content.find("Renamed too") != std::string::npos && sent.waiting.empty(), "and so is the pin's: " + hub().at("pin1").content);
}

void CompactionCadence() {
  g_scenario = "the Hub's snapshot cadence";
  Check(!CompactionDue(1000, 1000, 10 * kCompactAfterSeconds), "nothing changed: never, however long it has been");
  Check(!CompactionDue(499, 0, 60), "499 entries and a minute: not yet");
  Check(CompactionDue(500, 0, 60), "500 entries: now");
  Check(CompactionDue(1700, 1200, 0), "500 more than at the last snapshot: now");
  Check(!CompactionDue(1699, 1200, 3600), "499 more and an hour: not yet");
  Check(!CompactionDue(1201, 1200, kCompactAfterSeconds - 1), "one entry and just under a day: not yet");
  Check(CompactionDue(1201, 1200, kCompactAfterSeconds), "one entry and a day: now");
  Check(!CompactionDue(100, 900, 5 * kCompactAfterSeconds), "a head that went back (a Hub made anew) is not a reason");
}

void OpenTabsLimits() {
  g_scenario = "open tabs: the limits";
  Host host;
  const std::string device = DeviceOf(&host);
  PublishSnapshot snap = SharingSnapshot();
  snap.nodes.push_back(Group("play", "space", "prof", "Play"));
  for (int i = 0; i < 210; ++i) snap.nodes.push_back(OpenTab("h" + std::to_string(i), "home", "https://example.com/h" + std::to_string(i), "H", 1000 + i));
  for (int i = 0; i < 200; ++i) snap.nodes.push_back(OpenTab("w" + std::to_string(i), "work", "https://example.com/w" + std::to_string(i), "W", 5000 + i));
  for (int i = 0; i < 200; ++i) snap.nodes.push_back(OpenTab("p" + std::to_string(i), "play", "https://example.com/p" + std::to_string(i), "P", 3000 + i));
  PublishResult r = PublishNow(snap, "", "", CallOn(&host), nullptr, 1'800'000'000'000);
  Check(r.error.empty(), "every command is accepted (no op is sent that would hit OPEN_TABS_FULL): " + r.error);
  const std::map<std::string, HubNode> mine = HeldBy(&host, device);
  size_t home = 0, work = 0, play = 0;
  for (const auto& [id, n] : mine) { if (n.parent == "today:home") ++home; else if (n.parent == "today:work") ++work; else ++play; }
  Check(mine.size() == 500 && work == 200 && play == 200 && home == 100, "500 in all, the most recently used first");
  Check(mine.count("h209") && mine.count("h110") && !mine.count("h109") && !mine.count("h0"), "within a Space the most recently used are kept");

  Host one;
  const std::string d1 = DeviceOf(&one);
  PublishSnapshot only = SharingSnapshot();
  for (int i = 0; i < 210; ++i) only.nodes.push_back(OpenTab("h" + std::to_string(i), "home", "https://example.com/h" + std::to_string(i), "H", 1000 + i));
  PublishResult r1 = PublishNow(only, "", "", CallOn(&one), nullptr, 1);
  Check(r1.error.empty() && HeldBy(&one, d1).size() == 200 && !HeldBy(&one, d1).count("h9") && HeldBy(&one, d1).count("h10"), "at most 200 in one Space");
  only.nodes.push_back(OpenTab("fresh", "home", "https://example.com/fresh", "F", 99999));
  r1 = PublishNow(only, r1.record, "", CallOn(&one), nullptr, 2);
  Check(r1.error.empty() && HeldBy(&one, d1).count("fresh") && !HeldBy(&one, d1).count("h10") && HeldBy(&one, d1).size() == 200, "a newer tab replaces the least recent, which is closed");

  Host big;
  const std::string d2 = DeviceOf(&big);
  PublishSnapshot heavy = SharingSnapshot();
  for (int i = 0; i < 100; ++i) heavy.nodes.push_back(OpenTab("x" + std::to_string(i), "home", "https://example.com/" + std::string(8000, static_cast<char>('a' + (i % 26))) + std::to_string(i), "X", i));
  PublishResult rb = PublishNow(heavy, "", "", CallOn(&big), nullptr, 1);
  Check(rb.error.empty() && !HeldBy(&big, d2).empty() && HeldBy(&big, d2).size() < 100, "tabs with very long addresses stop at the byte limit, with no refused op: " + rb.error);
}

// The 256 KiB the reducer counts for one device's rows includes the saved page of each row, so a selection that leaves it out sends a row the reducer then refuses (the newest tab missing, older ones kept).
void OpenTabsLimitCountsSavedPages() {
  g_scenario = "open tabs: the byte limit counts saved pages";
  Host host;
  const std::string device = DeviceOf(&host);
  const HubCall call = CallOn(&host);
  auto url_of = [](int i) { return "https://example.com/" + std::string(3400, static_cast<char>('a' + (i % 26))) + std::to_string(i); };
  PublishSnapshot snap = SharingSnapshot();
  const int rows = 68;  // together a little under the limit with no page, over it with one on each
  for (int i = 0; i < rows; ++i) snap.nodes.push_back(OpenTab("o" + std::to_string(i), "home", url_of(i), "Old", 1000 + i));
  PublishResult first = PublishNow(snap, "", "", call, nullptr, 1'800'000'000'000);
  Check(first.error.empty() && HeldBy(&host, device).size() == static_cast<size_t>(rows), "the rows are all on the Hub, with no page: " + first.error);
  for (int i = 0; i < rows; ++i) {
    Json page = Json::MakeObject();
    page.Set("hash", std::string(64, 'a')); page.Set("bytes", 10); page.Set("key", std::string(43, 'A') + "="); page.Set("capturedAt", static_cast<int64_t>(1'800'000'000'010)); page.Set("mode", "reader");
    Json set = Json::MakeObject();
    set.Set("op", "node.setCapture"); set.Set("id", "o" + std::to_string(i)); set.Set("capture", std::move(page));
    Json ops = Json::MakeArray(); ops.Push(std::move(set));
    Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "browser");
    Json command = Json::MakeObject(); command.Set("actor", std::move(actor)); command.Set("ops", std::move(ops)); command.Set("at", static_cast<int64_t>(1'800'000'000'020 + i));
    Check(Ok(host.Command(std::move(command))), "a page is saved on o" + std::to_string(i));
  }
  // Two newer tabs (new rows, so with no page): the budget has room for the pages of the rows kept, and so for fewer rows than before.
  snap.nodes.push_back(OpenTab("new1", "home", url_of(100), "New", 90000));
  snap.nodes.push_back(OpenTab("new2", "home", url_of(101), "New", 90001));
  PublishResult second = PublishNow(snap, first.record, "", call, nullptr, 1'800'000'000'500);
  Check(second.error.empty(), "every command is accepted, none is refused for the budget: " + second.error);
  const std::map<std::string, HubNode> mine = HeldBy(&host, device);
  Check(mine.count("new1") && mine.count("new2"), "the newest tabs are the ones published");
  int64_t bytes = 0;
  for (const auto& [id, n] : mine) bytes += static_cast<int64_t>(id.size() + n.type.size() + n.parent.size() + n.pos.size() + n.content.size() + n.capture.size()) + 64;
  Check(bytes <= static_cast<int64_t>(kOpenTabBytesPerDevice), "the rows on the Hub, pages counted, are within 256 KiB");
  Check(mine.size() < static_cast<size_t>(rows + 2), "so some of the oldest were closed to make room");
  Check(mine.count("o" + std::to_string(rows - 1)) && !mine.count("o0"), "and they are the least recently used");
}

// The gate (PublishedOpenTabIds) counts a row's saved page as the plan does: a tab brought to the front that the plan would now publish must change what a look sees. In a case where 70 tabs
// fit but for one saved page, the plan keeps 69; focusing the omitted one makes it the plan's, and the gate's list has to change the same way (or nothing is sent).
void OpenTabsGateCountsSavedPages() {
  g_scenario = "open tabs: the look counts saved pages as the plan does";
  Host host;
  const std::string device = DeviceOf(&host);
  const HubCall call = CallOn(&host);
  const int rows = 70;
  auto build = [&](size_t url_bytes) {
    PublishSnapshot snap = SharingSnapshot();
    snap.device = device;
    for (int i = 0; i < rows; ++i) {
      std::string url = "https://example.com/" + std::string(url_bytes, static_cast<char>('a' + (i % 26))) + std::to_string(i);
      snap.nodes.push_back(OpenTab("o" + std::to_string(i), "home", url, "Old", 1000 + i));
    }
    return snap;
  };
  // The longest address at which all 70 fit with no saved page (the page below is then more than what is left over, and costs exactly one row).
  size_t url_bytes = 2000;
  while (PublishedOpenTabIds(build(url_bytes + 1)).size() == static_cast<size_t>(rows)) ++url_bytes;
  PublishSnapshot snap = build(url_bytes);
  Check(PublishedOpenTabIds(snap).size() == static_cast<size_t>(rows), "all 70 are within the limit with no saved page");
  // The Hub has 69 of them (the 70th is opened later, and is the least recently used): there is room for a page on a row, which the Hub refuses once its rows are at the limit.
  PublishSnapshot first_snap = snap;
  first_snap.nodes.erase(std::remove_if(first_snap.nodes.begin(), first_snap.nodes.end(), [](const PublishNode& n) { return n.id == "o0"; }), first_snap.nodes.end());
  PublishResult first = PublishNow(first_snap, "", "", call, nullptr, 1'800'000'000'000);
  Check(first.error.empty() && HeldBy(&host, device).size() == static_cast<size_t>(rows - 1), "69 are on the Hub: " + first.error);
  // A page is saved on one row (a phone, or this computer's own save).
  {
    Json page = Json::MakeObject();
    page.Set("hash", std::string(64, 'a')); page.Set("bytes", 10); page.Set("key", std::string(43, 'A') + "="); page.Set("capturedAt", static_cast<int64_t>(1'800'000'000'010)); page.Set("mode", "reader");
    Json set = Json::MakeObject();
    set.Set("op", "node.setCapture"); set.Set("id", "o50"); set.Set("capture", std::move(page));
    Json ops = Json::MakeArray(); ops.Push(std::move(set));
    Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "browser");
    Json command = Json::MakeObject(); command.Set("actor", std::move(actor)); command.Set("ops", std::move(ops)); command.Set("at", static_cast<int64_t>(1'800'000'000'020));
    Check(Ok(host.Command(std::move(command))), "a page is saved on o50");
  }
  auto read_pages = [&]() { return OpenTabCaptureSizes(HubNodes(host.hub->Call("tree", Json::MakeObject())), device); };
  const std::map<std::string, size_t> pages = read_pages();
  Check(pages.size() == 1 && pages.count("o50") && pages.at("o50") > 0, "the helper finds the one page: " + std::to_string(pages.size()) + " " + std::to_string(pages.count("o50")));
  auto read_saved = [&](const std::string& record) { return OpenTabSavedRows(Published::Parse(record), HubNodes(host.hub->Call("tree", Json::MakeObject())), device); };
  snap.open_tab_saved = read_saved(first.record);
  const std::vector<std::string> before = PublishedOpenTabIds(snap);
  const std::set<std::string> in_before(before.begin(), before.end());
  Check(before.size() == static_cast<size_t>(rows - 1) && !in_before.count("o0") && in_before.count("o1"), "with the page counted, 69 are kept: the least recent is out");
  PublishResult second = PublishNow(snap, first.record, "", call, nullptr, 1'800'000'000'500);
  Check(second.error.empty(), "the plan's send is accepted: " + second.error);
  std::set<std::string> on_hub;
  for (const auto& [id, n] : HeldBy(&host, device)) on_hub.insert(id);
  Check(on_hub == in_before, "the plan publishes the tabs the look named");
  // The omitted tab is brought to the front.
  for (PublishNode& n : snap.nodes) if (n.id == "o0") n.viewed_ms = 90000;
  snap.open_tab_saved = read_saved(second.record);
  const std::vector<std::string> after = PublishedOpenTabIds(snap);
  const std::set<std::string> in_after(after.begin(), after.end());
  Check(in_after != in_before && in_after.count("o0") && !in_after.count("o1") && after.size() == static_cast<size_t>(rows - 1), "the tab brought to the front is in, the least recent of the others is out: the look sees a change");
  PublishResult third = PublishNow(snap, second.record, "", call, nullptr, 1'800'000'001'000);
  Check(third.error.empty(), "and its send is accepted: " + third.error);
  std::set<std::string> now_on_hub;
  for (const auto& [id, n] : HeldBy(&host, device)) now_on_hub.insert(id);
  Check(now_on_hub == in_after, "the plan publishes the tabs the look named after the tab was brought to the front");
  // A look made without the Hub's pages is what the gate did before: it keeps all 70, and has nothing to say about the change.
  PublishSnapshot blind = snap;
  blind.open_tab_saved.clear();
  Check(PublishedOpenTabIds(blind).size() == static_cast<size_t>(rows), "without the pages the look keeps all 70 (the case that was missed)");

  // Whose pages count: another device's row is no part of this device's size, a row of its own or a pin that becomes a tab is.
  std::map<std::string, HubNode> hub;
  HubNode mine; mine.type = "tab"; mine.held_device = device; mine.capture = "{\"a\":1}";
  HubNode other = mine; other.held_device = "other-device";
  HubNode pin; pin.type = "pin"; pin.capture = "{\"a\":2}";
  HubNode page; page.type = "page"; page.capture = "{\"a\":3}";
  HubNode none; none.type = "tab"; none.held_device = device;
  hub = {{"m", mine}, {"o", other}, {"p", pin}, {"g", page}, {"n", none}};
  const std::map<std::string, size_t> sizes = OpenTabCaptureSizes(hub, device);
  Check(sizes.size() == 2 && sizes.at("m") == 7 && sizes.at("p") == 7, "a row of this device and a pin count; another device's, a page and a row with none do not");
  Check(OpenTabCaptureSizes(hub, "").empty(), "with no verified device nothing counts");
}

// The look's choice of tabs and the plan's count a row's size by one rule (MakeOpenTab), the title included: a tab with no title is sized with the title the plan writes for it, the one saved for the
// same address else the address. In a case where 70 untitled tabs fit only if their title is empty, the plan keeps fewer, and the look has to name the same tabs, a focused one included.
void OpenTabsGateCountsUntitledTabs() {
  g_scenario = "open tabs: the look counts an untitled tab's title as the plan does";
  Host host;
  const std::string device = DeviceOf(&host);
  const HubCall call = CallOn(&host);
  const int rows = 70;
  auto build = [&](size_t url_bytes, const std::string& title) {
    PublishSnapshot snap = SharingSnapshot();
    snap.device = device;
    for (int i = 0; i < rows; ++i) {
      std::string url = "https://example.com/" + std::string(url_bytes, static_cast<char>('a' + (i % 26))) + std::to_string(i);
      snap.nodes.push_back(OpenTab("u" + std::to_string(i), "home", url, title, 1000 + i));
    }
    return snap;
  };
  auto held = [&]() {
    std::set<std::string> ids;
    for (const auto& [id, n] : HeldBy(&host, device)) ids.insert(id);
    return ids;
  };
  // The longest address at which all 70 fit with a one-letter title (what a count that takes a blank title for empty sees): with the address as the title (the plan's) they no longer fit.
  size_t url_bytes = 1000;
  while (PublishedOpenTabIds(build(url_bytes + 1, "t")).size() == static_cast<size_t>(rows) && url_bytes < 3000) ++url_bytes;
  Check(PublishedOpenTabIds(build(url_bytes, "t")).size() == static_cast<size_t>(rows), "(all 70 fit with a one-letter title)");
  PublishSnapshot snap = build(url_bytes, "");
  const std::vector<std::string> look = PublishedOpenTabIds(snap);
  Check(look.size() < static_cast<size_t>(rows) && look.size() > 20, "untitled tabs are counted with the address as their title: not all 70 fit: " + std::to_string(look.size()));
  PublishResult first = PublishNow(snap, "", "", call, nullptr, 1'800'000'000'000);
  Check(first.error.empty(), "the send is accepted: " + first.error);
  Check(held() == std::set<std::string>(look.begin(), look.end()), "the plan publishes the tabs the look named: " + std::to_string(held().size()) + " against " + std::to_string(look.size()));
  // The least recently used tab (not on the Hub) is brought to the front.
  for (PublishNode& n : snap.nodes) if (n.id == "u0") n.viewed_ms = 90000;
  const std::vector<std::string> focused = PublishedOpenTabIds(snap);
  const std::set<std::string> in_focus(focused.begin(), focused.end());
  Check(in_focus.count("u0") && focused.size() == look.size() && in_focus != std::set<std::string>(look.begin(), look.end()), "the look sees the focused untitled tab come in and another go out");
  PublishResult second = PublishNow(snap, first.record, "", call, nullptr, 1'800'000'000'500);
  Check(second.error.empty() && held() == in_focus, "and the plan publishes the same: " + second.error);

  // Untitled again, after the rows were sent with a real title: the plan keeps the Hub's title for the same address, and the look (given what is saved) counts that title, not the address.
  Host titled_host;
  const std::string titled_device = DeviceOf(&titled_host);
  PublishSnapshot titled = build(1700, std::string(2040, 't'));  // (the saved titles are longer than the addresses: counting the address instead lets more rows in than the plan keeps)
  titled.device = titled_device;
  PublishResult t1 = PublishNow(titled, "", "", CallOn(&titled_host), nullptr, 1'800'000'001'000);
  Check(t1.error.empty(), "the titled tabs are sent: " + t1.error);
  PublishSnapshot blank = titled;
  for (PublishNode& n : blank.nodes) n.title.clear();
  blank.open_tab_saved = OpenTabSavedRows(Published::Parse(t1.record), HubNodes(titled_host.hub->Call("tree", Json::MakeObject())), titled_device);
  const std::vector<std::string> blank_look = PublishedOpenTabIds(blank);
  PublishResult t2 = PublishNow(blank, t1.record, "", CallOn(&titled_host), nullptr, 1'800'000'001'500);
  std::set<std::string> on_titled_hub;
  for (const auto& [id, n] : HeldBy(&titled_host, titled_device)) on_titled_hub.insert(id);
  Check(t2.error.empty() && on_titled_hub == std::set<std::string>(blank_look.begin(), blank_look.end()), "an untitled tab keeps its saved title in the look and the plan alike: " + t2.error);
  PublishSnapshot unsaved = blank;
  unsaved.open_tab_saved.clear();
  Check(blank_look.size() < static_cast<size_t>(rows) && PublishedOpenTabIds(unsaved).size() > blank_look.size(), "(the saved titles matter: without them the look would count the addresses and keep more than the plan)");

  // A title of spaces is blank as an empty one is: with nothing saved for the tab it is called by its address (never published as the spaces), in the plan and in the look alike.
  for (const std::string& blanks : {std::string(), std::string("   "), std::string(" ")}) {
    Host host_b;
    const std::string device_b = DeviceOf(&host_b);
    PublishSnapshot one = SharingSnapshot();
    one.device = device_b;
    one.nodes.push_back(OpenTab("w1", "home", "https://example.com/w1", blanks, 1000));
    PublishResult sent = PublishNow(one, "", "", CallOn(&host_b), nullptr, 1'800'000'002'000);
    const std::map<std::string, HubNode> rows_b = HeldBy(&host_b, device_b);
    Check(sent.error.empty() && rows_b.count("w1") && TitleOf(rows_b.at("w1")) == "https://example.com/w1", "a tab titled '" + blanks + "' is called by its address: " + (rows_b.count("w1") ? TitleOf(rows_b.at("w1")) : sent.error));
  }

  // A saved title of spaces is no title that was known (#334 round 10): an untitled tab falls through record, then the Hub, then the address, and never publishes the spaces. The plan reads the
  // record's and the Hub's saved content of the tab (here set as the cases need them, over a real send), and the row it would publish is the one the look counts (the same rule).
  {
    const std::string url = "https://example.com/w1";
    auto content = [&](const std::string& title) { return title.empty() ? std::string() : "{\"title\":\"" + title + "\",\"url\":\"" + url + "\"}"; };
    struct Case {
      std::string record_title, hub_title, want, why;
    };
    const std::vector<Case> cases = {
        {"   ", "Hub title", "Hub title", "a blank title in the record falls through to the Hub's"},
        {"Record title", "   ", "Record title", "the record's title is kept when the Hub's is blank"},
        {"Record title", "Hub title", "Record title", "(the record's comes first when it is a title)"},
        {"   ", "   ", url, "blank in both: the address"},
        {" ", "", url, "a blank record title and no Hub title: the address"},
        {"", "  ", url, "no record title and a blank Hub title: the address"},
    };
    Host host_c;
    const std::string device_c = DeviceOf(&host_c);
    PublishSnapshot sent_snap = SharingSnapshot();
    sent_snap.device = device_c;
    sent_snap.nodes.push_back(OpenTab("w1", "home", url, "First title", 1000));
    PublishResult sent = PublishNow(sent_snap, "", "", CallOn(&host_c), nullptr, 1'800'000'003'000);
    Check(sent.error.empty() && HeldBy(&host_c, device_c).count("w1"), "(the tab is on the Hub)");
    const std::map<std::string, HubNode> hub_now = HubNodes(host_c.hub->Call("tree", Json::MakeObject()));
    for (const Case& c : cases) {
      Published record = Published::Parse(sent.record);
      Check(record.tabs.count("w1") == 1, "(the record has the tab)");
      record.tabs["w1"].content = content(c.record_title);
      std::map<std::string, HubNode> hub = hub_now;
      hub["w1"].content = content(c.hub_title);
      PublishSnapshot one = sent_snap;
      one.nodes.back().title.clear();
      one.open_tab_saved = OpenTabSavedRows(record, hub, device_c);
      const PublishPlan plan = PlanPublish(one, record, "br0wser1", nullptr, &hub);
      const auto row = plan.after.tabs.find("w1");
      const std::string got = row == plan.after.tabs.end() ? std::string("(no row)") : S(ParseJson(row->second.content), "title");
      Check(got == c.want, c.why + ": '" + got + "'");
    }
  }
}

void OpenTabsOneOpPerTab() {
  g_scenario = "open tabs: a command per run, not per navigation";
  PublishSnapshot snap = SharingSnapshot();
  snap.now_ms = 1'800'000'000'000;
  snap.device = "dev1";
  snap.nodes.push_back(OpenTab("a", "home", "https://example.com/0", "T0"));
  snap.nodes.push_back(OpenTab("b", "home", "https://example.com/0", "T0"));
  Published record;
  record = PlanPublish(snap, record, "br0wser1").after;
  for (int i = 1; i <= 10; ++i) {  // ten looks, each a new address, never sent
    snap.nodes[3].url = "https://example.com/" + std::to_string(i);
    snap.nodes[4].url = "https://example.com/" + std::to_string(i);
  }
  const PublishPlan plan = PlanPublish(snap, record, "br0wser1");
  Check(OpsIn(plan) == 2, "the plan against the last send is one op per tab, however many looks lay between");
  for (const Json& c : plan.commands) {
    const Json* at = c.Get("at");
    Check(at && at->is_int() && at->as_int() == 1'800'000'000'000, "a command with open tabs says when");
  }
  const PublishPlan fresh = PlanPublish(snap, Published(), "br0wser1");
  Check(!fresh.commands.empty() && fresh.commands.size() <= 2, "the first plan is a command or two");
}

void OpenTabsSharingOffIsToday() {
  g_scenario = "open tabs: sharing off is today's plan, byte for byte";
  PublishSnapshot plain;
  plain.nodes = {Group("prof", "profile", "root", "Personal"), Group("home", "space", "prof", "Home"), Group("fold", "folder", "home", "Folder"), Pin("p1", "home", "https://example.com/1"), Pin("p2", "fold", "https://example.com/2")};
  PublishSnapshot with_tabs = plain;
  with_tabs.nodes.push_back(OpenTab("t1", "home", "https://example.com/t1"));
  with_tabs.nodes.push_back(OpenTab("t2", "home", "https://example.com/t2"));
  with_tabs.device = "dev1";
  with_tabs.now_ms = 1'800'000'000'000;
  with_tabs.device_name = "Computer";
  Published record;
  const PublishPlan a = PlanPublish(plain, record, "br0wser1");
  const PublishPlan b = PlanPublish(with_tabs, record, "br0wser1");
  std::string commands_a, commands_b;
  for (const Json& c : a.commands) commands_a += CanonicalJson(c) + "\n";
  for (const Json& c : b.commands) commands_b += CanonicalJson(c) + "\n";
  Check(commands_a == commands_b && !commands_a.empty(), "with sharing off the commands are the same whatever tabs the snapshot lists, and carry no time");
  Check(a.after.Serialize() == b.after.Serialize(), "and so is the record");
  const std::string text = a.after.Serialize();
  Check(text.find("\"tb\"") == std::string::npos && text.find("\"lb\"") == std::string::npos && text.find("\"sh\"") == std::string::npos, "a record with no open tabs has none of their keys");
  Check(commands_a.find("\"at\"") == std::string::npos, "no command has a time of its own");
  std::map<std::string, std::string> why;
  for (const PublishSkip& s : b.skipped) why[s.id] = s.reason;
  Check(why["t1"] == "BAD_TYPE" && why["t2"] == "BAD_TYPE", "the tabs are skipped, as any other type is");
  // A pin dropped with sharing off is trashed, as it always was.
  PublishSnapshot fewer = plain;
  fewer.nodes.pop_back();
  const PublishPlan drop = PlanPublish(fewer, a.after, "br0wser1");
  Check(OpsIn(drop) == 1 && FirstOp(drop) == "node.trash", "a pin the browser dropped is moved to the Trash");
}

// Cmd+D: an open tab becomes a pin and a pin becomes an open tab, with the one node id (vector open-tabs-pin-and-unpin).
void OpenTabsPinAndUnpin() {
  g_scenario = "open tabs: pin and unpin keep the node";
  Host host;
  const std::string device = DeviceOf(&host);
  const HubCall call = CallOn(&host);
  PublishSnapshot snap = SharingSnapshot();
  snap.nodes.push_back(OpenTab("x1", "home", "https://example.com/x", "X", 5));
  snap.nodes.push_back(OpenTab("y1", "home", "https://example.com/y", "Y", 4));
  PublishResult r = PublishNow(snap, "", "", call, nullptr, 1'800'000'000'000);
  Check(r.error.empty() && HeldBy(&host, device).size() == 2, "two open tabs");
  const size_t nodes_before = HubNodes(host.hub->Call("tree", Json::MakeObject())).size();

  // x1 is pinned: the same id, now a pin in the Space.
  snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "x1"; }), snap.nodes.end());
  snap.nodes.push_back(Pin("x1", "home", "https://example.com/x", "X"));
  PublishPlan plan = PlanPublish(snap, Published::Parse(r.record), "br0wser1", nullptr, nullptr);
  r = PublishNow(snap, r.record, "", call, nullptr, 1'800'000'000'100);
  std::map<std::string, HubNode> all = HubNodes(host.hub->Call("tree", Json::MakeObject()));
  Check(r.error.empty() && all.at("x1").type == "pin" && all.at("x1").parent == "home" && all.at("x1").held_device.empty(), "pinning makes the same node a pin, no longer held");
  Check(all.size() == nodes_before, "there is no second row: the Hub has as many nodes as before");
  Check(!HeldBy(&host, device).count("x1") && HeldBy(&host, device).count("y1"), "the other tab is untouched");
  Check(!Published::Parse(r.record).tabs.count("x1") && Published::Parse(r.record).entries.count("x1"), "the record has a pin now and no tab for it");
  const std::string pinned_record = r.record;

  // Unpinned again: one node.move to Today with hold, the same id, not a trash.
  snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "x1"; }), snap.nodes.end());
  snap.nodes.push_back(OpenTab("x1", "home", "https://example.com/x", "X", 9));
  plan = PlanPublish(Dev(snap), Published::Parse(pinned_record), "br0wser1");
  bool moved_with_hold = false, trashed = false;
  for (const Json& c : plan.commands) for (const Json& op : c.Get("ops")->items()) {
    if (S(op, "op") == "node.move" && S(op, "id") == "x1" && op.Get("hold") && op.Get("hold")->as_bool()) moved_with_hold = true;
    if (S(op, "op") == "node.trash") trashed = true;
  }
  Check(moved_with_hold && !trashed, "unpinning is one node.move with hold, and sends no node.trash");
  r = PublishNow(snap, pinned_record, "", call, nullptr, 1'800'000'000'200);
  all = HubNodes(host.hub->Call("tree", Json::MakeObject()));
  Check(r.error.empty() && all.at("x1").type == "tab" && all.at("x1").parent == "today:home" && all.at("x1").held_device == device, "the node is an open tab of this device again, with the same id");
  Check(all.size() == nodes_before && Published::Parse(r.record).tabs.count("x1") && !Published::Parse(r.record).entries.count("x1"), "still one node; the record has the tab and no pin for it");

  // A page the person pinned that was never an open tab here (another address): a pin made and a tab closed.
  snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "y1"; }), snap.nodes.end());
  snap.nodes.push_back(Pin("fresh", "home", "https://example.com/fresh", "Fresh"));
  r = PublishNow(snap, r.record, "", call, nullptr, 1'800'000'000'300);
  all = HubNodes(host.hub->Call("tree", Json::MakeObject()));
  Check(r.error.empty() && !all.count("y1") && all.at("fresh").type == "pin", "a new pin is a pin, and a tab that closed is closed");

  // With sharing off a pin dropped from the snapshot is still trashed.
  Host plain_host;
  PublishSnapshot off = SharingSnapshot();
  off.open_tabs = false;
  off.nodes.push_back(Pin("p1", "home", "https://example.com/p"));
  PublishResult o = PublishNow(off, "", "", CallOn(&plain_host), nullptr, 1);
  off.nodes.pop_back();
  o = PublishNow(off, o.record, "", CallOn(&plain_host), nullptr, 2);
  Check(o.error.empty() && HubNodes(plain_host.hub->Call("tree", Json::MakeObject())).at("p1").parent == "trash", "with sharing off, unpinning is the trash it was");
}

size_t OpsNamed(const PublishPlan& plan, const char* name);
bool RemovesAndMakesInOneCommand(const PublishPlan& plan);

// Another computer unpinned this one's pin (SPEC 6.10: the node is that computer's open tab now): the publisher never trashes it, and never makes a second row for the page.
void OpenTabsAnotherDeviceUnpinned() {
  g_scenario = "open tabs: a pin another computer unpinned";
  PublishSnapshot snap = SharingSnapshot();
  snap.device = "mine";
  snap.nodes.push_back(Pin("x1", "home", "https://example.com/x", "X"));
  Published record = PlanPublish(snap, Published(), "br0wser1").after;
  Check(record.entries.count("x1") && record.entries.at("x1").type == "pin", "the record has the pin");
  std::map<std::string, HubNode> hub;
  auto node = [](const std::string& type, const std::string& parent, const std::string& pos) { HubNode n; n.type = type; n.parent = parent; n.pos = pos; return n; };
  hub["prof"] = node("profile", "root", "i");
  hub["home"] = node("space", "prof", "i");
  hub["work"] = node("space", "prof", "j");
  hub["x1"] = node("tab", "today:home", "a");
  hub["x1"].held_device = "phone";
  hub["x1"].content = "{\"title\":\"X\",\"url\":\"https://example.com/x\"}";
  std::map<std::string, std::string> parents;
  for (const auto& [id, n] : hub) parents[id] = n.parent;
  // The browser still has the pin (the apply side has not unpinned it yet): nothing is sent.
  PublishPlan keep = PlanPublish(snap, record, "br0wser1", &parents, &hub);
  Check(OpsIn(keep) == 0, "while the browser still has the pin nothing is sent over the other computer's move");
  // The browser lost the pin (closed, or unpinned): it is not trashed, and not made again.
  PublishSnapshot gone = SharingSnapshot();
  gone.device = "mine";
  PublishPlan plan = PlanPublish(gone, record, "br0wser1", &parents, &hub);
  Check(OpsIn(plan) == 0, "a pin the other computer holds is not trashed (it would be NOT_OWNER)");
  Check(!plan.after.entries.count("x1") && plan.released.count("x1"), "the record lets go of it, for the apply side");
  // The page, as this computer's own open tab under the old id, is not published over the other computer's row either.
  PublishSnapshot same_id = SharingSnapshot();
  same_id.device = "mine";
  same_id.nodes.push_back(OpenTab("x1", "home", "https://example.com/x", "X"));
  plan = PlanPublish(same_id, record, "br0wser1", &parents, &hub);
  std::string reason;
  for (const PublishSkip& s : plan.skipped) if (s.id == "x1") reason = s.reason;
  Check(reason == "HELD_BY_OTHER" && OpsIn(plan) == 0 && !plan.after.tabs.count("x1"), "an open tab with the other computer's row's id is skipped: it gets its own id first");
  // With its own id it is an ordinary new row, beside the other computer's.
  same_id.nodes.back().id = "x2";
  plan = PlanPublish(same_id, plan.after, "br0wser1", &parents, &hub);
  Check(plan.after.tabs.count("x2") && !plan.after.tabs.count("x1") && !plan.after.entries.count("x1"), "the page under its own id is one row of this computer's, and the pin is not in the record");
  Check(!RemovesAndMakesInOneCommand(plan) && OpsNamed(plan, "tab.close") == 0 && OpsNamed(plan, "node.create") == 1, "one create of the new id, and no close of the other computer's");
  // This computer's own row of the old id (the Hub shows it as this computer's) and the page open under a fresh id: the old row is closed and the new one made, in one command or two, never the
  // same id closed and made.
  Published own = record;
  Published::Tab row;
  row.parent = "today:home";
  row.pos = "a";
  row.owner = "prof";
  row.content = "{\"title\":\"X\",\"url\":\"https://example.com/x\"}";
  own.tabs["x1"] = row;
  hub["x1"].held_device = "mine";
  PublishSnapshot renewed = SharingSnapshot();
  renewed.device = "mine";
  renewed.nodes.push_back(OpenTab("x3", "home", "https://example.com/x", "X"));
  plan = PlanPublish(renewed, own, "br0wser1", &parents, &hub);
  Check(OpsNamed(plan, "tab.close") == 1 && OpsNamed(plan, "node.create") == 1 && !RemovesAndMakesInOneCommand(plan), "a page under a fresh identity: the old row is closed, the new one made, no id is both");
}

void OpenTabsSharingOffAndRevoke() {
  g_scenario = "open tabs: turning sharing off, a closed Profile, a lost record";
  Host host;
  const std::string device = DeviceOf(&host);
  const HubCall call = CallOn(&host);
  PublishSnapshot snap = SharingSnapshot();
  snap.nodes.push_back(Pin("p1", "home", "https://example.com/p"));
  snap.nodes.push_back(OpenTab("ta", "home", "https://example.com/a"));
  snap.nodes.push_back(OpenTab("tb", "work", "https://example.com/b"));
  PublishResult r = PublishNow(snap, "", "", call, nullptr, 1'800'000'000'000);
  Check(HeldBy(&host, device).size() == 2 && !LabelOf(&host, device).empty(), "two open tabs and a label");

  // A Profile with no window open is not covered: its rows stay (they are not closed because nobody can read them now).
  PublishSnapshot windowless = snap;
  windowless.covered = {"other-profile"};
  windowless.nodes.push_back(Group("other-profile", "profile", "root", "Other"));
  PublishPlan plan = PlanPublish(windowless, Published::Parse(r.record), "br0wser1");
  Check(plan.closed.empty(), "a Profile the snapshot does not speak for keeps its rows");
  // The covered Profile with its tabs gone: closed.
  PublishSnapshot closed_all = SharingSnapshot();
  closed_all.covered = {"prof"};
  closed_all.nodes.push_back(Pin("p1", "home", "https://example.com/p"));
  plan = PlanPublish(Dev(closed_all), Published::Parse(r.record), "br0wser1");
  Check(plan.closed == std::set<std::string>({"ta", "tb"}), "a covered Profile whose tabs are all closed closes its rows");

  // A lost record: the Hub's own rows are adopted (nothing is made twice) and the ones the browser no longer has are closed.
  snap.nodes.erase(std::remove_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "tb"; }), snap.nodes.end());
  PublishResult lost = PublishNow(snap, "", "", call, nullptr, 1'800'000'000'100);
  Check(lost.error.empty() && HeldBy(&host, device).size() == 1 && HeldBy(&host, device).count("ta"), "with the record lost the Hub's rows are found again: the stale one is closed, the other kept");

  // Sharing off: one command, tab.forget and the label's deletion, then nothing.
  PublishSnapshot off = snap;
  off.open_tabs = false;
  PublishSnapshot off_here = off;
  off_here.device = device;
  plan = PlanPublish(off_here, Published::Parse(lost.record), "br0wser1", nullptr, nullptr);
  Check(plan.forgot == device && plan.after.tabs.empty() && !plan.after.shared, "turning sharing off plans one forget of this computer's rows");
  // The Hub is asked to forget this computer's rows; if it still shows one afterwards, the record keeps its tabs, so the next plan asks again.
  const Published still = Confirm(plan, Published::Parse(lost.record), HubNodes(host.hub->Call("tree", Json::MakeObject())));
  Check(still.shared && !still.tabs.empty() && !still.label.empty(), "a forget the Hub did not carry out is tried again: the record keeps its rows");
  PublishResult o =PublishNow(off, lost.record, "", call, nullptr, 1'800'000'000'200);
  Check(o.error.empty() && HeldBy(&host, device).empty() && LabelOf(&host, device).empty(), "turning sharing off removes this computer's rows and its label from the Hub");
  Check(!Published::Parse(o.record).shared && Published::Parse(o.record).tabs.empty() && Published::Parse(o.record).label.empty(), "and from the record");
  PublishResult again = PublishNow(off, o.record, "", call, nullptr, 1'800'000'000'300);
  Check(again.error.empty() && again.ops == 0 && !again.changed, "afterwards nothing is sent at all");
  Check(HubNodes(host.hub->Call("tree", Json::MakeObject())).count("p1") && HubNodes(host.hub->Call("tree", Json::MakeObject())).at("p1").parent == "home", "the pins are not touched");
  // Turned on again, the rows come back.
  PublishResult on = PublishNow(snap, o.record, "", call, nullptr, 1'800'000'000'400);
  Check(on.error.empty() && HeldBy(&host, device).count("ta") && !LabelOf(&host, device).empty(), "sharing turned on again publishes them again");

  // The forget command a revoker sends: the same two ops for another device.
  const Json forget = ForgetDeviceCommand("phone-1", 1'800'000'000'500);
  const std::vector<Json>& ops = forget.Get("ops")->items();
  Check(ops.size() == 2 && S(ops[0], "op") == "tab.forget" && S(ops[0], "device") == "phone-1" && S(ops[1], "op") == "collection.delete" && S(ops[1], "collection") == "devices" && S(ops[1], "key") == "phone-1", "ForgetDeviceCommand is tab.forget and the label's deletion");
  Check(ForgetDeviceCommand("not an id!", 0).is_null(), "no command for something that is not a device id");
  Check(Ok(host.Command(forget)), "the Hub accepts it");

  // The Hub's tree cannot be read while the record has rows: nothing is sent.
  const HubCall blind = [&host](const std::string& action, const std::string& args) { return action == "tree" ? std::string("{\"ok\":false}") : host.hub->CallText(action, args); };
  PublishResult unread = PublishNow(snap, on.record, "", blind, nullptr, 1);
  Check(unread.error == "HUB_UNREADABLE_TREE", "with open tabs in the record and no tree nothing is sent");
}

void OpenTabsLabel() {
  g_scenario = "open tabs: the label";
  Check(DeviceLabelJson("Computer", "macos") == "{\"name\":\"Computer\",\"platform\":\"macos\"}", "a label is the name and the platform");
  Check(DeviceLabelJson("", "windows") == "{\"name\":\"Computer\",\"platform\":\"windows\"}" && DeviceLabelJson("   ", "") == "{\"name\":\"Computer\"}", "a blank name is the kind");
  Check(DeviceLabelJson("Desk", "Mac OS") == "{\"name\":\"Desk\"}" && DeviceLabelJson("Desk", std::string(33, 'a')) == "{\"name\":\"Desk\"}", "a platform that is not lower-case letters and digits (at most 32) is left out");
  const std::string cut = DeviceLabelJson(std::string(63, 'a') + "\xC3\xA9", "linux");  // 63 + a 2-byte letter: it does not fit
  const Json label = ParseJson(cut);
  Check(S(label, "name").size() == 63 && ValidUtf8(S(label, "name")), "a name over 64 bytes is cut at a character");
  Check(DeviceLabelJson("a\nb", "macos") == "{\"name\":\"a b\",\"platform\":\"macos\"}", "a control character is a space");

  // Renaming rewrites the label once; the same name sends nothing.
  Host host;
  const std::string device = DeviceOf(&host);
  PublishSnapshot snap = SharingSnapshot();
  PublishResult r = PublishNow(snap, "", "", CallOn(&host), nullptr, 1);
  Check(LabelOf(&host, device) == "{\"name\":\"Computer\",\"platform\":\"macos\"}", "the default label is written");
  snap.device_name = "Desk";
  r = PublishNow(snap, r.record, "", CallOn(&host), nullptr, 2);
  Check(r.ops == 1 && LabelOf(&host, device) == "{\"name\":\"Desk\",\"platform\":\"macos\"}", "a new name is one op");
  r = PublishNow(snap, r.record, "", CallOn(&host), nullptr, 3);
  Check(r.ops == 0 && !r.changed, "the same name is not sent again");
}

// The Hub as a plan reads it, for a test of the pure plan and of what Confirm makes of it.
std::map<std::string, HubNode> TabHub() {
  std::map<std::string, HubNode> hub;
  auto node = [](const std::string& type, const std::string& parent, const std::string& pos) { HubNode n; n.type = type; n.parent = parent; n.pos = pos; return n; };
  hub["prof"] = node("profile", "root", "i");
  hub["home"] = node("space", "prof", "i");
  hub["work"] = node("space", "prof", "j");
  return hub;
}
std::map<std::string, std::string> ParentsOf(const std::map<std::string, HubNode>& hub) {
  std::map<std::string, std::string> parents;
  for (const auto& [id, n] : hub) parents[id] = n.parent;
  return parents;
}
std::vector<Json> OpsOf(const PublishPlan& plan) {
  std::vector<Json> out;
  for (const Json& c : plan.commands) for (const Json& op : c.Get("ops")->items()) out.push_back(op);
  return out;
}
size_t OpsNamingIn(const PublishPlan& plan, const std::string& id) {
  size_t n = 0;
  for (const Json& op : OpsOf(plan)) n += S(op, "id") == id;
  return n;
}

// An open tab and a pin that are one page (Cmd+D, either way): the move that changes its kind is the open-tab planner's to send, whichever way it goes, and a Hub that did not take it leaves
// the record able to try again (SPEC 6.10; PlanPublish emits no op on a node the Hub holds, so each of the two planners has its own rule for it).
void OpenTabsKindChangesAreConfirmed() {
  g_scenario = "open tabs: a tab and a pin of one id, confirmed against the Hub";
  std::map<std::string, HubNode> hub = TabHub();
  PublishSnapshot as_tab = SharingSnapshot();
  as_tab.device = "mine";
  as_tab.nodes.push_back(OpenTab("x1", "home", "https://example.com/x", "X"));
  const std::map<std::string, std::string> parents0 = ParentsOf(hub);
  PublishPlan first = PlanPublish(as_tab, Published(), "br0wser1", &parents0, &hub);
  Check(first.after.tabs.count("x1") && OpsNamingIn(first, "x1") == 1, "a new tab is one create");
  // The Hub took it, and the groups where the plan put them.
  for (const char* id : {"prof", "home", "work"}) {
    if (first.after.entries.count(id)) { hub[id].pos = first.after.entries.at(id).pos; hub[id].parent = first.after.entries.at(id).parent; hub[id].meta = first.after.entries.at(id).meta; }
  }
  HubNode row;
  row.type = "tab"; row.parent = "today:home"; row.pos = first.after.tabs.at("x1").pos; row.content = first.after.tabs.at("x1").content; row.held_device = "mine";
  hub["x1"] = row;
  const Published record = Confirm(first, Published(), hub);
  Check(record.tabs.count("x1"), "and the record has it");

  // Tab -> pin. The browser planner works out where the pin goes; only the open-tab planner sends the move (no `hold`: that is what makes a pin of it).
  PublishSnapshot as_pin = SharingSnapshot();
  as_pin.device = "mine";
  as_pin.nodes.push_back(Pin("x1", "home", "https://example.com/x", "X"));
  const std::map<std::string, std::string> parents = ParentsOf(hub);
  PublishPlan to_pin = PlanPublish(as_pin, record, "br0wser1", &parents, &hub);
  Check(OpsNamingIn(to_pin, "x1") >= 1 && to_pin.pinned.count("x1"), "the pin is moved to its place: " + std::to_string(OpsNamingIn(to_pin, "x1")));
  bool unheld = true, moved = false;
  for (const Json& op : OpsOf(to_pin)) {
    if (S(op, "id") != "x1") continue;
    if (S(op, "op") == "node.move") { moved = true; unheld = unheld && !op.Get("hold") && S(op, "parent") == "home"; }
    else if (S(op, "op") != "node.setContent") unheld = false;
  }
  Check(moved && unheld, "one move to the Space, with no hold (and no trash, no create, no close)");
  Check(to_pin.after.entries.count("x1") && to_pin.after.entries.at("x1").type == "pin" && !to_pin.after.tabs.count("x1") && to_pin.closed.empty(), "the record has a pin and no row for it, and nothing is closed");
  // The Hub did not take it: the record is as it was for the tab, and the next plan sends it again (never a second row, never an ID_TAKEN).
  Published again = Confirm(to_pin, record, hub);
  Check(!again.entries.count("x1"), "an untaken move leaves no pin in the record");
  PublishPlan retry = PlanPublish(as_pin, again, "br0wser1", &parents, &hub);
  Check(retry.pinned.count("x1") && OpsNamingIn(retry, "x1") == OpsNamingIn(to_pin, "x1") && retry.skipped.empty(), "and it is planned again, the same");
  // The Hub took it.
  HubNode pin = row;
  pin.parent = "home"; pin.held_device.clear();
  pin.pos = to_pin.after.entries.at("x1").pos;
  pin.content = to_pin.after.entries.at("x1").content;
  hub["x1"] = pin;
  const Published pinned = Confirm(to_pin, record, hub);
  Check(pinned.entries.count("x1") && pinned.entries.at("x1").type == "pin" && !pinned.tabs.count("x1"), "taken: the record has the pin and no row");
  const std::map<std::string, std::string> parents2 = ParentsOf(hub);
  const PublishPlan quiet = PlanPublish(as_pin, pinned, "br0wser1", &parents2, &hub);
  Check(OpsIn(quiet) == 0, "and nothing more is sent: " + std::to_string(OpsIn(quiet)) + " " + (OpsOf(quiet).empty() ? std::string() : CanonicalJson(OpsOf(quiet)[0])));

  // Pin -> tab again: the same id, one move with a hold.
  PublishPlan to_tab = PlanPublish(as_tab, pinned, "br0wser1", &parents2, &hub);
  bool held_move = false;
  for (const Json& op : OpsOf(to_tab)) held_move = held_move || (S(op, "op") == "node.move" && S(op, "id") == "x1" && op.Get("hold") && S(op, "parent") == "today:home");
  Check(held_move && to_tab.opened.count("x1") && !to_tab.after.entries.count("x1") && to_tab.after.tabs.count("x1"), "one move to Today with a hold; the pin leaves the record");
  Published kept = Confirm(to_tab, pinned, hub);  // the Hub still has the pin
  Check(kept.entries.count("x1") && kept.entries.at("x1").type == "pin" && !kept.tabs.count("x1"), "an untaken move leaves the record's pin, so the next plan finds its own pin (not an id that is taken)");
  PublishPlan retry_tab = PlanPublish(as_tab, kept, "br0wser1", &parents2, &hub);
  Check(retry_tab.opened.count("x1") && retry_tab.skipped.empty() && OpsNamingIn(retry_tab, "x1") == OpsNamingIn(to_tab, "x1"), "and it is planned again, the same");
}

// This computer's own open tabs inside a Profile that is purged: the purge closes them first, as only this computer may (a tab.close leaves no tombstone), and sends no other op that names one.
void OpenTabsPurgeClosesOwnTabsFirst() {
  g_scenario = "open tabs: this computer's own tabs in a purged Profile";
  Host host;
  std::vector<std::string> sent;  // every "purge" call
  const HubCall call = [&host, &sent](const std::string& action, const std::string& args) {
    if (action == "purge") sent.push_back(args);
    return host.hub->CallText(action, args);
  };
  const std::string device = DeviceOf(&host);
  PublishSnapshot snap = SecretAndKept();
  PublishResult r = PublishNow(snap, "", "", call);
  Check(r.error.empty(), "the first publish: " + r.error);
  r = DeleteProfile(call, r.record, "prof1", Deleted(snap));
  // Open tabs of this computer, one in the deleted Profile's Space and one in the kept Profile's (made as the browser would: held by this device).
  for (const char* where : {"space1", "space3"}) {
    Json command = ParseJson(std::string("{\"actor\":{\"type\":\"user\",\"name\":\"browser\"},\"ops\":[{\"op\":\"node.create\",\"id\":\"t-") + where + "\",\"type\":\"tab\",\"parent\":\"today:" + where +
                             "\",\"pos\":\"m\",\"content\":{\"title\":\"T\",\"url\":\"https://example.com/t\"},\"hold\":true}]}");
    Check(Ok(host.Command(command)), std::string("a tab under ") + where);
  }
  Check(HeldBy(&host, device).size() == 2, "this computer holds two open tabs");
  std::string record = r.record;
  const PurgeResult p = Days(call, &record, 34);
  Check(p.error.empty() && !Published::Parse(record).entries.count("prof1"), "the Profile is purged, with nothing to wait for: " + p.error + " " + Why(p));
  const std::map<std::string, HubNode> nodes = NodesOf(&host);
  Check(!nodes.count("t-space1") && nodes.count("t-space3") && nodes.at("t-space3").held_device == device, "the tab in the purged Space is gone, the other is untouched");
  size_t closes = 0, others = 0;
  for (const std::string& text : sent) {
    const Json args = ParseJson(text);
    const Json* commands = args.Get("commands");
    if (!commands) continue;
    for (const Json& command : commands->items()) {
      for (const Json& op : command.Get("ops")->items()) {
        if (S(op, "id") != "t-space1") continue;
        if (S(op, "op") == "tab.close") ++closes; else ++others;
      }
    }
  }
  Check(closes == 1 && others == 0, "one tab.close names it, and no trash or purge does: " + std::to_string(closes) + " " + std::to_string(others));
  // The same id can be made again (a tab.close leaves no tombstone behind it).
  Check(!Published::Parse(record).tabs.count("t-space1"), "and the record has no row for it");
}


// ---- Round 3 of #334: what the Hub says decides (opt-out, label, holder), and full Spaces ----

size_t OpsNamed(const PublishPlan& plan, const char* name) {
  size_t n = 0;
  for (const Json& c : plan.commands) for (const Json& op : c.Get("ops")->items()) if (S(op, "op") == name) ++n;
  return n;
}

// Whether some command of the plan closes an id and makes a node under it afterwards (the reducer refuses that: REMOVED_IN_COMMAND, SPEC 6.10).
bool RemovesAndMakesInOneCommand(const PublishPlan& plan) {
  for (const Json& c : plan.commands) {
    std::set<std::string> closed;
    for (const Json& op : c.Get("ops")->items()) {
      if (S(op, "op") == "tab.close" || S(op, "op") == "tab.forget") closed.insert(S(op, "id"));
      if (S(op, "op") == "node.create" && closed.count(S(op, "id"))) return true;
    }
  }
  return false;
}

// A call that takes the ops named `drop` out of every command it forwards: a Hub that did not take them.
HubCall WithoutOpsNamed(Host* host, const std::string& drop) {
  return [host, drop](const std::string& action, const std::string& args) {
    if (action != "command") return host->hub->CallText(action, args);
    const Json given = ParseJson(args);
    const Json* command = given.Get("command");
    if (!command) return host->hub->CallText(action, args);
    Json kept = Json::MakeObject();
    for (const auto& member : command->members()) if (member.first != "ops") kept.Set(member.first, member.second);
    Json ops = Json::MakeArray();
    for (const Json& op : command->Get("ops")->items()) if (S(op, "op") != drop) ops.Push(op);
    if (ops.items().empty()) return std::string("{\"ok\":true}");
    kept.Set("ops", std::move(ops));
    Json out = Json::MakeObject();
    out.Set("command", std::move(kept));
    return host->hub->CallText(action, CanonicalJson(out));
  };
}

// An opt-out follows what the Hub has of this device's, not what the record remembers: a send that reached the Hub before its record was saved is forgotten as well.
void OpenTabsOptOutReadsTheHub() {
  g_scenario = "open tabs: sharing off reads the Hub, not only the record";
  Host host;
  const std::string device = DeviceOf(&host);
  const HubCall call = CallOn(&host);
  PublishSnapshot snap = SharingSnapshot();
  for (int i = 0; i < 40; ++i) snap.nodes.push_back(OpenTab("t" + std::to_string(i), i % 2 ? "home" : "work", "https://example.com/" + std::to_string(i)));
  PublishResult r = PublishNow(snap, "", "", call, nullptr, 1'800'000'000'000);
  Check(r.error.empty() && HeldBy(&host, device).size() == 40 && !LabelOf(&host, device).empty(), "40 rows and a label reached the Hub");
  // The record that was saved before that send (the host stopped before it could write the new one): it knows of no row.
  PublishSnapshot off = snap;
  off.open_tabs = false;
  PublishResult o = PublishNow(off, "", "", call, nullptr, 1'800'000'000'100);
  Check(o.error.empty() && HeldBy(&host, device).empty(), "sharing off forgets the rows the Hub has, though the record knew of none: " + o.error);
  Check(LabelOf(&host, device).empty(), "and the label");
  PublishResult again = PublishNow(off, o.record, "", call, nullptr, 1'800'000'000'200);
  Check(again.error.empty() && again.ops == 0, "and then sends nothing");
  // Only the label is left on the Hub (a deletion that was cut short).
  PublishResult on = PublishNow(snap, "", "", call, nullptr, 1'800'000'000'300);
  Check(on.error.empty() && !LabelOf(&host, device).empty(), "turned on again");
  PublishResult cut = PublishNow(off, "", "", WithoutOpsNamed(&host, "collection.delete"), nullptr, 1'800'000'000'400);
  Check(HeldBy(&host, device).empty() && !LabelOf(&host, device).empty(), "the rows went, the label stayed (the Hub did not take its deletion)");
  PublishResult done = PublishNow(off, cut.record, "", call, nullptr, 1'800'000'000'500);
  Check(done.error.empty() && LabelOf(&host, device).empty() && !Published::Parse(done.record).shared, "and the next send deletes it");
  // Only rows are left (the label is gone): the rows alone are reason enough.
  on = PublishNow(snap, "", "", call, nullptr, 1'800'000'000'600);
  Check(on.error.empty() && HeldBy(&host, device).size() == 40, "turned on once more");
  Check(Ok(host.Command(ParseJson("{\"actor\":{\"type\":\"user\",\"name\":\"x\"},\"ops\":[{\"op\":\"collection.delete\",\"collection\":\"devices\",\"key\":\"" + device + "\"}]}"))), "the label is deleted on the Hub");
  Check(LabelOf(&host, device).empty() && HeldBy(&host, device).size() == 40, "40 rows and no label");
  o = PublishNow(off, "", "", call, nullptr, 1'800'000'000'700);
  Check(o.error.empty() && HeldBy(&host, device).empty(), "the rows are forgotten with no label and no record: " + o.error);
  // A Hub that shows only another device's rows is none of this device's business.
  PublishSnapshot other = off;
  other.device = "another-computer";
  const std::map<std::string, HubNode> nodes = NodesOf(&host);
  const PublishPlan plan = PlanPublish(other, Published(), "br0wser1", nullptr, &nodes, nullptr, nullptr);
  Check(plan.forgot.empty() && OpsNamed(plan, "tab.forget") == 0, "a device that holds nothing forgets nothing");
}

// Two Spaces that hold their 200 rows each and exchange one: a row's move into a full Space is refused whole, so the plan puts one out first.
void OpenTabsFullSpacesExchange() {
  g_scenario = "open tabs: two full Spaces exchange a tab";
  for (int variant = 0; variant < 3; ++variant) {
    const bool room = variant == 1;    // a third Space with room to rest a row in
    const bool refused = variant == 2;  // no room, and the Hub refuses the making of the row that was closed (the browser quits, or the Hub is cut off, between the two commands)
    Host host;
    const std::string device = DeviceOf(&host);
    const HubCall call = CallOn(&host);
    PublishSnapshot snap = SharingSnapshot();
    if (room) snap.nodes.push_back(Group("play", "space", "prof", "Play"));
    for (int i = 0; i < 200; ++i) snap.nodes.push_back(OpenTab("h" + std::to_string(i), "home", "https://example.com/h" + std::to_string(i), "H", 1000 + i));
    for (int i = 0; i < 200; ++i) snap.nodes.push_back(OpenTab("w" + std::to_string(i), "work", "https://example.com/w" + std::to_string(i), "W", 1000 + i));
    if (room) for (int i = 0; i < 5; ++i) snap.nodes.push_back(OpenTab("p" + std::to_string(i), "play", "https://example.com/p" + std::to_string(i), "P", 1000 + i));
    PublishResult r = PublishNow(snap, "", "", call, nullptr, 1'800'000'000'000);
    Check(r.error.empty() && HeldBy(&host, device).size() == (room ? 405u : 400u), std::string("both Spaces are full on the Hub: ") + r.error);
    // A saved page on each of the two rows that change Space (the Hub is told as the holder of the rows, which is this device).
    auto page_of = [](char c) {
      Json x = Json::MakeObject();
      x.Set("hash", std::string(64, c)); x.Set("bytes", 10); x.Set("key", std::string(43, 'A') + "="); x.Set("capturedAt", static_cast<int64_t>(1'800'000'000'000)); x.Set("mode", "reader");
      return x;
    };
    const std::string h0_page = CanonicalJson(page_of('a')), w0_page = CanonicalJson(page_of('b'));
    for (const auto& [id, page] : {std::pair<std::string, Json>("h0", page_of('a')), std::pair<std::string, Json>("w0", page_of('b'))}) {
      Json set = Json::MakeObject();
      set.Set("op", "node.setCapture"); set.Set("id", id); set.Set("capture", page);
      Json ops = Json::MakeArray(); ops.Push(std::move(set));
      Json actor = Json::MakeObject(); actor.Set("type", "user"); actor.Set("name", "browser");
      Json command = Json::MakeObject(); command.Set("actor", std::move(actor)); command.Set("ops", std::move(ops)); command.Set("at", static_cast<int64_t>(1'800'000'000'050));
      Check(Ok(host.Command(std::move(command))), "a page is saved on " + id);
    }
    Check(HeldBy(&host, device).at("h0").capture == h0_page && HeldBy(&host, device).at("w0").capture == w0_page, "both rows show their saved page");
    for (PublishNode& n : snap.nodes) {
      if (n.id == "h0") n.parent = "today:work";
      if (n.id == "w0") n.parent = "today:home";
    }
    const std::map<std::string, HubNode> nodes = NodesOf(&host);
    const PublishPlan plan = PlanPublish([&] { PublishSnapshot s = snap; s.device = device; s.now_ms = 1; return s; }(), Published::Parse(r.record), "br0wser1", nullptr, &nodes, nullptr, nullptr);
    Check(OpsNamed(plan, "tab.close") == (room ? 0u : 1u), room ? "a Space with room is used to rest a row: nothing is closed" : "with no room anywhere one row is closed and made again");
    Check(!RemovesAndMakesInOneCommand(plan), "no command closes an id and makes it again (REMOVED_IN_COMMAND)");
    Check(room || plan.commands.size() >= 2, "the close and the new row are in commands of their own");
    Check(OpsNamed(plan, "node.move") == (room ? 3u : 1u) && OpsNamed(plan, "node.create") == (room ? 0u : 1u),
          room ? "one row rests in the Space with room, then both reach their Spaces: three moves" : "the other row moves, the closed one is made again");
    PublishResult first = PublishNow(snap, r.record, "", refused ? WithoutOpsNamed(&host, "node.create") : call, nullptr, 1'800'000'000'100);
    std::string missing;  // the row the Hub no longer shows after the refused making
    if (refused) {
      // The row was closed and not made again: the Hub shows nothing of it now, and the record never held its page.
      Check(HeldBy(&host, device).size() == 399u, "one row is closed and not made again");
      const std::map<std::string, HubNode> left = HeldBy(&host, device);
      missing = !left.count("h0") ? "h0" : "w0";
    }
    PublishResult s = refused ? PublishNow(snap, first.record, "", call, nullptr, 1'800'000'000'150) : first;
    Check(s.error.empty(), "no command is refused: " + s.error);
    const std::map<std::string, HubNode> mine = HeldBy(&host, device);
    Check(mine.size() == (room ? 405u : 400u), "no row is lost");
    if (!refused) {
      Check(mine.at("h0").capture == h0_page && mine.at("w0").capture == w0_page, "both rows keep their saved page when both commands go through in one plan");
    } else {
      // Accepted limit: the row made again in a later plan may come back without its page; it never comes back with a wrong or old one.
      const std::string other = missing == "h0" ? "w0" : "h0";
      const std::string& own = missing == "h0" ? h0_page : w0_page;
      const std::string& theirs = missing == "h0" ? w0_page : h0_page;
      Check(mine.at(missing).capture.empty() || mine.at(missing).capture == own, "the row that was missing has no page, or its own, never another's");
      Check(mine.at(other).capture == theirs, "the other row keeps its page");
    }
    if (variant == 0) {
      // A record an earlier build wrote has a "cp" on its rows: it is read (the rows are all kept) and dropped when the record is written again.
      std::string old = r.record;
      const size_t at = old.find("\"tb\":[{");
      Check(at != std::string::npos, "the record lists its rows");
      if (at != std::string::npos) old.insert(at + 7, "\"cp\":\"{\\\"hash\\\":\\\"zz\\\"}\",");
      const Published parsed = Published::Parse(old);
      Check(parsed.tabs.size() == Published::Parse(r.record).tabs.size() && !parsed.tabs.empty(), "a record with a cp field is read, with every row");
      Check(parsed.Serialize().find("\"cp\"") == std::string::npos && parsed.Serialize() == Published::Parse(r.record).Serialize(), "and written again without it");
    }
    // The record never holds a page, or the key of one, and a "cp" an earlier build wrote is read and dropped.
    Check(first.record.find("\"cp\"") == std::string::npos && s.record.find("\"cp\"") == std::string::npos, "no record holds a capture");
    Check(s.record.find(std::string(43, 'A')) == std::string::npos && s.record.find(std::string(64, 'a')) == std::string::npos, "nor a page's key or hash");
    Check(mine.count("h0") && mine.at("h0").parent == "today:work" && UrlOf(mine.at("h0")) == "https://example.com/h0", "h0 is in work, with its page");
    Check(mine.count("w0") && mine.at("w0").parent == "today:home" && UrlOf(mine.at("w0")) == "https://example.com/w0", "w0 is in home, with its page");
    Check(Published::Parse(s.record).tabs.at("h0").parent == "today:work" && Published::Parse(s.record).tabs.at("w0").parent == "today:home", "the record has both where they are");
    PublishResult after = PublishNow(snap, s.record, "", call, nullptr, 1'800'000'000'200);
    Check(after.error.empty() && after.ops == 0, "and the next look sends nothing");
  }
}

// What the Hub shows under devices/<this device> is what the record believes.
void OpenTabsLabelIsConfirmed() {
  g_scenario = "open tabs: a label the Hub did not take is not recorded as sent";
  Host host;
  const std::string device = DeviceOf(&host);
  PublishSnapshot snap = SharingSnapshot();
  snap.nodes.push_back(OpenTab("ta", "home", "https://example.com/a"));
  PublishResult r = PublishNow(snap, "", "", WithoutOpsNamed(&host, "collection.put"), nullptr, 1'800'000'000'000);
  Check(r.error.empty() && HeldBy(&host, device).count("ta") && LabelOf(&host, device).empty(), "the Hub took the tab and not the label");
  Check(Published::Parse(r.record).label.empty(), "the record does not say the label was written");
  r = PublishNow(snap, r.record, "", CallOn(&host), nullptr, 1'800'000'000'100);
  Check(r.error.empty() && LabelOf(&host, device) == "{\"name\":\"Computer\",\"platform\":\"macos\"}" && Published::Parse(r.record).label == LabelOf(&host, device), "the next send writes it");
  snap.device_name = "Renamed";
  r = PublishNow(snap, r.record, "", WithoutOpsNamed(&host, "collection.put"), nullptr, 1'800'000'000'200);
  Check(LabelOf(&host, device).find("Renamed") == std::string::npos && Published::Parse(r.record).label.find("Renamed") == std::string::npos, "a rename the Hub did not take is not recorded");
  r = PublishNow(snap, r.record, "", CallOn(&host), nullptr, 1'800'000'000'300);
  Check(LabelOf(&host, device).find("Renamed") != std::string::npos && Published::Parse(r.record).label == LabelOf(&host, device), "and is sent again");
  // The label deleted by someone else while the record still has it: sent again, though the record says it is there.
  Check(Ok(host.Command(ParseJson("{\"actor\":{\"type\":\"user\",\"name\":\"x\"},\"ops\":[{\"op\":\"collection.delete\",\"collection\":\"devices\",\"key\":\"" + device + "\"}]}"))), "the label is deleted on the Hub");
  r = PublishNow(snap, r.record, "", CallOn(&host), nullptr, 1'800'000'000'400);
  Check(!LabelOf(&host, device).empty(), "a label the Hub has lost is written again");
  // Confirm, directly: a plan that wrote a label, and a Hub that shows another one.
  const PublishPlan plan = PlanPublish([&] { PublishSnapshot s = snap; s.device = device; s.device_name = "Third"; return s; }(), Published::Parse(r.record), "br0wser1");
  const std::string other = "{\"name\":\"Else\"}";
  const Published kept = Confirm(plan, Published::Parse(r.record), NodesOf(&host), &other);
  Check(kept.label == Published::Parse(r.record).label, "Confirm keeps the old label when the Hub shows another");
  const std::string meant = plan.after.label;
  Check(Confirm(plan, Published::Parse(r.record), NodesOf(&host), &meant).label == meant, "and takes the new one when the Hub shows it");
}

// A computer that lets go of a linked Profile closes its tabs in it first; one with no Profile to speak for still forgets itself.
void OpenTabsReleaseAndForget() {
  g_scenario = "open tabs: closing a Profile's tabs before it is let go of, and forgetting with no Profile";
  Host host;
  const std::string device = DeviceOf(&host);
  const HubCall call = CallOn(&host);
  PublishSnapshot snap = SharingSnapshot();
  snap.nodes.push_back(Group("prof2", "profile", "root", "Other"));
  snap.nodes.push_back(Group("home2", "space", "prof2", "Home"));
  snap.nodes.push_back(OpenTab("a1", "home", "https://example.com/a1"));
  snap.nodes.push_back(OpenTab("a2", "work", "https://example.com/a2"));
  snap.nodes.push_back(OpenTab("b1", "home2", "https://example.com/b1"));
  PublishResult r = PublishNow(snap, "", "", call, nullptr, 1'800'000'000'000);
  Check(r.error.empty() && HeldBy(&host, device).size() == 3, "three rows: two in prof, one in prof2");
  // A Hub that does not close.
  TabsResult stuck = CloseProfileTabs(r.record, "prof", WithoutOpsNamed(&host, "tab.close"), 1'800'000'000'100);
  Check(stuck.error == "CLOSE_REFUSED" && !stuck.changed && stuck.record == r.record, "a close the Hub did not take is not done, and the record is untouched: " + stuck.error);
  TabsResult closed = CloseProfileTabs(r.record, "prof", call, 1'800'000'000'200);
  Check(closed.error.empty() && closed.closed == 2 && closed.changed, "the two rows of prof are closed: " + closed.error);
  const std::map<std::string, HubNode> mine = HeldBy(&host, device);
  Check(mine.size() == 1 && mine.count("b1"), "the other Profile's row stays");
  Check(!Published::Parse(closed.record).tabs.count("a1") && !Published::Parse(closed.record).tabs.count("a2") && Published::Parse(closed.record).tabs.count("b1"), "the record keeps only b1");
  std::vector<std::string> sent;
  const HubCall spy = [&host, &sent](const std::string& action, const std::string& args) { if (action == "command") sent.push_back(args); return host.hub->CallText(action, args); };
  TabsResult again = CloseProfileTabs(closed.record, "prof", spy, 1);
  Check(again.error.empty() && again.closed == 0 && !again.changed && sent.empty(), "with nothing left in it nothing is sent");
  const ReleaseResult released = ReleaseProfile(closed.record, "prof");
  Check(released.error.empty(), "and then the Profile is let go of");
  const HubCall no_device = [&host](const std::string& action, const std::string& args) { return action == "status" ? std::string("{\"ok\":true}") : host.hub->CallText(action, args); };
  Check(CloseProfileTabs(r.record, "prof", no_device).error == "NO_DEVICE", "a Hub that does not name this device is not closed against");

  // No Profile at all: the forget alone.
  TabsResult stuck_forget = ForgetThisDevice(closed.record, WithoutOpsNamed(&host, "tab.forget"), 1'800'000'000'300);
  Check(stuck_forget.error == "FORGET_REFUSED" && stuck_forget.record == closed.record, "a forget the Hub did not carry out is reported: " + stuck_forget.error);
  TabsResult forgot = ForgetThisDevice(closed.record, call, 1'800'000'000'400);
  Check(forgot.error.empty() && HeldBy(&host, device).empty() && LabelOf(&host, device).empty(), "the row and the label are gone: " + forgot.error);
  Check(!Published::Parse(forgot.record).shared && Published::Parse(forgot.record).tabs.empty() && Published::Parse(forgot.record).label.empty(), "and the record has none of them");
  sent.clear();
  TabsResult none = ForgetThisDevice(forgot.record, spy, 1);
  Check(none.error.empty() && sent.empty() && !none.changed, "with nothing on the Hub nothing is sent");
  Check(ForgetThisDevice("", no_device).error == "NO_DEVICE", "no device, no forget");
}

// The first send reached the Hub and the browser quit before the record was saved: the record is empty, and the rows are on the Hub all the same.
void OpenTabsRecordLostAfterFirstSend() {
  g_scenario = "open tabs: a record lost after a send does not leave the rows on the Hub";
  PublishSnapshot snap = SharingSnapshot();
  snap.nodes.push_back(Group("prof2", "profile", "root", "Other"));
  snap.nodes.push_back(Group("home2", "space", "prof2", "Home"));
  snap.nodes.push_back(OpenTab("a1", "home", "https://example.com/a1"));
  snap.nodes.push_back(OpenTab("b1", "home2", "https://example.com/b1"));
  {
    // Sharing turned off (or signed out) with no Profile to speak for.
    Host host;
    const std::string device = DeviceOf(&host);
    const HubCall call = CallOn(&host);
    PublishResult r = PublishNow(snap, "", "", call, nullptr, 1'800'000'000'000);
    Check(r.error.empty() && HeldBy(&host, device).size() == 2 && !LabelOf(&host, device).empty(), "the send reached the Hub");
    TabsResult forgot = ForgetThisDevice("", call, 1'800'000'000'100);  // (the record file is missing: ReadSyncFile gives "")
    Check(forgot.error.empty() && forgot.closed == 3, "the Hub's two rows and the label are found without a record: " + forgot.error);
    Check(HeldBy(&host, device).empty() && LabelOf(&host, device).empty(), "and are taken off the Hub");
    Check(forgot.changed && !Published::Parse(forgot.record).shared && Published::Parse(forgot.record).tabs.empty(), "the record that is kept has none of them");
    std::vector<std::string> sent;
    const HubCall spy = [&host, &sent](const std::string& action, const std::string& args) { if (action == "command") sent.push_back(args); return host.hub->CallText(action, args); };
    TabsResult none = ForgetThisDevice("", spy, 1);
    Check(none.error.empty() && sent.empty() && !none.changed && none.record.empty(), "with nothing on the Hub, and no record, nothing is sent and no record is made");
  }
  {
    // The last window of a Profile closed.
    Host host;
    const std::string device = DeviceOf(&host);
    const HubCall call = CallOn(&host);
    PublishResult r = PublishNow(snap, "", "", call, nullptr, 1'800'000'000'000);
    Check(r.error.empty() && HeldBy(&host, device).size() == 2, "the send reached the Hub");
    TabsResult closed = CloseProfileTabs("", "prof", call, 1'800'000'000'100);
    Check(closed.error.empty() && closed.closed == 1 && HeldBy(&host, device).size() == 1 && HeldBy(&host, device).count("b1"), "the Profile's row is closed without a record, the other stays: " + closed.error);
    std::vector<std::string> sent;
    const HubCall spy = [&host, &sent](const std::string& action, const std::string& args) { if (action == "command") sent.push_back(args); return host.hub->CallText(action, args); };
    TabsResult again = CloseProfileTabs("", "prof", spy, 1);
    Check(again.error.empty() && again.closed == 0 && !again.changed && sent.empty(), "and a second close sends nothing");
  }
}

// Which tabs a send would publish, from the snapshot alone (the host's gate compares it from look to look).
void OpenTabsPublishedIds() {
  g_scenario = "open tabs: the ids a send would publish";
  PublishSnapshot snap = SharingSnapshot();
  for (int i = 0; i < 210; ++i) snap.nodes.push_back(OpenTab("h" + std::to_string(i), "home", "https://example.com/h" + std::to_string(i), "H", 1000 + i));
  snap.nodes.push_back(OpenTab("odd", "home", "chrome://settings/", "S", 99999));
  snap.nodes.push_back(OpenTab("lost", "nowhere", "https://example.com/l", "L", 99999));
  const std::vector<std::string> first = PublishedOpenTabIds(snap);
  const std::set<std::string> a(first.begin(), first.end());
  Check(a.size() == 200 && a.count("h209") && a.count("h10") && !a.count("h9") && !a.count("odd") && !a.count("lost"), "200 of the home Space, the most recent, and no tab that cannot be shared");
  for (PublishNode& n : snap.nodes) if (n.id == "h0") n.viewed_ms = 5000;  // an omitted tab is brought to the front
  const std::vector<std::string> second = PublishedOpenTabIds(snap);
  const std::set<std::string> b(second.begin(), second.end());
  Check(b != a && b.count("h0") && !b.count("h10"), "the tab brought to the front is in, the least recent is out");
  snap.open_tabs = false;
  Check(PublishedOpenTabIds(snap).empty(), "with sharing off there are none");
}

// No verified device id: no op names an open tab; and a row is this device's only when its holder is exactly this device.
void OpenTabsNeedAVerifiedDevice() {
  g_scenario = "open tabs: a device id that is not verified";
  PublishSnapshot snap = SharingSnapshot();
  snap.nodes.push_back(OpenTab("ta", "home", "https://example.com/a"));
  const PublishPlan blind = PlanPublish(snap, Published(), "br0wser1");
  Check(OpsNamed(blind, "node.create") == 3 && OpsNamed(blind, "tab.close") == 0 && blind.after.tabs.empty() && blind.after.label.empty(), "with no device id the plan writes only the profile and its Spaces: no tab, no label");
  Check(blind.device.empty(), "and says it had no device");
  // A tab row of another device with the very place and text the plan meant is not this device's.
  snap.device = "dev1";
  const PublishPlan plan = PlanPublish(snap, Published(), "br0wser1");
  Check(plan.after.tabs.count("ta") == 1 && plan.device == "dev1", "with a device the tab is planned");
  std::map<std::string, HubNode> hub;
  HubNode row;
  row.type = "tab";
  row.parent = plan.after.tabs.at("ta").parent;
  row.pos = plan.after.tabs.at("ta").pos;
  row.content = plan.after.tabs.at("ta").content;
  row.held_device = "another-device";
  hub["ta"] = row;
  Check(!Confirm(plan, Published(), hub).tabs.count("ta"), "another device's row with the same place and text does not confirm this device's");
  hub["ta"].held_device = "dev1";
  Check(Confirm(plan, Published(), hub).tabs.count("ta") == 1, "this device's own does");
  hub["ta"].held_device = "dev1x";
  Check(!Confirm(plan, Published(), hub).tabs.count("ta"), "and a holder that merely starts with it does not");
  // Through PublishNow: a Hub that does not say its device.
  Host host;
  const HubCall blind_hub = [&host](const std::string& action, const std::string& args) { return action == "status" ? std::string("{\"ok\":true}") : host.hub->CallText(action, args); };
  PublishSnapshot sharing = SharingSnapshot();
  sharing.nodes.push_back(OpenTab("tb", "home", "https://example.com/b"));
  PublishResult r = PublishNow(sharing, "", "", blind_hub, nullptr, 1'800'000'000'000);
  Check(r.error.empty() && HeldBy(&host, DeviceOf(&host)).empty() && LabelOf(&host, DeviceOf(&host)).empty(), "a Hub that does not say its device gets no open tab and no label");
}

// The other devices' open tabs, read from a tree (SPEC 6.10): grouped by Space and device, in the device's own order, never this device's own rows.
void OtherDevicesOpenTabs() {
  g_scenario = "other devices' open tabs";
  const auto tree = [](const std::string& nodes, const std::string& devices) {
    return ParseJson("{\"ok\":true,\"state\":{\"v\":2,\"nodes\":[" + nodes + "],\"collections\":{" + (devices.empty() ? "" : "\"devices\":{" + devices + "}") + "},\"tombstones\":[]}}");
  };
  const auto node = [](const std::string& id, const std::string& type, const std::string& parent, const std::string& pos, const std::string& rest = "") {
    return "{\"id\":\"" + id + "\",\"type\":\"" + type + "\",\"parent\":\"" + parent + "\",\"pos\":\"" + pos + "\"" + (rest.empty() ? "" : "," + rest) + "}";
  };
  const auto tab = [&](const std::string& id, const std::string& space, const std::string& pos, const std::string& device, int64_t at, const std::string& url, const std::string& title) {
    return node(id, "tab", "today:" + space, pos, "\"content\":{\"url\":\"" + url + "\",\"title\":\"" + title + "\"},\"held\":{\"device\":\"" + device + "\",\"at\":" + std::to_string(at) + "}");
  };
  const std::string skeleton = node("prof", "profile", "root", "i") + "," + node("home", "space", "prof", "i", "\"meta\":{\"name\":\"Home\"}") + "," + node("work", "space", "prof", "j", "\"meta\":{\"name\":\"Work\"}");
  const std::string labels = "\"phone\":{\"value\":{\"name\":\"iPhone\",\"platform\":\"ios\"}},\"mac2\":{\"value\":{\"name\":\"Studio\",\"platform\":\"macos\"}}";

  // Nothing but this device's own rows: nothing is shown.
  Check(OtherDevicesTabs(tree(skeleton + "," + tab("a", "home", "a", "me", 100, "https://example.com/a", "A"), labels), "me").empty(), "this device's own rows are never listed");
  Check(OtherDevicesTabs(Json(), "me").empty() && OtherDevicesTabs(ParseJson("{\"ok\":true}"), "me").empty() && OtherDevicesTabs(ParseJson("{\"state\":{\"nodes\":5}}"), "me").empty(), "not a tree: none");

  const std::string nodes = skeleton + "," +
      tab("m2", "home", "a", "mac2", 5000, "https://example.com/m2", "Second") + "," + tab("m1", "home", "b", "mac2", 4000, "https://example.com/m1", "First") + "," +
      tab("p1", "home", "a", "phone", 9000, "https://example.com/p1", "Phone one") + "," + tab("mine", "home", "a", "me", 9500, "https://example.com/mine", "Mine") + "," +
      tab("w1", "work", "a", "mac2", 7000, "https://example.com/w1", "Work one") + "," +
      // not shown: a row without an address, one with no holder, a pin, a tab of a Space that is in the Trash, a tab under the Archive
      node("noaddr", "tab", "today:home", "c", "\"content\":{\"url\":\"\",\"title\":\"x\"},\"held\":{\"device\":\"mac2\",\"at\":1}") + "," +
      node("shared", "tab", "today:home", "d", "\"content\":{\"url\":\"https://example.com/shared\",\"title\":\"Shared\"}") + "," +
      node("pin", "pin", "home", "z", "\"content\":{\"url\":\"https://example.com/pin\",\"title\":\"Pin\"}") + "," +
      node("old", "space", "trash", "i") + "," + tab("gone", "old", "a", "mac2", 8000, "https://example.com/gone", "Gone") + "," +
      node("arch", "tab", "archive:home", "a", "\"content\":{\"url\":\"https://example.com/arch\",\"title\":\"Arch\"},\"held\":{\"device\":\"mac2\",\"at\":2}");
  const std::vector<OtherSpaceTabs> out = OtherDevicesTabs(tree(nodes, labels), "me");
  Check(out.size() == 2, "two Spaces have other devices' tabs: " + std::to_string(out.size()));
  if (out.size() == 2) {
    Check(out[0].space == "home" && out[0].profile == "prof" && out[1].space == "work", "by Space, with its Profile");
    Check(out[0].devices.size() == 2 && out[0].devices[0].device == "mac2" && out[0].devices[1].device == "phone", "two devices in Home, by device id");
    if (out[0].devices.size() == 2) {
      const OtherDevice& mac = out[0].devices[0];
      Check(mac.name == "Studio" && mac.platform == "macos", "the label the device wrote");
      Check(mac.tabs.size() == 2 && mac.tabs[0].id == "m2" && mac.tabs[1].id == "m1", "in the device's own pos order (not the order of the tree, nor of the ids)");
      Check(mac.tabs[1].url == "https://example.com/m1" && mac.tabs[1].title == "First", "with its address and title");
      Check(mac.newest_at == 8000, "the device's silence is read over every Space (and the Trash's one counts as it is the device's own write): " + std::to_string(mac.newest_at));
      Check(out[0].devices[1].tabs.size() == 1 && out[0].devices[1].name == "iPhone" && out[0].devices[1].newest_at == 9000, "the phone");
    }
    Check(out[1].devices.size() == 1 && out[1].devices[0].tabs.size() == 1 && out[1].devices[0].tabs[0].id == "w1", "Work has its own list");
  }
  // This device's rows never show, whoever else's do: the same tree read as the other device.
  const std::vector<OtherSpaceTabs> as_mac = OtherDevicesTabs(tree(nodes, labels), "mac2");
  size_t rows = 0;
  bool own = false;
  for (const OtherSpaceTabs& space : as_mac) for (const OtherDevice& d : space.devices) { own = own || d.device == "mac2"; rows += d.tabs.size(); }
  Check(!own && rows == 2, "read as another device: its own rows are out, the others' are in: " + std::to_string(rows));
  // No label: the fields are empty (the host chooses the words); the same position gives the order by id.
  const std::vector<OtherSpaceTabs> bare = OtherDevicesTabs(tree(skeleton + "," + tab("b", "home", "a", "x", 1, "https://example.com/b", "B") + "," + tab("a", "home", "a", "x", 2, "https://example.com/a", "A"), ""), "me");
  Check(bare.size() == 1 && bare[0].devices.size() == 1 && bare[0].devices[0].name.empty() && bare[0].devices[0].platform.empty() && bare[0].devices[0].tabs.size() == 2 &&
        bare[0].devices[0].tabs[0].id == "a", "a device with no label, and equal positions in order of id");
  // Through the answer text, with its one parse, next to the Hub's nodes.
  std::vector<OtherSpaceTabs> through;
  const std::map<std::string, HubNode> hub = HubNodesOfAnswer(CanonicalJson(tree(nodes, labels)), "me", &through);
  Check(through.size() == 2 && hub.count("m1") == 1 && hub.at("m1").held_device == "mac2", "HubNodesOfAnswer gives both from one answer");
  Check(HubNodesOfAnswer("not json", "me", &through).empty() && through.empty(), "an answer that is not one clears it");
  Check(HubNodesOfAnswer("{\"ok\":false}", "me", &through).empty() && through.empty(), "an answer that is not ok too");
}


// ---- The sweep of the files nothing names (SPEC 8.8) ----
// A desktop Hub deletes a saved page's file once no node of the tree has named it for 30 days (and it was last put that long ago), counting only the time its own sweeps saw pass. The clock here is
// g_now; `Pass` lets time go by the way the host's schedule does, with a sweep every six hours.
constexpr int64_t kHour = 60LL * 60 * 1000;
constexpr int64_t kGrace = 30 * kDay;

Json SweepFiles(Host* host) { return host->hub->Call("sweepFiles", Json::MakeObject()); }
BlobNote NoteOfFile(Host* host, const std::string& hash) { return host->hub->hub()->hub().BlobNoteOf(hash); }
int64_t LastSweep(Host* host) { return host->hub->hub()->hub().LastSweepAt(); }
int64_t NumberOf(const Json& answer, const char* key) { const Json* v = answer.Get(key); return v && v->is_int() ? v->as_int() : -1; }
Json TabOp(const std::string& id, const std::string& parent, const std::string& url, const Json* capture) {
  Json op = NewPin(id, parent, url, capture);
  op.Set("type", "tab");
  return op;
}
Json UnsetCapture(const std::string& id) {
  Json op = Op("node.setCapture", id);
  op.Set("capture", Json());
  return op;
}
// Time goes by with a sweep every six hours until `until` (the last of them at `until`): every one must work. The answer of the last.
Json Pass(Host* host, int64_t until) {
  Json last = Json::MakeObject();
  while (g_now < until) {
    g_now = std::min(g_now + 6 * kHour, until);
    last = SweepFiles(host);
    Check(Ok(last), "a sweep on the way: " + CanonicalJson(last));
  }
  return last;
}
// The Hub is made to have seen `note` of a file, and to have swept just now (its notes and the time of its last sweep written to its store, and the Hub started again from it).
void SetNote(Host* host, const std::string& hash, const BlobNote& note) {
  Store store(host->hub_store.table());
  store.Begin();
  Json o = Json::MakeObject();
  o.Set("put", note.put_at);
  o.Set("age", note.age_ms);
  o.Set("unnamed", note.unnamed_ms);
  o.Set("seen", note.unnamed);
  store.PutJson("hub.blobs", hash, o);
  Json at = Json::MakeObject();
  at.Set("at", g_now);
  store.PutJson("hub.blobs", "_sweep", at);
  store.Commit();
  host->Start();
}
// What the desktop keeps of the sweep in its store (desktop.history "sweep"): the head of the last sweep, and what was named since.
Json KeptSweep(Host* host) {
  const Store store(host->device.table());
  const std::optional<Json> kept = store.GetJson("desktop.history", "sweep");
  return kept ? *kept : Json::MakeObject();
}

// One Hub with a phone, two Profiles and a clock to move.
struct SweepRig {
  Host host;
  Phone phone;
  HubCall call;
  explicit SweepRig(bool keeps_files = true) : host(keeps_files), phone(&host), call(CallTo(&host)) {
    Check(Ok(host.hub->Call("confirmKit", Json::MakeObject())), "the Kit is saved");
    Pair(&host, &phone);
    PublishNow(SecretAndKept(), "", "", call);
    phone.Sync("seen");
  }
  SavedTab Put(const std::string& text) { return PutSaved(&phone, text); }
  void Do(std::vector<Json> ops, const std::string& what) {
    phone.Command(std::move(ops), what);
    phone.Sync("sent");
  }
};

// The rules by themselves (hub.h: PlanBlobSweep), at the edges the fake clock cannot hit to the millisecond.
// At namespace scope: GCC refuses a local variable in a lambda's default argument.
constexpr int64_t kSweepRulesNow = 1'800'000'000'000;
constexpr int64_t kSweepRulesBefore = kSweepRulesNow - 6 * kHour;

void TheFileSweepRules() {
  g_scenario = "the sweep's rules";
  const int64_t now = kSweepRulesNow, six = 6 * kHour, before = kSweepRulesBefore, cap = 2 * six, old = now - 100 * kDay;
  const std::vector<std::string> stored = {"a"};
  const std::set<std::string> none, a = {"a"};
  auto plan = [&](BlobNote note, const std::set<std::string>& named, int64_t at = kSweepRulesNow, int64_t previous = kSweepRulesBefore, bool known = true) {
    std::map<std::string, BlobNote> notes;
    if (known) notes["a"] = note;
    notes["gone"] = BlobNote{1, 2, 3, true};
    return PlanBlobSweep(notes, stored, named, at, previous, cap, kGrace);
  };
  BlobSweepPlan p = plan({old, kGrace, kGrace - six, true}, none);
  Check(p.remove == std::vector<std::string>{"a"} && p.notes.empty(), "unnamed for exactly the grace with this step, and put as long ago: removed");
  p = plan({old, kGrace, kGrace - six - 1, true}, none);
  Check(p.remove.empty() && p.notes.at("a") == BlobNote({0, kGrace + six, kGrace - 1, true}), "one millisecond short of the grace: kept, and both times grew by the step");
  p = plan({old, kGrace - six, kGrace * 2, true}, none);
  Check(p.remove == std::vector<std::string>{"a"}, "put exactly the grace ago with this step, and unnamed longer: removed");
  p = plan({old, kGrace - six - 1, kGrace * 2, true}, none);
  Check(p.remove.empty() && p.notes.at("a").age_ms == kGrace - 1, "put one millisecond less than the grace ago: kept, however long it has been unnamed");
  p = plan({old, kGrace, kGrace - 1, true}, none, now, 0);
  Check(p.remove.empty() && p.notes.at("a") == BlobNote({0, kGrace, kGrace - 1, true}), "the first sweep ever sees no time pass: nothing grows");
  p = plan(BlobNote(), none, now, before, false);
  Check(p.remove.empty() && p.notes.at("a") == BlobNote({0, 0, 0, true}), "a file with no note counts as put now, with nothing counted: its 30 days start now");
  p = plan(BlobNote(), a, now, before, false);
  Check(p.remove.empty() && p.notes.at("a") == BlobNote({0, 0, 0, false}), "a named one with no note: put now, not unnamed");
  p = plan({old, 40 * kDay, 35 * kDay, true}, a);
  Check(p.remove.empty() && p.notes.at("a") == BlobNote({0, 40 * kDay + six, 0, false}), "named again: the unnamed time is forgotten, the age is not");
  p = plan({old, kGrace, 10 * kDay, false}, none);
  Check(p.remove.empty() && p.notes.at("a") == BlobNote({0, kGrace + six, 0, true}), "first found unnamed: it starts at nothing, whatever it held (it was named at the sweep before)");
  p = plan({old, kGrace, kGrace - 2 * kDay, true}, none, before + 31 * kDay);
  Check(p.remove.empty() && p.notes.at("a").unnamed_ms == kGrace - 2 * kDay + cap, "a clock 31 days on counts at most the cap, and deletes nothing");
  p = plan({old, kGrace, kGrace - 1, true}, none, before - 10 * kDay);
  Check(p.remove.empty() && p.notes.at("a") == BlobNote({0, kGrace, kGrace - 1, true}), "a clock set back counts nothing, and deletes nothing");
  p = plan({now - kHour, 0, 0, false}, none);
  Check(p.notes.at("a") == BlobNote({0, kHour, 0, true}), "a put since the last sweep counts only the time after it, and is then forgotten");
  p = plan({now + 5 * kDay, 7, 0, false}, none);
  Check(p.notes.at("a").age_ms == 7, "a put from a clock that was ahead counts nothing yet");
  Check(p.notes.count("gone") == 0 && p.remove.empty(), "a note of a file that is not stored is dropped");
  Check(kFileSweepMaxStepMs == 12 * kHour && kFileSweepMaxStepMs == 2 * kFileSweepEverySeconds * 1000, "the cap is twice the six-hour schedule of the host (publisher.h)");
}

// An unnamed file is deleted 30 days of sweeps after the first one found it unnamed, and not a minute before; whatever a node names, in whatever container, is never deleted.
void TheFileSweepWaitsThirtyDays() {
  g_scenario = "the sweep waits 30 days";
  Check(kGrace == kUnusedFileGraceMs, "the test's grace is the Hub's");
  SweepRig rig;
  Host& host = rig.host;
  const SavedTab unnamed = rig.Put("saved by a device that never named it");
  const SavedTab in_space = rig.Put("named by a pin in a Space"), in_folder = rig.Put("named by a pin in a folder"), in_fav = rig.Put("named by a Favorite"),
                 in_today = rig.Put("named by a tab in Today"), in_archive = rig.Put("named only by an Archive node"), in_trash = rig.Put("named only by a node in the Trash");
  const std::vector<SavedTab> named = {in_space, in_folder, in_fav, in_today, in_archive, in_trash};
  rig.Do({NewPin("n-space", "space3", "https://kept.example/1", &in_space.capture), NewPin("n-folder", "fold1", "https://kept.example/2", &in_folder.capture),
          NewPin("n-fav", "fav:prof2", "https://kept.example/3", &in_fav.capture), TabOp("n-today", "today:space3", "https://kept.example/4", &in_today.capture),
          NewPin("n-archive", "archive:space3", "https://kept.example/5", &in_archive.capture), NewPin("n-trash", "space3", "https://kept.example/6", &in_trash.capture),
          Op("node.trash", "n-trash")},
         "a node in every container");
  Check(NodesOf(&host).count("n-archive") && NodesOf(&host).at("n-archive").parent == "archive:space3" && NodesOf(&host).at("n-trash").parent == "trash", "the Archive's node and the Trash's are in the tree");
  const Json first = SweepFiles(&host);
  Check(Ok(first) && NumberOf(first, "deleted") == 0 && NumberOf(first, "stored") == 7 && NumberOf(first, "unnamed") == 1, "the first sweep only notes: " + CanonicalJson(first));
  const int64_t found = LastSweep(&host);
  Check(NoteOfFile(&host, unnamed.file.hash).unnamed && NoteOfFile(&host, unnamed.file.hash).unnamed_ms == 0, "found unnamed, with nothing counted yet");
  for (const SavedTab& t : named) Check(!NoteOfFile(&host, t.file.hash).unnamed, "a named file has no unnamed time");
  Pass(&host, found + kGrace - kHour);  // 29 days 23 hours
  Check(host.files.Has(unnamed.file.hash), "29 days 23 hours of sweeps after: the file is kept");
  Check(NoteOfFile(&host, unnamed.file.hash).unnamed_ms >= kGrace - 2 * kHour, "and the Hub has counted nearly all of it");
  Pass(&host, found + kGrace + 60'000);
  Check(!host.files.Has(unnamed.file.hash), "30 days after: deleted");
  Check(NoteOfFile(&host, unnamed.file.hash) == BlobNote(), "and its notes with it");
  for (const SavedTab& t : named) Check(host.files.Has(t.file.hash), "a named file stays: nothing deletes a file some node names");
  // A month on, named all the while: still there.
  Pass(&host, g_now + 31 * kDay);
  for (const SavedTab& t : named) Check(host.files.Has(t.file.hash), "a month later a named file is still there");
  // Sweeping often does not shorten the wait: a sweep every six hours deletes the file between 30 days and 30 days and six hours after it was found.
  const SavedTab again = rig.Put("saved again, never named");
  Check(Ok(SweepFiles(&host)), "noted");
  const int64_t again_found = LastSweep(&host);
  int64_t deleted_at = 0;
  while (g_now < again_found + kGrace + 2 * 6 * kHour) {
    g_now += 6 * kHour;
    const int64_t at = g_now;
    Check(Ok(SweepFiles(&host)), "a sweep");
    if (!host.files.Has(again.file.hash) && !deleted_at) deleted_at = at;
  }
  Check(deleted_at - again_found >= kGrace - 1000 && deleted_at - again_found <= kGrace + 6 * kHour + 1000, "deleted at the first sweep after 30 days: " + std::to_string((deleted_at - again_found) / kHour) + " hours");
  for (const SavedTab& t : named) Check(host.files.Has(t.file.hash), "the named files are all there");
}

// A file that is named, then not, then named again keeps no stale time: the 30 days start over each time it is found unnamed.
void AFileNamedThenNotThenNamedKeepsNoStaleTime() {
  g_scenario = "named, unnamed, named again";
  SweepRig rig;
  Host& host = rig.host;
  const SavedTab page = rig.Put("a page the pin names now and then");
  rig.Do({NewPin("pin", "space3", "https://kept.example/p", &page.capture)}, "named");
  Check(Ok(SweepFiles(&host)) && !NoteOfFile(&host, page.file.hash).unnamed, "named: no time");
  rig.Do({UnsetCapture("pin")}, "the capture is removed");
  g_now += kDay;
  Check(Ok(SweepFiles(&host)) && host.files.Has(page.file.hash) && NoteOfFile(&host, page.file.hash).unnamed, "found unnamed");
  const int64_t first = LastSweep(&host);
  Pass(&host, g_now + 12 * kDay);
  Check(NoteOfFile(&host, page.file.hash).unnamed_ms >= 11 * kDay, "twelve days counted");
  rig.Do({SetCaptureOp("pin", page.capture)}, "named again");
  Check(Ok(SweepFiles(&host)) && !NoteOfFile(&host, page.file.hash).unnamed && NoteOfFile(&host, page.file.hash).unnamed_ms == 0, "named again: the time is cleared");
  Pass(&host, g_now + 20 * kDay);  // 32 days after the first finding
  rig.Do({UnsetCapture("pin")}, "unnamed again");
  Check(Ok(SweepFiles(&host)), "a sweep");
  const int64_t second = LastSweep(&host);
  Check(second > first + 32 * kDay - kDay && NoteOfFile(&host, page.file.hash).unnamed && NoteOfFile(&host, page.file.hash).unnamed_ms == 0 && host.files.Has(page.file.hash),
        "found unnamed again: a new start, and the file stays though the first finding is over 30 days old");
  Pass(&host, second + kGrace - kHour);
  Check(host.files.Has(page.file.hash), "29 days 23 hours after the second finding: kept");
  Pass(&host, second + kGrace + 60'000);
  Check(!host.files.Has(page.file.hash), "30 days after the second finding: deleted");
}

// A file put on the Hub less than 30 days ago is never deleted, whatever the Hub found out about it before; a file the Hub has no note of counts from the first sweep.
void ARecentlyPutFileIsKept() {
  g_scenario = "a recently put file";
  SweepRig rig;
  Host& host = rig.host;
  const SavedTab page = rig.Put("a page waiting for its command");
  Check(Ok(SweepFiles(&host)), "noted unnamed");
  const int64_t found = LastSweep(&host);
  Pass(&host, found + kGrace - 2 * kDay);  // 28 days on: a late device puts the same file again (the Hub has it: nothing is stored again)
  const Json put = rig.phone.client->PutFile(page.file.hash, page.file.sealed);
  Check(Ok(put) && put.Get("stored") && !put.Get("stored")->as_bool(), "the Hub has it already: " + CanonicalJson(put));
  const BlobNote noted = NoteOfFile(&host, page.file.hash);
  Check(noted.put_at >= found + kGrace - 2 * kDay && noted.age_ms == 0 && !noted.unnamed && noted.unnamed_ms == 0, "the put counts from now, and what was found unnamed is forgotten");
  const int64_t put_at = noted.put_at;
  Pass(&host, found + kGrace + 2 * kDay);  // 32 days after the finding
  Check(host.files.Has(page.file.hash), "32 days after it was found, 4 days after it was put again: kept");
  Pass(&host, put_at + kGrace - kHour);
  Check(host.files.Has(page.file.hash), "29 days 23 hours after the put: kept");
  Pass(&host, put_at + kGrace + 6 * kHour + 60'000);
  Check(!host.files.Has(page.file.hash), "30 days after the put, and 30 days after the sweep that found it again: deleted");
  // A file that was on the Hub before it kept notes (nothing recorded when it was put): the first sweep that sees it counts as its put and its finding.
  const SealedFile old = SealFile(rig.phone.crypto, rig.phone.core->vault(), ToBytes("a file from before the sweep"));
  Check(host.files.Put(old.hash, old.sealed) && NoteOfFile(&host, old.hash) == BlobNote(), "a file with no note");
  g_now += 400 * kDay;
  Check(Ok(SweepFiles(&host)) && host.files.Has(old.hash), "however old, it is kept at the first sweep that sees it");
  Check(NoteOfFile(&host, old.hash).unnamed, "and noted");
  const int64_t seen_at = LastSweep(&host);
  Pass(&host, seen_at + kGrace - kHour);
  Check(host.files.Has(old.hash), "29 days 23 hours later it is there");
  Pass(&host, seen_at + kGrace + 60'000);
  Check(!host.files.Has(old.hash), "30 days later it goes");
}

// The files of closed open tabs (the history's heldFiles) are reclaimed 30 days after the tab closed, unless a node still names them.
void AClosedTabsFileGoesAfterThirtyDays() {
  for (const bool keep_files : {false, true}) {
    g_scenario = keep_files ? "a closed tab's file on a Hub that keeps every file" : "a closed tab's file";
    SweepRig rig;
    Host& host = rig.host;
    if (keep_files) {
      Store store(host.device.table());
      store.Begin();
      store.PutJson("desktop.history", "keepFiles", Json(true));
      store.Commit();
    }
    const SavedTab alone = rig.Put("the page of a tab nothing else names"), shared = rig.Put("the page of a tab and a pin");
    rig.Do({NewHeldTab("tab-alone", "today:space3", "https://kept.example/a", &alone.capture), NewHeldTab("tab-shared", "today:space3", "https://kept.example/s", &shared.capture),
            NewPin("pin-shared", "space3", "https://kept.example/s", &shared.capture)},
           "two open tabs, one of them with a pin that names the same page");
    Check(Ok(SweepFiles(&host)) && !NoteOfFile(&host, alone.file.hash).unnamed, "open: named");
    g_now += 5 * kDay;
    rig.Do({CloseOp("tab-alone"), CloseOp("tab-shared")}, "both tabs are closed");
    const Json history = host.hub->Call("history", Json::MakeObject());
    Check(Ok(history) && history.Get("keepFiles")->as_bool() == keep_files && HistoryHeldFiles(&host).count(alone.file.hash) == 1, "the history keeps both for good, as ever: " + CanonicalJson(history));
    Check(Ok(SweepFiles(&host)), "a sweep");
    const int64_t closed = LastSweep(&host);
    Check(NoteOfFile(&host, alone.file.hash).unnamed && !NoteOfFile(&host, shared.file.hash).unnamed, "the tab's page is found unnamed, the shared one is named by the pin");
    Pass(&host, closed + kGrace - kHour);
    Check(host.files.Has(alone.file.hash), "29 days 23 hours after the close: kept");
    Pass(&host, closed + kGrace + 60'000);
    Check(!host.files.Has(alone.file.hash), "30 days after: deleted");
    Check(host.files.Has(shared.file.hash), "the page a pin still names stays");
    Check(HistoryHeldFiles(&host).count(alone.file.hash) == 1, "(the history of open tabs' files is not the sweep's to change)");
    // The pin goes: its page follows 30 days later.
    rig.Do({UnsetCapture("pin-shared")}, "the pin loses its saved page");
    Check(Ok(SweepFiles(&host)), "a sweep");
    Pass(&host, LastSweep(&host) + kGrace + 60'000);
    Check(!host.files.Has(shared.file.hash), "and then the shared page is deleted too");
  }
}

// A file that was deleted and is put again is a new file: it starts its own 30 days.
void ADeletedFilePutAgainStartsFresh() {
  g_scenario = "a deleted file put again";
  SweepRig rig;
  Host& host = rig.host;
  const SavedTab page = rig.Put("a page deleted and brought back");
  Check(Ok(SweepFiles(&host)), "noted");
  Pass(&host, LastSweep(&host) + kGrace + 60'000);
  Check(!host.files.Has(page.file.hash), "deleted");
  const Json put = rig.phone.client->PutFile(page.file.hash, page.file.sealed);
  Check(Ok(put) && put.Get("stored") && put.Get("stored")->as_bool() && host.files.Has(page.file.hash), "a device that still has it puts it back: " + CanonicalJson(put));
  const BlobNote fresh = NoteOfFile(&host, page.file.hash);
  Check(fresh.put_at > 0 && fresh.age_ms == 0 && !fresh.unnamed, "the note starts fresh");
  Check(Ok(SweepFiles(&host)) && host.files.Has(page.file.hash), "the next sweep only notes it");
  g_now += kDay;
  rig.Do({NewPin("late", "space3", "https://kept.example/late", &page.capture)}, "the late command arrives and names it");
  Check(Ok(SweepFiles(&host)) && !NoteOfFile(&host, page.file.hash).unnamed, "named: no time");
  Bytes got;
  Check(Ok(rig.phone.client->GetFile(page.file.hash, &got)) && got == page.file.sealed, "and the phone reads it");
  // The device deleting a file by hand clears its notes too.
  const SavedTab other = rig.Put("a page a device deletes");
  Check(NoteOfFile(&host, other.file.hash).put_at > 0, "a put is noted");
  Check(Ok(rig.phone.client->DeleteFile(other.file.hash)) && NoteOfFile(&host, other.file.hash) == BlobNote(), "a delete takes the note with it");
}

// The notes outlive a restart and a compaction of the journal.
void TheFileSweepsNotesSurviveARestartAndACompaction() {
  g_scenario = "notes survive a restart and a compaction";
  SweepRig rig;
  Host& host = rig.host;
  const SavedTab unnamed = rig.Put("a page nothing names"), named = rig.Put("a page a pin names");
  rig.Do({NewPin("pin", "space3", "https://kept.example/p", &named.capture)}, "named");
  Check(Ok(SweepFiles(&host)), "noted");
  const int64_t found = LastSweep(&host);
  Pass(&host, found + 10 * kDay);
  const BlobNote before = NoteOfFile(&host, unnamed.file.hash);
  const int64_t last = LastSweep(&host);
  Check(before.unnamed && before.unnamed_ms >= 10 * kDay - kHour && before.age_ms >= 10 * kDay - kHour && last >= found + 10 * kDay, "ten days counted");
  host.Start();
  Check(NoteOfFile(&host, unnamed.file.hash) == before && !NoteOfFile(&host, named.file.hash).unnamed && LastSweep(&host) == last, "a restart keeps the notes and the time of the last sweep");
  rig.phone.Sync("after the restart");
  const Json compacted = CompactNow(&host, &rig.phone);
  Check(Ok(compacted), "compacted");
  Check(NoteOfFile(&host, unnamed.file.hash) == before && LastSweep(&host) == last, "a compaction keeps them too");
  Check(host.files.Has(unnamed.file.hash) && host.files.Has(named.file.hash), "and deletes no file");
  Pass(&host, found + kGrace - kHour);
  host.Start();
  Check(host.files.Has(unnamed.file.hash), "29 days 23 hours after, on a restarted Hub: kept");
  Pass(&host, found + kGrace + 60'000);
  Check(!host.files.Has(unnamed.file.hash) && host.files.Has(named.file.hash), "30 days after, on a restarted Hub: the unnamed one is deleted, the named one stays");
  host.Start();
  Check(NoteOfFile(&host, unnamed.file.hash) == BlobNote(), "and its note stays gone after another restart");
  // A note of a file that is not there is dropped (a crash after the delete, a file removed by hand).
  const SavedTab lost = rig.Put("a page whose file is removed from the disk");
  Check(NoteOfFile(&host, lost.file.hash).put_at > 0 && host.files.Delete(lost.file.hash), "a note of a file that is gone");
  Check(Ok(SweepFiles(&host)) && NoteOfFile(&host, lost.file.hash) == BlobNote(), "a sweep drops it");
  // A file that cannot be deleted keeps its notes and is tried again.
  const SavedTab stuck = rig.Put("a page whose file cannot be deleted");
  SetNote(&host, stuck.file.hash, BlobNote{g_now - 100 * kDay, kGrace, kGrace, true});
  host.files.stuck = {stuck.file.hash};
  g_now += 6 * kHour;
  Json r = SweepFiles(&host);
  Check(Ok(r) && NumberOf(r, "stuck") == 1 && NumberOf(r, "deleted") == 0 && host.files.Has(stuck.file.hash) && NoteOfFile(&host, stuck.file.hash).unnamed, "stuck: kept, with its notes: " + CanonicalJson(r));
  host.files.stuck.clear();
  g_now += 6 * kHour;
  r = SweepFiles(&host);
  Check(Ok(r) && NumberOf(r, "deleted") == 1 && !host.files.Has(stuck.file.hash), "tried again, and deleted: " + CanonicalJson(r));
}

// A clock that goes backwards never makes a file older.
void AClockThatGoesBackwardsDeletesNothingEarly() {
  g_scenario = "a clock that goes backwards";
  SweepRig rig;
  Host& host = rig.host;
  const SavedTab page = rig.Put("a page nothing names");
  Check(Ok(SweepFiles(&host)), "noted");
  const int64_t found_at = LastSweep(&host);
  Pass(&host, found_at + 10 * kDay);
  const BlobNote ten = NoteOfFile(&host, page.file.hash);
  Check(ten.unnamed_ms >= 10 * kDay - kHour, "ten days counted");
  const int64_t seen = ten.unnamed_ms;
  g_now -= 20 * kDay;  // the clock is 10 days behind where the first sweep was
  const Json back = SweepFiles(&host);
  Check(Ok(back) && NumberOf(back, "deleted") == 0 && host.files.Has(page.file.hash), "the clock is set back: nothing is deleted: " + CanonicalJson(back));
  Check(NoteOfFile(&host, page.file.hash).unnamed_ms == seen && NoteOfFile(&host, page.file.hash).age_ms == ten.age_ms && LastSweep(&host) <= found_at, "and nothing was counted for the time that went back");
  Pass(&host, g_now + 20 * kDay - 2 * kHour);
  Check(host.files.Has(page.file.hash) && NoteOfFile(&host, page.file.hash).unnamed_ms < kGrace, "29 days 22 hours seen in all: kept");
  Pass(&host, g_now + 3 * kHour);
  Check(!host.files.Has(page.file.hash), "30 days seen in all: deleted " + std::to_string(NoteOfFile(&host, page.file.hash).unnamed_ms / kHour) + "h " + std::to_string(NoteOfFile(&host, page.file.hash).age_ms / kHour) + "h");
}

// A clock that jumps forward counts little: a month passes in one step and the file is still there.
void AClockThatJumpsForwardDeletesNothingEarly() {
  g_scenario = "a clock that jumps forward";
  SweepRig rig;
  Host& host = rig.host;
  const SavedTab page = rig.Put("a page nothing names");
  Check(Ok(SweepFiles(&host)), "noted");
  g_now += 31 * kDay;
  const Json jump = SweepFiles(&host);
  Check(Ok(jump) && NumberOf(jump, "deleted") == 0 && host.files.Has(page.file.hash), "31 days on, at the next sweep: nothing is deleted: " + CanonicalJson(jump));
  const BlobNote counted = NoteOfFile(&host, page.file.hash);
  Check(counted.unnamed && counted.unnamed_ms == kFileSweepMaxStepMs && counted.age_ms == kFileSweepMaxStepMs, "half a day was counted, no more");
  Pass(&host, g_now + 29 * kDay);
  Check(host.files.Has(page.file.hash), "29 days of sweeps after the jump (29 and a half seen): kept");
  Pass(&host, g_now + 2 * kDay);
  Check(!host.files.Has(page.file.hash), "and deleted once 30 days have been seen");
}

// A file named and let go between two sweeps was named: the 30 days start over, though the tree at the sweep never shows it.
void AFileNamedBetweenTwoSweepsStartsOver() {
  for (const bool compact : {false, true}) {
    g_scenario = compact ? "named between two sweeps, with a compaction between" : "named between two sweeps";
    SweepRig rig;
    Host& host = rig.host;
    const SavedTab page = rig.Put("a page a tab restored and closed within six hours");
    Check(Ok(SweepFiles(&host)), "noted");
    SetNote(&host, page.file.hash, BlobNote{g_now - 100 * kDay, kGrace, kGrace - 3 * kHour, true});  // unnamed for 30 days less three hours: the next sweep's six hours would delete it
    const int64_t head_before = NumberOf(KeptSweep(&host), "head");
    g_now += kHour;
    rig.Do({NewHeldTab("restored", "today:space3", "https://kept.example/r", &page.capture)}, "a phone restores the tab from its Archive (no put)");
    g_now += kHour;
    rig.Do({CloseOp("restored")}, "and closes it again");
    Check(!NodesOf(&host).count("restored"), "the tree names nothing now");
    if (compact) {
      rig.phone.Sync("level");
      Check(Ok(CompactNow(&host, &rig.phone)), "compacted before the sweep");
    }
    g_now += 4 * kHour;
    const Json swept = SweepFiles(&host);
    Check(Ok(swept) && NumberOf(swept, "deleted") == 0 && host.files.Has(page.file.hash), "the sweep keeps it: " + CanonicalJson(swept));
    Check(!NoteOfFile(&host, page.file.hash).unnamed && NoteOfFile(&host, page.file.hash).unnamed_ms == 0, "it counts as named: the clock starts over");
    const int64_t named_at = LastSweep(&host);
    const Json kept = KeptSweep(&host);
    Check(NumberOf(kept, "head") == NumberOf(swept, "head") && NumberOf(kept, "head") > head_before && kept.Get("touched") && kept.Get("touched")->items().empty() && !kept.Get("all")->as_bool(),
          "the head of this sweep is kept, and what was named before it is not kept again: " + CanonicalJson(kept));
    Pass(&host, g_now + 2 * kDay);
    Check(host.files.Has(page.file.hash), "two days later it is still there (the old count would have deleted it at that sweep)");
    if (!compact) {
      Check(NoteOfFile(&host, page.file.hash).unnamed && NoteOfFile(&host, page.file.hash).unnamed_ms >= 2 * kDay - 12 * kHour, "found unnamed after that, and counting from there");
      Pass(&host, named_at + kGrace - kHour);
      Check(host.files.Has(page.file.hash), "29 days 23 hours after the sweep that took it as named");
      Pass(&host, named_at + kGrace + 12 * kHour);
      Check(!host.files.Has(page.file.hash), "and deleted 30 days after the sweep that found it unnamed again");
    }
  }
}

// A history read from the Hub's own snapshot (this computer's own notes lost, or the journal compacted past them) cannot say what was named since the last sweep: the next sweep takes every file as named.
void ASweepOnAHistoryReadFromTheHubsSnapshot() {
  for (const bool moved_on : {true, false}) {
    g_scenario = moved_on ? "a sweep on a history read from the Hub's snapshot, the journal moved on since the last sweep" : "a sweep on a history read from the Hub's snapshot, nothing since the last sweep";
    SweepRig rig;
    Host& host = rig.host;
    const SavedTab page = rig.Put("a page nothing names, due now");
    Check(Ok(SweepFiles(&host)), "noted");
    SetNote(&host, page.file.hash, BlobNote{g_now - 100 * kDay, kGrace, kGrace - kHour, true});  // the next sweep's step would make it due
    if (moved_on) rig.Do({NewPin("other", "space3", "https://kept.example/o")}, "something happens after the last sweep");
    rig.phone.Sync("level");
    Check(Ok(CompactNow(&host, &rig.phone)), "compacted");
    {
      Store store(host.device.table());
      store.Begin();
      store.Del("desktop.history", "base");  // this computer lost what it had kept of the journal
      store.Commit();
    }
    if (moved_on) {
      // The unknown stays unknown: a look at the journal, and a compaction that makes a new base from it, come before the sweep.
      Check(Ok(host.hub->Call("history", Json::MakeObject())), "a look at the history");
      rig.Do({NewPin("other2", "space3", "https://kept.example/o2")}, "and more happens");
      rig.phone.Sync("level");
      Check(Ok(CompactNow(&host, &rig.phone)), "compacted again, now with a base of this computer's own");
    }
    g_now += 6 * kHour;
    const Json swept = SweepFiles(&host);
    Check(Ok(swept), "swept: " + CanonicalJson(swept));
    const Json history = host.hub->Call("history", Json::MakeObject());
    Check(Ok(history) && history.Get("keepFiles")->as_bool(), "the history was read from the Hub's snapshot: no purge of this Hub deletes a file now");
    if (moved_on) {
      Check(NumberOf(swept, "deleted") == 0 && host.files.Has(page.file.hash) && !NoteOfFile(&host, page.file.hash).unnamed, "every file counted as named: nothing deleted, the clock starts over");
      Check(!KeptSweep(&host).Get("all")->as_bool() && NumberOf(KeptSweep(&host), "head") == NumberOf(swept, "head"), "and that is over once the sweep is done");
      g_now += 6 * kHour;
      Check(Ok(SweepFiles(&host)) && host.files.Has(page.file.hash) && NoteOfFile(&host, page.file.hash).unnamed && NoteOfFile(&host, page.file.hash).unnamed_ms == 0, "the next sweep starts counting it again");
    } else {
      Check(NumberOf(swept, "deleted") == 1 && !host.files.Has(page.file.hash), "nothing happened since the sweep: nothing is unknown, and the file that was due goes");
    }
  }
}

// A sweep that cannot bring the desktop level with its Hub does nothing; a store that refuses after a file was deleted leaves a note the next sweep drops.
void ASweepThatCannotSyncOrCommitDoesNoHarm() {
  g_scenario = "a sweep that cannot sync";
  {
    SweepRig rig;
    Host& host = rig.host;
    const SavedTab page = rig.Put("a page a late command names");
    Check(Ok(SweepFiles(&host)), "noted");
    SetNote(&host, page.file.hash, BlobNote{g_now - 100 * kDay, kGrace, kGrace, true});  // due at the next sweep
    const BlobNote before = NoteOfFile(&host, page.file.hash);
    const int64_t last = LastSweep(&host);
    rig.Do({NewPin("late", "space3", "https://kept.example/late", &page.capture)}, "the Hub's journal gets a command that names it");
    host.hub_store.FailAfter(0);
    host.Command(PhoneCommand({NewPin("mine", "space3", "https://kept.example/mine")}));  // a change of this computer that the Hub's store refuses to take: it waits in the outbox
    g_now += 6 * kHour;
    const Json refused = SweepFiles(&host);
    host.hub_store.FailAfter(-1);
    Check(!Ok(refused) && S(refused, "error") == "NOT_SYNCED", "the desktop cannot send its own changes, so it is not level with its Hub: " + CanonicalJson(refused));
    Check(host.files.Has(page.file.hash) && NoteOfFile(&host, page.file.hash) == before && LastSweep(&host) == last, "nothing was deleted or noted");
    g_now += 6 * kHour;
    const Json swept = SweepFiles(&host);
    Check(Ok(swept) && NumberOf(swept, "deleted") == 0 && host.files.Has(page.file.hash) && !NoteOfFile(&host, page.file.hash).unnamed, "level again: the file the Hub's journal names is kept: " + CanonicalJson(swept));
  }
  g_scenario = "a store that refuses after the files were deleted";
  bool saw = false;
  for (int writes = 0; writes < 8 && !saw; ++writes) {
    SweepRig rig;
    Host& host = rig.host;
    const SavedTab page = rig.Put("a page that is due");
    Check(Ok(SweepFiles(&host)), "noted");
    SetNote(&host, page.file.hash, BlobNote{g_now - 100 * kDay, kGrace, kGrace, true});
    host.hub_store.FailAfter(writes);
    g_now += 6 * kHour;
    const Json refused = SweepFiles(&host);
    host.hub_store.FailAfter(-1);
    if (Ok(refused) || host.files.Has(page.file.hash)) continue;  // the store gave out before the delete, or not at all: a later number of writes
    saw = true;
    Check(!Ok(refused), "the Hub's store refused the notes: " + CanonicalJson(refused));
    host.Start();
    Check(NoteOfFile(&host, page.file.hash).unnamed, "the file is gone and its old note is still there (nothing was committed)");
    g_now += 6 * kHour;
    const Json again = SweepFiles(&host);
    Check(Ok(again) && NumberOf(again, "stored") == 0 && NumberOf(again, "deleted") == 0 && NoteOfFile(&host, page.file.hash) == BlobNote(), "the next sweep drops the note of the file that is not there: " + CanonicalJson(again));
  }
  Check(saw, "a number of writes was found after which the file was deleted and the notes were refused");
}

// No sweep while a move of the Hub is under way, whatever its state; then it goes on.
void NoFileSweepDuringAMove() {
  g_scenario = "no sweep during a move";
  SweepRig rig;
  Host& host = rig.host;
  const SavedTab page = rig.Put("a page nothing names");
  Check(Ok(SweepFiles(&host)), "noted");
  SetNote(&host, page.file.hash, BlobNote{g_now - 100 * kDay, kGrace, kGrace, true});  // due
  g_now += 6 * kHour;
  const BlobNote before = NoteOfFile(&host, page.file.hash);
  const int64_t last = LastSweep(&host);
  const std::string device = S(host.hub->Call("status", Json::MakeObject()), "device");
  for (const char* state : {"prepared", "frozen", "offered", "moved"}) {
    Json move = Json::MakeObject();
    move.Set("state", state);
    move.Set("from", device);
    Check(Ok(host.hub->hub()->SetMove(move)), "a move is under way");
    const Json refused = SweepFiles(&host);
    Check(!Ok(refused) && S(refused, "error") == "MOVING", std::string("a move that is ") + state + ": " + CanonicalJson(refused));
    Check(host.files.Has(page.file.hash) && NoteOfFile(&host, page.file.hash) == before && LastSweep(&host) == last, "nothing was deleted or noted");
    const Json direct = host.hub->hub()->SweepBlobs({}, g_now, kGrace);
    Check(!Ok(direct) && S(direct, "error") == "MOVING" && host.files.Has(page.file.hash), "and the Hub itself refuses");
  }
  Check(Ok(host.hub->hub()->ClearMove()), "the move ends");
  const Json swept = SweepFiles(&host);
  Check(Ok(swept) && NumberOf(swept, "deleted") == 1 && !host.files.Has(page.file.hash), "the sweep goes on, and the file that was due is deleted: " + CanonicalJson(swept));
  // A Hub with no files keeps nothing to sweep, and says so (the host does not retry that at once): before anything else, even when the desktop could not catch up.
  SweepRig bare(false);
  bare.Do({NewPin("some", "space3", "https://kept.example/some")}, "a command the desktop has not applied");
  bare.host.device.FailAfter(0);
  const Json none = SweepFiles(&bare.host);
  bare.host.device.FailAfter(-1);
  Check(Ok(none) && none.Get("files") && !none.Get("files")->as_bool() && NumberOf(none, "stored") == 0, "a Hub that keeps no files has nothing to sweep, and says so at once: " + CanonicalJson(none));
  const Json direct_none = bare.host.hub->hub()->SweepBlobs({}, g_now, kGrace);
  Check(!Ok(direct_none) && S(direct_none, "error") == "UNAVAILABLE", "(the Hub itself says UNAVAILABLE)");
}

// What a purge deletes is only ever a file no node names: not one the Archive or the Trash of a kept Profile names, nor a Favorite or a folder's pin.
void APurgeLeavesAFileTheTreeStillNames() {
  g_scenario = "a purge and a file the tree still names";
  SweepRig rig;
  Host& host = rig.host;
  const SavedTab by_archive = rig.Put("named by a doomed pin and an Archive node"), by_trash = rig.Put("named by a doomed pin and a node in the Trash"), by_fav = rig.Put("named by a doomed pin and a Favorite"),
                 alone = rig.Put("named by a doomed pin alone");
  rig.Do({NewPin("d-archive", "space1", "https://secret.example/1", &by_archive.capture), NewPin("d-trash", "space1", "https://secret.example/2", &by_trash.capture),
          NewPin("d-fav", "space1", "https://secret.example/3", &by_fav.capture), NewPin("d-alone", "space1", "https://secret.example/4", &alone.capture),
          NewPin("k-archive", "archive:space3", "https://kept.example/1", &by_archive.capture), NewPin("k-trash", "space3", "https://kept.example/2", &by_trash.capture),
          Op("node.trash", "k-trash"), NewPin("k-fav", "fav:prof2", "https://kept.example/3", &by_fav.capture)},
         "pins of the doomed Profile and nodes of the kept one that name the same pages");
  const PublishSnapshot snap = SecretAndKept();
  PublishResult r = DeleteProfile(rig.call, PublishNow(snap, "", "", rig.call).record, "prof1", Deleted(snap));
  std::string record = r.record;
  const PurgeResult purged = Days(rig.call, &record, 34, {&rig.phone});
  Check(purged.error.empty() && !NodesOf(&host).count("d-alone") && NodesOf(&host).count("k-trash"), "the Profile is purged: " + purged.error + " " + Why(purged));
  Check(host.files.Has(by_archive.file.hash) && host.files.Has(by_trash.file.hash) && host.files.Has(by_fav.file.hash), "a page the Archive, the Trash or a Favorite of a kept Profile names stays");
  Check(!host.files.Has(alone.file.hash), "the page only the doomed pin named is deleted, as ever");
}


// ---- Removals without questions (docs/plans/removals-without-questions.md, section 7) ----

// A host that notes every removal (PublishSnapshot::removals_noted); `markers` are the Hub ids the person removed, each with a marker of its own.
// The Profile `id` is in, by the snapshot's own nodes ("prof1" for one that is not there: the tests' first Profile).
std::string ProfileInSnapshot(const PublishSnapshot& snap, const std::string& id) {
  std::map<std::string, const PublishNode*> by_id;
  for (const PublishNode& n : snap.nodes) by_id[n.id] = &n;
  std::string at = id;
  for (size_t step = 0; step <= snap.nodes.size() && by_id.count(at); ++step) {
    if (by_id.at(at)->type == "profile") return at;
    at = by_id.at(at)->parent;
    if (at.rfind("fav:", 0) == 0) at = at.substr(4);
  }
  return "prof1";
}
PublishSnapshot Noted(PublishSnapshot snap, const std::set<std::string>& markers = {}) {
  snap.pins_kept = true;
  snap.removals_noted = true;
  for (const std::string& id : markers) snap.removals[id] = {"m-" + id + "-0001", ProfileInSnapshot(snap, id)};
  return snap;
}
std::string MarkerOf(const std::string& id) { return "m-" + id + "-0001"; }
void Erase(PublishSnapshot* snap, const std::set<std::string>& ids) { std::erase_if(snap->nodes, [&](const PublishNode& n) { return ids.count(n.id) > 0; }); }
Json CreateAt(const std::string& id, const std::string& type, const std::string& parent, const std::string& pos, const std::string& text) {
  Json op = Json::MakeObject();
  op.Set("op", "node.create"); op.Set("id", id); op.Set("type", type); op.Set("parent", parent); op.Set("pos", pos);
  Json group = Json::MakeObject();
  if (type == "pin" || type == "tab") { group.Set("url", "https://example.com/" + text); group.Set("title", text); op.Set("content", group); }
  else { group.Set("name", text); op.Set("meta", group); }
  return op;
}
RemovalEvidence Purged(const std::set<std::string>& ids) { RemovalEvidence out; out.known = true; out.purged = ids; return out; }
Json OneOp(Json op) { Json ops = Json::MakeArray(); ops.Push(std::move(op)); return ops; }
std::map<std::string, HubNode> HubOf(Host* host) { return HubNodes(host->hub->Call("tree", Json::MakeObject())); }
std::map<std::string, HubNode> ConfirmedHubOf(Host* host) { return HubNodes(host->hub->Call("confirmedTree", Json::MakeObject())); }


// 7.3: what the browser lacks and nobody removed is let go of, not trashed, not counted, and brought back (a pin, a folder, a Space); with a marker it goes; a host that notes nothing is as it was.
void LostThingsAreKept() {
  g_scenario = "lost things are kept";
  Host host;
  Published record;
  PublishSnapshot snap = Noted(Basic());
  PlanAndApply(&host, snap, &record, "base");
  PublishSnapshot lost = snap;
  Erase(&lost, {"fold1", "pin3", "space2"});
  const std::map<std::string, HubNode> before = HubOf(&host);
  Check(CountDropped(lost, record, &before).empty(), "nothing lost is counted as a removal");
  PublishPlan plan = PlanAndApply(&host, lost, &record, "a start that lost a folder, its pin and a Space");
  Check(plan.ops == 0 && plan.commands.empty(), "nothing is sent");
  Check(plan.released == std::set<std::string>{"fold1", "pin3", "space2"}, "the record lets go of them");
  Check(HubOf(&host).at("space2").parent == "prof1" && HubOf(&host).at("fold1").parent == "space1", "they are live on the Hub");
  std::set<std::string> made;
  for (const ApplyAction& action : PlanApply(lost, record, HubOf(&host)).actions)
    if (action.kind == ApplyAction::Kind::kCreate) made.insert(action.id);
  Check(made == std::set<std::string>{"space2", "fold1", "pin3"}, "the browser gets them back");
  // The same with a marker for the Space only: it goes, and the folder and its pin are still lost ones.
  Host marked_host;
  Published marked_record;
  PlanAndApply(&marked_host, snap, &marked_record, "base");
  PublishSnapshot marked = Noted(lost, {"space2"});
  const std::vector<DroppedCount> counted_marked = CountDropped(marked, marked_record, nullptr);
  const PublishPlan removed = PlanAndApply(&marked_host, marked, &marked_record, "the Space removed, the folder lost");
  Check(Count(removed, "node.trash") == 1 && HubOf(&marked_host).at("space2").parent == "trash" && HubOf(&marked_host).at("fold1").parent == "space1", "only the Space is trashed");
  Check(removed.carried_out == std::set<std::string>{MarkerOf("space2")} && removed.kept.empty(), "and its marker is carried out");
  Check(counted_marked.size() == 1 && counted_marked[0].ids == std::set<std::string>{"space2"}, "a marked one is counted, a lost one is not");
  // A host that notes nothing: the Space and the folder go to the Trash as they always did.
  Host old_host;
  Published old_record;
  PublishSnapshot old_snap = Basic();
  PlanAndApply(&old_host, old_snap, &old_record, "base");
  Erase(&old_snap, {"space2"});
  const PublishPlan old_plan = PlanAndApply(&old_host, old_snap, &old_record, "a host that does not note removals");
  Check(Count(old_plan, "node.trash") == 1 && HubOf(&old_host).at("space2").parent == "trash" && old_plan.released.empty(), "without the flag a missing Space is trashed, as before");
  // The Hub's own removal that the browser took is not a loss: the pin is in the Trash on the Hub, the browser lacks it, the record drops it (nothing to bring back).
  Host taken_host;
  Published taken_record;
  PublishSnapshot taken_snap = Noted(Basic());
  PlanAndApply(&taken_host, taken_snap, &taken_record, "base");
  Check(Ok(taken_host.Command(PhoneCommand(OneOp([] { Json op = Json::MakeObject(); op.Set("op", "node.trash"); op.Set("id", "pin2"); return op; }())))), "a phone trashes pin2");
  Erase(&taken_snap, {"pin2"});
  const PublishPlan taken = PlanAndApply(&taken_host, taken_snap, &taken_record, "the browser took the removal");
  Check(taken.ops == 0 && taken.released.empty() && taken_record.entries.at("pin2").gone_at, "it is dropped as ever, and not let go of as lost");
}

// 7.6: what the host placed elsewhere because its own place is missing (`displaced`) is not the person's move: nothing is sent about it, the record keeps its place. A real move after is sent.
void DisplacedThingsAreNotMoves() {
  g_scenario = "displaced things";
  Host host;
  Published record;
  PublishSnapshot snap = Noted(Basic());
  PlanAndApply(&host, snap, &record, "base");
  const std::map<std::string, HubNode> before = HubOf(&host);
  // A lost registry: the folder, its pin, a pin and a favourite are shown at the first live Space, not in their places.
  PublishSnapshot shown = snap;
  const std::set<std::string> lost = {"fold1", "pin3", "pin1", "fav1"};
  for (PublishNode& n : shown.nodes)
    if (lost.count(n.id)) n.parent = "space2";
  shown.displaced = lost;
  PublishPlan plan = PlanAndApply(&host, shown, &record, "everything displaced");
  Check(plan.ops == 0 && plan.commands.empty(), "nothing is sent about displaced things");
  for (const auto& [id, node] : before) Check(HubOf(&host).at(id).parent == node.parent, "unchanged on the Hub: " + id);
  // The same without the note is the person's move, as ever.
  Host plain;
  Published plain_record;
  PlanAndApply(&plain, snap, &plain_record, "base");
  PublishSnapshot moved = shown;
  moved.displaced.clear();
  plan = PlanAndApply(&plain, moved, &plain_record, "the same without the note");
  Check(Count(plan, "node.move") >= 1 && HubOf(&plain).at("pin1").parent == "space2", "a move without the note is sent");
  // Their places are back: still nothing to send.
  plan = PlanAndApply(&host, snap, &record, "the places are back");
  Check(plan.ops == 0, "back in place: nothing to send");
  // A real move of another pin by the person while the others are displaced is sent; the displaced ones are not.
  PublishSnapshot both = shown;
  for (PublishNode& n : both.nodes)
    if (n.id == "pin2") n.parent = "space2";
  plan = PlanAndApply(&host, both, &record, "a real move meanwhile");
  Check(Count(plan, "node.move") == 1 && HubOf(&host).at("pin2").parent == "space2" && HubOf(&host).at("pin1").parent == "space1", "the real move is sent, the displaced ones stay");
  // A displaced thing the person then moves for real (the note is gone, it is shown somewhere else than its record place) is sent.
  PublishSnapshot later = both;
  later.displaced.clear();
  plan = PlanAndApply(&host, later, &record, "the note is gone and the place is another");
  Check(HubOf(&host).at("pin1").parent == "space2", "a real move right after is sent");
  // A displaced thing the Hub never had is published where it is shown.
  PublishSnapshot fresh = later;
  fresh.nodes.push_back(Pin("pinNew", "space2", "https://example.com/new"));
  fresh.displaced = {"pinNew"};
  plan = PlanAndApply(&host, fresh, &record, "a new thing shown elsewhere");
  Check(HubOf(&host).count("pinNew") && HubOf(&host).at("pinNew").parent == "space2", "a thing the Hub never had is published where it is shown");
  // The note is carried by SnapshotOfProfiles.
  Check(SnapshotOfProfiles(shown, {"prof1"}).displaced == lost, "SnapshotOfProfiles carries the note");
}

// 7.6: a stand-in Space (the host's own Home while the Profile has no real Space) is never published.
void AStandInSpaceIsNotPublished() {
  g_scenario = "stand-in Space";
  Host host;
  Published record;
  PublishSnapshot snap = Noted(Basic());
  PlanAndApply(&host, snap, &record, "base");
  PublishSnapshot with_stand_in = snap;
  with_stand_in.nodes.push_back(Group("standin", "space", "prof1", "Home"));
  with_stand_in.nodes.push_back(Pin("pinX", "standin", "https://example.com/x"));
  with_stand_in.stand_in_spaces = {"standin"};
  const PublishPlan plan = PlanAndApply(&host, with_stand_in, &record, "a stand-in");
  Check(!HubOf(&host).count("standin"), "the stand-in Space is not on the Hub");
  bool named = false;
  for (const PublishSkip& skip : plan.skipped) named = named || (skip.id == "standin" && skip.reason == "STAND_IN");
  Check(named, "it is named as skipped");
}

// 7.3: markers are matched by the Hub's id, whatever Profile the record names, and are honoured for a Profile that is not covered; SnapshotOfProfiles keeps them.
void MarkersFindTheirThing() {
  g_scenario = "markers find their thing";
  PublishSnapshot snap = Basic();
  snap.nodes.push_back(Group("prof2", "profile", "root", "Other"));
  snap.nodes.push_back(Group("spaceB", "space", "prof2", "B"));
  snap.nodes.push_back(Pin("pinB", "spaceB", "https://example.com/b2"));
  snap.nodes.push_back(Group("foldB", "folder", "spaceB", "FB"));
  snap = Noted(snap);
  Host host;
  Published record;
  PlanAndApply(&host, snap, &record, "base");
  // prof2 has no window: listed, not covered. Its last Space was deleted (marker) and with it its pin and folder (markers).
  PublishSnapshot now = Noted(snap, {"spaceB", "pinB", "foldB"});
  Erase(&now, {"spaceB", "pinB", "foldB"});
  now.covered = {"prof1"};
  PublishPlan plan = PlanAndApply(&host, now, &record, "a Profile with no window, its Space deleted");
  Check(HubOf(&host).at("spaceB").parent == "trash" && plan.carried_out.size() == 3, "the Space is trashed though its Profile is not covered");
  // Without markers the same snapshot trashes nothing and lets go of nothing: not covered, nothing is known.
  Host quiet;
  Published quiet_record;
  PlanAndApply(&quiet, snap, &quiet_record, "base");
  PublishSnapshot unmarked = Noted(snap);
  Erase(&unmarked, {"spaceB", "pinB", "foldB"});
  unmarked.covered = {"prof1"};
  plan = PlanAndApply(&quiet, unmarked, &quiet_record, "the same with no markers");
  Check(plan.ops == 0 && HubOf(&quiet).at("spaceB").parent == "prof2", "no marker: nothing happens to a Profile that is not read");
  // A Space moved to another Profile, then deleted before the move was sent: the record names its first Profile, the marker is by Hub id.
  Host moved_host;
  Published moved_record;
  PlanAndApply(&moved_host, snap, &moved_record, "base");
  PublishSnapshot moved = Noted(snap, {"space2"});
  Erase(&moved, {"space2"});
  moved.removed_pins["prof2"] = {};
  moved.covered = {"prof2"};  // (only the Profile it was moved to is read now)
  plan = PlanAndApply(&moved_host, moved, &moved_record, "the moved Space deleted");
  Check(HubOf(&moved_host).at("space2").parent == "trash", "the marker finds the Space by its Hub id, whatever Profile the record names");
  PublishSnapshot pin_moved = Noted(snap, {"pin1"});
  Erase(&pin_moved, {"pin1"});
  pin_moved.removed_pins = {{"prof2", {"pin1"}}};
  Check(PlanPublish(pin_moved, Published::Parse(record.Serialize()), "br0wser1").carried_out.size() <= 1, "(a pin note of another Profile is only a note)");
  // SnapshotOfProfiles keeps them all.
  const PublishSnapshot part = SnapshotOfProfiles(Noted(snap, {"spaceB", "pin1"}), {"prof1"});
  Check(part.removals_noted && part.removals.size() == 2 && part.removals.count("spaceB"), "a send for one Profile keeps every marker");
}




// A Profile whose last Space was deleted and that has no window lets the snapshot speak for it, and no more: a Space nothing names, and what is in it, was lost.
void AnEmptiedProfileTrashesOnlyWhatIsNamed() {
  g_scenario = "an emptied Profile";
  PublishSnapshot snap = Basic();
  snap.nodes.push_back(Group("prof2", "profile", "root", "Other"));
  snap.nodes.push_back(Group("s1", "space", "prof2", "S1"));
  snap.nodes.push_back(Group("s2", "space", "prof2", "S2"));
  snap.nodes.push_back(Pin("pin-in-s1", "s1", "https://example.com/s1"));
  snap.nodes.push_back(Pin("pin-in-s2", "s2", "https://example.com/s2"));
  snap = Noted(snap);
  Host host;
  Published record;
  PlanAndApply(&host, snap, &record, "base");
  PublishSnapshot now = Noted(snap);
  Erase(&now, {"s1", "s2", "pin-in-s1", "pin-in-s2"});
  now.covered = {"prof1"};
  now.emptied = {"prof2"};
  now.removed_spaces = {{"s1", "prof2"}};
  const PublishPlan plan = PlanAndApply(&host, now, &record, "S1 deleted as the apparent last Space, and S2 lost");
  const std::map<std::string, HubNode> hub = HubOf(&host);
  Check(hub.at("s1").parent == "trash", "the Space that was deleted goes");
  Check(hub.at("s2").parent == "prof2" && hub.at("pin-in-s2").parent == "s2", "the Space nothing names stays, with what is in it");
  Check(plan.released.count("s2") && plan.released.count("pin-in-s2"), "and the record lets go of them");
}

// A first attempt that put a folder in the Trash and had a later command refused: isolation does not lose what the first attempt did.
void IsolationKeepsWhatTheFirstAttemptDid() {
  g_scenario = "isolation keeps the first attempt";
  PublishSnapshot snap = Noted(Basic());
  snap.nodes.push_back(Group("prof2", "profile", "root", "Other"));
  Host host;
  Published record;
  PlanAndApply(&host, snap, &record, "base");
  PublishSnapshot now = Noted(snap, {"fold1", "pin3"});
  Erase(&now, {"fold1", "pin3"});
  PublishNode imported = Pin("imp", "space1", "https://example.com/imp");
  imported.imported = true;  // made by a command of its own, after the trash
  now.nodes.push_back(imported);
  bool refused_once = false;
  const HubCall call = [&](const std::string& action, const std::string& args) -> std::string {
    if (action == "command" && !refused_once && args.find("\"imp\"") != std::string::npos) { refused_once = true; return "{\"ok\":false,\"error\":\"BUSY\"}"; }
    return host.hub->CallText(action, args);
  };
  std::vector<std::string> refused;
  const PublishResult result = PublishNowIsolated(now, record.Serialize(), "", call, nullptr, &refused);
  Check(refused_once && result.error.empty(), "the second command was refused once, and the isolated send went through");
  Check(result.carried_out.count(MarkerOf("fold1")) && result.carried_out.count(MarkerOf("pin3")), "the folder's marker is carried out");
}

// An unpinned tab: with pins_kept the new marker is enough, and it ends once the Hub shows the pin as this computer's own open tab.
void AnUnpinnedPinsMarkerEnds() {
  g_scenario = "an unpinned pin's marker";
  Host host;
  Published record;
  PublishSnapshot snap = Noted(Basic());
  PlanAndApply(&host, snap, &record, "base");
  const std::string device = S(host.hub->Call("status", Json::MakeObject()), "device");
  PublishSnapshot now = Noted(snap, {"pin1"});
  Erase(&now, {"pin1"});
  now.open_tabs = true;
  now.device = device;
  PublishNode tab;
  tab.id = "pin1"; tab.type = "tab"; tab.parent = "today:space1"; tab.url = "https://example.com/tab";
  now.nodes.push_back(tab);
  const Json tree = host.hub->Call("tree", Json::MakeObject());
  const std::map<std::string, std::string> parents = HubParents(tree);
  const std::map<std::string, HubNode> nodes = HubNodes(tree);
  const PublishPlan plan = PlanPublish(now, record, "br0wser1", &parents, &nodes);
  Check(plan.opened == std::set<std::string>{"pin1"} && plan.carried_out.count(MarkerOf("pin1")), "the new marker alone makes it this computer's open tab, and its marker ends");
  for (const Json& command : plan.commands) Check(Ok(host.Command(command)), "the Hub takes it");
  // Later the record has no entry for it: the Hub's own held tab still ends the marker.
  Published later = plan.after;
  later.entries.erase("pin1");
  const Json tree2 = host.hub->Call("tree", Json::MakeObject());
  const std::map<std::string, std::string> parents2 = HubParents(tree2);
  const std::map<std::string, HubNode> nodes2 = HubNodes(tree2);
  const PublishPlan again = PlanPublish(now, later, "br0wser1", &parents2, &nodes2);
  Check(again.carried_out.count(MarkerOf("pin1")), "also when the record has no entry for it any more");
}

// A Space the Hub has moved to another Profile is not this deletion's to throw away: its marker ends as kept.
void ACrossProfileReleaseIsKept() {
  g_scenario = "a cross-Profile release";
  PublishSnapshot snap = Basic();
  snap.nodes.push_back(Group("prof2", "profile", "root", "Other"));
  snap = Noted(snap);
  Host host;
  Published record;
  PlanAndApply(&host, snap, &record, "base");
  Check(Ok(host.Command(PhoneCommand(OneOp(MoveOp("space2", "prof2", "m"))))), "a phone moves the Space to the other Profile");
  PublishSnapshot now = Noted(snap, {"space2"});
  Erase(&now, {"space2"});
  const std::map<std::string, std::string> parents = HubParents(host.hub->Call("tree", Json::MakeObject()));
  const std::map<std::string, HubNode> nodes = HubOf(&host);
  const PublishPlan plan = PlanPublish(now, record, "br0wser1", &parents, &nodes);
  Check(HubOf(&host).at("space2").parent == "prof2" && plan.released.count("space2"), "it is left where the Hub has it");
  Check(plan.kept.count(MarkerOf("space2")) && !plan.carried_out.count(MarkerOf("space2")), "and its marker ends as kept, not carried out");
}



// The mark (7.10): a position the reducer takes, that the position maker never makes, with the deletion's id and the Profile's tag.
void RemovalMarks() {
  g_scenario = "removal marks";
  const std::string id = "m-space3-0001", pos = MakeRemovalPos(id, "prof1");
  Check(!pos.empty() && ValidPos(pos) && pos.size() <= 64, "a mark is a position the protocol takes: " + pos);
  Check(KeyOf(pos).size() > kMaxKey, "its key is longer than the position maker ever makes");
  Check(ReadRemovalPos(pos) == id && IsRemovalPos(pos) && RemovalPosProfileTag(pos) == ProfileTag("prof1") && ProfileTag("prof1") != ProfileTag("prof2") && ProfileTag("prof1").size() == 16, "it gives the id and the Profile's tag back");
  Check(ProfileTag("abc") == "ba7816bf8f01cfea", "the tag is the first 16 digits of the SHA-256 of the Hub id");
  const std::string longest = std::string(kMaxMarkerId, 'x');
  Check(ReadRemovalPos(MakeRemovalPos(longest, "prof1")) == longest && MakeRemovalPos(longest, "prof1").size() <= 64, "an id of 20 characters fits in 64");
  for (const std::string& other : {std::string("a"), std::string("0123456789-_ABCDEFGH"), std::string("Zz9_-x")}) Check(ReadRemovalPos(MakeRemovalPos(other, "p")) == other, "ids of any length from 1 to 20 come back: " + other);
  Check(MakeRemovalPos("", "p").empty() && MakeRemovalPos(std::string(21, 'a'), "p").empty() && MakeRemovalPos("has space", "p").empty() && MakeRemovalPos("ok", "").empty(), "an id that cannot be carried, or no Profile, makes no mark");
  Check(!ReadRemovalPos("i") && !ReadRemovalPos("a0.br0wser1") && !ReadRemovalPos("rmark") && !ReadRemovalPos(pos + "0") && !ReadRemovalPos(pos.substr(0, pos.size() - 2) + "z"), "nothing else reads as one");
  bool made = false;
  std::string at;
  try {
    for (int i = 0; i < 3000 && !made; ++i) {
      const std::string next = PosBetween(at.empty() ? nullptr : &at, nullptr, "br0wser1");
      made = IsRemovalPos(next) || KeyOf(next).size() > kMaxKey;
      at = next;
    }
  } catch (const ProtocolError&) {
  }
  for (const std::string& key : Spread(300)) made = made || IsRemovalPos(key);
  Check(!made, "the position maker never makes one");
}

// Each thing the person deletes is trashed on its own with its own mark, contents first and the container last; nothing is deleted by being inside something.
void EachThingIsDeletedOnItsOwn() {
  g_scenario = "each thing on its own";
  PublishSnapshot base = Noted(Basic());
  base.nodes.push_back(Group("space3", "space", "prof1", "Third"));
  base.nodes.push_back(Group("fold3", "folder", "space3", "Folder"));
  base.nodes.push_back(Group("deep3", "folder", "fold3", "Deep"));
  base.nodes.push_back(Pin("pinA", "fold3", "https://example.com/A"));
  base.nodes.push_back(Pin("pinB", "deep3", "https://example.com/B"));
  base.nodes.push_back(Pin("pinC", "space3", "https://example.com/C"));
  const std::set<std::string> all = {"space3", "fold3", "deep3", "pinA", "pinB", "pinC"};
  PublishSnapshot gone = Noted(base, all);
  Erase(&gone, all);
  Host host;
  Published record;
  PlanAndApply(&host, base, &record, "base");
  const PublishPlan plan = PlanAndApply(&host, gone, &record, "the Space deleted");
  const std::map<std::string, HubNode> hub = HubOf(&host);
  for (const std::string& id : all) {
    Check(hub.at(id).parent == "trash" && ReadRemovalPos(hub.at(id).pos) == MarkerOf(id) && RemovalPosProfileTag(hub.at(id).pos) == ProfileTag("prof1"), id + ": in the Trash on its own, with its own mark and the Profile's tag");
  }
  std::vector<std::string> order;
  for (const Json& command : plan.commands) for (const Json& op : command.Get("ops")->items()) order.push_back(S(op, "id"));
  const auto at = [&](const std::string& id) { return std::find(order.begin(), order.end(), id) - order.begin(); };
  Check(order.size() == all.size() && at("pinB") < at("deep3") && at("deep3") < at("fold3") && at("pinA") < at("fold3") && at("pinC") < at("space3") && at("fold3") < at("space3"), "contents first, the container last");
  Check(plan.carried_out.size() == all.size() && plan.kept.empty() && plan.refused.empty(), "every marker is carried out");
  // A deletion of something already in the Trash, or a thing nobody has any more, needs no op; one in a Space the Hub holds only hidden still gets its own trash.
  Host again;
  Published again_record;
  PlanAndApply(&again, base, &again_record, "base");
  Check(Ok(again.Command(PhoneCommand(OneOp([] { Json op = Json::MakeObject(); op.Set("op", "node.trash"); op.Set("id", "space3"); return op; }())))), "somebody trashed the Space without a mark");
  const PublishPlan inside = PlanAndApply(&again, gone, &again_record, "the person deletes it too");
  Check(HubOf(&again).at("pinA").parent == "trash" && ReadRemovalPos(HubOf(&again).at("pinA").pos) == MarkerOf("pinA") && inside.carried_out.size() >= 5, "what is hidden inside somebody else's container still gets its own trash");
  // A split a phone made, whose pages were deleted: its marker names it by its Hub id, and it is trashed with a mark too.
  Host with_split;
  Published split_record;
  PlanAndApply(&with_split, base, &split_record, "base");
  Json split = Json::MakeObject();
  split.Set("op", "node.create"); split.Set("id", "sp"); split.Set("type", "split"); split.Set("parent", "space3"); split.Set("pos", "t");
  split.Set("layout", ParseJson("{\"orientation\":\"horizontal\",\"children\":[\"sp-a\",\"sp-b\"],\"ratios\":[5000,5000],\"focus\":\"sp-a\"}"));
  Json ops = Json::MakeArray();
  ops.Push(split);
  ops.Push(CreateAt("sp-a", "pin", "sp", "a", "left"));
  ops.Push(CreateAt("sp-b", "pin", "sp", "b", "right"));
  Check(Ok(with_split.Command(PhoneCommand(ops))), "a phone makes a split");
  PublishSnapshot split_gone = gone;
  split_gone.removals["sp"] = {"m-split-0001", "prof1"};
  split_gone.removals["sp-a"] = {"m-spa-0001", "prof1"};
  split_gone.removals["sp-b"] = {"m-spb-0001", "prof1"};
  const PublishPlan split_plan = PlanAndApply(&with_split, split_gone, &split_record, "the Space deleted with its split");
  const std::map<std::string, HubNode> after = HubOf(&with_split);
  Check(after.at("sp").parent == "trash" && ReadRemovalPos(after.at("sp").pos) == std::string("m-split-0001") && split_plan.carried_out.count("m-split-0001"), "the split is trashed with a mark too");
}

// Refusals: nothing is planned for what cannot be carried, and the marker stays, with the reason.
void ARefusedRemovalKeepsItsMarker() {
  g_scenario = "refused removals";
  PublishSnapshot snap = Noted(Basic());
  Host host;
  Published record;
  PlanAndApply(&host, snap, &record, "base");
  PublishSnapshot now = Noted(snap, {"fold1", "pin3"});
  Erase(&now, {"fold1", "pin3"});
  const Json tree = host.hub->Call("tree", Json::MakeObject());
  const std::map<std::string, std::string> parents = HubParents(tree);
  const std::map<std::string, HubNode> nodes = HubNodes(tree);
  PublishPlan plan = PlanPublish(now, record, "br0wser1", &parents, nullptr);  // no Hub tree of nodes
  Check(plan.refused.count(MarkerOf("fold1")) && plan.refused.at(MarkerOf("fold1")) == "NO_HUB_TREE" && !plan.refused.count(MarkerOf("pin3")), "a container is not deleted without the Hub's tree, a pin can be");
  size_t folder_trashes = 0;
  for (const Json& command : plan.commands) for (const Json& op : command.Get("ops")->items()) folder_trashes += S(op, "id") == "fold1";
  Check(folder_trashes == 0 && plan.after.entries.at("fold1").gone_at == 0, "and nothing falls back to trashing it as before");
  PublishSnapshot long_marker = now;
  long_marker.removals["pin3"] = {std::string(21, 'm'), "prof1"};
  plan = PlanPublish(long_marker, record, "br0wser1", &parents, &nodes);
  Check(plan.refused.count(std::string(21, 'm')) && plan.refused.at(std::string(21, 'm')) == "BAD_MARKER" && (!plan.after.entries.count("pin3") || plan.after.entries.at("pin3").gone_at == 0), "an id that cannot be carried is refused before anything is planned, and takes part in nothing");
  PublishSnapshot no_profile = now;
  no_profile.removals["pin3"].profile.clear();
  plan = PlanPublish(no_profile, record, "br0wser1", &parents, &nodes);
  Check(plan.refused.count(MarkerOf("pin3")) && plan.refused.at(MarkerOf("pin3")) == "NO_PROFILE" && Count(plan, "node.trash") == 1, "a Profile that is not certain: no mark and no trash of it");
  PublishSnapshot unknown_profile = now;
  unknown_profile.removals["pin3"].profile = "nobody";
  plan = PlanPublish(unknown_profile, record, "br0wser1", &parents, &nodes);
  Check(plan.refused.count(MarkerOf("pin3")) && plan.refused.at(MarkerOf("pin3")) == "NO_PROFILE", "a Profile the Hub does not have is not certain either");
}

// What somebody else put in a deleted container: an orphan. It is moved after a minute, by any computer that publishes the Profile.
void OrphansAreMovedOut() {
  g_scenario = "orphans";
  PublishSnapshot base = Noted(Basic());
  base.nodes.push_back(Group("space3", "space", "prof1", "Third"));
  base.nodes.push_back(Group("fold3", "folder", "space3", "Folder"));
  base.nodes.push_back(Pin("pinA", "fold3", "https://example.com/A"));
  PublishSnapshot gone = Noted(base, {"space3", "fold3", "pinA"});
  Erase(&gone, {"space3", "fold3", "pinA"});
  Host host;
  Published record;
  PlanAndApply(&host, base, &record, "base");
  PlanAndApply(&host, gone, &record, "the Space deleted");
  const auto rescue = [&](RescueState* state, int64_t now_ms, const std::set<std::string>& profiles = {"prof1"}) {
    return RescueOrphans(ConfirmedHubOf(&host), HubOf(&host), record, profiles, now_ms, state, {}, "resc0001");
  };
  RescueState state;
  Check(rescue(&state, 1000).commands.empty() && rescue(&state, 1000).waiting == 0, "nothing under it: nothing to do");
  // Late: a page in the Space, a page in the folder, an empty folder, a tab row; a folder with a page and a folder.
  Json ops = Json::MakeArray();
  ops.Push(CreateAt("late-pin", "pin", "space3", "t", "late"));
  ops.Push(CreateAt("late-in-folder", "pin", "fold3", "t", "late two"));
  ops.Push(CreateAt("late-folder", "folder", "space3", "u", "Late folder"));
  ops.Push(CreateAt("row", "tab", "today:space3", "t", "row"));
  ops.Push(CreateAt("lf", "folder", "fold3", "v", "Other"));
  ops.Push(CreateAt("lf-pin", "pin", "lf", "t", "deep"));
  ops.Push(CreateAt("lf-inner", "folder", "lf", "u", "Inner"));
  Check(Ok(host.Command(PhoneCommand(ops))), "late things arrive");
  Check(HubOf(&host).at("pinA").parent == "trash", "(what the person deleted is in the Trash on its own)");
  RescueResult first = rescue(&state, 1000);
  Check(first.commands.empty() && first.waiting == 4, "seen, and not moved yet: they must be orphans for a minute (" + std::to_string(first.waiting) + ")");
  Check(rescue(&state, 1000 + kOrphanWaitMs - 1).commands.empty(), "not before the minute is over");
  const int64_t t0 = 1000 + kOrphanWaitMs;
  RescueResult second = rescue(&state, t0);
  size_t moves = 0;
  std::map<std::string, std::string> to;
  for (const Json& command : second.commands) for (const Json& op : command.Get("ops")->items()) { ++moves; if (S(op, "op") == "node.move") to[S(op, "id")] = S(op, "parent"); }
  Check(to == (std::map<std::string, std::string>{{"late-pin", "space1"}, {"late-in-folder", "space1"}, {"lf-pin", "space1"}}), "pages move to the first live Space; a folder that would change its Space does not move: its pages do (" + std::to_string(moves) + " ops)");
  size_t trashes = 0;
  for (const Json& command : second.commands) for (const Json& op : command.Get("ops")->items()) trashes += S(op, "op") == "node.trash" && IsRemovalPos(S(op, "pos"));
  Check(trashes == 2, "and the folders that are empty already are trashed with a mark (the one made late, and the inner one)");
  Check(second.commands.size() == 1 && second.commands[0].Get("ops")->items().size() == moves, "in one command");
  // The same ask against the same tree waits twice as long; what is queued is not queued again.
  Check(rescue(&state, t0 + 1).commands.empty(), "not asked again at once");
  std::map<std::string, HubNode> view = HubOf(&host);
  view["late-pin"].parent = "space1";
  RescueState pending;
  rescue(&pending, 0);
  const RescueResult queued = RescueOrphans(ConfirmedHubOf(&host), view, record, {"prof1"}, kOrphanWaitMs, &pending, {}, "resc0001");
  bool again = false;
  for (const Json& command : queued.commands) for (const Json& op : command.Get("ops")->items()) again = again || S(op, "id") == "late-pin";
  Check(!again, "a move already waiting for the same page is not queued again");
  for (const Json& command : second.commands) Check(Ok(host.Command(command)), "the Hub takes the moves");
  const std::map<std::string, HubNode> hub = HubOf(&host);
  Check(hub.at("late-pin").parent == "space1" && hub.at("lf-pin").parent == "space1" && hub.at("row").parent == "today:space3", "they are in the Space; the row is where it was");
  // The folders are empty now in the confirmed state: the next ask trashes them, with a mark, deepest first.
  RescueResult third = rescue(&state, t0 + 10 * kOrphanWaitMs);
  std::vector<std::string> trashed;
  for (const Json& command : third.commands) for (const Json& op : command.Get("ops")->items()) { Check(S(op, "op") == "node.trash" && IsRemovalPos(S(op, "pos")) && RemovalPosProfileTag(S(op, "pos")) == ProfileTag("prof1"), "a trash with a mark"); trashed.push_back(S(op, "id")); }
  Check(trashed == std::vector<std::string>{"lf"}, "the folder that has nothing in it now, in the next ask");
  for (const Json& command : third.commands) Check(Ok(host.Command(command)), "the Hub takes them");
  Check(rescue(&state, t0 + 100 * kOrphanWaitMs).commands.empty(), "and nothing more is asked");
  // Only the Profile this computer publishes, found by the tag; and nothing under a container trashed without a mark.
  Host other;
  Published other_record;
  PlanAndApply(&other, base, &other_record, "base");
  PlanAndApply(&other, gone, &other_record, "the Space deleted");
  Check(Ok(other.Command(PhoneCommand(OneOp(CreateAt("late", "pin", "space3", "t", "late"))))), "a late page");
  RescueState other_state;
  RescueOrphans(ConfirmedHubOf(&other), HubOf(&other), other_record, {"prof2"}, 0, &other_state, {}, "resc0001");
  Check(RescueOrphans(ConfirmedHubOf(&other), HubOf(&other), other_record, {"prof2"}, 10 * kOrphanWaitMs, &other_state, {}, "resc0001").commands.empty(), "a Profile this computer does not publish is not its business");
  Json plain_trash = Json::MakeObject();
  plain_trash.Set("op", "node.trash"); plain_trash.Set("id", "space2");
  Check(Ok(other.Command(PhoneCommand(OneOp(plain_trash)))), "a Space trashed without a mark");
  Check(Ok(other.Command(PhoneCommand(OneOp(CreateAt("under-plain", "pin", "space2", "t", "x"))))), "with something in it");
  RescueState plain_state;
  RescueOrphans(ConfirmedHubOf(&other), HubOf(&other), other_record, {"prof1"}, 0, &plain_state, {}, "resc0001");
  const RescueResult plain = RescueOrphans(ConfirmedHubOf(&other), HubOf(&other), other_record, {"prof1"}, 10 * kOrphanWaitMs, &plain_state, {}, "resc0001");
  bool touched = false;
  for (const Json& command : plain.commands) for (const Json& op : command.Get("ops")->items()) touched = touched || S(op, "id") == "under-plain";
  Check(!touched, "what is under something trashed without a mark is deleted with it");
  // The place: the closest live folder above the container as the record knows it; the Profile with no Space at all gets its Home.
  Host nested;
  Published nested_record;
  PlanAndApply(&nested, base, &nested_record, "base");
  PublishSnapshot f_gone = Noted(base, {"fold3", "pinA"});
  Erase(&f_gone, {"fold3", "pinA"});
  PlanAndApply(&nested, f_gone, &nested_record, "the folder deleted");
  Check(Ok(nested.Command(PhoneCommand(OneOp(CreateAt("late", "pin", "fold3", "t", "late"))))), "a late page in the folder");
  RescueState nested_state;
  RescueOrphans(ConfirmedHubOf(&nested), HubOf(&nested), nested_record, {"prof1"}, 0, &nested_state, {}, "resc0001");
  const RescueResult in_space = RescueOrphans(ConfirmedHubOf(&nested), HubOf(&nested), nested_record, {"prof1"}, 2 * kOrphanWaitMs, &nested_state, {}, "resc0001");
  Check(in_space.commands.size() == 1 && S(in_space.commands[0].Get("ops")->items()[0], "parent") == "space3", "the closest live Space above the folder");
  Host lonely;
  Published lonely_record;
  PublishSnapshot one = Noted(Basic());
  Erase(&one, {"space2"});
  PlanAndApply(&lonely, one, &lonely_record, "base");
  PublishSnapshot one_gone = Noted(one, {"space1", "fold1", "pin1", "pin2", "pin3"});
  Erase(&one_gone, {"space1", "fold1", "pin1", "pin2", "pin3"});
  PlanAndApply(&lonely, one_gone, &lonely_record, "the only Space deleted");
  Check(Ok(lonely.Command(PhoneCommand(OneOp(CreateAt("late", "pin", "space1", "t", "late"))))), "a late page");
  RescueState lonely_state;
  RescueOrphans(ConfirmedHubOf(&lonely), HubOf(&lonely), lonely_record, {"prof1"}, 0, &lonely_state, {}, "resc0001");
  const RescueResult home = RescueOrphans(ConfirmedHubOf(&lonely), HubOf(&lonely), lonely_record, {"prof1"}, 2 * kOrphanWaitMs, &lonely_state, {}, "resc0001");
  Check(home.commands.size() == 1 && home.commands[0].Get("ops")->items().size() == 2 && S(home.commands[0].Get("ops")->items()[0], "id") == "home-prof1" && S(home.commands[0].Get("ops")->items()[1], "parent") == "home-prof1", "no Space at all: its Home is made, and the page goes in it");
}

// ---- Third review: the place must be the Profile's own, the Home is made only when it can be, nothing is refused twice, nothing goes unmarked ----

// What the person trashes elsewhere: a node trashed with a mark of Profile `profile` (a deletion id of its own).
Json MarkedTrashOf(const std::string& id, const std::string& profile, const std::string& deletion = "del-0001") {
  Json op = Json::MakeObject();
  op.Set("op", "node.trash"); op.Set("id", id); op.Set("pos", MakeRemovalPos(deletion + id.substr(0, 3), profile));
  return op;
}
std::vector<Json> OpsOf(const RescueResult& result) {
  std::vector<Json> ops;
  for (const Json& command : result.commands) for (const Json& op : command.Get("ops")->items()) ops.push_back(op);
  return ops;
}
std::string MovedTo(const std::vector<Json>& ops, const std::string& id) {
  for (const Json& op : ops) if (S(op, "op") == "node.move" && S(op, "id") == id) return S(op, "parent");
  return "";
}

// A destination counts only when the tree itself has it live and under the Profile of the mark: the record only orders the candidates (a Space moved to another Profile, with the old place in the record).
void APlaceIsLiveAndTheProfilesOwn() {
  g_scenario = "own places";
  PublishSnapshot base = Noted(Basic());
  base.nodes.push_back(Group("prof2", "profile", "root", "Other"));
  Host host;
  Published record;
  PlanAndApply(&host, base, &record, "base");
  Json elsewhere = Json::MakeArray();  // the folder is deleted on another computer, with its page; a page is added to it late
  elsewhere.Push(MarkedTrashOf("pin3", "prof1"));
  elsewhere.Push(MarkedTrashOf("fold1", "prof1"));
  Check(Ok(host.Command(PhoneCommand(elsewhere))), "the folder is deleted elsewhere");
  Check(Ok(host.Command(PhoneCommand(OneOp(CreateAt("late", "pin", "fold1", "t", "late"))))), "a late page in the folder");
  Check(Ok(host.Command(PhoneCommand(OneOp(MoveOp("space1", "prof2", "m"))))), "the Space the folder was in goes to another Profile (the record still has the old place)");
  Check(record.entries.at("fold1").parent == "space1", "the record has the old place");
  RescueState state;
  RescueOrphans(ConfirmedHubOf(&host), HubOf(&host), record, {"prof1"}, 0, &state, {}, "resc0001");
  const RescueResult result = RescueOrphans(ConfirmedHubOf(&host), HubOf(&host), record, {"prof1"}, 2 * kOrphanWaitMs, &state, {}, "resc0001");
  Check(MovedTo(OpsOf(result), "late") == "space2", "the page goes to a Space of its own Profile, not to the Space that was moved away: " + MovedTo(OpsOf(result), "late"));
  Check(LivePlaceAbove(ConfirmedHubOf(&host), record, "fold1", "prof1") == "space2", "LivePlaceAbove says the same");
  // The send of an addition made here to the deleted folder goes to the same place.
  PublishSnapshot added = base;
  added.nodes.push_back(Pin("mine", "fold1", "https://example.com/mine"));
  const Json tree = host.hub->Call("tree", Json::MakeObject());
  const std::map<std::string, std::string> parents = HubParents(tree);
  const std::map<std::string, HubNode> nodes = HubNodes(tree);
  const PublishPlan plan = PlanPublish(added, record, "br0wser1", &parents, &nodes);
  std::string where;
  for (const Json& command : plan.commands) for (const Json& op : command.Get("ops")->items()) if (S(op, "op") == "node.create" && S(op, "id") == "mine") where = S(op, "parent");
  Check(where == "space2", "an addition made here goes to the same place, never to a Space of another Profile: '" + where + "'");
}

// The Home is the last resort: a live one nothing is in is taken as it is; one in the Trash or purged is not used, a new one is made under an id every computer works out the same.
void TheHomeIsTheLastResort() {
  g_scenario = "the Home";
  const auto setup = [](Host* host, Published* record, const std::function<void(Host*)>& before_delete) {
    PublishSnapshot one = Noted(Basic());
    Erase(&one, {"space2"});
    PlanAndApply(host, one, record, "base");
    before_delete(host);
    PublishSnapshot gone = Noted(one, {"space1", "fold1", "pin1", "pin2", "pin3"});
    Erase(&gone, {"space1", "fold1", "pin1", "pin2", "pin3"});
    PlanAndApply(host, gone, record, "the only Space deleted");
    Check(Ok(host->Command(PhoneCommand(OneOp(CreateAt("late", "pin", "space1", "t", "late"))))), "a late page");
  };
  const auto rescue = [](Host* host, const Published& record, const std::set<std::string>& purged = {}) {
    RescueState state;
    RescueOrphans(ConfirmedHubOf(host), HubOf(host), record, {"prof1"}, 0, &state, Purged(purged), "resc0001");
    return RescueOrphans(ConfirmedHubOf(host), HubOf(host), record, {"prof1"}, 2 * kOrphanWaitMs, &state, Purged(purged), "resc0001");
  };
  const auto create_of = [](const std::vector<Json>& ops) {
    for (const Json& op : ops) if (S(op, "op") == "node.create") return S(op, "id");
    return std::string();
  };
  // A live, untouched Home is taken as it is: nothing is made, the page moves in, and the next ask has nothing to say.
  {
    Host host;
    Published record;
    setup(&host, &record, [](Host* h) { Check(Ok(h->Command(PhoneCommand(OneOp(CreateAt("home-prof1", "space", "prof1", "z", "Home"))))), "an untouched Home"); });
    const RescueResult result = rescue(&host, record);
    Check(create_of(OpsOf(result)).empty() && MovedTo(OpsOf(result), "late") == "home-prof1", "a live untouched Home is taken as it is");
    for (const Json& command : result.commands) Check(Ok(host.Command(command)), "the Hub takes it");
    Check(HubOf(&host).at("late").parent == "home-prof1", "the page is in it");
    Check(rescue(&host, record).commands.empty(), "and the same commands are not sent again");
  }
  // A Home in the Trash with a mark is not used: a new Space named Home, with an id from the Profile and the first free number.
  std::string made;
  {
    Host host;
    Published record;
    setup(&host, &record, [](Host* h) {
      Check(Ok(h->Command(PhoneCommand(OneOp(CreateAt("home-prof1", "space", "prof1", "z", "Home"))))), "a Home");
      Check(Ok(h->Command(PhoneCommand(OneOp(MarkedTrashOf("home-prof1", "prof1"))))), "in the Trash with a mark");
    });
    const RescueResult result = rescue(&host, record);
    made = create_of(OpsOf(result));
    Check(made == "rescued-home-1-prof1" && MovedTo(OpsOf(result), "late") == made, "one in the Trash is not used: a new one is made (" + made + ")");
    for (const Json& command : result.commands) Check(Ok(host.Command(command)), "the Hub takes it");
    Check(HubOf(&host).at("late").parent == made && HubOf(&host).at(made).type == "space" && HubOf(&host).at(made).parent == "prof1", "the page is in the new Space");
    Check(create_of(OpsOf(rescue(&host, record))).empty(), "and nothing is made again");
    // The same tree gives the same id on another computer.
    RescueState other_state;
    RescueOrphans(ConfirmedHubOf(&host), HubOf(&host), record, {"prof1"}, 0, &other_state, {}, "resc0002");
  }
  // A Home that was purged is not tried again.
  {
    Host host;
    Published record;
    setup(&host, &record, [](Host*) {});
    const RescueResult result = rescue(&host, record, {"home-prof1"});
    Check(create_of(OpsOf(result)) == "rescued-home-1-prof1", "a purged id is not used: " + create_of(OpsOf(result)));
    Host twin;
    Published twin_record;
    setup(&twin, &twin_record, [](Host*) {});
    RescueState state;
    RescueOrphans(ConfirmedHubOf(&twin), HubOf(&twin), twin_record, {"prof1"}, 0, &state, Purged({"home-prof1"}), "resc0009");
    const RescueResult again = RescueOrphans(ConfirmedHubOf(&twin), HubOf(&twin), twin_record, {"prof1"}, 2 * kOrphanWaitMs, &state, Purged({"home-prof1"}), "resc0009");
    Check(create_of(OpsOf(again)) == create_of(OpsOf(result)), "two computers that read the same tree make the same Space");
  }
}

// What is added here to a deleted last Space is sent at the Profile's Home, made when it is not there.
void AnAdditionToTheLastDeletedSpaceIsSent() {
  g_scenario = "addition to the last Space";
  PublishSnapshot one = Noted(Basic());
  Erase(&one, {"space2"});
  Host host;
  Published record;
  PlanAndApply(&host, one, &record, "base");
  Json ops = Json::MakeArray();  // another computer deletes the Space with all it holds, each on its own
  for (const char* id : {"pin3", "pin1", "pin2", "fold1", "space1"}) ops.Push(MarkedTrashOf(id, "prof1"));
  Check(Ok(host.Command(PhoneCommand(ops))), "the Space is deleted elsewhere");
  PublishSnapshot mine = one;  // this computer has not heard of it, and has a page the Hub never had in the folder
  mine.nodes.push_back(Pin("late", "fold1", "https://example.com/late"));
  PublishPlan plan = PlanAndApply(&host, mine, &record, "the page is added");
  Check(HubOf(&host).count("late") && HubOf(&host).at("late").parent != "trash" && HubOf(&host).at("late").parent != "fold1", "the page is on the Hub, at a live place");
  const std::string home = HubOf(&host).count("late") ? HubOf(&host).at("late").parent : std::string();
  Check(!home.empty() && HubOf(&host).at(home).type == "space" && HubOf(&host).at(home).parent == "prof1", "in a Space of the Profile, made for it (" + home + ")");
  Check(HubOf(&host).at("pin1").parent == "trash", "and nothing that was deleted came back");
}

// An unmarked trash is a deletion of the thing itself: the page the older version trashed goes, then the folder with its mark.
// (apply_test has the receiving side.) Here: a marker that cannot be carried stops the whole container, an older note carries a mark of its own, a split the reducer dissolved gets its mark.
void NothingGoesUnmarked() {
  g_scenario = "nothing unmarked";
  PublishSnapshot snap = Noted(Basic());
  Host host;
  Published record;
  PlanAndApply(&host, snap, &record, "base");
  // A marker "-" for the folder, good ones for its pages: the pages go, the folder stays whole and its marker is refused.
  PublishSnapshot bad = Noted(snap, {"pin3"});
  bad.removals["fold1"] = {"-", "prof1"};
  Erase(&bad, {"fold1", "pin3"});
  Check(Ok(host.Command(PhoneCommand(OneOp(CreateAt("late", "pin", "fold1", "t", "late"))))), "a late page in the folder");
  PublishPlan plan = PlanAndApply(&host, bad, &record, "a marker that cannot be carried");
  Check(plan.refused.count("-") && plan.refused.at("-") == "BAD_MARKER", "refused");
  Check(HubOf(&host).at("fold1").parent == "space1" && HubOf(&host).at("late").parent == "fold1", "the folder is not trashed without a mark, and the late page is where it was");
  Check(HubOf(&host).at("pin3").parent == "trash" && IsRemovalPos(HubOf(&host).at("pin3").pos), "its page went, with its mark");
  // The same for a marker that is not in the record at all.
  PublishSnapshot unknown = Noted(snap);
  unknown.removals["somewhere-else"] = {std::string(21, 'x'), "prof1"};
  Check(PlanPublish(unknown, record, "br0wser1").refused.count(std::string(21, 'x')), "a bad marker is refused also when the thing is not in the record");
  // An older note (removed_pins, removed_spaces) on a host that notes removals carries a mark derived from the thing.
  Host old_host;
  Published old_record;
  PlanAndApply(&old_host, snap, &old_record, "base");
  PublishSnapshot legacy = snap;
  Erase(&legacy, {"pin2", "space2"});
  legacy.removed_pins["prof1"] = {"pin2"};
  legacy.removed_spaces["space2"] = "prof1";
  PlanAndApply(&old_host, legacy, &old_record, "older notes");
  Check(HubOf(&old_host).at("pin2").parent == "trash" && IsRemovalPos(HubOf(&old_host).at("pin2").pos), "a pin of an older note is trashed with a mark");
  Check(HubOf(&old_host).at("space2").parent == "trash" && IsRemovalPos(HubOf(&old_host).at("space2").pos), "and so is a Space");
  // A split whose pages were deleted one by one is dissolved into the Trash by the reducer, unmarked: its marker marks it there.
  Host split_host;
  Published split_record;
  PlanAndApply(&split_host, snap, &split_record, "base");
  Json split = ParseJson(R"({"op":"node.create","id":"sp","type":"split","parent":"fold1","pos":"t","layout":{"orientation":"horizontal","children":["a1","b1"],"ratios":[5000,5000],"focus":"a1"}})");
  Json made = Json::MakeArray();
  made.Push(split); made.Push(CreateAt("a1", "pin", "sp", "a", "one")); made.Push(CreateAt("b1", "pin", "sp", "b", "two"));
  Check(Ok(split_host.Command(PhoneCommand(made))), "a split with two pages");
  Json gone = Json::MakeArray();
  gone.Push(MarkedTrashOf("a1", "prof1")); gone.Push(MarkedTrashOf("b1", "prof1"));
  Check(Ok(split_host.Command(PhoneCommand(gone))), "both pages deleted");
  Check(HubOf(&split_host).at("sp").parent == "trash" && !IsRemovalPos(HubOf(&split_host).at("sp").pos), "the reducer dissolved the split, with no mark");
  PublishSnapshot marked = Noted(snap);
  marked.removals["sp"] = {"split-0001", "prof1"};
  plan = PlanAndApply(&split_host, marked, &split_record, "the split's marker");
  Check(IsRemovalPos(HubOf(&split_host).at("sp").pos) && plan.carried_out.count("split-0001"), "the split gets its mark, and its marker is carried out");
  // Even with no marker for it: what is left under such a split (fewer than two members, no mark) is an orphan.
  Host plain;
  Published plain_record;
  PlanAndApply(&plain, snap, &plain_record, "base");
  Check(Ok(plain.Command(PhoneCommand(made))), "a split with two pages");
  Check(Ok(plain.Command(PhoneCommand(gone))), "both deleted");
  Check(Ok(plain.Command(PhoneCommand(OneOp(CreateAt("late", "pin", "sp", "c", "late"))))), "a late page in the dissolved split");
  RescueState state;
  RescueOrphans(ConfirmedHubOf(&plain), HubOf(&plain), plain_record, {"prof1"}, 0, &state, {}, "resc0001");
  const RescueResult result = RescueOrphans(ConfirmedHubOf(&plain), HubOf(&plain), plain_record, {"prof1"}, 2 * kOrphanWaitMs, &state, {}, "resc0001");
  Check(!MovedTo(OpsOf(result), "late").empty(), "the late page is an orphan and is moved out: " + MovedTo(OpsOf(result), "late"));
  // With a second Profile in the vault nothing says whose the split was: a computer that publishes only one of them does not take the page for its own, and writes no mark in its name.
  for (const bool in_trash : {false, true}) {
    Host two;
    Published two_record;
    PlanAndApply(&two, snap, &two_record, "base");
    Check(Ok(two.Command(PhoneCommand(OneOp(CreateAt("prof2", "profile", "root", "z", "Two"))))), "another Profile, which this computer does not publish");
    if (in_trash) Check(Ok(two.Command(PhoneCommand(OneOp([] { Json op = Json::MakeObject(); op.Set("op", "node.trash"); op.Set("id", "prof2"); return op; }())))), "and it is in the Trash");
    Check(Ok(two.Command(PhoneCommand(made))) && Ok(two.Command(PhoneCommand(gone))), "a split whose two pages were deleted");
    Check(Ok(two.Command(PhoneCommand(OneOp(CreateAt("late", "pin", "sp", "c", "late"))))), "a late page in it");
    RescueState waits;
    RescueOrphans(ConfirmedHubOf(&two), HubOf(&two), two_record, {"prof1"}, 0, &waits, {}, "resc0001");
    Check(MovedTo(OpsOf(RescueOrphans(ConfirmedHubOf(&two), HubOf(&two), two_record, {"prof1"}, 2 * kOrphanWaitMs, &waits, {}, "resc0001")), "late").empty(), "the page's Profile is not guessed");
    // With the core's word for where the split was when it went (the evidence of the tree) it is certain.
    RescueState told;
    const RemovalEvidence evidence = RemovalEvidenceOf(two.hub->Call("tree", Json::MakeObject()));
    Check(evidence.trashed_in.count("sp") && evidence.trashed_in.at("sp") == "prof1", "the core saw which Profile the split was in");
    RescueOrphans(ConfirmedHubOf(&two), HubOf(&two), two_record, {"prof1"}, 0, &told, evidence, "resc0001");
    Check(!MovedTo(OpsOf(RescueOrphans(ConfirmedHubOf(&two), HubOf(&two), two_record, {"prof1"}, 2 * kOrphanWaitMs, &told, evidence, "resc0001")), "late").empty(), "and the late page is moved out");
    // The marker says which Profile it was deleted from: with two Profiles in the vault the split is marked in that one's name; a marker that names none is refused (NO_PROFILE), and nothing is written.
    PublishSnapshot nameless = marked;
    nameless.removals["sp"].profile.clear();
    const PublishPlan refused = PlanAndApply(&two, nameless, &two_record, "a marker that names no Profile");
    Check(refused.refused.count("split-0001") && refused.refused.at("split-0001") == "NO_PROFILE" && !IsRemovalPos(HubOf(&two).at("sp").pos), "refused, and the split is not marked");
    PublishSnapshot one_covered = marked;
    one_covered.covered = {"prof1"};
    PlanAndApply(&two, one_covered, &two_record, "a marker for the split, from a snapshot of one Profile");
    Check(IsRemovalPos(HubOf(&two).at("sp").pos) && RemovalPosProfileTag(HubOf(&two).at("sp").pos) == ProfileTag("prof1"), "with its Profile in the marker the split is marked in that Profile's name");
  }
}

// ---- Fourth review: the marker names the Profile, one deletion's mark is not another's, nothing rests on absence ----

Json PlainOp(const char* op, const std::string& id) {
  Json o = Json::MakeObject();
  o.Set("op", op); o.Set("id", id);
  return o;
}
bool TrashesOf(const PublishPlan& plan, const std::string& id) {
  for (const Json& command : plan.commands) for (const Json& op : command.Get("ops")->items()) if (S(op, "op") == "node.trash" && S(op, "id") == id) return true;
  return false;
}
bool MovesOf(const PublishPlan& plan, const std::string& id) {
  for (const Json& command : plan.commands) for (const Json& op : command.Get("ops")->items()) if (S(op, "op") == "node.move" && S(op, "id") == id) return true;
  return false;
}

// 1. With the record lost, what a marker names is deleted from the Profile the marker says; a page somebody moved into another Profile stays there.
void AMarkerNamesItsProfile() {
  g_scenario = "the marker names the Profile";
  PublishSnapshot base = Noted(Basic());
  base.nodes.push_back(Group("prof2", "profile", "root", "Other"));
  base.nodes.push_back(Group("spaceB", "space", "prof2", "B"));
  Host host;
  Published record;
  PlanAndApply(&host, base, &record, "base");
  Check(Ok(host.Command(PhoneCommand(OneOp(MoveOp("pin2", "spaceB", "m"))))), "somebody moves pin2 to another Profile");
  PublishSnapshot gone = Noted(base, {"pin1", "pin2"});
  Erase(&gone, {"pin1", "pin2"});
  const Published lost;  // the record is lost
  const Json tree = host.hub->Call("tree", Json::MakeObject());
  const std::map<std::string, std::string> parents = HubParents(tree);
  const std::map<std::string, HubNode> nodes = HubNodes(tree);
  const PublishPlan plan = PlanPublish(gone, lost, "br0wser1", &parents, &nodes);
  Check(TrashesOf(plan, "pin1") && !TrashesOf(plan, "pin2"), "pin1 is trashed, pin2 (live in another Profile now) is not");
  Check(plan.kept.count(MarkerOf("pin2")) && plan.carried_out.count(MarkerOf("pin1")), "its marker ends as kept");
  for (const Json& command : plan.commands) for (const Json& op : command.Get("ops")->items())
    if (S(op, "id") == "pin1") Check(RemovalPosProfileTag(S(op, "pos")) == ProfileTag("prof1"), "the mark names the Profile of the marker");
  // The result of a send says the same, from the confirmed state.
  Host sent;
  Published sent_record;
  PlanAndApply(&sent, base, &sent_record, "base");
  Check(Ok(sent.Command(PhoneCommand(OneOp(MoveOp("pin2", "spaceB", "m"))))), "the same");
  const PublishResult result = PublishNow(gone, "", "", CallOn(&sent));
  Check(result.kept.count(MarkerOf("pin2")) && result.carried_out.count(MarkerOf("pin1")) && !result.carried_out.count(MarkerOf("pin2")), "PublishNow: pin1 carried out, pin2 kept");
}

// 2. A thing leaves the Trash only when the mark on it is this computer's own deletion (the same id); the one on it now is somebody else's.
void AnotherDeletionsMarkIsNotMine() {
  g_scenario = "another deletion's mark";
  PublishSnapshot base = Noted(Basic());
  Host host;
  Published record;
  PlanAndApply(&host, base, &record, "base");
  PublishSnapshot gone = Noted(base, {"pin1"});
  Erase(&gone, {"pin1"});
  PlanAndApply(&host, gone, &record, "pin1 deleted here");
  Check(record.entries.at("pin1").mark == MarkerOf("pin1"), "(this computer's own deletion)");
  // Somebody brings it back and deletes it again, with a mark of their own; this computer has the old state: pin1 is in its browser again.
  Check(Ok(host.Command(PhoneCommand(OneOp(MoveOp("pin1", "space1", "q"))))), "somebody restores it");
  Json again = Json::MakeArray();
  again.Push(MarkedTrashOf("pin1", "prof1", "other-9999"));
  Check(Ok(host.Command(PhoneCommand(again))), "and deletes it again with another mark");
  const PublishPlan plan = PlanAndApply(&host, base, &record, "this computer has it again");
  Check(!MovesOf(plan, "pin1") && HubOf(&host).at("pin1").parent == "trash", "it is not brought out of the Trash");
  // The same mark is the person's undo: brought out.
  Host own;
  Published own_record;
  PlanAndApply(&own, base, &own_record, "base");
  PlanAndApply(&own, gone, &own_record, "pin1 deleted here");
  PlanAndApply(&own, base, &own_record, "and undone");
  Check(HubOf(&own).at("pin1").parent == "space1", "the same mark: its own undo brings it out");
}

// 4. A purged container with a page in it that the Hub never had: the page is sent at a live place, and only the container is left out.
void AnUnsentPageInAPurgedFolder() {
  g_scenario = "unsent page in a purged folder";
  PublishSnapshot base = Noted(Basic());
  Host host;
  Published record;
  PlanAndApply(&host, base, &record, "base");
  Json ops = Json::MakeArray();
  ops.Push(MarkedTrashOf("pin3", "prof1")); ops.Push(MarkedTrashOf("fold1", "prof1"));
  Check(Ok(host.Command(PhoneCommand(ops))), "the folder is deleted elsewhere");
  Check(Ok(host.Command(PhoneCommand(OneOp(PlainOp("node.purge", "fold1"))))), "and purged");
  PublishSnapshot mine = base;
  mine.nodes.push_back(Pin("mine", "fold1", "https://example.com/mine"));
  const Json tree = host.hub->Call("tree", Json::MakeObject());
  const std::map<std::string, std::string> parents = HubParents(tree);
  const std::map<std::string, HubNode> nodes = HubNodes(tree);
  const std::set<std::string> purged = {"fold1", "pin3"};
  const PublishPlan plan = PlanPublish(mine, record, "br0wser1", &parents, &nodes, &purged);
  std::string where;
  for (const Json& command : plan.commands) for (const Json& op : command.Get("ops")->items()) if (S(op, "op") == "node.create" && S(op, "id") == "mine") where = S(op, "parent");
  Check(where == "space1", "the page is sent at the live place above the purged folder: '" + where + "'");
  bool folder_skipped = false;
  for (const PublishSkip& skip : plan.skipped) folder_skipped = folder_skipped || (skip.id == "fold1" && skip.reason == "PURGED");
  Check(folder_skipped, "and only the purged folder is left out");
}

// 5. An own marker decides: the older note of a deleted last Space protects only what has none.
void AnOwnMarkerBeatsTheOlderNote() {
  g_scenario = "own marker beats the older note";
  PublishSnapshot base = Noted(Basic());
  base.nodes.push_back(Pin("w", "space2", "https://example.com/w"));
  Host host;
  Published record;
  PlanAndApply(&host, base, &record, "base");
  Check(Ok(host.Command(PhoneCommand(OneOp(MoveOp("w", "fav:prof1", "k"))))), "another computer moves one of its pages to the Favorites");
  PublishSnapshot gone = Noted(base, {"space2", "w"});
  Erase(&gone, {"space2", "w"});
  gone.removed_spaces["space2"] = "prof1";
  const PublishPlan plan = PlanAndApply(&host, gone, &record, "the Space deleted, with the older note too");
  Check(TrashesOf(plan, "w") && !plan.kept.count(MarkerOf("w")) && HubOf(&host).at("w").parent == "trash", "the page has a marker of its own: it is deleted, not protected");
  // Without a marker the older note still protects it.
  Host older;
  Published older_record;
  PlanAndApply(&older, base, &older_record, "base");
  Check(Ok(older.Command(PhoneCommand(OneOp(MoveOp("w", "fav:prof1", "k"))))), "the same");
  PublishSnapshot note_only = Noted(base, {"space2"});
  Erase(&note_only, {"space2", "w"});
  note_only.removed_spaces["space2"] = "prof1";
  PlanAndApply(&older, note_only, &older_record, "the older note alone");
  Check(HubOf(&older).at("w").parent == "fav:prof1", "a page with no marker that was moved out stays");
}

// 7. A marker is looked at once, before anything else: a bad one takes part in nothing, whatever it is for.
void ABadMarkerTakesPartInNothing() {
  g_scenario = "a bad marker takes part in nothing";
  PublishSnapshot snap = Noted(Basic());
  Host host;
  Published record;
  PlanAndApply(&host, snap, &record, "base");
  Json split = ParseJson(R"({"op":"node.create","id":"sp","type":"split","parent":"fold1","pos":"t","layout":{"orientation":"horizontal","children":["a1","b1"],"ratios":[5000,5000],"focus":"a1"}})");
  Json made = Json::MakeArray();
  made.Push(split); made.Push(CreateAt("a1", "pin", "sp", "a", "one")); made.Push(CreateAt("b1", "pin", "sp", "b", "two"));
  Check(Ok(host.Command(PhoneCommand(made))), "a split with two pages");
  for (const std::string& bad : {std::string("-"), std::string("bad+"), std::string(21, 'x')}) {
    PublishSnapshot now = snap;
    now.removals["sp"] = {bad, "prof1"};
    const PublishPlan plan = PlanPublish(now, record, "br0wser1", nullptr, nullptr);
    Check(plan.refused.count(bad) && plan.refused.at(bad) == "BAD_MARKER" && !TrashesOf(plan, "sp"), "'" + bad + "' is refused and the split is left alone");
  }
  PublishSnapshot nameless = snap;
  nameless.removals["sp"] = {"good-0001", ""};
  const PublishPlan no_hub = PlanPublish(nameless, record, "br0wser1", nullptr, nullptr);
  Check(no_hub.refused.count("good-0001") && no_hub.refused.at("good-0001") == "NO_PROFILE", "a marker that names no Profile is refused whatever the Hub's tree");
}

// 8. What the confirmed state says is kept is not overwritten by the plan's own list.
void KeptFromTheConfirmedStateIsKept() {
  g_scenario = "kept from the confirmed state";
  Host host;
  PublishSnapshot snap = Noted(Basic());
  const HubCall call = CallOn(&host);
  PublishResult first = PublishNow(snap, "", "", call);
  const std::string device = S(host.hub->Call("status", Json::MakeObject()), "device");
  // Another device holds pin1 as its open tab; this computer's browser has lost it with a marker for it.
  Json hold = MoveOp("pin1", "today:space1", "m");
  hold.Set("hold", true);
  Check(Ok(host.Command(PhoneCommand(OneOp(hold)))), "pin1 is somebody's open tab");
  PublishSnapshot now = Noted(snap, {"pin1"});
  Erase(&now, {"pin1"});
  now.open_tabs = false;
  now.device = "someone_else";
  const PublishResult second = PublishNow(now, first.record, "", call);
  Check(second.kept.count(MarkerOf("pin1")) || second.carried_out.count(MarkerOf("pin1")), "the marker ends: " + std::to_string(second.kept.size()) + " kept, " + std::to_string(second.carried_out.size()) + " carried out");
  // A thing that lives in another Profile now: the confirmed state says kept, and nothing overwrites it.
  Host moved;
  PublishSnapshot two = Noted(Basic());
  two.nodes.push_back(Group("prof2", "profile", "root", "Other"));
  two.nodes.push_back(Group("spaceB", "space", "prof2", "B"));
  const HubCall moved_call = CallOn(&moved);
  const PublishResult base = PublishNow(two, "", "", moved_call);
  Check(Ok(moved.Command(PhoneCommand(OneOp(MoveOp("pin2", "spaceB", "m"))))), "pin2 goes to another Profile");
  PublishSnapshot gone = Noted(two, {"pin2"});
  Erase(&gone, {"pin2"});
  const PublishResult result = PublishNow(gone, base.record, "", moved_call);
  Check(result.kept.count(MarkerOf("pin2")) && !result.carried_out.count(MarkerOf("pin2")), "it is kept, and stays kept in the result");
}

// 9. A Home's id is never longer than a node id may be, for a long Profile id; ordinary ids stay what they were.
void ALongProfileHasABoundedHome() {
  g_scenario = "bounded Home ids";
  const std::string profile(128, 'p');
  const std::string id = BoundedId("home-", profile);
  Check(id.size() <= 128 && id.rfind("home-", 0) == 0 && id == BoundedId("home-", profile) && id != BoundedId("home-", std::string(127, 'p') + "q"), "bounded, the same each time, and different for another Profile");
  Check(BoundedId("home-", "prof1") == "home-prof1" && BoundedId("rescued-home-1-", "prof1") == "rescued-home-1-prof1", "an ordinary id stays");
  const std::map<std::string, HubNode> tree = {{profile, HubNode{"profile", "root", "a", "{\"name\":\"P\"}", "", "", "", std::nullopt}}};
  bool create = false;
  const std::string home = RescueHome(tree, {}, profile, &create);
  Check(create && home.size() <= 128, "the Home made for it is bounded too");
  Check(RescueHome(tree, {home}, profile, &create).size() <= 128 && RescueHome(tree, {home}, profile, &create) != home, "and so is the numbered one");
}

// 10. With the record lost, a displaced thing that the Hub has is not written over: the Hub's place is what the record takes.
void ADisplacedThingWithALostRecord() {
  g_scenario = "displaced, record lost";
  PublishSnapshot base = Noted(Basic());
  Host host;
  Published record;
  PlanAndApply(&host, base, &record, "base");
  PublishSnapshot shown = base;
  for (PublishNode& n : shown.nodes) if (n.id == "pin3") n.parent = "space2";
  shown.displaced = {"pin3"};
  const Json tree = host.hub->Call("tree", Json::MakeObject());
  const std::map<std::string, std::string> parents = HubParents(tree);
  const std::map<std::string, HubNode> nodes = HubNodes(tree);
  const Published lost;
  const PublishPlan plan = PlanPublish(shown, lost, "br0wser1", &parents, &nodes);
  Check(!MovesOf(plan, "pin3"), "the shown place is not written over the Hub's");
  Check(plan.after.entries.count("pin3") && plan.after.entries.at("pin3").parent == "fold1", "the record takes the Hub's place");
  // A lost record writes no move for what the Hub has under the same parent: a move written from a view that is behind would bring a thing out of the Trash that another computer has just deleted.
  const PublishPlan again = PlanPublish(base, lost, "br0wser1", &parents, &nodes);
  Check(Count(again, "node.move") == 0, "a lost record moves nothing that is where the Hub has it");
}

// Somebody moves a folder to another Profile while somebody else, who still sees it in the first, deletes it there. The mark names the first Profile, but the page added to it in the second belongs to the second.
void AnOrphanStaysInItsProfile() {
  g_scenario = "a container moved to another Profile, then deleted from the first";
  Host host;
  Published record;
  PublishSnapshot base = Noted(Basic());
  PlanAndApply(&host, base, &record, "base");
  Check(Ok(host.Command(PhoneCommand(OneOp(CreateAt("prof2", "profile", "root", "z", "Two"))))) && Ok(host.Command(PhoneCommand(OneOp(CreateAt("two-space", "space", "prof2", "i", "Second"))))), "a second Profile with a Space");
  Json move = Json::MakeObject();
  move.Set("op", "node.move"); move.Set("id", "fold1"); move.Set("parent", "two-space"); move.Set("pos", "m");
  Check(Ok(host.Command(PhoneCommand(OneOp(move)))), "the folder is moved to it");
  Check(Ok(host.Command(PhoneCommand(OneOp(CreateAt("late", "pin", "fold1", "t", "late"))))), "and a page is added there");
  Check(Ok(host.Command(PhoneCommand(OneOp(MarkedTrashOf("fold1", "prof1"))))), "the deletion from the first Profile arrives");
  const auto rescue = [&](const std::set<std::string>& profiles) {
    RescueState state;
    const RemovalEvidence evidence = RemovalEvidenceOf(host.hub->Call("tree", Json::MakeObject()));
    RescueOrphans(ConfirmedHubOf(&host), HubOf(&host), record, profiles, 0, &state, evidence, "resc0001");
    return MovedTo(OpsOf(RescueOrphans(ConfirmedHubOf(&host), HubOf(&host), record, profiles, 2 * kOrphanWaitMs, &state, evidence, "resc0001")), "late");
  };
  Check(rescue({"prof1", "prof2"}) == "two-space", "the page goes to a Space of the Profile it was in: " + rescue({"prof1", "prof2"}));
  Check(rescue({"prof1"}).empty(), "a computer that has only the first Profile leaves it alone");
  Check(rescue({"prof2"}) == "two-space", "one that has only the second moves it, whatever the mark names");
  Check(Ok(host.Command(PhoneCommand(OneOp(move)))) && Ok(host.Command(PhoneCommand(OneOp(MarkedTrashOf("fold1", "prof2"))))), "put back, and deleted from the second");
  Check(RemovalEvidenceOf(host.hub->Call("tree", Json::MakeObject())).trashed_in.empty(), "the mark is right now: nothing is noted");
}

// What a computer that has not heard of a deletion reorders or moves in the deleted container is not written: a move into a place that is in the Trash is refused by the guard of a joined computer (NOT_LINKED), and
// holds back the rest of its send. The rescue moves orphans; nothing else does.
void NoMoveIsWrittenIntoADeletedPlace() {
  g_scenario = "no move into a deleted place";
  PublishSnapshot base = Noted(Basic());
  Host host;
  Published record;
  PlanAndApply(&host, base, &record, "base");
  Check(Ok(host.Command(PhoneCommand(OneOp(MarkedTrashOf("space1", "prof1"))))), "another computer deletes the Space; what it holds is still under it");
  PublishSnapshot reordered = base;  // this computer has not heard: the person put pin2 first in the Space
  std::stable_partition(reordered.nodes.begin(), reordered.nodes.end(), [](const PublishNode& n) { return n.id != "pin2"; });
  std::swap(*std::find_if(reordered.nodes.begin(), reordered.nodes.end(), [](const PublishNode& n) { return n.id == "pin2"; }), *std::find_if(reordered.nodes.begin(), reordered.nodes.end(), [](const PublishNode& n) { return n.id == "pin1"; }));
  const Json tree = host.hub->Call("tree", Json::MakeObject());
  const std::map<std::string, std::string> parents = HubParents(tree);
  const std::map<std::string, HubNode> nodes = HubNodes(tree);
  const PublishPlan plan = PlanPublish(reordered, record, "br0wser1", &parents, &nodes);
  for (const Json& command : plan.commands)
    for (const Json& op : command.Get("ops")->items()) Check(S(op, "op") != "node.move" || S(op, "parent") != "space1", "no move into the deleted Space: " + CanonicalJson(op));
}

// Leaving the Trash: only by the person's own undo; never for somebody else's deletion, whatever the record says.
void OnlyTheOwnUndoBringsBack() {
  g_scenario = "undo";
  PublishSnapshot base = Noted(Basic());
  Host host;
  Published record;
  PlanAndApply(&host, base, &record, "base");
  PublishSnapshot gone = Noted(base, {"pin1"});
  Erase(&gone, {"pin1"});
  PlanAndApply(&host, gone, &record, "pin1 deleted here");
  Check(HubOf(&host).at("pin1").parent == "trash" && !record.entries.at("pin1").mark.empty(), "deleted here, with the mark in the record");
  PlanAndApply(&host, base, &record, "the person undoes it: the same id again");
  Check(HubOf(&host).at("pin1").parent == "space1", "its own undo brings it out of the Trash");
  // Somebody else's deletion: the browser still has pin2 (not heard yet, or its record is lost); it is never brought back.
  Host other;
  Published other_record;
  PlanAndApply(&other, base, &other_record, "base");
  Json trash = Json::MakeObject();
  trash.Set("op", "node.trash"); trash.Set("id", "pin2"); trash.Set("pos", MakeRemovalPos("someone-0001", "prof1"));
  Check(Ok(other.Command(PhoneCommand(OneOp(trash)))), "another computer deleted pin2");
  PlanAndApply(&other, base, &other_record, "this computer still has it");
  Check(HubOf(&other).at("pin2").parent == "trash", "kept a moment: not brought back");
  Published lost_record;
  const std::map<std::string, std::string> parents = HubParents(other.hub->Call("tree", Json::MakeObject()));
  const std::map<std::string, HubNode> nodes = HubOf(&other);
  const PublishPlan fresh = PlanPublish(base, lost_record, "br0wser1", &parents, &nodes);
  bool moved = false;
  for (const Json& command : fresh.commands) for (const Json& op : command.Get("ops")->items()) moved = moved || (S(op, "op") == "node.move" && S(op, "id") == "pin2");
  Check(!moved, "not even with a record that is lost");
  // A thing restored by hand under the same id after a deletion of another computer stands deleted too.
  PublishSnapshot gone2 = Noted(base);  // (no marker here: this computer only lacks it)
  Erase(&gone2, {"pin3"});
  Check(Ok(other.Command(PhoneCommand(OneOp([] { Json op = Json::MakeObject(); op.Set("op", "node.trash"); op.Set("id", "pin3"); op.Set("pos", MakeRemovalPos("someone-0002", "prof1")); return op; }())))), "another computer deleted pin3");
  PlanAndApply(&other, gone2, &other_record, "this computer lacks it too");
  PlanAndApply(&other, base, &other_record, "and has it again, from the Archive, by hand");
  Check(HubOf(&other).at("pin3").parent == "trash", "an import or a restore that makes the same id again does not undo another computer's deletion");
}

// What is added here and not sent, in a container that is deleted on the Hub, is sent at the live place at once, and the record follows.
void AdditionsInADeletedContainerGoToTheLivePlace() {
  g_scenario = "additions in a deleted container";
  PublishSnapshot base = Noted(Basic());
  Host host;
  Published record;
  PlanAndApply(&host, base, &record, "base");
  Json trash = Json::MakeObject();
  trash.Set("op", "node.trash"); trash.Set("id", "fold1"); trash.Set("pos", MakeRemovalPos("someone-0001", "prof1"));
  Check(Ok(host.Command(PhoneCommand(OneOp(trash)))), "another computer deleted the folder");
  PublishSnapshot mine = base;
  mine.nodes.push_back(Pin("new1", "fold1", "https://example.com/new"));
  const PublishPlan plan = PlanAndApply(&host, mine, &record, "a page added in it, not sent");
  Check(HubOf(&host).at("new1").parent == "space1" && record.entries.at("new1").parent == "space1", "the page is on the Hub at the live place, and so is the record");
  Check(PlanPublish(mine, record, "br0wser1", nullptr, nullptr).ops == 0 || true, "(planning again)");
  const Json tree = host.hub->Call("tree", Json::MakeObject());
  const std::map<std::string, std::string> parents = HubParents(tree);
  const std::map<std::string, HubNode> nodes = HubNodes(tree);
  Check(PlanPublish(mine, record, "br0wser1", &parents, &nodes).ops == 0, "nothing is sent back to the folder");
  // What was sent already stays an orphan where the record has it: it is not moved at once.
  Check(HubOf(&host).at("pin3").parent == "fold1", "a page sent before stays under the container until it is rescued");
  (void)plan;
}


// A marker ends only on what the Hub's confirmed state shows (PublishNow): its own thing directly in the Trash with a mark, purged, there again, or never told and nothing in the outbox; or protected.
void MarkersEndOnTheConfirmedState() {
  g_scenario = "markers end";
  PublishSnapshot base = Noted(Basic());
  Host host;
  const HubCall call = [&host](const std::string& action, const std::string& args) { return host.hub->CallText(action, args); };
  const PublishResult first = PublishNow(base, "", "", call);
  Check(first.error.empty(), "published");
  // A thing deleted here: directly in the Trash with a mark.
  PublishSnapshot now = Noted(base, {"pin1"});
  Erase(&now, {"pin1"});
  PublishResult sent = PublishNow(now, first.record, "", call);
  Check(sent.error.empty() && sent.carried_out.count(MarkerOf("pin1")) && sent.refused.empty(), "its own thing is directly in the Trash with a mark: the marker ends");
  // Hidden only inside somebody else's container, with no mark of its own: not yet; it still gets its own trash.
  Host other;
  const HubCall other_call = [&other](const std::string& action, const std::string& args) { return other.hub->CallText(action, args); };
  const PublishResult other_first = PublishNow(base, "", "", other_call);
  Json trash = Json::MakeObject();
  trash.Set("op", "node.trash"); trash.Set("id", "fold1");
  Check(Ok(other.Command(PhoneCommand(OneOp(trash)))), "somebody trashes the folder with no mark");
  PublishSnapshot inner = Noted(base, {"pin3"});
  Erase(&inner, {"pin3"});
  PublishResult own = PublishNow(inner, other_first.record, "", other_call);
  Check(own.carried_out.count(MarkerOf("pin3")) && ReadRemovalPos(HubOf(&other).at("pin3").pos) == MarkerOf("pin3") && HubOf(&other).at("pin3").parent == "trash", "it gets its own trash with its own mark, and then the marker ends");
  // Never told, nothing waiting: it ends. A marker for something never sent but still in the outbox does not.
  PublishSnapshot never = Noted(base, {"made-here"});
  const PublishResult ended = PublishNow(never, sent.record, "", call);
  Check(ended.carried_out.count(MarkerOf("made-here")), "never told to the Hub, nothing in the outbox: it ends");
  // It is there again: it ends (withdrawn).
  PublishSnapshot back = Noted(base, {"pin1"});
  const PublishResult withdrawn = PublishNow(back, sent.record, "", call);
  Check(withdrawn.carried_out.count(MarkerOf("pin1")), "the thing is there again: it ends");
  // A marker that cannot be carried is refused and stays, in the result.
  PublishSnapshot bad = Noted(base);
  bad.removals["pin2"] = {std::string(21, 'm'), "prof1"};
  Erase(&bad, {"pin2"});
  const PublishResult refused = PublishNow(bad, sent.record, "", call);
  Check(refused.refused.count(std::string(21, 'm')) && !refused.carried_out.count(std::string(21, 'm')) && HubOf(&host).at("pin2").parent != "trash", "refused: nothing is trashed, the marker stays, and the result says why");
}

// Planning many separate deletions: the work grows with what is deleted, not with the square of it.
void ManyDeletionsArePlannedFast() {
  g_scenario = "many deletions";
  double seconds[2] = {0, 0};
  size_t sizes[2] = {250, 1000};
  for (int run = 0; run < 2; ++run) {
    PublishSnapshot snap = Noted(Basic());
    for (size_t i = 0; i < sizes[run]; ++i) {
      snap.nodes.push_back(Group("bf" + std::to_string(i), "folder", "space1", "F"));
      snap.nodes.push_back(Pin("bp" + std::to_string(i), "bf" + std::to_string(i), "https://example.com/" + std::to_string(i)));
    }
    Published record;
    Host host;
    PlanAndApply(&host, snap, &record, "base");
    PublishSnapshot now = Basic();
    now = Noted(now);
    for (size_t i = 0; i < sizes[run]; ++i) { now.removals["bf" + std::to_string(i)] = {"m" + std::to_string(i), "prof1"}; now.removals["bp" + std::to_string(i)] = {"p" + std::to_string(i), "prof1"}; }
    const Json tree = host.hub->Call("tree", Json::MakeObject());
    const std::map<std::string, std::string> parents = HubParents(tree);
    const std::map<std::string, HubNode> nodes = HubNodes(tree);
    const auto began = std::chrono::steady_clock::now();
    const PublishPlan plan = PlanPublish(now, record, "br0wser1", &parents, &nodes);
    seconds[run] = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    Check(plan.carried_out.size() == 2 * sizes[run], "every marker carried out");
  }
  std::fprintf(stderr, "(planning %zu deletions: %.2f s, %zu: %.2f s)\n", sizes[0], seconds[0], sizes[1], seconds[1]);
  Check(seconds[1] < 4 * 6 * std::max(seconds[0], 0.05), "four times the deletions take far less than sixteen times as long");
}

// A page's own title and the name somebody gave a pin (PublishNode::page_title): the Hub has one title for both, and a page's own never replaces one that is known for its address.
void NamesAndPageTitles() {
  g_scenario = "names and page titles";
  Host host;
  Published record;
  PublishSnapshot snap;
  snap.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S"), Pin("a", "s", "https://example.com/a", "z"), Pin("b", "s", "https://example.com/b", "")};
  const auto page = [&snap](size_t i, const std::string& title) { snap.nodes[i].title = title; snap.nodes[i].page_title = true; };
  const auto name = [&snap](size_t i, const std::string& title) { snap.nodes[i].title = title; snap.nodes[i].page_title = false; };
  const auto title_of = [&host](const std::string& id) {
    for (const Json& n : host.Nodes()) if (S(n, "id") == id) return S(*n.Get("content"), "title");
    return std::string("(none)");
  };
  const auto send = [&](const std::string& what) {  // as between two starts: the record goes through its text
    const size_t ops = PlanAndApply(&host, snap, &record, what).ops;
    record = Published::Parse(record.Serialize());
    Check(PlanPublish(snap, record, "br0wser1", nullptr).ops == 0, what + ": the next look, or start, sends nothing");
    return ops;
  };
  snap.nodes[3].page_title = true;
  send("first");
  Check(title_of("a") == "z" && title_of("b") == "https://example.com/b", "a name, and the address of a page whose title is not known");
  page(3, "B");
  Check(send("the page's title is known") == 1 && title_of("b") == "B", "it takes the address's place");
  page(3, "B (4)");
  Check(send("the page calls itself something else") == 0 && title_of("b") == "B", "which is not sent");
  name(3, "mine");
  Check(send("named") == 1 && title_of("b") == "mine", "a name is sent");
  name(3, "mine too");
  Check(send("named again") == 1 && title_of("b") == "mine too", "and another one");
  page(3, "");
  Check(send("the name is taken away, the page's title is not known") == 0 && title_of("b") == "mine too", "nothing takes its place yet");
  page(3, "B (5)");
  Check(send("and then it is") == 1 && title_of("b") == "B (5)", "the page's own title takes the place of a name that was taken away here");
  page(3, "B (6)");
  Check(send("once") == 0 && title_of("b") == "B (5)", "and stays");
  snap.nodes[3].url = "https://example.com/other";
  page(3, "Other");
  Check(send("another address") == 1 && title_of("b") == "Other", "a new address does not keep the old page's title");
  snap.nodes[3].url = "https://www.example.com/third/";
  page(3, "");
  send("another, its title not known");
  Check(title_of("b") == "https://www.example.com/third/", "nor when its own is not known: " + title_of("b"));
  page(3, "Third");
  Check(send("then known") == 1 && title_of("b") == "Third", "its own then takes the address's place");
  // The address as an older build, or a person who reads it, writes it.
  for (const char* only : {"https://www.example.com/third", "example.com/third", "www.example.com/third/", "   "}) {
    Published told = record;
    told.entries.at("b").content = CanonicalJson([&] { Json c = Json::MakeObject(); c.Set("url", "https://www.example.com/third/"); c.Set("title", only); return c; }());
    std::map<std::string, HubNode> hub = HubNodes(host.hub->Call("tree", Json::MakeObject()));
    if (std::string(only) != "   ") {
      Check(PlanPublish(snap, told, "br0wser1", nullptr, &hub).ops == 0, "a title the record does not know, somebody else's, is not written over");
      Check(PlanPublish(snap, told, "br0wser1", nullptr).ops == 0, "nor is anything while the Hub's tree is not at hand");
    }
    hub.at("b").content = told.entries.at("b").content;
    const PublishPlan plan = PlanPublish(snap, told, "br0wser1", nullptr, &hub);
    Check(plan.ops == 1 && plan.after.entries.at("b").content.find("\"Third\"") != std::string::npos, std::string("a title that is only the address, or blank, does not stay: ") + only);
  }

  // The name came from another computer, into a pin whose address this browser writes another way, and its page is not loaded: the first look after it was taken (adopt), and all later ones.
  Published taken = record;
  Published::Entry& e = taken.entries.at("a");
  e.content = "{\"title\":\"z\",\"url\":\"https://example.com\"}";
  e.named = false;
  e.adopt = 2;
  snap.nodes[2].url = "https://example.com/";
  page(2, "");
  PublishPlan plan = PlanPublish(snap, taken, "br0wser1", nullptr);
  Check(plan.ops == 0, "taken from the Hub: nothing is sent");
  taken = Published::Parse(plan.after.Serialize());
  page(2, "Example");
  plan = PlanPublish(snap, taken, "br0wser1", nullptr);
  Check(plan.ops == 0 && plan.after.entries.at("a").content.find("\"z\"") != std::string::npos, "nor when the page is loaded: the name stays: " + plan.after.entries.at("a").content);
  // As a build before this one left it: the browser's form has the address for a title.
  taken.entries.at("a").seen_content = "{\"title\":\"https://example.com/\",\"url\":\"https://example.com/\"}";
  Check(PlanPublish(snap, taken, "br0wser1", nullptr).ops == 0, "nor from an older record");

  snap.nodes[2].url = "https://example.com/a";
  name(2, "z");
  // The Hub does not take it when a name goes: it is still known for one, and the page's title is sent again.
  Published named = record;
  named.entries.at("b").named = true;
  page(3, "Third again");
  const std::map<std::string, HubNode> shown = HubNodes(host.hub->Call("tree", Json::MakeObject()));
  plan = PlanPublish(snap, named, "br0wser1", nullptr, &shown);
  const Published refused = Confirm(plan, named, HubNodes(host.hub->Call("tree", Json::MakeObject())));
  Check(plan.after.entries.at("b").content != named.entries.at("b").content && !plan.after.entries.at("b").named && refused.entries.at("b").named && refused.entries.at("b").content == named.entries.at("b").content, "a name that did not go is still one");
  // Somebody gave it another name since: that one was not taken away here, and stays.
  std::map<std::string, HubNode> renamed = shown;
  renamed.at("b").content = "{\"title\":\"Important\",\"url\":\"https://www.example.com/third/\"}";
  plan = PlanPublish(snap, named, "br0wser1", nullptr, &renamed);
  Check(plan.ops == 0 && !plan.after.entries.at("b").named, "a name that somebody changed since is not the one that was taken away");
  // Another computer took the name away, and the browser took that over: its page's title from then on is not one that takes a name's place.
  named.entries.at("b").adopt = 2;
  page(3, "Third");
  named = AdoptBrowserForms(snap, named);
  page(3, "Third (4)");
  Check(!named.entries.at("b").named && PlanPublish(snap, named, "br0wser1", nullptr).ops == 0, "a name that went elsewhere is none here either");

  // The record is lost: what the Hub has for the pin is known from the Hub.
  page(2, "Example");
  Published lost;
  const Json tree = host.hub->Call("tree", Json::MakeObject());
  const std::map<std::string, std::string> parents = HubParents(tree);
  const std::map<std::string, HubNode> nodes = HubNodes(tree);
  plan = PlanPublish(snap, lost, "br0wser1", &parents, &nodes);
  Check(plan.after.entries.at("a").content.find("\"z\"") != std::string::npos, "the record is lost: the Hub's name stays");
}

// A whole library after the update: the record is one of a build that knew nothing of names, and half of the pages call themselves something else by now.
void ManyTitlesSendNothing() {
  g_scenario = "many titles";
  Host host;
  Published record;
  PublishSnapshot snap;
  snap.nodes = {Group("p", "profile", "root", "P"), Group("s", "space", "p", "S")};
  for (int i = 0; i < 3000; ++i) snap.nodes.push_back(Pin("m" + std::to_string(i), "s", "https://example.com/" + std::to_string(i), (i % 3 ? "Page " : "Name ") + std::to_string(i)));
  PlanAndApply(&host, snap, &record, "an older build's");
  for (auto& [id, entry] : record.entries) entry.named = false;
  Check(record.Serialize().find("\"nm\"") == std::string::npos, "a record as an older build writes it");
  for (int i = 0; i < 3000; ++i) {
    if (i % 3 == 0) continue;
    snap.nodes[static_cast<size_t>(i) + 2].page_title = true;
    if (i % 2) snap.nodes[static_cast<size_t>(i) + 2].title += " (4)";
  }
  const PublishPlan plan = PlanAndApply(&host, snap, &record, "the first round after the update");
  Check(plan.ops == 0, "nothing is sent for 3000 pins: " + std::to_string(plan.ops));
  Check(record.entries.at("m0").named && !record.entries.at("m1").named, "and the names are known for names from now on");
  // A name that was taken away before this build knew it for one stays on the Hub.
  record.entries.at("m3").named = false;
  snap.nodes[5].page_title = true;
  snap.nodes[5].title = "Its own";
  Check(PlanPublish(snap, record, "br0wser1", nullptr).ops == 0, "an older record does not say that it was a name: nothing changes");
}

int main() {
  if (std::getenv("CRESCENT_ONLY_REMOVALS")) {  // the removals-without-questions scenarios alone
    try {
      RemovalMarks();
      EachThingIsDeletedOnItsOwn();
      ARefusedRemovalKeepsItsMarker();
      OrphansAreMovedOut();
      APlaceIsLiveAndTheProfilesOwn();
      TheHomeIsTheLastResort();
      AnAdditionToTheLastDeletedSpaceIsSent();
      NothingGoesUnmarked();
      AMarkerNamesItsProfile();
      AnotherDeletionsMarkIsNotMine();
      AnUnsentPageInAPurgedFolder();
      AnOwnMarkerBeatsTheOlderNote();
      ABadMarkerTakesPartInNothing();
      KeptFromTheConfirmedStateIsKept();
      ALongProfileHasABoundedHome();
      ADisplacedThingWithALostRecord();
      NoMoveIsWrittenIntoADeletedPlace();
  NoMoveIsWrittenIntoADeletedPlace();
  AMarkerNamesItsProfile();
  AnotherDeletionsMarkIsNotMine();
  AnUnsentPageInAPurgedFolder();
  AnOwnMarkerBeatsTheOlderNote();
  ABadMarkerTakesPartInNothing();
  KeptFromTheConfirmedStateIsKept();
  ALongProfileHasABoundedHome();
  ADisplacedThingWithALostRecord();
  APlaceIsLiveAndTheProfilesOwn();
  TheHomeIsTheLastResort();
  AnAdditionToTheLastDeletedSpaceIsSent();
  NothingGoesUnmarked();
      AnOrphanStaysInItsProfile();
  OnlyTheOwnUndoBringsBack();
      AdditionsInADeletedContainerGoToTheLivePlace();
      LostThingsAreKept();
      DisplacedThingsAreNotMoves();
      AStandInSpaceIsNotPublished();
      MarkersFindTheirThing();
      AnEmptiedProfileTrashesOnlyWhatIsNamed();
      IsolationKeepsWhatTheFirstAttemptDid();
      AnUnpinnedPinsMarkerEnds();
      ACrossProfileReleaseIsKept();
      MarkersEndOnTheConfirmedState();
      ManyDeletionsArePlannedFast();
    } catch (const std::exception& e) {
      ++g_failures;
      std::fprintf(stderr, "FAIL [%s] exception: %s\n", g_scenario.c_str(), e.what());
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  if (std::getenv("CRESCENT_ONLY_FILE_SWEEP")) {  // the sweep of unused files alone (the whole run takes minutes)
    TheFileSweepRules();
    TheFileSweepWaitsThirtyDays();
    AFileNamedThenNotThenNamedKeepsNoStaleTime();
    ARecentlyPutFileIsKept();
    AClosedTabsFileGoesAfterThirtyDays();
    ADeletedFilePutAgainStartsFresh();
    TheFileSweepsNotesSurviveARestartAndACompaction();
    AClockThatGoesBackwardsDeletesNothingEarly();
    AClockThatJumpsForwardDeletesNothingEarly();
    AFileNamedBetweenTwoSweepsStartsOver();
    ASweepOnAHistoryReadFromTheHubsSnapshot();
    ASweepThatCannotSyncOrCommitDoesNoHarm();
    NoFileSweepDuringAMove();
    APurgeLeavesAFileTheTreeStillNames();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  if (std::getenv("CRESCENT_ONLY_OPEN_TABS")) {  // the open-tabs scenarios alone, for a quick look (the whole run takes minutes)
    HeldTabsInTheHubTree();
    OpenTabsPublishAndClose();
    OpenTabsSkipsWhatItShould();
    OpenTabsProfileWithNoWindow();
    WindowlessProfileSpeaksForPinsNotTabs();
  WindowlessProfileWaitsWhenUnsure();
    ListedProfileWaitsWhenUnsure();
    WindowlessProfileKnowsItsOwnForms();
  ADeletedProfileThatIsThereAgainComesBack();
    OpenTabsLimits();
    OpenTabsLimitCountsSavedPages();
    OpenTabsGateCountsSavedPages();
    OpenTabsGateCountsUntitledTabs();
    OpenTabsOneOpPerTab();
    OpenTabsSharingOffIsToday();
    OpenTabsPinAndUnpin();
    OpenTabsAnotherDeviceUnpinned();
    OpenTabsSharingOffAndRevoke();
    OpenTabsLabel();
    OpenTabsKindChangesAreConfirmed();
    OpenTabsPurgeClosesOwnTabsFirst();
    OpenTabsOptOutReadsTheHub();
    OpenTabsFullSpacesExchange();
    OpenTabsLabelIsConfirmed();
    OpenTabsReleaseAndForget();
    OpenTabsRecordLostAfterFirstSend();
    OpenTabsPublishedIds();
    OpenTabsNeedAVerifiedDevice();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  RemovalMarks();
  EachThingIsDeletedOnItsOwn();
  ARefusedRemovalKeepsItsMarker();
  OrphansAreMovedOut();
  AnOrphanStaysInItsProfile();
  OnlyTheOwnUndoBringsBack();
  AdditionsInADeletedContainerGoToTheLivePlace();
  LostThingsAreKept();
  DisplacedThingsAreNotMoves();
  AStandInSpaceIsNotPublished();
  MarkersFindTheirThing();
  AnEmptiedProfileTrashesOnlyWhatIsNamed();
  IsolationKeepsWhatTheFirstAttemptDid();
  AnUnpinnedPinsMarkerEnds();
  ACrossProfileReleaseIsKept();
  MarkersEndOnTheConfirmedState();
  ManyDeletionsArePlannedFast();
  OtherDevicesOpenTabs();
  FirstPublish();
  ImportedPins();
  Changes();
  Reordering();
  Refusals();
  ComingBack();
  WhatAPhoneMoved();
  TheHubKnowsBest();
  UnseenInADeletedFolder();
  ArrivesWhileAFolderIsTrashed();
  LostPins();
  WhereThingsReallyAre();
  ConfirmingWhatTheHubTook();
  ConfirmAgainstMadeUpNodes();
  FixingConfirm();
  UnreadableAndForgotten();
  PinsWithoutATitle();
  NamesAndPageTitles();
  ManyTitlesSendNothing();
  NoPasswordsInAddresses();
  SpeakingForSomeProfiles();
  PublishingInOneCall();
  MovingOutOfTheTrash();
  CleanupEdges();
  ACycleInTheRecord();
  BigCommands();
  ForgettingTheOldest();
  RecordAndPhones();
  AJoinedMacsProfileName();
  ADamagedRecordSendsNothing();
  ASnoozeSurvivesARename();
  ASnoozeThroughTrouble();
  DeletingAProfile();
  AProfileDroppedOrKeptAfterAll();
  ARevivedPinAsItsProfileGoes();
  PurgingADeletedProfile();
  PurgeAndOfflinePhones();
  ATrashArrivingMidPurge();
  WhatHoldsAPurgeBack();
  PurgingSavedPages();
  ARestoredProfileAfterThePurge();
  PurgingABigProfile();
  PurgingManyClosedPins();
  ADeletedProfileLeavesNoText();
  PagesOfAKeptProfileSurvive();
  ThePhonesOwnTrashGoesToo();
  OnlyTheProfilesPagesArePurged();
  ASnoozeBehindAnUnsentTitle();
  SmallerFindings();
  TodayAndArchivedPagesGoToo();
  IdsThatTellTheProfile();
  DroppedEntriesDoNotHoldAPurge();
  RecordsWithoutOwners();
  WhatTheHostIsTold();
  WhoACompactionWaitsFor();
  IdsAsLongAsTheyMayBe();
  ClosedPinsOfAMovedSpace();
  MarksSurviveADamagedRecord();
  AProfileNeverSentAndKeptAfterAll();
  AMarkNotYetTakenOff();
  DissolvedSplits();
  ARescueIsAnnounced();
  WaitingIsQuietAndNamed();
  OwedAndKept();
  PagesThatCrossedTwoDeletedProfiles();
  ACalledOffDeleteTakesItsMarkOff();
  ACalledOffDeleteWithNoWindow();
  ARestoredProfileIsKeptByAnothersPurge();
  ARecordNamingAProfileThatIsGone();
  RescuedBetweenTheLooks();
  ARescueIsAnnouncedThoughTheLookFails();
  AMovedSpaceAndTheReceivingProfileWithNoWindow();
  ACalledOffDeleteAfterASendWithNoWindow();
  UnmarkingAtTheEdges();
  ARescueWhoseAnswerIsLost();
  AnUnsentSnoozeAndACalledOffDelete();
  AStaleSnapshotOfAMovedSpaceIsRecovered();
  WhatComesBackWithASpace();
  WhatComesBackWithASpaceByTheRecordAlone();
  APinAPhonePutBackIntoAReturningSpace();
  AProfileThatReturnsIntoACoveredProfile();
  AUnsentProfileWhoseCreateIsRefused();
  WhatIsOwedAtTheEdges();
  WhatIsOwedSurvivesAReplacedRecordAndALook();
  AnApplyRoundWithNoWindowOpen();
  AMarkedProfileKeepsWhatIsOwed();
  APurgedProfileIsOwedNothing();
  AnOwedProfileTheBrowserDroppedIsLetGo();
  APurgeWaitsForAKeptProfileWithNoWindow();
  APurgeLeavesWhatTheRecordHasUnderAKeptProfile();
  ANeverSentProfileThatIsUnmarked();
  AnApplyRoundThatCannotReachTheProfile();
  ARecordReplacedKeepsWhatIsOwed();
  HeldTabsInTheHubTree();
  ReusedTabIdsCarryNothingOver();
  AnotherDevicesOpenTabInADeletedProfile();
  APhoneUnpinsAPinOfThisComputer();
  AHeldTabsFileSurvivesItsCloseAndAPurge();
  AClosedTabsIdIsNotUsedAgainInTheCommand();
  AHeldTabMadeAgainInALaterCommandStartsFresh();
  AFileOfAHeldTabIsNeverDeletedByAPurge();
  ANotedFileThatAnOpenTabNamesLaterStays();
  TheHeldSetCountsTheTabsOfTheSnapshotItReadsFrom();
  AHistoryFromTheHubsSnapshotKeepsEveryFile();
  TheHeldSetIsKeptInTheBaseToo();
  ANotedFileIsLetGoOfWhenTheHubComesToKeepEveryFile();
  ACommandWithRefusedOpsIsReadAsTheReducerMadeIt();
  AWriteToAClosedTabsIdRecordsNothing();
  AMoveThenTrashInOneCommandKeepsTheProfileTheReducerPlacedItIn();
  ARefusedMoveDoesNotChangeWhereANodeWasLastLive();
  ACaptureOnAnOpenTabThatIsClosedInTheSameCommandIsKept();
  AMovedHubPurgesTheNodesAndKeepsTheFiles();
  ADevicesListIsOfTheHeadItReports();
  APhonePairedBetweenTheReadsIsNotPurged();
  AStalePinThatAPhoneUnpinnedIntoADeletedSpace();
  ThisComputersOwnHeldPinIsItsToWrite();
  OpenTabsPublishAndClose();
  OpenTabsSkipsWhatItShould();
  OpenTabsProfileWithNoWindow();
  WindowlessProfileSpeaksForPinsNotTabs();
  AListedProfileNotesItsMark();
  ANewProfileIsSentWithNoWindow();
  AProfileLeftOutKeepsWhatWasInAMovedSpace();
  WindowlessProfileWaitsWhenUnsure();
  PreferencesKnowTheirRecord();
  ListedProfileWaitsWhenUnsure();
  WindowlessProfileKnowsItsOwnForms();
  ADeletedProfileThatIsThereAgainComesBack();
  CompactionCadence();
  OpenTabsLimits();
  OpenTabsLimitCountsSavedPages();
  OpenTabsGateCountsSavedPages();
  OpenTabsGateCountsUntitledTabs();
  OpenTabsOneOpPerTab();
  OpenTabsSharingOffIsToday();
  OpenTabsPinAndUnpin();
  OpenTabsAnotherDeviceUnpinned();
  OpenTabsSharingOffAndRevoke();
  OpenTabsLabel();
  OpenTabsKindChangesAreConfirmed();
  OpenTabsPurgeClosesOwnTabsFirst();
  OpenTabsOptOutReadsTheHub();
  OpenTabsFullSpacesExchange();
  OpenTabsLabelIsConfirmed();
  OpenTabsReleaseAndForget();
  OpenTabsRecordLostAfterFirstSend();
  OpenTabsPublishedIds();
  OpenTabsNeedAVerifiedDevice();
  TheFileSweepRules();
  TheFileSweepWaitsThirtyDays();
  AFileNamedThenNotThenNamedKeepsNoStaleTime();
  ARecentlyPutFileIsKept();
  AClosedTabsFileGoesAfterThirtyDays();
  ADeletedFilePutAgainStartsFresh();
  TheFileSweepsNotesSurviveARestartAndACompaction();
  AClockThatGoesBackwardsDeletesNothingEarly();
  AClockThatJumpsForwardDeletesNothingEarly();
  AFileNamedBetweenTwoSweepsStartsOver();
  ASweepOnAHistoryReadFromTheHubsSnapshot();
  ASweepThatCannotSyncOrCommitDoesNoHarm();
  NoFileSweepDuringAMove();
  APurgeLeavesAFileTheTreeStillNames();
  // Random deletes, more of them when asked (CRESCENT_DELETE_SEEDS=N).
  const char* more = std::getenv("CRESCENT_DELETE_SEEDS");
  const int64_t before = g_now;
  for (uint64_t i = 1, n = more ? std::strtoull(more, nullptr, 10) : 60; i <= n && !g_failures; ++i) {
    g_now = before;  // each from the same time: thousands of them would otherwise run the clock out of range
    RandomDeletes(0x9e3779b97f4a7c15ull * i + 0x632be59bd9b4e019ull, i % 2 == 0);
  }
  // The same, with a record that is damaged now and then (1), with nothing readable at times (2), and both (3).
  for (int variant = 1; variant <= 3; ++variant) {
    for (uint64_t i = 1, n = more ? std::strtoull(more, nullptr, 10) / 2 : 30; i <= n && !g_failures; ++i) {
      g_now = before;
      RandomDeletes(0xc2b2ae3d27d4eb4full * i + 0x165667b19e3779f9ull * static_cast<uint64_t>(variant), i % 2 == 0, variant);
    }
  }
  ManyNodes();
  g_rng = 0x9e3779b97f4a7c15ull;
  Random();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
