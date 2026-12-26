// Copyright 2026 Crescent Authors. MIT License.
// The apply side: a phone's changes in the Hub, brought into the browser. The browser is a model (a snapshot that the plan's actions change, as the browser's executor does), the Hub is
// DesktopHub, and a phone's commands go into it. The oracle: after the browser applies a plan and the publisher runs, the Hub's live tree is the browser's (every node, its parent,
// its text and the order of every list); when the browser changed nothing itself, the publisher has nothing to send (no echo); and planning again plans nothing.
#include <algorithm>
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
#include "native/core/sync/pos.h"
#include "native/core/sync/providers/openssl_crypto.h"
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
int64_t SnoozeOf(const Json& content) { const Json* v = content.Get("snooze"); return v && v->is_int() ? v->as_int() : 0; }
constexpr int64_t kWake = 1'900'000'000'000, kLater = 1'950'000'000'000, kPast = 1'700'000'000'000;  // snooze times

int64_t g_now = 1'800'000'000'000;
int64_t Now() { return ++g_now; }

struct Host {
  OpenSslCrypto provider;
  MemoryStore device, hub_store;
  std::unique_ptr<DesktopHub> hub;
  Host() {
    DesktopHub::Config config;
    config.crypto = provider.table();
    config.device_store = device.table();
    config.hub_store = hub_store.table();
    config.now = Now;
    hub = std::make_unique<DesktopHub>(std::move(config));
    Check(Ok(hub->Open(Bytes(32, 0x42))), "the vault is founded");
  }
  Json Tree() { return hub->Call("tree", Json::MakeObject()); }
  std::map<std::string, HubNode> Nodes() { return HubNodes(Tree()); }
  bool Command(Json command) {
    Json args = Json::MakeObject();
    args.Set("command", std::move(command));
    return Ok(hub->Call("command", args));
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

// The browser's side of publishing, as PublishNow does it: plan with the Hub's tree, apply every command, keep what Confirm says. Returns the ops sent.
size_t Publish(Host* host, const PublishSnapshot& snap, Published* record, const std::string& what) {
  const Json tree = host->Tree();
  const std::map<std::string, std::string> parents = HubParents(tree);
  const std::map<std::string, HubNode> nodes = HubNodes(tree);
  const PublishPlan plan = PlanPublish(snap, *record, "br0wser1", parents.empty() ? nullptr : &parents, nodes.empty() ? nullptr : &nodes);
  for (const Json& command : plan.commands) Check(host->Command(command), what + ": the Hub takes the browser's command");
  *record = Confirm(plan, *record, host->Nodes());
  Check(plan.skipped.empty(), what + ": the publisher skips nothing");
  return plan.ops;
}

// The browser as a model: what each action does to the snapshot, as the browser's executor does it to its Spaces, folders and pins (and as the collector then reads them).
bool IsBelow(const PublishSnapshot& snap, const std::string& id, const std::string& ancestor) {
  std::string at = id;
  for (int step = 0; step < 200; ++step) {
    if (at == ancestor) return true;
    const auto it = std::find_if(snap.nodes.begin(), snap.nodes.end(), [&at](const PublishNode& n) { return n.id == at; });
    if (it == snap.nodes.end()) return false;
    at = it->parent.rfind("fav:", 0) == 0 ? it->parent.substr(4) : it->parent;
  }
  return false;
}
// What the browser makes of what a phone gives it, as the real one does: an address with no path gets one ("/"), a pin's name is at most 256 characters, a Space's icon is
// one it has a picture for (here: not plain ASCII, as an emoji is not) or none, and it has no theme at all.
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
  // As in the browser, a node goes only under one that is there.
  auto parent_there = [&]() { return Find(snap, a.parent.rfind("fav:", 0) == 0 ? a.parent.substr(4) : a.parent) != nullptr; };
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
      if (!n || !parent_there() || IsBelow(*snap, a.parent.rfind("fav:", 0) == 0 ? a.parent.substr(4) : a.parent, a.id)) return false;  // never into itself
      n->parent = a.parent;
      if (n->type == "pin" && a.parent.rfind("fav:", 0) == 0) n->snooze = 0;  // making a Favorite wakes it
      return true;
    }
    case ApplyAction::Kind::kSetMeta: {
      PublishNode* n = Find(snap, a.id);
      if (!n) return false;
      n->name = a.name;
      if (n->type == "space" && (a.icon.empty() || BrowserIcon(a.icon))) n->icon = a.icon;  // one it has no picture for leaves its own
      return true;
    }
    case ApplyAction::Kind::kSetContent: {
      PublishNode* n = Find(snap, a.id);
      if (!n) return false;
      if (a.url_changed) n->url = BrowserUrl(a.url);
      if (a.title_changed) n->title = BrowserTitle(a.title);
      if (a.snooze_changed) {
        if (a.snooze && n->parent.rfind("fav:", 0) == 0) return false;  // the browser refuses: the plan never asks
        n->snooze = a.snooze;
      }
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
    case ApplyAction::Kind::kUnpin: {
      // The browser's unpin: the page leaves Pinned and stays open in the Space's Today, under an identity of its own (the pin's id is the other computer's row now).
      PublishNode* n = Find(snap, a.id);
      if (!n) return false;
      std::string space = n->parent.rfind("fav:", 0) == 0 ? std::string() : n->parent;
      for (int step = 0; step < 20 && !space.empty(); ++step) {
        const PublishNode* up = Find(snap, space);
        if (!up || up->type == "space") break;
        space = up->parent;
      }
      if (space.empty()) space = "p1_s1";
      n->id = a.id + "-here";
      n->type = "tab";
      n->parent = "today:" + space;
      n->snooze.reset();
      return true;
    }
    case ApplyAction::Kind::kOrder: {
      std::vector<size_t> slots;
      std::vector<std::string> old;
      for (size_t i = 0; i < snap->nodes.size(); ++i) if (snap->nodes[i].parent == a.parent) { slots.push_back(i); old.push_back(snap->nodes[i].id); }
      std::set<std::string> members(old.begin(), old.end()), named(a.order.begin(), a.order.end());
      for (const std::string& id : a.order) if (!members.count(id)) return false;
      if (named.size() != a.order.size()) return false;
      // The members the order does not name stay after the member before them.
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

// What the browser is asked to do with a Space the Hub has in the Trash (ApplyOptions::spaces_follow_trash): off for the older scenarios, on for the Space deletion ones and for a second random run.
ApplyOptions g_options;

// Plans from the Hub's tree, makes the changes in the model (each fails when `fail` says so), and keeps the record. Returns the plan.
bool g_with_evidence = false;  // the host has opted in: it passes the evidence of the confirmed state
ApplyPlan Apply(Host* host, PublishSnapshot* snap, Published* record, const std::function<bool(const ApplyAction&)>& fail = nullptr) {
  ApplyOptions options = g_options;
  if (g_with_evidence) options.evidence = RemovalEvidenceOf(host->Tree());
  const ApplyPlan plan = PlanApply(*snap, *record, host->Nodes(), options);
  Check(plan.error.empty(), "the plan is made");
  std::vector<bool> done;
  for (size_t i = 0; i < plan.actions.size(); ++i) done.push_back(!(fail && fail(plan.actions[i])) && Execute(snap, plan.actions[i]));
  *record = RecordAfterApply(plan, *record, done);
  *record = AdoptBrowserForms(*snap, *record);  // as the browser does a moment after making them
  return plan;
}

size_t Count(const ApplyPlan& plan, ApplyAction::Kind kind) {
  return static_cast<size_t>(std::count_if(plan.actions.begin(), plan.actions.end(), [kind](const ApplyAction& a) { return a.kind == kind; }));
}
bool Skipped(const ApplyPlan& plan, const std::string& id, const std::string& reason) {
  return std::any_of(plan.skipped.begin(), plan.skipped.end(), [&](const ApplySkip& s) { return s.id == id && s.reason == reason; });
}

// The Hub's live tree is the model: the same nodes (besides `extra`, what a phone put where the browser has no home for it, and what is under it), each under the same parent with the same
// text, in the same order.
void CheckMirror(Host* host, const PublishSnapshot& snap, const std::string& what, const std::set<std::string>& extra = {}) {
  const std::map<std::string, HubNode> hub = host->Nodes();
  std::map<std::string, std::vector<std::pair<std::string, std::string>>> kids;
  for (const auto& [id, n] : hub) kids[n.parent].push_back({n.pos, id});
  for (auto& [parent, list] : kids) std::sort(list.begin(), list.end());
  std::set<std::string> live;
  std::vector<std::string> stack = {"root"};
  while (!stack.empty()) {
    const std::string key = stack.back();
    stack.pop_back();
    for (const auto& [pos, id] : kids[key]) {
      if (extra.count(id)) continue;
      live.insert(id);
      stack.push_back(id);
      if (hub.at(id).type == "profile") stack.push_back("fav:" + id);
    }
  }
  std::set<std::string> model;
  std::map<std::string, std::vector<std::string>> model_kids;
  for (const PublishNode& n : snap.nodes) {
    if (std::any_of(extra.begin(), extra.end(), [&](const std::string& e) { return IsBelow(snap, n.id, e); })) continue;
    model.insert(n.id);
    model_kids[n.parent].push_back(n.id);
    const auto h = hub.find(n.id);
    if (h == hub.end() || !live.count(n.id)) { Check(false, what + ": the Hub shows " + n.id); continue; }
    Check(h->second.parent == n.parent && h->second.type == n.type, what + ": " + n.id + " is a " + n.type + " under " + n.parent + " in the Hub (it has " + h->second.type + " under " + h->second.parent + ")");
    if (n.type == "pin") {
      // The Hub may have the phone's form of what the browser holds in its own (BrowserUrl, BrowserTitle).
      const Json content = ParseJson(h->second.content);
      Check(BrowserUrl(S(content, "url")) == n.url, what + ": " + n.id + " has the browser's address: " + h->second.content);
      Check(BrowserTitle(S(content, "title")) == n.title, what + ": " + n.id + " has the browser's title: " + h->second.content);
      if (n.snooze && n.parent.rfind("fav:", 0) != 0) Check(SnoozeOf(content) == *n.snooze, what + ": " + n.id + " is asleep on the Hub as in the browser (" + std::to_string(*n.snooze) + "): " + h->second.content);
    } else {
      Check(h->second.meta.find("\"name\":\"" + n.name + "\"") != std::string::npos, what + ": " + n.id + " has the browser's name: " + h->second.meta);
    }
  }
  for (const std::string& id : live) Check(model.count(id) > 0, what + ": the browser has " + id + ", which the Hub shows");
  for (const auto& [parent, ids] : model_kids) {
    std::vector<std::string> got;
    for (const auto& [pos, id] : kids[parent]) if (model.count(id)) got.push_back(id);
    Check(got == ids, what + ": the order under " + parent + " is the browser's");
  }
}

// A phone's command.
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
  op.Set(type == "pin" || type == "tab" ? "content" : "meta", group);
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
Json ContentOp(const std::string& id, const std::string& url, const std::string& title) {
  Json op = Json::MakeObject();
  op.Set("op", "node.setContent"); op.Set("id", id); op.Set("content", Content(url, title));
  return op;
}
// A phone rewrites a pin's content, whole (SPEC 6.1), with its snooze (0: none).
Json SnoozeOp(const std::string& id, const std::string& url, const std::string& title, int64_t snooze) {
  Json op = ContentOp(id, url, title);
  Json content = Content(url, title);
  if (snooze) content.Set("snooze", snooze);
  op.Set("content", content);
  return op;
}
Json MetaOf(const std::string& name, const std::string& icon, const std::string& theme) {
  Json m = Json::MakeObject(); m.Set("name", name);
  if (!icon.empty()) m.Set("icon", icon);
  if (!theme.empty()) m.Set("theme", theme);
  return m;
}
Json TrashOp(const std::string& id) { Json op = Json::MakeObject(); op.Set("op", "node.trash"); op.Set("id", id); return op; }
Json PurgeOp(const std::string& id) { Json op = Json::MakeObject(); op.Set("op", "node.purge"); op.Set("id", id); return op; }

// A position under `parent` in the Hub: first, last, or right before `before`.
std::string PosIn(Host* host, const std::string& parent, const std::string& before = "", bool first = false) {
  std::vector<std::pair<std::string, std::string>> kids;
  for (const auto& [id, n] : host->Nodes()) if (n.parent == parent) kids.push_back({n.pos, id});
  std::sort(kids.begin(), kids.end());
  if (kids.empty()) return PosBetween(nullptr, nullptr, "phone1");
  if (first) return PosBetween(nullptr, &kids.front().first, "phone1");
  if (before.empty()) return PosBetween(&kids.back().first, nullptr, "phone1");
  for (size_t i = 0; i < kids.size(); ++i) {
    if (kids[i].second != before) continue;
    return PosBetween(i > 0 ? &kids[i - 1].first : nullptr, &kids[i].first, "phone1");
  }
  return PosBetween(&kids.back().first, nullptr, "phone1");
}

PublishSnapshot Basic() {
  PublishSnapshot s;
  s.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_s1", "space", "p1", "Home"), Group("p1_s2", "space", "p1", "Work"), Group("p1_f1", "folder", "p1_s1", "Reading"),
             Pin("p1_a", "p1_s1", "https://example.com/a", "A"), Pin("p1_b", "p1_s1", "https://example.com/b", "B"), Pin("p1_c", "p1_f1", "https://example.com/c", "C"),
             Pin("p1_fav", "fav:p1", "https://example.com/f", "F"), Pin("p1_w", "p1_s2", "https://example.com/w", "W")};
  return s;
}

// The cycle a scenario checks after a phone's changes: apply, publish (nothing to send unless `echo`), the Hub is the browser, and a second plan has nothing to do.
ApplyPlan ApplyAndCheck(Host* host, PublishSnapshot* snap, Published* record, const std::string& what, bool echo = false, const std::set<std::string>& extra = {}) {
  const ApplyPlan plan = Apply(host, snap, record);
  const size_t ops = Publish(host, *snap, record, what);
  if (!echo) Check(ops == 0, what + ": the publisher has nothing to send, not " + std::to_string(ops) + " ops");
  CheckMirror(host, *snap, what, extra);
  const ApplyPlan again = PlanApply(*snap, *record, host->Nodes(), g_options);
  Check(again.actions.empty(), what + ": planning again plans nothing (" + std::to_string(again.actions.size()) + " actions)");
  return plan;
}

void NothingChanged() {
  g_scenario = "nothing changed";
  Host host;
  PublishSnapshot snap = Basic();
  Published record;
  Publish(&host, snap, &record, "first publish");
  const ApplyPlan plan = ApplyAndCheck(&host, &snap, &record, "no phone");
  Check(plan.actions.empty() && plan.record.empty(), "nothing to do");
  Check(PlanApply(snap, record, {}).actions.empty(), "a tree that could not be read plans nothing");
  PublishSnapshot other = snap;
  other.covered = {"nobody"};
  Check(PlanApply(other, record, host.Nodes()).actions.empty(), "a snapshot that speaks for no Profile it has plans nothing");
}

// The text forms, for a host that cannot unwind.
void AsText() {
  g_scenario = "as text";
  Host host;
  PublishSnapshot snap = Basic();
  Published record;
  Publish(&host, snap, &record, "first publish");
  const std::string answer = host.hub->CallText("tree", "{}");
  const std::map<std::string, HubNode> nodes = HubNodesOfAnswer(answer), direct = host.Nodes();
  Check(nodes.size() == direct.size() && nodes.at("p1_c").parent == "p1_f1" && nodes.at("p1_c").type == "pin" && nodes.at("p1_c").content == direct.at("p1_c").content, "the answer's text gives the same nodes");
  Check(HubNodesOfAnswer("").empty() && HubNodesOfAnswer("{\"ok\":false,\"error\":\"X\"}").empty() && HubNodesOfAnswer("[1,2").empty(), "text that is not an answer gives none");
  const std::string text = record.Serialize();
  Check(RecordTextAfterApply(ApplyPlan(), text, {}, snap) == text, "nothing applied: the same text");
  Check(host.Command(PhoneCommand({MetaOp("p1_f1", "Later")})), "a rename");
  const ApplyPlan plan = PlanApply(snap, record, HubNodesOfAnswer(host.hub->CallText("tree", "{}")));
  Check(RecordTextAfterApply(plan, text, {false}, snap) == text, "an action that failed: the same text");
  const std::string after = RecordTextAfterApply(plan, text, {true}, snap);
  Check(after != text && Published::Parse(after).entries.at("p1_f1").meta.find("Later") != std::string::npos, "a rename made: the record has the new name");
}

// The person changes, straight after a phone's change arrived, the very thing the phone changed. The browser's form of what it took is read as the changes are made, so
// this change is the person's own: it is sent.
void AChangeRightAfterAnApply() {
  g_scenario = "a change right after an apply";
  Host host;
  PublishSnapshot snap = Basic();
  Published start;
  Publish(&host, snap, &start, "first publish");
  const std::string text = start.Serialize();
  // The phone renames a Space (with a theme the browser has no home for) and a pin, and gives another an address the browser writes with a slash.
  Json themed = Json::MakeObject(); themed.Set("op", "node.setMeta"); themed.Set("id", "p1_s2"); themed.Set("meta", MetaOf("Phone Space", "", "dusk"));
  Check(host.Command(PhoneCommand({MetaOp("p1_f1", "Phone folder"), themed, ContentOp("p1_a", "https://example.com/a", "Phone title"), ContentOp("p1_b", "https://example.org", "B")})), "the phone's command");
  const ApplyPlan plan = PlanApply(snap, start, host.Nodes());
  std::vector<bool> done;
  for (const ApplyAction& a : plan.actions) done.push_back(Execute(&snap, a));
  // the browser's host, as phone_sync.cc runs it: the record is written as the changes are made, the browser's forms of them read in the same turn ...
  const std::string record = RecordTextAfterApply(plan, text, done, snap);
  Published kept = Published::Parse(record);
  Check(std::none_of(kept.entries.begin(), kept.entries.end(), [](const auto& e) { return e.second.adopt != 0; }), "nothing is left to be read later");
  { Published unchanged = kept; Check(Publish(&host, snap, &unchanged, "before the person's change") == 0, "nothing to send for what was applied"); }
  // ... and the person renames what the phone just renamed.
  Find(&snap, "p1_f1")->name = "Desktop folder";
  Find(&snap, "p1_a")->title = "Desktop title";
  Check(Publish(&host, snap, &kept, "after the person's change") == 2, "the person's two changes are sent");
  const std::map<std::string, HubNode> nodes = host.Nodes();
  Check(nodes.at("p1_f1").meta.find("Desktop folder") != std::string::npos && S(ParseJson(nodes.at("p1_a").content), "title") == "Desktop title", "the phone gets them: " + nodes.at("p1_f1").meta + " " + nodes.at("p1_a").content);
  Check(S(ParseJson(nodes.at("p1_s2").meta), "theme") == "dusk" && S(ParseJson(nodes.at("p1_b").content), "url") == "https://example.org", "what the browser only holds in its own form stays as the phone has it");
}

void TextChanges() {
  g_scenario = "names, titles and addresses";
  Host host;
  PublishSnapshot snap = Basic();
  Published record;
  Publish(&host, snap, &record, "first publish");
  Check(host.Command(PhoneCommand({MetaOp("p1_f1", "Later"), MetaOp("p1_s2", "Office"), ContentOp("p1_a", "https://example.com/a", "My page"), ContentOp("p1_b", "https://example.org/b2", "B")})), "the phone's command");
  const ApplyPlan plan = ApplyAndCheck(&host, &snap, &record, "renamed");
  Check(Count(plan, ApplyAction::Kind::kSetMeta) == 2 && Count(plan, ApplyAction::Kind::kSetContent) == 2 && plan.actions.size() == 4, "two renames and two content changes");
  for (const ApplyAction& a : plan.actions) {
    if (a.id == "p1_a") Check(a.title_changed && !a.url_changed && a.title == "My page", "a new title is a new title only");
    if (a.id == "p1_b") Check(a.url_changed && !a.title_changed && a.url == "https://example.org/b2", "a new address is a new address only");
    Check(a.profile == "p1", "each action names its Profile");
  }
  Check(Find(&snap, "p1_f1")->name == "Later" && Find(&snap, "p1_s2")->name == "Office", "the browser has the new names");
  // A name that is not one is not taken.
  Check(host.Command(PhoneCommand({MetaOp("p1_f1", "   ")})), "a blank name");
  const ApplyPlan blank = PlanApply(snap, record, host.Nodes());
  Check(blank.actions.empty() && Skipped(blank, "p1_f1", "NO_NAME"), "a blank name is skipped");
  Check(host.Command(PhoneCommand({MetaOp("p1_f1", "Tab\there")})), "a name with a tab in it");
  Check(Skipped(PlanApply(snap, record, host.Nodes()), "p1_f1", "BAD_TEXT"), "a name with a control character is skipped");
  Check(host.Command(PhoneCommand({MetaOp("p1_f1", "Later"), ContentOp("p1_a", "javascript:alert(1)", "x")})), "an address that is not a web page");
  Check(Skipped(PlanApply(snap, record, host.Nodes()), "p1_a", "BAD_URL"), "an address that is not a web page is skipped");
  Check(host.Command(PhoneCommand({ContentOp("p1_a", "https://example.com/a", "My page")})), "back");
  // A Profile's name is the browser's.
  Check(host.Command(PhoneCommand({MetaOp("p1", "Renamed")})), "a Profile renamed");
  const ApplyPlan profile = PlanApply(snap, record, host.Nodes());
  Check(profile.actions.empty() && Skipped(profile, "p1", "NOT_REPRESENTED"), "a Profile's name is not taken");
  Check(Publish(&host, snap, &record, "the publisher leaves it") == 0, "and the publisher leaves it as the phone has it");
}

void Moves() {
  g_scenario = "moves and order";
  Host host;
  PublishSnapshot snap = Basic();
  Published record;
  Publish(&host, snap, &record, "first publish");
  // B goes first in Home, C comes out of its folder before A, W goes into the folder, A becomes a Favorite.
  Check(host.Command(PhoneCommand({MoveOp("p1_b", "p1_s1", PosIn(&host, "p1_s1", "", true))})), "B first");
  Check(host.Command(PhoneCommand({MoveOp("p1_c", "p1_s1", PosIn(&host, "p1_s1", "p1_a"))})), "C out, before A");
  Check(host.Command(PhoneCommand({MoveOp("p1_w", "p1_f1", PosIn(&host, "p1_f1"))})), "W into the folder");
  ApplyPlan plan = ApplyAndCheck(&host, &snap, &record, "moved");
  Check(Count(plan, ApplyAction::Kind::kMove) == 2, "two pins change lists: " + std::to_string(Count(plan, ApplyAction::Kind::kMove)));
  Check(Count(plan, ApplyAction::Kind::kOrder) == 2, "two lists change: Home and the folder (Work only lost W)");
  // Favorites, both ways, and a folder moves into another.
  Check(host.Command(PhoneCommand({MoveOp("p1_a", "fav:p1", PosIn(&host, "fav:p1", "", true)), MoveOp("p1_fav", "p1_s2", PosIn(&host, "p1_s2"))})), "to and from Favorites");
  plan = ApplyAndCheck(&host, &snap, &record, "favorites");
  Check(Find(&snap, "p1_a")->parent == "fav:p1" && Find(&snap, "p1_fav")->parent == "p1_s2", "A is a Favorite, F is not");
  Check(host.Command(PhoneCommand({CreateOp("FOLDER-2", "folder", "p1_s1", PosIn(&host, "p1_s1"), Meta("Inner"))})), "a second folder");
  ApplyAndCheck(&host, &snap, &record, "second folder");
  Check(host.Command(PhoneCommand({MoveOp("FOLDER-2", "p1_f1", PosIn(&host, "p1_f1"))})), "the second folder into the first");
  plan = ApplyAndCheck(&host, &snap, &record, "nested");
  Check(Find(&snap, "FOLDER-2")->parent == "p1_f1", "the folder is nested");
  // Spaces in another order.
  Check(host.Command(PhoneCommand({MoveOp("p1_s2", "p1", PosIn(&host, "p1", "", true))})), "Work first");
  plan = ApplyAndCheck(&host, &snap, &record, "spaces");
  Check(plan.actions.size() == 1 && plan.actions[0].kind == ApplyAction::Kind::kOrder && plan.actions[0].type == "profile" && plan.actions[0].order == std::vector<std::string>({"p1_s2", "p1_s1"}), "one order: the Spaces");
  // What the browser has no list for stays as the Hub has it: Today, another Profile, a folder in another Space.
  Check(host.Command(PhoneCommand({MoveOp("p1_b", "today:p1_s1", PosIn(&host, "today:p1_s1"))})), "B into Today");
  plan = ApplyAndCheck(&host, &snap, &record, "today", false, {"p1_b"});
  Check(plan.actions.empty() && Skipped(plan, "p1_b", "NOT_REPRESENTED"), "a pin moved to Today is not taken");
  Check(Find(&snap, "p1_b") != nullptr, "the browser keeps it as its pin");
  Check(host.Command(PhoneCommand({MoveOp("p1_b", "p1_s1", PosIn(&host, "p1_s1"))})), "B back");
  ApplyAndCheck(&host, &snap, &record, "back from today");
  Check(host.Command(PhoneCommand({MoveOp("p1_f1", "p1_s2", PosIn(&host, "p1_s2"))})), "the folder to Work");
  plan = ApplyAndCheck(&host, &snap, &record, "another space", false, {"p1_f1"});
  Check(plan.actions.empty() && Skipped(plan, "p1_f1", "NOT_REPRESENTED"), "a folder does not change Spaces");
  Check(host.Command(PhoneCommand({MoveOp("p1_f1", "p1_s1", PosIn(&host, "p1_s1"))})), "the folder back");
  ApplyAndCheck(&host, &snap, &record, "folder back");
}

void TwoProfiles() {
  g_scenario = "two profiles";
  Host host;
  PublishSnapshot snap = Basic();
  for (PublishNode n : std::vector<PublishNode>{Group("p2", "profile", "root", "Work"), Group("p2_s", "space", "p2", "Desk"), Pin("p2_x", "p2_s", "https://example.com/x", "X")}) snap.nodes.push_back(n);
  Published record;
  Publish(&host, snap, &record, "first publish");
  Check(host.Command(PhoneCommand({MoveOp("p1_a", "p2_s", PosIn(&host, "p2_s"))})), "A to the other Profile");
  ApplyPlan plan = ApplyAndCheck(&host, &snap, &record, "other profile", false, {"p1_a"});
  Check(plan.actions.empty() && Skipped(plan, "p1_a", "OTHER_PROFILE"), "a pin does not change Profiles");
  Check(host.Command(PhoneCommand({MoveOp("p1_a", "p1_s1", PosIn(&host, "p1_s1", "p1_b"))})), "A back");
  ApplyAndCheck(&host, &snap, &record, "back");
  // A Profile the snapshot does not speak for (no window open) is left alone, and so is what the phone does there.
  PublishSnapshot only_first = snap;
  only_first.nodes.erase(std::remove_if(only_first.nodes.begin(), only_first.nodes.end(), [](const PublishNode& n) { return n.id.rfind("p2", 0) == 0; }), only_first.nodes.end());
  only_first.covered = {"p1"};
  // The browser's form of a phone's change is not read from a snapshot that leaves its Profile out (no window open now): the flag waits for one that has it.
  Json theme = Json::MakeObject(); theme.Set("op", "node.setMeta"); theme.Set("id", "p2_s"); theme.Set("meta", MetaOf("Desk", "", "dusk"));
  Check(host.Command(PhoneCommand({theme})), "a theme on the second Profile's Space");
  const ApplyPlan themed = PlanApply(snap, record, host.Nodes());
  std::vector<bool> made;
  for (const ApplyAction& a : themed.actions) made.push_back(Execute(&snap, a));
  record = RecordAfterApply(themed, record, made);
  record = AdoptBrowserForms(only_first, record);
  Check(record.entries.at("p2_s").adopt == 1, "the flag stays while the Profile is not in the snapshot");
  record = AdoptBrowserForms(snap, record);
  Check(record.entries.at("p2_s").adopt == 0 && Publish(&host, snap, &record, "the theme stays") == 0 && S(ParseJson(host.Nodes().at("p2_s").meta), "theme") == "dusk",
        "read once the Profile is: nothing sent, the theme stays");
  Check(host.Command(PhoneCommand({MetaOp("p2_s", "Elsewhere"), CreateOp("PIN-IN-2", "pin", "p2_s", PosIn(&host, "p2_s"), Content("https://example.com/n", "N"))})), "changes in the closed Profile");
  plan = PlanApply(only_first, record, host.Nodes());
  Check(plan.actions.empty() && plan.skipped.empty(), "nothing is planned for a Profile with no window");
  ApplyAndCheck(&host, &snap, &record, "the profile opens");
  Check(Find(&snap, "p2_s")->name == "Elsewhere" && Find(&snap, "PIN-IN-2") != nullptr, "once it is open, it gets them");
}

void Creates() {
  g_scenario = "a phone makes things";
  Host host;
  PublishSnapshot snap = Basic();
  Published record;
  Publish(&host, snap, &record, "first publish");
  // A Space with a folder with a pin, all in one command; a pin in an existing folder; a Favorite.
  Check(host.Command(PhoneCommand({CreateOp("SPACE-1", "space", "p1", PosIn(&host, "p1"), Meta("Trips")),
                                    CreateOp("FOLDER-1", "folder", "SPACE-1", "i", Meta("Japan")),
                                    CreateOp("PIN-1", "pin", "FOLDER-1", "i", Content("https://example.com/kyoto", "Kyoto")),
                                    CreateOp("PIN-2", "pin", "p1_f1", PosIn(&host, "p1_f1", "", true), Content("https://example.com/d", "D")),
                                    CreateOp("PIN-3", "pin", "fav:p1", PosIn(&host, "fav:p1"), Content("https://example.com/g", "G"))})), "the phone makes them");
  const ApplyPlan plan = ApplyAndCheck(&host, &snap, &record, "made");
  Check(Count(plan, ApplyAction::Kind::kCreate) == 5, "five things made");
  std::vector<std::string> made;
  for (const ApplyAction& a : plan.actions) if (a.kind == ApplyAction::Kind::kCreate) made.push_back(a.id);
  Check(made == std::vector<std::string>({"SPACE-1", "FOLDER-1", "PIN-1", "PIN-2", "PIN-3"}) || made == std::vector<std::string>({"SPACE-1", "FOLDER-1", "PIN-2", "PIN-3", "PIN-1"}) ||
        (made.size() == 5 && made[0] == "SPACE-1" && made[1] == "FOLDER-1"), "parents first: the Space, then its folder, then the pins");
  const auto pin1 = std::find(made.begin(), made.end(), "PIN-1");
  Check(pin1 != made.end() && pin1 > std::find(made.begin(), made.end(), "FOLDER-1"), "a pin after its folder");
  // A pin made under what the browser has no home for is not made: a split, Today, the made-up Home of a Profile with no Space.
  Check(host.Command(PhoneCommand({CreateOp("TAB-1", "tab", "today:p1_s1", "i", Content("https://example.com/t", "T"))})), "a Today tab");
  const ApplyPlan today = ApplyAndCheck(&host, &snap, &record, "today tab", false, {"TAB-1"});
  Check(today.actions.empty() && Skipped(today, "TAB-1", "NOT_REPRESENTED"), "a Today tab is not made");
  // A node the browser dropped that a phone brings back from the Trash is made again, with its id.
  PublishSnapshot without = snap;
  without.nodes.erase(std::remove_if(without.nodes.begin(), without.nodes.end(), [](const PublishNode& n) { return n.id == "p1_w"; }), without.nodes.end());
  snap = without;
  Publish(&host, snap, &record, "the browser drops W");
  Check(host.Nodes().at("p1_w").parent == "trash", "W is in the Trash");
  Check(host.Command(PhoneCommand({MoveOp("p1_w", "p1_s2", PosIn(&host, "p1_s2"))})), "the phone brings W back");
  const ApplyPlan back = ApplyAndCheck(&host, &snap, &record, "brought back", false, {"TAB-1"});
  Check(Count(back, ApplyAction::Kind::kCreate) == 1 && Find(&snap, "p1_w") != nullptr, "the browser makes W again with its id");
}

void Removals() {
  g_scenario = "a phone removes things";
  Host host;
  PublishSnapshot snap = Basic();
  Published record;
  Publish(&host, snap, &record, "first publish");
  Check(host.Command(PhoneCommand({TrashOp("p1_a")})), "A to the Trash");
  ApplyPlan plan = ApplyAndCheck(&host, &snap, &record, "pin trashed");
  Check(plan.actions.size() == 1 && plan.actions[0].kind == ApplyAction::Kind::kRemove && plan.actions[0].id == "p1_a", "A is removed, nothing else");
  Check(host.Command(PhoneCommand({TrashOp("p1_f1")})), "the folder to the Trash");
  plan = ApplyAndCheck(&host, &snap, &record, "folder trashed");
  Check(plan.actions.size() == 1 && plan.actions[0].id == "p1_f1" && plan.actions[0].type == "folder", "one removal: the folder, with its pin");
  Check(!Find(&snap, "p1_c"), "its pin went with it");
  Check(host.Command(PhoneCommand({TrashOp("p1_b")})), "B to the Trash");
  Check(host.Command(PhoneCommand({PurgeOp("p1_b")})), "and purged");
  plan = ApplyAndCheck(&host, &snap, &record, "purged");
  Check(plan.actions.size() == 1 && plan.actions[0].id == "p1_b", "a purged pin is removed");
  // A Space is kept (v1), and the Hub gets it back with what is in it.
  Check(host.Command(PhoneCommand({TrashOp("p1_s2")})), "Work to the Trash");
  plan = Apply(&host, &snap, &record);
  Check(plan.actions.empty() && Skipped(plan, "p1_s2", "KEPT") && Find(&snap, "p1_w"), "the Space and its pin stay");
  Check(Publish(&host, snap, &record, "the Space comes back") == 1, "one move brings the Space back");
  CheckMirror(&host, snap, "space kept");
  Check(PlanApply(snap, record, host.Nodes()).actions.empty(), "and then nothing is planned");
  // What a phone made or moved in a Space just before deleting it comes back with it, in the same pass.
  Check(host.Command(PhoneCommand({CreateOp("PIN-IN", "pin", "p1_s2", PosIn(&host, "p1_s2", "", true), Content("https://example.com/in", "In")), TrashOp("p1_s2")})), "a pin made in Work, then Work to the Trash");
  plan = Apply(&host, &snap, &record);
  Check(Count(plan, ApplyAction::Kind::kCreate) == 1 && Find(&snap, "PIN-IN") && Skipped(plan, "p1_s2", "KEPT"), "the pin is made, the Space kept");
  Check(Publish(&host, snap, &record, "Work comes back") == 1, "one move brings the Space back");
  CheckMirror(&host, snap, "space kept with the phone's pin");
  // A purged Space cannot come back; the browser keeps it all the same.
  Check(host.Command(PhoneCommand({TrashOp("p1_s2")})) && host.Command(PhoneCommand({PurgeOp("p1_s2")})), "Work purged");
  plan = PlanApply(snap, record, host.Nodes());
  Check(plan.actions.empty() && Skipped(plan, "p1_s2", "KEPT_PURGED") && Skipped(plan, "p1_w", "KEPT_PURGED"), "a purged Space and its pins are kept");
}

// A Space the Hub has in the Trash goes from the browser, through Delete Space, under the rules of ApplyOptions::spaces_follow_trash.
// A Mac deletes its Profile's last Space (Delete Space, owner decision 2026-12-13, as Arc): the Mac keeps the Profile with no Space, which the collector reads as the Profile with a Home made up. Another Mac that
// still has the Space, and the Hub, must come to the same place without an error, without removing the Profile, and without a Profile with no Space on any other device: the Space goes to the Trash, the made-up Home
// is the Hub Profile's Space the other Mac makes for real, and the Space (with the pages the first Mac archived) is removed there as any deleted Space is.
void AProfileKeptWithNoSpaces() {
  const ApplyOptions before = g_options;
  g_options = ApplyOptions();
  g_options.spaces_follow_trash = true;
  // Two Macs hold the same Space, the Profile's only one. The first deletes it with Delete Space: the Profile has no Space and the collector lists the Profile and NOTHING under it (no made-up Home: it holds
  // nothing, so it is not published), naming the Space it deleted. The other Mac deletes its copy too, as Delete Space does (its pages into the Archive), and is left with no Space as well: the person's deletion reaches
  // every computer, the Profile's last Space included (2026-12-14: it used to be kept there, and used to grow a new empty Home). Nothing is made anywhere, and nothing is sent back.
  // variant 0: plain; 1: a phone put a pin into the Space that the first Mac never saw (it goes with the Space, into the Archive: the Hub trashed it with the Space, and the person deleted the Space knowing it
  // holds what it holds); 2: the other Mac holds a page of its own that the Hub was never told of (the Space stays, as any removal does: the Hub gets it back, the first Mac does not).
  g_options.last_space_follows_trash = true;
  for (const int variant : {0, 1, 2}) {
    g_scenario = variant == 0 ? "a Profile's last Space deleted on one Mac, and on another" : variant == 1 ? "a Profile's last Space deleted on one Mac, with a phone's pin the Mac never saw" : "a Profile's last Space deleted on one Mac, a page of its own on the other";
    Host host;
    PublishSnapshot first;
    first.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_s1", "space", "p1", "Only"), Pin("p1_a", "p1_s1", "https://example.com/a", "A"), Pin("p1_b", "p1_s1", "https://example.com/b", "B")};
    PublishSnapshot other = first;  // the other Mac's browser
    Published record;
    Publish(&host, first, &record, "first publish");
    Published other_record = record;  // both have told the Hub the same
    if (variant == 1) {
      Check(host.Command(PhoneCommand({CreateOp("p1_ph", "pin", "p1_s1", PosIn(&host, "p1_s1", "", true), Content("https://example.com/ph", "Phone"))})), "a phone puts a pin into the Space");
      Apply(&host, &other, &other_record);
      Check(Find(&other, "p1_ph") != nullptr, "the other Mac has it; the first never looked");
    }
    if (variant == 2) other.nodes.push_back(Pin("p1_own", "p1_s1", "https://example.com/own", "Own"));
    // The first Mac deletes the Space: its Profile has none, so the collector lists the Profile and nothing under it, and names the Space it deleted.
    PublishSnapshot kept_none;
    kept_none.nodes = {Group("p1", "profile", "root", "Personal")};
    kept_none.removed_spaces = {{"p1_s1", "p1"}};
    Publish(&host, kept_none, &record, "the Space is deleted");
    Check(!host.Nodes().count("p1") || host.Nodes().at("p1").parent == "root", "the Profile stays where it is on the Hub");
    Check(host.Nodes().count("p1_s1") && host.Nodes().at("p1_s1").parent == "trash", "the Space is in the Trash, not purged");
    Check(!host.Nodes().count("home-p1"), "and the Hub has no Home made up for the empty Profile");
    // The first Mac's own next round: nothing to take, nothing to send, nothing skipped for a reason that repeats.
    const ApplyPlan own = PlanApply(kept_none, record, host.Nodes(), g_options);
    Check(own.actions.empty() && own.error.empty(), "the Mac that deleted it takes nothing back from the Hub and is not asked to make a Space");
    Check(Publish(&host, kept_none, &record, "the next round") == 0, "and has nothing more to send");
    // The other Mac.
    const ApplyPlan there = Apply(&host, &other, &other_record);
    Check(!Find(&other, "home-p1") && Count(there, ApplyAction::Kind::kCreate) == 0 && there.held.empty() && there.error.empty(), "the other Mac makes no Space (and holds nothing for the person)");
    if (variant != 2) {
      Check(Count(there, ApplyAction::Kind::kRemove) == 1 && there.actions[0].id == "p1_s1" && there.actions[0].may_be_last, "the other Mac deletes the Space as its Profile's last, with what is in it");
      Check(!Find(&other, "p1_s1") && !Find(&other, "p1_a") && !Find(&other, "p1_b") && !Find(&other, "p1_ph") && Find(&other, "p1") != nullptr, "the Space and its pages are gone from it and the Profile is kept with no Space");
      Check(Publish(&host, other, &other_record, "the other Mac's round") == 0 && host.Nodes().at("p1_s1").parent == "trash", "nothing is sent back, and the Space stays in the Trash");
      if (variant == 1) Check(host.Nodes().count("p1_ph") && (host.Nodes().at("p1_ph").parent == "trash" || host.Nodes().at("p1_ph").parent == "p1_s1"), "the phone's pin is still on the Hub, in the Trash with the Space: nothing is purged");
      Check(!Find(&other, "home-p1") && Publish(&host, other, &other_record, "again") == 0, "no Home is made up, and nothing more is sent");
      // The second Mac names the Space it deleted too (kProfileTrashedSpacePref): a stale look at the Hub does not make it again.
      PublishSnapshot named = other;
      named.removed_spaces = {{"p1_s1", "p1"}};
      Check(PlanApply(named, other_record, host.Nodes(), g_options).actions.empty(), "and nothing is planned for it");
    } else {
      // A page of its own that the Hub was never told of keeps the Space: the removal is not made, and the Hub gets the Space back (with the page, once it is sent).
      Check(Count(there, ApplyAction::Kind::kRemove) == 0 && Skipped(there, "p1_s1", "KEPT") && Find(&other, "p1_s1") && Find(&other, "p1_own"), "the other Mac keeps a Space that holds a page of its own");
      Check(Publish(&host, other, &other_record, "the other Mac's round") > 0 && host.Nodes().at("p1_s1").parent == "p1", "and the Hub gets the Space back");
    }
    // The Space comes back to the first Mac as NO new one: it still has none, and plans nothing.
    const ApplyPlan again = PlanApply(kept_none, record, host.Nodes(), g_options);
    Check(again.actions.empty() && Count(again, ApplyAction::Kind::kCreate) == 0, "the first Mac does not get the Space back");
    if (variant == 2) Check(Skipped(again, "p1_s1", "DELETED_HERE"), "it says so by a reason that is not 'no place for it'");
    Check(Publish(&host, kept_none, &record, "and has nothing to send") == 0, "and sends nothing");
  }
  // Off (the host cannot delete a Profile's last Space), the other Mac keeps its only Space, whatever the Hub says.
  {
    g_options.last_space_follows_trash = false;
    g_scenario = "a Profile's last Space deleted elsewhere, a host that cannot delete it";
    Host host;
    PublishSnapshot first;
    first.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_s1", "space", "p1", "Only")};
    PublishSnapshot other = first;
    Published record;
    Publish(&host, first, &record, "first publish");
    Published other_record = record;
    PublishSnapshot kept_none;
    kept_none.nodes = {Group("p1", "profile", "root", "Personal")};
    Publish(&host, kept_none, &record, "the Space is deleted");
    const ApplyPlan there = Apply(&host, &other, &other_record);
    Check(Count(there, ApplyAction::Kind::kRemove) == 0 && Skipped(there, "p1_s1", "KEPT") && Find(&other, "p1_s1"), "the Space stays");
    g_options.last_space_follows_trash = true;
  }
  // The window of the Profile closed as the window moved to another Profile's Space: the snapshot has another Profile (p2) READ and the deleted one only LISTED. The publisher keeps what the Hub holds of a Profile the
  // snapshot does not speak for, so the deleted Space stays live beside the made-up Home unless the host marks the Profile `emptied` (it does, for a Profile emptied on purpose: phone_sync_collect.h EmptiedOnPurpose). Marked,
  // only the Spaces the record knows of it and what is in them (a folder, a pin) go to the Trash: the Profile's Favorites belong to it, not to a Space, and stay live.
  // `phone_moved`: before the Space is deleted a phone has moved one pin into the Profile's Favorites and another into another Profile's Space; the record still has them in the removed Space. What the Hub
  // has outside the Space NOW is never trashed (the publisher reads the Hub's current parent, not the one it last told the Hub).
  for (const int variant : {0, 1, 2}) {
    const bool emptied = variant >= 1, phone_moved = variant == 2;
    g_scenario = phone_moved ? "a Profile's last Space deleted after a phone moved pins out of it" : emptied ? "a Profile's last Space deleted, its window gone, the host marks it emptied" : "a Profile's last Space deleted, its window gone, the host does not mark it";
    Host host;
    PublishSnapshot first;
    first.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_s1", "space", "p1", "Only"), Group("p1_f", "folder", "p1_s1", "Saved"), Pin("p1_a", "p1_s1", "https://example.com/a", "A"),
                   Pin("p1_b", "p1_f", "https://example.com/b", "B"), Pin("p1_fav", "fav:p1", "https://example.com/fav", "Favorite"),
                   Group("p2", "profile", "root", "Work"), Group("p2_s1", "space", "p2", "Home"), Pin("p2_a", "p2_s1", "https://example.com/w", "W")};
    first.covered = {"p1", "p2"};
    Published record;
    Publish(&host, first, &record, "first publish");
    Check(host.Nodes().count("p1_fav") && host.Nodes().at("p1_fav").parent == "fav:p1", "the Favorite is on the Hub in the Profile's Favorites");
    if (phone_moved) {
      Check(host.Command(PhoneCommand({MoveOp("p1_a", "fav:p1", "n"), MoveOp("p1_b", "p2_s1", "n")})), "a phone promotes a pin to the Favorites and moves another into the other Profile's Space");
      Check(host.Nodes().at("p1_a").parent == "fav:p1" && host.Nodes().at("p1_b").parent == "p2_s1", "the Hub has them there");
    }
    PublishSnapshot after;
    after.nodes = {Group("p1", "profile", "root", "Personal"), Group("home-p1", "space", "p1", "Home"),
                   Group("p2", "profile", "root", "Work"), Group("p2_s1", "space", "p2", "Home"), Pin("p2_a", "p2_s1", "https://example.com/w", "W")};
    after.made_up_spaces = {"home-p1"};
    after.covered = {"p2"};
    if (emptied) after.emptied = {"p1"};
    Publish(&host, after, &record, "the send after the window closed");
    auto gone = [&](const std::string& id) {
      // In the Trash itself, or under something that is.
      for (std::string at = id; host.Nodes().count(at);) {
        const std::string parent = host.Nodes().at(at).parent;
        if (parent == "trash") return true;
        if (parent == "root") return false;
        at = parent.rfind("fav:", 0) == 0 ? parent.substr(4) : parent;
      }
      return false;
    };
    Check(gone("p1_s1") == emptied, emptied ? "the deleted Space is in the Trash" : "the deleted Space stays live (what the host's mark is for)");
    if (phone_moved) {
      Check(!gone("p1_a") && host.Nodes().at("p1_a").parent == "fav:p1", "the pin the phone promoted is a live Favorite, not trashed");
      Check(!gone("p1_b") && host.Nodes().at("p1_b").parent == "p2_s1", "the pin the phone moved to another Profile stays there");
      Check(gone("p1_f"), "the folder, still in the removed Space, goes with it");
    } else {
      Check(gone("p1_a") == emptied && gone("p1_f") == emptied && gone("p1_b") == emptied, emptied ? "its pins and its folder go with it" : "its pins and its folder stay");
    }
    Check(!gone("p1_fav") && host.Nodes().at("p1_fav").parent == "fav:p1", "the Profile's Favorite stays live in the Favorites, in both");
    Check(host.Nodes().at("p2_s1").parent == "p2" && host.Nodes().at("p2_a").parent == "p2_s1", "the other Profile is untouched");
    Check(host.Nodes().count("home-p1") && host.Nodes().at("home-p1").parent == "p1", "and the Hub Profile has its made-up Home");
    if (emptied) {
      // The Profile gets a Space again (a window of it opens: the host makes a Home with an id of its own): the Hub has the new Home, the old Space stays in the Trash, the made-up Home goes, the Favorite stays, and
      // nothing is made twice.
      PublishSnapshot reopened;
      reopened.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_new", "space", "p1", "Home"), Pin("p1_fav", "fav:p1", "https://example.com/fav", "Favorite"),
                        Group("p2", "profile", "root", "Work"), Group("p2_s1", "space", "p2", "Home"), Pin("p2_a", "p2_s1", "https://example.com/w", "W")};
      reopened.covered = {"p1", "p2"};
      Publish(&host, reopened, &record, "the Profile is opened again");
      Check(host.Nodes().count("p1_new") && host.Nodes().at("p1_new").parent == "p1" && !gone("p1_new"), "the new Home is live");
      Check(gone("p1_s1") && !gone("home-p1") && (phone_moved || (gone("p1_a") && gone("p1_b"))), "the old Space with its pages stays in the Trash; the made-up Home the browser stopped claiming is left as it is");
      if (phone_moved) Check(!gone("p1_a") && !gone("p1_b"), "the pins the phone moved out are still live");
      Check(!gone("p1_fav") && host.Nodes().at("p1_fav").parent == "fav:p1", "the Favorite is still live");
      size_t live_spaces = 0;
      for (const auto& [id, node] : host.Nodes()) live_spaces += node.type == "space" && node.parent == "p1" ? 1 : 0;
      Check(live_spaces == 2, "the Profile has its new Home and the empty one nobody trashes (pristine: no computer makes a Space of it)");
      Check(Publish(&host, reopened, &record, "the next look") == 0, "and the next look has nothing to send");
    }
  }
  // The Profile's window is still open (or it was reopened before the deletion was sent): the Profile is COVERED and has a new Home, and the host names the Space the person deleted (removed_spaces). Covered, nothing
  // else checks the Hub's own places, so without that a pin a phone promoted to the Favorites would be trashed with the Space.
  for (const bool phone_moved : {false, true}) {
    g_scenario = phone_moved ? "a covered Profile whose last Space was deleted after a phone promoted a pin" : "a covered Profile whose last Space was deleted";
    Host host;
    PublishSnapshot first;
    first.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_s1", "space", "p1", "Only"), Pin("p1_a", "p1_s1", "https://example.com/a", "A"), Pin("p1_b", "p1_s1", "https://example.com/b", "B"),
                   Pin("p1_fav", "fav:p1", "https://example.com/fav", "Favorite"),
                   Group("p2", "profile", "root", "Work"), Group("p2_s1", "space", "p2", "Home"), Pin("p2_a", "p2_s1", "https://example.com/w", "W")};
    first.covered = {"p1", "p2"};
    Published record;
    Publish(&host, first, &record, "first publish");
    if (phone_moved) Check(host.Command(PhoneCommand({MoveOp("p1_a", "fav:p1", "n")})), "a phone promotes a pin to the Favorites");
    PublishSnapshot after;
    after.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_new", "space", "p1", "Home"), Pin("p1_fav", "fav:p1", "https://example.com/fav", "Favorite"),
                   Group("p2", "profile", "root", "Work"), Group("p2_s1", "space", "p2", "Home"), Pin("p2_a", "p2_s1", "https://example.com/w", "W")};
    after.covered = {"p1", "p2"};
    after.removed_spaces = {{"p1_s1", "p1"}};
    Publish(&host, after, &record, "the send with the Profile's window open");
    auto in_trash = [&](const std::string& id) {
      for (std::string at = id; host.Nodes().count(at);) {
        const std::string parent = host.Nodes().at(at).parent;
        if (parent == "trash") return true;
        if (parent == "root") return false;
        at = parent.rfind("fav:", 0) == 0 ? parent.substr(4) : parent;
      }
      return false;
    };
    Check(in_trash("p1_s1") && in_trash("p1_b"), "the deleted Space and its pin are in the Trash");
    Check(in_trash("p1_a") == !phone_moved, phone_moved ? "the pin the phone promoted is not trashed" : "its other pin goes too");
    if (phone_moved) Check(host.Nodes().at("p1_a").parent == "fav:p1", "it is a live Favorite");
    Check(!in_trash("p1_fav") && !in_trash("p1_new") && host.Nodes().at("p2_a").parent == "p2_s1", "the Favorite, the new Home and the other Profile are live");
  }
  g_options = before;
}

void SpaceDeletion() {
  g_options.spaces_follow_trash = true;
  g_scenario = "a Space is deleted on another device";
  {
    Host host;
    PublishSnapshot snap = Basic();
    Published record;
    Publish(&host, snap, &record, "first publish");
    Check(host.Command(PhoneCommand({TrashOp("p1_s2")})), "Work to the Trash");
    ApplyPlan plan = ApplyAndCheck(&host, &snap, &record, "Space trashed");
    Check(plan.actions.size() == 1 && plan.actions[0].kind == ApplyAction::Kind::kRemove && plan.actions[0].type == "space" && plan.actions[0].id == "p1_s2" && plan.actions[0].profile == "p1",
          "one removal: the Space, which takes its pin with it");
    Check(plan.actions[0].order.empty(), "no new order comes with it: the browser keeps the pages under its own main Space");
    Check(!Find(&snap, "p1_s2") && !Find(&snap, "p1_w") && Find(&snap, "p1_s1") && Find(&snap, "p1_c"), "Work and its pin are gone, Home is not touched");
    Check(plan.skipped.empty(), "nothing is skipped");
  }
  g_scenario = "a Space is deleted and another moved to the front";
  {
    Host host;
    PublishSnapshot snap = Basic();
    snap.nodes.push_back(Group("p1_s3", "space", "p1", "Later"));
    Published record;
    Publish(&host, snap, &record, "first publish");
    Check(host.Command(PhoneCommand({MoveOp("p1_s3", "p1", PosIn(&host, "p1", "", true)), TrashOp("p1_s2")})), "Later first, Work to the Trash");
    const ApplyPlan plan = Apply(&host, &snap, &record);
    const auto removal = std::find_if(plan.actions.begin(), plan.actions.end(), [](const ApplyAction& x) { return x.kind == ApplyAction::Kind::kRemove && x.type == "space"; });
    Check(removal != plan.actions.end() && removal->order == std::vector<std::string>({"p1_s3", "p1_s1"}), "the removal carries the order the plan leaves");
  }
  g_scenario = "a Space the Hub purged";
  {
    Host host;
    PublishSnapshot snap = Basic();
    Published record;
    Publish(&host, snap, &record, "first publish");
    Check(host.Command(PhoneCommand({TrashOp("p1_s2")})) && host.Command(PhoneCommand({PurgeOp("p1_s2")})), "Work purged");
    const ApplyPlan plan = ApplyAndCheck(&host, &snap, &record, "Space purged");
    Check(Count(plan, ApplyAction::Kind::kRemove) == 1 && !Find(&snap, "p1_s2") && !Find(&snap, "p1_w"), "a purged Space goes too");
  }
  g_scenario = "a Space this Mac renamed";
  {
    Host host;
    PublishSnapshot snap = Basic();
    Published record;
    Publish(&host, snap, &record, "first publish");
    Find(&snap, "p1_s2")->name = "Work, renamed here";
    Check(host.Command(PhoneCommand({TrashOp("p1_s2")})), "Work to the Trash");
    const ApplyPlan plan = Apply(&host, &snap, &record);
    Check(plan.actions.empty() && Find(&snap, "p1_s2") && Find(&snap, "p1_w") && Skipped(plan, "p1_s2", "KEPT"), "a Space this Mac renamed since is kept");
    Publish(&host, snap, &record, "the Space comes back");
    CheckMirror(&host, snap, "kept after a rename");
    Check(PlanApply(snap, record, host.Nodes(), g_options).actions.empty(), "and then nothing is planned");
  }
  g_scenario = "a Space this Mac moved";
  {
    Host host;
    PublishSnapshot snap = Basic();
    Published record;
    Publish(&host, snap, &record, "first publish");
    {  // Work moves up above Home in the sidebar
      const auto at = std::find_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "p1_s2"; });
      PublishNode work = *at;
      snap.nodes.erase(at);
      snap.nodes.insert(std::find_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "p1_s1"; }), work);
    }
    Check(host.Command(PhoneCommand({TrashOp("p1_s2")})), "Work to the Trash");
    const ApplyPlan plan = Apply(&host, &snap, &record);
    Check(plan.actions.empty() && Find(&snap, "p1_s2") && Skipped(plan, "p1_s2", "BROWSER_CHANGED"), "a Space this Mac moved since is kept");
    Check(Find(&snap, "p1_s2") && Find(&snap, "p1_w"), "with its pin");
  }
  g_scenario = "a Space that holds a page the Hub was never told of";
  {
    Host host;
    PublishSnapshot snap = Basic();
    Published record;
    Publish(&host, snap, &record, "first publish");
    snap.nodes.push_back(Pin("p1_mine", "p1_s2", "https://example.com/mine", "Mine, not sent"));
    Check(host.Command(PhoneCommand({TrashOp("p1_s2")})), "Work to the Trash");
    ApplyPlan plan = Apply(&host, &snap, &record);
    Check(plan.actions.empty() && Find(&snap, "p1_s2") && Find(&snap, "p1_mine") && Find(&snap, "p1_w") && Skipped(plan, "p1_s2", "KEPT"), "a Space holding something unsent is kept with all it holds");
    Publish(&host, snap, &record, "the Space and the page go to the Hub");
    CheckMirror(&host, snap, "kept with the page");
  }
  g_scenario = "a Space that holds a folder this Mac changed";
  {
    Host host;
    PublishSnapshot snap = Basic();
    Published record;
    Publish(&host, snap, &record, "first publish");
    snap.nodes.push_back(Group("p1_f2", "folder", "p1_s2", "A folder made here"));
    Check(host.Command(PhoneCommand({TrashOp("p1_s2")})), "Work to the Trash");
    const ApplyPlan plan = Apply(&host, &snap, &record);
    Check(plan.actions.empty() && Find(&snap, "p1_f2") && Skipped(plan, "p1_s2", "KEPT"), "a folder made here keeps the Space");
  }
  g_scenario = "the last Space";
  {
    Host host;
    PublishSnapshot snap;
    snap.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_s1", "space", "p1", "Only"), Pin("p1_a", "p1_s1", "https://example.com/a", "A")};
    Published record;
    Publish(&host, snap, &record, "first publish");
    Check(host.Command(PhoneCommand({TrashOp("p1_s1")})), "the only Space to the Trash");
    const ApplyPlan plan = Apply(&host, &snap, &record);
    Check(plan.actions.empty() && Find(&snap, "p1_s1") && Find(&snap, "p1_a") && Skipped(plan, "p1_s1", "KEPT"), "a Profile's last Space is never removed");
    Check(Publish(&host, snap, &record, "it comes back") == 1, "one move brings it back");
    CheckMirror(&host, snap, "last Space kept");
  }
  g_scenario = "every Space deleted at once";
  {
    Host host;
    PublishSnapshot snap = Basic();
    Published record;
    Publish(&host, snap, &record, "first publish");
    Check(host.Command(PhoneCommand({TrashOp("p1_s1"), TrashOp("p1_s2")})), "both Spaces to the Trash");
    const ApplyPlan plan = Apply(&host, &snap, &record);
    const size_t gone = static_cast<size_t>(!Find(&snap, "p1_s1")) + static_cast<size_t>(!Find(&snap, "p1_s2"));
    Check(gone == 1 && Count(plan, ApplyAction::Kind::kRemove) == 1, "of two Spaces that would both go, one stays");
    Publish(&host, snap, &record, "the one that stayed comes back");
    CheckMirror(&host, snap, "one Space is left");
    Check(PlanApply(snap, record, host.Nodes(), g_options).actions.empty(), "and then nothing is planned");
  }
  g_scenario = "a Space of a Profile that is in the Trash";
  {
    Host host;
    PublishSnapshot snap = Basic();
    Published record;
    Publish(&host, snap, &record, "first publish");
    Check(host.Command(PhoneCommand({TrashOp("p1")})), "the Profile to the Trash");
    const ApplyPlan plan = PlanApply(snap, record, host.Nodes(), g_options);
    const bool space_removed = std::any_of(plan.actions.begin(), plan.actions.end(), [](const ApplyAction& a) { return a.kind == ApplyAction::Kind::kRemove && a.type == "space"; });
    Check(!space_removed, "a Profile in the Trash is never a reason to remove its Spaces here");
  }
  g_scenario = "off";
  {
    g_options.spaces_follow_trash = false;
    Host host;
    PublishSnapshot snap = Basic();
    Published record;
    Publish(&host, snap, &record, "first publish");
    Check(host.Command(PhoneCommand({TrashOp("p1_s2")})), "Work to the Trash");
    const ApplyPlan plan = Apply(&host, &snap, &record);
    Check(plan.actions.empty() && Skipped(plan, "p1_s2", "KEPT") && Find(&snap, "p1_s2"), "with the option off a Space another device deleted is kept, as before");
    g_options.spaces_follow_trash = true;
  }
  g_options.spaces_follow_trash = false;
}

// Mass removal (publisher.h: IsMassRemoval): more than 25 nodes and more than a quarter of the Profile wait for the person.
PublishSnapshot Many(int pins) {
  PublishSnapshot s;
  s.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_s1", "space", "p1", "Home"), Group("p1_s2", "space", "p1", "Work")};
  for (int i = 0; i < pins; ++i) s.nodes.push_back(Pin("p1_n" + std::to_string(i), i % 2 ? "p1_s1" : "p1_s2", "https://example.com/n" + std::to_string(i), "N" + std::to_string(i)));
  return s;
}
void MassRemoval() {
  g_scenario = "mass removal";
  g_options = ApplyOptions();
  g_options.spaces_follow_trash = true;
  g_options.hold_mass_removals = true;
  // What waits says which Spaces are among it, and whether the same plan reorders the Profile's Spaces: both leave open which Space would keep their pages.
  for (bool reordered : {false, true}) {
    Host host;
    PublishSnapshot snap = Many(60);
    snap.nodes.push_back(Group("p1_s3", "space", "p1", "Later"));
    Published record;
    Publish(&host, snap, &record, "first publish");
    std::vector<Json> ops = {TrashOp("p1_s2")};
    if (reordered) ops.push_back(MoveOp("p1_s3", "p1", PosIn(&host, "p1", "", true)));
    Check(host.Command(PhoneCommand(ops)), "a Space with 30 pages is thrown away");
    const ApplyPlan plan = PlanApply(snap, record, host.Nodes(), g_options);
    Check(plan.held.size() == 1 && plan.held[0].spaces == std::vector<std::string>({"p1_s2"}), "the Space among what is held is named");
    Check(plan.held.size() == 1 && plan.held[0].reorders_spaces == reordered, reordered ? "the plan also reorders" : "the plan does not reorder");
  }
  auto trash_pins = [](Host* host, int from, int to) {
    std::vector<Json> ops;
    for (int i = from; i < to; ++i) ops.push_back(TrashOp("p1_n" + std::to_string(i)));
    return host->Command(PhoneCommand(ops));
  };
  {
    Host host;
    PublishSnapshot snap = Many(60);
    Published record;
    Publish(&host, snap, &record, "first publish");
    Check(trash_pins(&host, 0, 40), "40 of 60 pages thrown away");
    ApplyPlan plan = Apply(&host, &snap, &record);
    Check(plan.held.size() == 1 && plan.held[0].profile == "p1" && plan.held[0].removed == 40 && plan.held[0].total == 62, "40 removals of a Profile of 62 nodes are held (" + std::to_string(plan.held.size()) + ")");
    Check(Count(plan, ApplyAction::Kind::kRemove) == 0 && snap.nodes.size() == 63, "nothing is removed while they are held");
    Check(Publish(&host, snap, &record, "held") == 0, "and nothing is sent back for them");
    plan = Apply(&host, &snap, &record);
    Check(plan.held.size() == 1 && plan.actions.empty(), "the same question the next round, nothing happens meanwhile");
    // Everything else in the round is applied while the removals wait: a page a phone made.
    Check(host.Command(PhoneCommand({CreateOp("PH-1", "pin", "p1_s1", PosIn(&host, "p1_s1"), Content("https://example.com/ph", "Phone page"))})), "a phone adds a page");
    plan = Apply(&host, &snap, &record);
    Check(Count(plan, ApplyAction::Kind::kCreate) == 1 && Find(&snap, "PH-1") && plan.held.size() == 1, "everything else is applied");
    Publish(&host, snap, &record, "after the new page");
    // "Remove them here".
    ApplyOptions confirmed = g_options;
    confirmed.confirmed_removals = {{"p1", plan.held[0].ids}};
    Check(plan.held[0].ids.size() == 40 && plan.held[0].ids.count("p1_n0") && !plan.held[0].ids.count("p1_n40"), "the question is about the 40");
    plan = PlanApply(snap, record, host.Nodes(), confirmed);
    Check(plan.held.empty() && Count(plan, ApplyAction::Kind::kRemove) == 40, "confirmed: the 40 are removed");
    std::vector<bool> done;
    for (const ApplyAction& a : plan.actions) done.push_back(Execute(&snap, a));
    record = RecordAfterApply(plan, record, done);
    record = AdoptBrowserForms(snap, record);
    Check(Publish(&host, snap, &record, "after the confirmed removal") == 0, "and nothing is sent back");
    CheckMirror(&host, snap, "confirmed");
  }
  {
    // The person's "remove" is for what the question showed: 30 confirmed, 30 more thrown away before the round that uses the answer.
    Host host;
    PublishSnapshot snap = Many(80);
    Published record;
    Publish(&host, snap, &record, "first publish");
    Check(trash_pins(&host, 0, 30), "30 of 80 pages thrown away");
    const ApplyPlan asked = PlanApply(snap, record, host.Nodes(), g_options);
    Check(asked.held.size() == 1 && asked.held[0].removed == 30, "30 are asked about");
    ApplyOptions confirmed = g_options;
    confirmed.confirmed_removals = {{"p1", asked.held[0].ids}};
    Check(trash_pins(&host, 30, 60), "30 more thrown away");
    const ApplyPlan grown = PlanApply(snap, record, host.Nodes(), confirmed);
    Check(grown.held.size() == 1 && grown.held[0].removed == 60 && Count(grown, ApplyAction::Kind::kRemove) == 0, "a removal that has grown is asked about again, and nothing goes meanwhile");
    confirmed.confirmed_removals = {{"p1", grown.held[0].ids}};
    Check(Count(PlanApply(snap, record, host.Nodes(), confirmed), ApplyAction::Kind::kRemove) == 60, "confirmed again: the 60 are removed");
    confirmed.confirmed_removals["p1"].insert("p1_n70");
    Check(PlanApply(snap, record, host.Nodes(), confirmed).held.empty(), "an answer that covers more than is left still stands");
  }
  {
    Host host;
    PublishSnapshot snap = Many(60);
    Published record;
    Publish(&host, snap, &record, "first publish");
    Check(trash_pins(&host, 0, 40), "40 of 60 pages thrown away");
    ApplyOptions keep = g_options;
    keep.keep_profiles = {"p1"};
    const ApplyPlan plan = PlanApply(snap, record, host.Nodes(), keep);
    Check(plan.held.empty() && Count(plan, ApplyAction::Kind::kRemove) == 0 && plan.publish_owed, "keep: nothing is removed, and the Hub is to get them back");
    std::vector<bool> done(plan.actions.size(), true);
    record = RecordAfterApply(plan, record, done);
    Check(Publish(&host, snap, &record, "kept") > 0, "the Hub gets them back");
    CheckMirror(&host, snap, "kept");
    Check(trash_pins(&host, 0, 3), "and a few thrown away later");
    const ApplyPlan few = PlanApply(snap, record, host.Nodes(), g_options);
    Check(few.held.empty() && Count(few, ApplyAction::Kind::kRemove) == 3, "three pages are an ordinary removal");
  }
  {
    // 30 pages is more than 25 but not more than a quarter of a Profile of 200.
    Host host;
    PublishSnapshot snap = Many(200);
    Published record;
    Publish(&host, snap, &record, "first publish");
    Check(trash_pins(&host, 0, 30), "30 of 200 pages thrown away");
    const ApplyPlan plan = PlanApply(snap, record, host.Nodes(), g_options);
    Check(plan.held.empty() && Count(plan, ApplyAction::Kind::kRemove) == 30, "30 of 200 is under a quarter: removed");
  }
  {
    // A quarter or more but 25 or fewer: removed.
    Host host;
    PublishSnapshot snap = Many(40);
    Published record;
    Publish(&host, snap, &record, "first publish");
    Check(trash_pins(&host, 0, 25), "25 of 40 pages thrown away");
    const ApplyPlan plan = PlanApply(snap, record, host.Nodes(), g_options);
    Check(plan.held.empty() && Count(plan, ApplyAction::Kind::kRemove) == 25, "25 pages are never a mass removal");
  }
  {
    // The send side: a browser that lost 40 of its 62 nodes.
    Host host;
    PublishSnapshot snap = Many(60);
    Published record;
    Publish(&host, snap, &record, "first publish");
    PublishSnapshot lost = snap;
    lost.covered = {"p1"};
    lost.nodes.erase(std::remove_if(lost.nodes.begin(), lost.nodes.end(), [](const PublishNode& n) { return n.type == "pin" && std::stoi(n.id.substr(4)) < 40; }), lost.nodes.end());
    const std::vector<DroppedCount> counts = CountDropped(lost, record);
    Check(counts.size() == 1 && counts[0].profile == "p1" && counts[0].dropped == 40 && counts[0].total == 62 && counts[0].mass(), "a send that would trash 40 of 62 is a mass removal");
    PublishSnapshot few = snap;
    few.covered = {"p1"};
    few.nodes.erase(std::remove_if(few.nodes.begin(), few.nodes.end(), [](const PublishNode& n) { return n.id == "p1_n0" || n.id == "p1_n1"; }), few.nodes.end());
    const std::vector<DroppedCount> small = CountDropped(few, record);
    Check(small.size() == 1 && small[0].dropped == 2 && !small[0].mass(), "two pages are not");
    PublishSnapshot unspoken = lost;
    unspoken.covered = {"another"};
    Check(CountDropped(unspoken, record).empty(), "a Profile the snapshot does not speak for drops nothing");
    PublishSnapshot gone = lost;
    gone.nodes.erase(std::remove_if(gone.nodes.begin(), gone.nodes.end(), [](const PublishNode& n) { return n.type == "profile"; }), gone.nodes.end());
    Check(CountDropped(gone, record).empty(), "a Profile that is not listed (deleted) is not a mass removal: that is its own matter");
    // What the Hub itself already has in the Trash is not a removal this send would make: the browser took it from the Hub (apply.h), so nothing is held for it.
    {
      Host other;
      PublishSnapshot mirror = Many(60);
      Published mirrored;
      Publish(&other, mirror, &mirrored, "first publish");
      Check(trash_pins(&other, 0, 40), "40 pages thrown away on the Hub");
      const ApplyPlan asked = PlanApply(mirror, mirrored, other.Nodes(), g_options);
      Check(asked.held.size() == 1, "which the other side asks about");
      ApplyOptions confirmed = g_options;
      if (!asked.held.empty()) confirmed.confirmed_removals = {{"p1", asked.held[0].ids}};
      const ApplyPlan plan = PlanApply(mirror, mirrored, other.Nodes(), confirmed);
      std::vector<bool> done;
      for (const ApplyAction& a : plan.actions) done.push_back(Execute(&mirror, a));
      mirrored = RecordAfterApply(plan, mirrored, done);
      mirror.covered = {"p1"};
      const std::map<std::string, HubNode> hub_now = other.Nodes();
      Check(CountDropped(mirror, mirrored).size() == 1 && CountDropped(mirror, mirrored)[0].mass(), "without the Hub's tree, 40 removals that came from the Hub look like a mass removal");
      Check(CountDropped(mirror, mirrored, &hub_now).empty(), "with it, what the Hub already has in the Trash is not counted");
      // And a purged one too.
      std::vector<Json> purge;
      for (int i = 0; i < 40; ++i) purge.push_back(PurgeOp("p1_n" + std::to_string(i)));
      Check(other.Command(PhoneCommand(purge)), "and purged");
      const std::map<std::string, HubNode> hub_purged = other.Nodes();
      Check(CountDropped(mirror, mirrored, &hub_purged).empty(), "a purged page is not counted either");
    }
    // "Keep them": the record forgets what the browser lost; the Hub keeps it and the next apply brings it back.
    const ForgetDroppedResult forgotten = ForgetDropped(record.Serialize(), lost, {"p1"});
    Check(forgotten.error.empty() && forgotten.changed && forgotten.forgotten == 40, "forgetting 40 dropped entries");
    Published after = Published::Parse(forgotten.record);
    Check(Publish(&host, lost, &after, "after forgetting") == 0, "nothing is sent for what the browser lost");
    const ApplyPlan back = PlanApply(lost, after, host.Nodes(), g_options);
    Check(Count(back, ApplyAction::Kind::kCreate) == 40, "and the next apply makes the 40 again");
    Check(ForgetDropped(forgotten.record, lost, {"p1"}).changed == false, "forgetting again changes nothing");
    Check(ForgetDropped(record.Serialize(), lost, {"nobody"}).changed == false, "another Profile's entries are never forgotten");
    // "Remove them": the send goes out as any send does.
    Published sending = record;
    Check(Publish(&host, lost, &sending, "confirmed") > 0, "confirmed: the 40 go to the Trash");
  }
  g_options = ApplyOptions();
}

void Conflicts() {
  g_scenario = "both changed it";
  Host host;
  PublishSnapshot snap = Basic();
  Published record;
  Publish(&host, snap, &record, "first publish");
  // Both rename the folder; both move A; the browser moves B where the phone trashes it.
  Check(host.Command(PhoneCommand({MetaOp("p1_f1", "Phone"), MoveOp("p1_a", "p1_s2", PosIn(&host, "p1_s2")), TrashOp("p1_b")})), "the phone's changes");
  Find(&snap, "p1_f1")->name = "Desktop";
  Find(&snap, "p1_a")->parent = "p1_f1";
  Find(&snap, "p1_b")->parent = "fav:p1";
  ApplyPlan plan = Apply(&host, &snap, &record);
  Check(plan.actions.empty(), "the browser's own changes stand");
  Check(Skipped(plan, "p1_f1", "BROWSER_CHANGED") && Skipped(plan, "p1_a", "BROWSER_CHANGED") && Skipped(plan, "p1_b", "BROWSER_CHANGED"), "each is skipped as the browser's");
  Publish(&host, snap, &record, "the browser's win");
  CheckMirror(&host, snap, "browser wins");
  // Different groups do not conflict: the browser renames a pin's title, the phone moves it.
  Check(host.Command(PhoneCommand({MoveOp("p1_w", "p1_s1", PosIn(&host, "p1_s1"))})), "the phone moves W");
  Find(&snap, "p1_w")->title = "New title";
  plan = Apply(&host, &snap, &record);
  Check(Count(plan, ApplyAction::Kind::kMove) == 1 && Find(&snap, "p1_w")->parent == "p1_s1", "the move is taken");
  Publish(&host, snap, &record, "the title is sent");
  CheckMirror(&host, snap, "both kept");
  // Delete beats an edit: the phone trashes a pin whose title the browser changed.
  Check(host.Command(PhoneCommand({TrashOp("p1_w")})), "the phone trashes W");
  Find(&snap, "p1_w")->title = "Another title";
  plan = Apply(&host, &snap, &record);
  Check(plan.actions.size() == 1 && plan.actions[0].kind == ApplyAction::Kind::kRemove && !Find(&snap, "p1_w"), "W is removed");
  Check(Publish(&host, snap, &record, "nothing to send") == 0, "nothing to send");
  CheckMirror(&host, snap, "delete wins");
  // A cycle: the browser puts the folder into a new folder G, the phone puts G into the folder.
  snap.nodes.push_back(Group("p1_g", "folder", "p1_s1", "G"));
  Publish(&host, snap, &record, "G");
  Check(host.Command(PhoneCommand({MoveOp("p1_g", "p1_f1", PosIn(&host, "p1_f1"))})), "the phone: G into the folder");
  Find(&snap, "p1_f1")->parent = "p1_g";
  plan = Apply(&host, &snap, &record);
  Check(plan.actions.empty() && Skipped(plan, "p1_g", "CYCLE"), "the phone's move would make a cycle: not taken");
  Publish(&host, snap, &record, "the browser's tree");
  CheckMirror(&host, snap, "no cycle");
}

void KeptWhole() {
  g_scenario = "what is kept is kept whole";
  Host host;
  PublishSnapshot snap = Basic();
  snap.nodes.push_back(Pin("p1_file", "p1_f1", "file:///Users/me/notes.txt", "Notes"));  // the browser has it; it cannot be published
  Published record;
  PublishPlan first = PlanPublish(snap, record, "br0wser1");
  for (const Json& c : first.commands) Check(host.Command(c), "first publish");
  record = Confirm(first, record, host.Nodes());
  Check(host.Command(PhoneCommand({TrashOp("p1_f1")})), "the folder to the Trash");
  ApplyPlan plan = Apply(&host, &snap, &record);
  Check(plan.actions.empty() && Skipped(plan, "p1_f1", "KEPT") && Find(&snap, "p1_c"), "a folder holding what the phone cannot see is kept, with all it holds");
  // A folder holding a pin the browser moved in since: kept too; and a pin moved out first by the phone goes where the phone put it.
  snap.nodes.pop_back();
  Publish(&host, snap, &record, "the file pin is gone");
  CheckMirror(&host, snap, "folder back");
  Check(host.Command(PhoneCommand({MoveOp("p1_c", "p1_s2", PosIn(&host, "p1_s2")), TrashOp("p1_f1")})), "C out, then the folder to the Trash");
  plan = ApplyAndCheck(&host, &snap, &record, "moved out first");
  Check(Find(&snap, "p1_c") && Find(&snap, "p1_c")->parent == "p1_s2" && !Find(&snap, "p1_f1"), "C is in Work, the folder is gone");
  std::vector<ApplyAction::Kind> kinds;
  for (const ApplyAction& a : plan.actions) kinds.push_back(a.kind);
  Check(kinds.size() >= 2 && kinds[0] == ApplyAction::Kind::kMove && std::find(kinds.begin(), kinds.end(), ApplyAction::Kind::kRemove) < std::find(kinds.begin(), kinds.end(), ApplyAction::Kind::kOrder),
        "the move comes before the removal, the orders last");
  snap.nodes.push_back(Group("p1_h", "folder", "p1_s1", "H"));
  Publish(&host, snap, &record, "H");
  Check(host.Command(PhoneCommand({TrashOp("p1_h")})), "the phone trashes H");
  snap.nodes.push_back(Pin("p1_new", "p1_h", "https://example.com/new", "New"));
  plan = Apply(&host, &snap, &record);
  Check(plan.actions.empty() && Skipped(plan, "p1_h", "KEPT"), "H holds a pin the browser just made: kept");
  Publish(&host, snap, &record, "H back with the new pin");
  CheckMirror(&host, snap, "kept with the new pin");
}

// What the browser cannot hold of a phone's change (a Space's theme, an icon it has no picture for, an address it writes another way, a name longer than it keeps) stays as the phone
// has it: nothing is sent back after the apply, nor when the browser later changes something else of the same group.
void WhatTheBrowserCannotHold() {
  g_scenario = "what the browser cannot hold";
  Host host;
  PublishSnapshot snap = Basic();
  Published record;
  Publish(&host, snap, &record, "first publish");
  const std::string long_title(300, 'T');
  Json space = CreateOp("SPACE-T", "space", "p1", PosIn(&host, "p1"), MetaOf("Trips", "airplane", "aurora"));
  Check(host.Command(PhoneCommand({space, CreateOp("PIN-T", "pin", "SPACE-T", "i", Content("https://example.com", long_title))})), "the phone's Space and pin");
  ApplyAndCheck(&host, &snap, &record, "made");
  Check(Find(&snap, "SPACE-T")->icon.empty() && Find(&snap, "PIN-T")->url == "https://example.com/" && Find(&snap, "PIN-T")->title.size() == 256, "the browser has its own form of them");
  auto hub_meta = [&](const std::string& id) { return ParseJson(host.Nodes().at(id).meta); };
  auto hub_content = [&](const std::string& id) { return ParseJson(host.Nodes().at(id).content); };
  Check(S(hub_meta("SPACE-T"), "icon") == "airplane" && S(hub_meta("SPACE-T"), "theme") == "aurora", "the Hub keeps the phone's icon and theme");
  Check(S(hub_content("PIN-T"), "url") == "https://example.com" && S(hub_content("PIN-T"), "title") == long_title, "and its address and title as the phone wrote them");
  // A theme changed on the phone, on a Space of the browser's: taken (nothing to do), and not sent back.
  Json op = Json::MakeObject(); op.Set("op", "node.setMeta"); op.Set("id", "p1_s2"); op.Set("meta", MetaOf("Work", "", "dusk"));
  Check(host.Command(PhoneCommand({op})), "a theme on Work");
  ApplyAndCheck(&host, &snap, &record, "theme");
  Check(S(hub_meta("p1_s2"), "theme") == "dusk", "the theme stays");
  // The browser renames both: only the name goes, over what the phone has.
  Find(&snap, "p1_s2")->name = "Office";
  Find(&snap, "SPACE-T")->name = "Travel";
  Find(&snap, "PIN-T")->title = "Short";
  Check(Publish(&host, snap, &record, "renamed on the desktop") == 3, "three changes sent");
  Check(S(hub_meta("p1_s2"), "name") == "Office" && S(hub_meta("p1_s2"), "theme") == "dusk", "Work: the new name, the phone's theme");
  Check(S(hub_meta("SPACE-T"), "name") == "Travel" && S(hub_meta("SPACE-T"), "icon") == "airplane" && S(hub_meta("SPACE-T"), "theme") == "aurora", "Trips: the new name, the phone's icon and theme");
  Check(S(hub_content("PIN-T"), "title") == "Short" && S(hub_content("PIN-T"), "url") == "https://example.com", "the pin: the new title, the phone's address");
  Check(Publish(&host, snap, &record, "again") == 0 && PlanApply(snap, record, host.Nodes()).actions.empty(), "then in step");
  // The browser sets an icon of its own: that replaces the phone's.
  Find(&snap, "SPACE-T")->icon = "\xe2\x9c\x88";
  Check(Publish(&host, snap, &record, "an icon") == 1 && S(hub_meta("SPACE-T"), "icon") == "\xe2\x9c\x88" && S(hub_meta("SPACE-T"), "theme") == "aurora", "the browser's icon, the phone's theme");
  // A change the person makes on the desktop right after an apply is theirs and is sent, over what the phone has (the browser's form was read at once).
  Json theme = Json::MakeObject(); theme.Set("op", "node.setMeta"); theme.Set("id", "p1_s1"); theme.Set("meta", MetaOf("Home", "", "sunrise"));
  Check(host.Command(PhoneCommand({theme})), "a theme on Home");
  Apply(&host, &snap, &record);
  Find(&snap, "p1_s1")->name = "Local";
  Check(Publish(&host, snap, &record, "renamed right after") == 1 && S(hub_meta("p1_s1"), "name") == "Local" && S(hub_meta("p1_s1"), "theme") == "sunrise", "the rename goes, with the phone's theme");
  Check(PlanApply(snap, record, host.Nodes()).actions.empty(), "and the phone's name is not brought back");
  // A pin with no title (unloaded, no name of its own) after the phone's address was kept: its title is the one the browser had, not its address.
  Check(host.Command(PhoneCommand({CreateOp("PIN-D", "pin", "p1_s1", PosIn(&host, "p1_s1"), Content("https://docs.example", "Docs"))})), "a pin at a bare address");
  ApplyAndCheck(&host, &snap, &record, "docs");
  Find(&snap, "PIN-D")->title = "";
  Check(Publish(&host, snap, &record, "no title now") == 0 && S(hub_content("PIN-D"), "title") == "Docs", "nothing sent: its title stays Docs");
  Check(PlanApply(snap, record, host.Nodes()).actions.empty(), "and nothing planned");
  Find(&snap, "PIN-D")->title = "Docs";
  // The pin is closed and pinned again (the same id comes back out of the Trash): the phone's address and title stay.
  PublishNode docs = *Find(&snap, "PIN-T");
  snap.nodes.erase(std::find_if(snap.nodes.begin(), snap.nodes.end(), [](const PublishNode& n) { return n.id == "PIN-T"; }));
  Publish(&host, snap, &record, "closed");
  snap.nodes.push_back(docs);
  Publish(&host, snap, &record, "pinned again");
  Check(host.Nodes().at("PIN-T").parent == "SPACE-T" && S(hub_content("PIN-T"), "url") == "https://example.com" && S(hub_content("PIN-T"), "title") == "Short",
        "back out of the Trash with the phone's address and the browser's own title");
  // The record keeps the browser's form across being written down.
  Check(Published::Parse(record.Serialize()).Serialize() == record.Serialize(), "the record survives being written down");
  CheckMirror(&host, snap, "end");
}

void Failures() {
  g_scenario = "an action that fails";
  Host host;
  PublishSnapshot snap = Basic();
  Published record;
  Publish(&host, snap, &record, "first publish");
  Check(host.Command(PhoneCommand({CreateOp("PIN-9", "pin", "p1_s1", PosIn(&host, "p1_s1", "", true), Content("https://example.com/9", "Nine")), MetaOp("p1_f1", "Renamed")})), "the phone's changes");
  // Nothing is made: the record stays, nothing is sent, and the next plan has it all again.
  ApplyPlan plan = Apply(&host, &snap, &record, [](const ApplyAction&) { return true; });
  Check(plan.actions.size() == 3, "a create, its order, a rename");
  Check(Publish(&host, snap, &record, "after a failure") == 0, "the publisher sends nothing over the phone's changes");
  plan = Apply(&host, &snap, &record, [](const ApplyAction& a) { return a.kind == ApplyAction::Kind::kCreate; });  // the create fails again, the rename is made
  Check(Find(&snap, "p1_f1")->name == "Renamed", "the rename is made");
  Check(Publish(&host, snap, &record, "after the rename") == 0, "nothing to send");
  plan = ApplyAndCheck(&host, &snap, &record, "made at last");
  Check(Find(&snap, "PIN-9") != nullptr, "the pin is made on the third try");
}

// A browser that reads snooze from its pins, as the real one does: every pin it has a tab of says whether it is awake (0) or until when it sleeps.
PublishSnapshot Awake() {
  PublishSnapshot s = Basic();
  for (PublishNode& n : s.nodes) if (n.type == "pin") n.snooze = 0;
  return s;
}
const ApplyAction* ActionOn(const ApplyPlan& plan, const std::string& id, ApplyAction::Kind kind) {
  for (const ApplyAction& a : plan.actions) if (a.id == id && a.kind == kind) return &a;
  return nullptr;
}
std::string HubTitle(Host* host, const std::string& id) { return S(ParseJson(host->Nodes().at(id).content), "title"); }
int64_t HubSnooze(Host* host, const std::string& id) { return SnoozeOf(ParseJson(host->Nodes().at(id).content)); }

// The owner's check (docs/plans/all-snoozed-list.md): a pin snoozed on the phone shows as snoozed on the computer after the sync lands, and stays snoozed when it is renamed there.
void Snoozes() {
  g_scenario = "snoozes";
  Host host;
  PublishSnapshot snap = Awake();
  Published record;
  Publish(&host, snap, &record, "first publish");
  Check(host.Command(PhoneCommand({SnoozeOp("p1_a", "https://example.com/a", "A", kWake)})), "the phone snoozes A");
  ApplyPlan plan = ApplyAndCheck(&host, &snap, &record, "snoozed on the phone");
  const ApplyAction* a = ActionOn(plan, "p1_a", ApplyAction::Kind::kSetContent);
  Check(plan.actions.size() == 1 && a && a->snooze_changed && a->snooze == kWake && !a->url_changed && !a->title_changed, "one change: the snooze, nothing else");
  Check(Find(&snap, "p1_a")->snooze == kWake, "A sleeps on the computer");
  Find(&snap, "p1_a")->title = "Renamed on the computer";
  Check(Publish(&host, snap, &record, "renamed on the computer") == 1, "one change sent");
  Check(HubTitle(&host, "p1_a") == "Renamed on the computer" && HubSnooze(&host, "p1_a") == kWake, "renamed and still snoozed");
  Check(PlanApply(snap, record, host.Nodes()).actions.empty(), "and nothing to bring back");
  // The phone wakes it; a snooze that is over (due) stays as it is.
  Check(host.Command(PhoneCommand({SnoozeOp("p1_a", "https://example.com/a", "Renamed on the computer", 0)})), "the phone wakes A");
  plan = ApplyAndCheck(&host, &snap, &record, "woken on the phone");
  a = ActionOn(plan, "p1_a", ApplyAction::Kind::kSetContent);
  Check(a && a->snooze_changed && a->snooze == 0 && Find(&snap, "p1_a")->snooze == 0, "A is awake on the computer");
  Check(host.Command(PhoneCommand({SnoozeOp("p1_b", "https://example.com/b", "B", kPast)})), "a snooze that is already over");
  ApplyAndCheck(&host, &snap, &record, "due");
  Check(Find(&snap, "p1_b")->snooze == kPast, "B is due on the computer");
  // The computer snoozes and wakes: the phone gets it.
  Find(&snap, "p1_c")->snooze = kLater;
  Check(Publish(&host, snap, &record, "snoozed on the computer") == 1 && HubSnooze(&host, "p1_c") == kLater, "the phone gets the computer's snooze");
  Find(&snap, "p1_c")->snooze = kWake;
  Check(Publish(&host, snap, &record, "another time") == 1 && HubSnooze(&host, "p1_c") == kWake, "another time");
  Find(&snap, "p1_c")->snooze = 0;
  Check(Publish(&host, snap, &record, "woken on the computer") == 1 && HubSnooze(&host, "p1_c") == 0, "the phone sees it wake");
  Check(PlanApply(snap, record, host.Nodes()).actions.empty(), "nothing to bring back");
  // A phone makes a pin that is already snoozed.
  Json made = CreateOp("PIN-S", "pin", "p1_s1", PosIn(&host, "p1_s1"), Content("https://example.com/s", "S"));
  Json content = Content("https://example.com/s", "S");
  content.Set("snooze", kWake);
  made.Set("content", content);
  Check(host.Command(PhoneCommand({made})), "a snoozed pin from the phone");
  plan = ApplyAndCheck(&host, &snap, &record, "made asleep");
  a = ActionOn(plan, "PIN-S", ApplyAction::Kind::kCreate);
  Check(a && a->snooze == kWake && Find(&snap, "PIN-S")->snooze == kWake, "the computer makes it asleep");
  // A move into a folder keeps it.
  Find(&snap, "PIN-S")->parent = "p1_f1";
  Publish(&host, snap, &record, "into a folder");
  Check(host.Nodes().at("PIN-S").parent == "p1_f1" && HubSnooze(&host, "PIN-S") == kWake, "a folder keeps it");
}

// Both sides touch the same pin before either has heard of the other: the snooze and the page are changed apart, and both changes hold. Whichever of the publisher and the apply side
// runs first, both end in step.
void SnoozesThatCross() {
  struct Case {
    const char* name;
    std::string phone_title;
    int64_t phone_snooze;
    std::string computer_title;           // "": the computer does not rename
    std::optional<int64_t> computer_snooze;  // set: the computer snoozes or wakes
    std::string title;
    int64_t snooze;
  };
  const std::vector<Case> cases = {
      {"phone snoozes, computer renames", "A", kWake, "Desk", std::nullopt, "Desk", kWake},
      {"phone renames, computer snoozes", "Phone", 0, "", kWake, "Phone", kWake},
      {"phone renames and snoozes, computer renames", "Phone", kWake, "Desk", std::nullopt, "Desk", kWake},
      {"both snooze", "A", kWake, "", kLater, "A", kLater},
      {"phone snoozes, computer renames and snoozes", "A", kWake, "Desk", kLater, "Desk", kLater},
  };
  for (const Case& c : cases) {
    for (const bool apply_first : {true, false}) {
      g_scenario = std::string("crossing: ") + c.name + (apply_first ? ", apply first" : ", publish first");
      Host host;
      PublishSnapshot snap = Awake();
      Published record;
      Publish(&host, snap, &record, "first publish");
      Check(host.Command(PhoneCommand({SnoozeOp("p1_a", "https://example.com/a", c.phone_title, c.phone_snooze)})), "the phone's change");
      if (!c.computer_title.empty()) Find(&snap, "p1_a")->title = c.computer_title;
      if (c.computer_snooze) Find(&snap, "p1_a")->snooze = c.computer_snooze;
      if (apply_first) Apply(&host, &snap, &record);
      Publish(&host, snap, &record, "publish");
      ApplyAndCheck(&host, &snap, &record, "settled");
      Check(HubTitle(&host, "p1_a") == c.title && Find(&snap, "p1_a")->title == c.title, "the title on both: " + HubTitle(&host, "p1_a") + " / " + Find(&snap, "p1_a")->title);
      Check(HubSnooze(&host, "p1_a") == c.snooze && Find(&snap, "p1_a")->snooze == c.snooze, "the snooze on both: " + std::to_string(HubSnooze(&host, "p1_a")) + " / " + std::to_string(*Find(&snap, "p1_a")->snooze));
    }
  }
  // A wake that crosses a rename, both ways round: the pin is snoozed on both first.
  for (const bool phone_wakes : {true, false}) {
    for (const bool apply_first : {true, false}) {
      g_scenario = std::string("crossing a wake: ") + (phone_wakes ? "phone wakes" : "computer wakes") + (apply_first ? ", apply first" : ", publish first");
      Host host;
      PublishSnapshot snap = Awake();
      Find(&snap, "p1_a")->snooze = kWake;
      Published record;
      Publish(&host, snap, &record, "first publish");
      Check(HubSnooze(&host, "p1_a") == kWake, "asleep on both");
      if (phone_wakes) {
        Check(host.Command(PhoneCommand({SnoozeOp("p1_a", "https://example.com/a", "A", 0)})), "the phone wakes it");
        Find(&snap, "p1_a")->title = "Desk";
      } else {
        Check(host.Command(PhoneCommand({SnoozeOp("p1_a", "https://example.com/a", "Phone", kWake)})), "the phone renames it, carrying the snooze");
        Find(&snap, "p1_a")->snooze = 0;
      }
      if (apply_first) Apply(&host, &snap, &record);
      Publish(&host, snap, &record, "publish");
      ApplyAndCheck(&host, &snap, &record, "settled");
      Check(HubSnooze(&host, "p1_a") == 0 && Find(&snap, "p1_a")->snooze == 0, "awake on both");
      Check(HubTitle(&host, "p1_a") == (phone_wakes ? "Desk" : "Phone") && Find(&snap, "p1_a")->title == HubTitle(&host, "p1_a"), "and renamed on both: " + HubTitle(&host, "p1_a"));
    }
  }
}

// A Favorite never snoozes: a pin that becomes one (or stops being one) is sent without a snooze it did not set.
void SnoozesAndFavorites() {
  g_scenario = "snoozes and favorites";
  Host host;
  PublishSnapshot snap = Awake();
  Find(&snap, "p1_a")->snooze = kWake;
  Published record;
  Publish(&host, snap, &record, "first publish");
  Find(&snap, "p1_a")->parent = "fav:p1";
  Find(&snap, "p1_a")->snooze = 0;  // the browser wakes what it makes a Favorite
  Publish(&host, snap, &record, "a snoozed pin made a Favorite");
  Check(host.Nodes().at("p1_a").parent == "fav:p1" && HubSnooze(&host, "p1_a") == 0, "its snooze goes");
  // Even one a phone set that the computer had not heard of yet.
  Check(host.Command(PhoneCommand({SnoozeOp("p1_b", "https://example.com/b", "B", kWake)})), "the phone snoozes B");
  Find(&snap, "p1_b")->parent = "fav:p1";
  Publish(&host, snap, &record, "B made a Favorite meanwhile");
  Check(host.Nodes().at("p1_b").parent == "fav:p1" && HubSnooze(&host, "p1_b") == 0, "it goes too: " + host.Nodes().at("p1_b").content);
  ApplyAndCheck(&host, &snap, &record, "in step");
  // A phone snoozes a Favorite (it should not): the computer takes nothing of it, and does not echo.
  Check(host.Command(PhoneCommand({SnoozeOp("p1_fav", "https://example.com/f", "F", kWake)})), "a snooze on a Favorite");
  ApplyPlan plan = ApplyAndCheck(&host, &snap, &record, "ignored");
  Check(std::none_of(plan.actions.begin(), plan.actions.end(), [](const ApplyAction& a) { return a.snooze_changed || a.snooze; }), "nothing about a snooze is asked of the browser");
  // The computer makes it a pin of a Space again: the stale snooze does not put it to sleep on the phone.
  Find(&snap, "p1_fav")->parent = "p1_s1";
  Publish(&host, snap, &record, "back to a Space");
  Check(HubSnooze(&host, "p1_fav") == 0, "awake: " + host.Nodes().at("p1_fav").content);
  CheckMirror(&host, snap, "back to a Space");
  // A phone makes a snoozed pin a Favorite and leaves the snooze in it: the computer's pin is a Favorite, awake, and nothing is sent back.
  Check(host.Command(PhoneCommand({SnoozeOp("p1_c", "https://example.com/c", "C", kWake)})), "the phone snoozes C");
  ApplyAndCheck(&host, &snap, &record, "C asleep");
  Check(host.Command(PhoneCommand({MoveOp("p1_c", "fav:p1", PosIn(&host, "fav:p1"))})), "and moves it to Favorites without taking the snooze off");
  ApplyAndCheck(&host, &snap, &record, "C a Favorite");
  Check(Find(&snap, "p1_c")->parent == "fav:p1" && Find(&snap, "p1_c")->snooze == 0, "awake on the computer");
  // Back into a Space on the phone, still carrying it: the computer's pin sleeps, as the phone shows it.
  Check(host.Command(PhoneCommand({MoveOp("p1_c", "p1_s1", PosIn(&host, "p1_s1"))})), "back into a Space, the snooze still in it");
  plan = ApplyAndCheck(&host, &snap, &record, "C back in a Space");
  Check(Find(&snap, "p1_c")->snooze == kWake && ActionOn(plan, "p1_c", ApplyAction::Kind::kSetContent), "asleep on the computer");
  // The computer renames a pin at the moment it brings it out of Favorites for the phone: the name is still sent, with the snooze the phone left in it.
  for (const bool apply_first : {true, false}) {
    Check(host.Command(PhoneCommand({MoveOp("p1_c", "fav:p1", PosIn(&host, "fav:p1")), SnoozeOp("p1_c", "https://example.com/c", Find(&snap, "p1_c")->title, kLater)})), "to Favorites with a snooze");
    ApplyAndCheck(&host, &snap, &record, "a Favorite again");
    Check(host.Command(PhoneCommand({MoveOp("p1_c", "p1_s1", PosIn(&host, "p1_s1"))})), "and out again");
    const std::string name = apply_first ? "Desk one" : "Desk two";
    Find(&snap, "p1_c")->title = name;
    if (apply_first) Apply(&host, &snap, &record);
    Publish(&host, snap, &record, "renamed meanwhile");
    ApplyAndCheck(&host, &snap, &record, "settled");
    Check(HubTitle(&host, "p1_c") == name && HubSnooze(&host, "p1_c") == kLater && Find(&snap, "p1_c")->snooze == kLater && Find(&snap, "p1_c")->parent == "p1_s1",
          "renamed, in the Space and asleep on both: " + host.Nodes().at("p1_c").content);
    Find(&snap, "p1_c")->snooze = 0;
    Publish(&host, snap, &record, "woken");
  }
  // A phone throws a Favorite away while the computer makes it a pin of a Space: it comes back awake, whatever the Favorite had in it.
  Check(host.Command(PhoneCommand({SnoozeOp("p1_fav", "https://example.com/f", "F", 0), MoveOp("p1_fav", "fav:p1", PosIn(&host, "fav:p1"))})), "F a Favorite");
  ApplyAndCheck(&host, &snap, &record, "F a Favorite again");
  Check(host.Command(PhoneCommand({SnoozeOp("p1_fav", "https://example.com/f", "F", kWake)})), "a snooze on it");
  ApplyAndCheck(&host, &snap, &record, "ignored again");
  Check(host.Command(PhoneCommand({TrashOp("p1_fav")})), "thrown away");
  Find(&snap, "p1_fav")->parent = "p1_s1";
  ApplyAndCheck(&host, &snap, &record, "kept in a Space", /*echo=*/true);
  Check(host.Nodes().at("p1_fav").parent == "p1_s1" && HubSnooze(&host, "p1_fav") == 0 && Find(&snap, "p1_fav")->snooze == 0, "awake on both: " + host.Nodes().at("p1_fav").content);
}

// A browser that cannot say whether a pin sleeps (it has no tab of it), or cannot hold a snooze it was given (a page of a split view), never wakes it on the phone.
void SnoozesTheBrowserCannotHold() {
  g_scenario = "snoozes the browser cannot hold";
  Host host;
  PublishSnapshot snap = Basic();  // no pin says anything about snooze
  Published record;
  Publish(&host, snap, &record, "first publish");
  Check(host.Command(PhoneCommand({SnoozeOp("p1_a", "https://example.com/a", "A", kWake)})), "the phone snoozes A");
  Find(&snap, "p1_a")->title = "Renamed";
  Publish(&host, snap, &record, "renamed by a browser that cannot say");
  Check(HubTitle(&host, "p1_a") == "Renamed" && HubSnooze(&host, "p1_a") == kWake, "still snoozed");
  // The browser says it made the change but kept the pin awake: nothing is sent back, then or after a rename.
  Find(&snap, "p1_a")->snooze = 0;
  const ApplyPlan plan = PlanApply(snap, record, host.Nodes());
  Check(plan.actions.size() == 1 && plan.actions[0].snooze_changed, "the snooze is brought in");
  record = RecordAfterApply(plan, record, {true});
  record = AdoptBrowserForms(snap, record);
  Check(Publish(&host, snap, &record, "kept awake") == 0 && HubSnooze(&host, "p1_a") == kWake, "nothing sent back");
  Find(&snap, "p1_a")->title = "Again";
  Check(Publish(&host, snap, &record, "renamed") == 1 && HubTitle(&host, "p1_a") == "Again" && HubSnooze(&host, "p1_a") == kWake, "the rename goes with the phone's snooze");
  // A snooze the browser then sets itself is its own change.
  Find(&snap, "p1_a")->snooze = kLater;
  Check(Publish(&host, snap, &record, "snoozed here") == 1 && HubSnooze(&host, "p1_a") == kLater, "sent");
  // And a pin it can no longer say anything about keeps what it last told.
  Find(&snap, "p1_a")->snooze = std::nullopt;
  Check(Publish(&host, snap, &record, "no tab of it") == 0 && HubSnooze(&host, "p1_a") == kLater, "kept");
  // A time that is not one is nothing said.
  Find(&snap, "p1_a")->snooze = kSnoozeLimitMs;
  Check(Publish(&host, snap, &record, "past 2100") == 0, "ignored");
  Find(&snap, "p1_a")->snooze = -5;
  Check(Publish(&host, snap, &record, "negative") == 0 && HubSnooze(&host, "p1_a") == kLater, "ignored too");
}

// A record written before the computer brought snoozes in has the phone's snooze as told, though no pin of the browser's sleeps: it is brought in now, and not sent back.
void ASnoozeFromBefore() {
  g_scenario = "a record from before";
  Host host;
  PublishSnapshot snap = Basic();
  Published record;
  Publish(&host, snap, &record, "first publish");
  Check(host.Command(PhoneCommand({SnoozeOp("p1_a", "https://example.com/a", "A", kWake)})), "the phone snoozes A");
  Apply(&host, &snap, &record);  // a browser that knows nothing of snooze takes it: its pin stays as it is
  // What an earlier build wrote: no "sz".
  const std::string text = record.Serialize();
  std::string old = text;
  const size_t at = old.find(",\"sz\":1");
  Check(at != std::string::npos, "a record says it carries snooze");
  if (at == std::string::npos) return;
  old.erase(at, 7);
  Check(Published::Readable(old), "an earlier record is readable");
  PublishSnapshot now = Awake();  // the browser that reads snooze now, with the pin awake
  const HubCall call = [&host](const std::string& action, const std::string& args) { return host.hub->CallText(action, args); };
  const PublishResult published = PublishNow(now, old, "br0wser1", call);
  Check(published.error.empty() && published.ops == 0 && published.record == old, "nothing is sent over it");
  Published from_old = Published::Parse(old);
  const ApplyPlan plan = ApplyAndCheck(&host, &now, &from_old, "brought in");
  const ApplyAction* a = ActionOn(plan, "p1_a", ApplyAction::Kind::kSetContent);
  Check(a && a->snooze_changed && a->snooze == kWake && Find(&now, "p1_a")->snooze == kWake && HubSnooze(&host, "p1_a") == kWake, "the computer's pin sleeps now");
  Check(from_old.Serialize().find("\"sz\":1") != std::string::npos, "and the record says so from now on");
}

// Random rounds: a phone changes the Hub, the browser sometimes changes its own, some actions fail; after the apply and the publish the Hub is the browser, and a round where only the
// phone changed things and nothing failed sends nothing.
uint64_t g_rng = 0x2545f4914f6cdd1dull;
uint64_t Rand() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }
size_t Pick(size_t n) { return static_cast<size_t>(Rand() % n); }

// With `snoozes`, the browser reads snooze from its pins, and both sides also snooze and wake them.
// The Space the model browser puts its own new pages in: Home while it has it, else any Space of the Profile ("" when it has none).
std::string HomeOf(const PublishSnapshot& snap) {
  if (Find(const_cast<PublishSnapshot*>(&snap), "p1_s1")) return "p1_s1";
  for (const PublishNode& n : snap.nodes) if (n.type == "space" && n.parent == "p1") return n.id;
  return std::string();
}

void Random(uint64_t seed, bool snoozes = false, bool spaces_go = false, bool profile_names = false, bool held_tabs = false) {
  g_options.spaces_follow_trash = spaces_go;
  g_options.profile_names = profile_names;
  g_scenario = std::string(snoozes ? "random with snoozes " : "random ") + (spaces_go ? "and Spaces that go " : "") + (profile_names ? "and Profile names " : "") + std::to_string(seed);
  g_rng = seed;
  Host host;
  PublishSnapshot snap = snoozes ? Awake() : Basic();
  Published record;
  Publish(&host, snap, &record, "first publish");
  if (held_tabs) {
    // This device's own open tabs are in the Hub's tree all along (they come back to it): the run must not mind, and none of them is ever acted on.
    g_options.device = S(host.hub->Call("status", Json::MakeObject()), "device");
    std::vector<Json> ops;
    for (int i = 0; i < 4; ++i) {
      Json op = CreateOp("held" + std::to_string(i), "tab", i % 2 ? "today:p1_s2" : "today:p1_s1", PosBetween(nullptr, nullptr, "desk0001"), Content("https://example.com/held" + std::to_string(i), "Held"));
      op.Set("hold", true);
      ops.push_back(std::move(op));
    }
    Check(host.Command(PhoneCommand(ops)), "this device's open tabs are in the Hub");
  }
  int next = 0;
  size_t quiet_rounds = 0, applied = 0, kept = 0, slept = 0, woken = 0, spaces_removed = 0;
  for (int round = 0; round < 500; ++round) {
    const std::string what = "round " + std::to_string(round);
    const std::map<std::string, HubNode> hub = host.Nodes();
    // The live tree as the Hub has it (from the root), to pick from.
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
    auto of_type = [&](std::initializer_list<const char*> types) {
      std::vector<std::string> out;
      for (const std::string& id : live) for (const char* t : types) if (hub.at(id).type == t) out.push_back(id);
      return out;
    };
    auto space_of = [&](std::string id) {
      for (int step = 0; step < 100; ++step) {
        const auto n = hub.find(id);
        if (n == hub.end()) return std::string();
        if (n->second.type == "space") return id;
        id = n->second.parent;
      }
      return std::string();
    };
    bool echo = false;
    std::vector<Json> ops;
    const size_t phone_ops = 1 + Pick(3);
    for (size_t k = 0; k < phone_ops; ++k) {
      const size_t kind = Pick(12);
      const std::string n = std::to_string(++next);
      const std::vector<std::string> holders = of_type({"space", "folder"});
      const std::vector<std::string> pins = of_type({"pin"});
      const std::vector<std::string> folders = of_type({"folder"});
      if (kind == 0) {
        ops.push_back(CreateOp("SP-" + n, "space", "p1", PosIn(&host, "p1"), Pick(2) ? Meta("Space " + n) : MetaOf("Space " + n, "star.fill", "aurora")));
      } else if (kind == 1 && !holders.empty()) {
        const std::string parent = holders[Pick(holders.size())];
        ops.push_back(CreateOp("FO-" + n, "folder", parent, PosIn(&host, parent), Meta("Folder " + n)));
      } else if (kind <= 3 && !holders.empty()) {
        const std::string parent = Pick(5) == 0 ? std::string("fav:p1") : holders[Pick(holders.size())];
        ops.push_back(CreateOp("PI-" + n, "pin", parent, PosIn(&host, parent, "", Pick(2) == 0),
                               Pick(4) ? Content("https://example.com/" + n, "Page " + n) : Content("https://p" + n + ".example", std::string(300, 'L'))));
      } else if (kind <= 5 && !pins.empty()) {  // a pin to another list, or another place in its own
        const std::string pin = pins[Pick(pins.size())];
        const std::string parent = Pick(3) == 0 ? hub.at(pin).parent : Pick(6) == 0 ? std::string("fav:p1") : holders.empty() ? hub.at(pin).parent : holders[Pick(holders.size())];
        ops.push_back(MoveOp(pin, parent, PosIn(&host, parent, "", Pick(2) == 0)));
      } else if (kind == 6 && !folders.empty()) {  // a folder within its Space
        const std::string folder = folders[Pick(folders.size())];
        std::vector<std::string> places;
        for (const std::string& h : holders) if (space_of(h) == space_of(folder)) places.push_back(h);
        const std::string parent = places[Pick(places.size())];
        ops.push_back(MoveOp(folder, parent, PosIn(&host, parent)));  // the reducer refuses a cycle on its own
      } else if (kind == 7 && !live.empty()) {
        const std::string id = live[Pick(live.size())];
        if (hub.at(id).type == "pin") ops.push_back(ContentOp(id, Pick(2) ? "https://example.net/" + n : S(ParseJson(hub.at(id).content), "url"), "Title " + n));
        else if (hub.at(id).type == "space" && Pick(2)) { Json op = Json::MakeObject(); op.Set("op", "node.setMeta"); op.Set("id", id); op.Set("meta", MetaOf("Name " + n, "", "theme" + n)); ops.push_back(op); }
        else if (hub.at(id).type != "profile" || profile_names) ops.push_back(MetaOp(id, "Name " + n));
      } else if (kind <= 9 && !pins.empty()) {
        ops.push_back(TrashOp(pins[Pick(pins.size())]));
      } else if (kind == 10 && Pick(3) == 0) {  // a Space: the browser keeps it, and the Hub gets it back
        const std::vector<std::string> spaces = of_type({"space"});
        ops.push_back(TrashOp(spaces[Pick(spaces.size())]));
      } else if (kind == 10 && !folders.empty()) {
        ops.push_back(TrashOp(folders[Pick(folders.size())]));
      } else if (kind == 11) {
        std::vector<std::string> trashed;
        for (const auto& [id, node] : hub) if (node.parent == "trash") trashed.push_back(id);
        if (!trashed.empty() && Pick(2)) ops.push_back(PurgeOp(trashed[Pick(trashed.size())]));
        else if (!trashed.empty() && !holders.empty()) {  // something comes back out of the Trash
          const std::string id = trashed[Pick(trashed.size())];
          if (hub.at(id).type == "pin" || hub.at(id).type == "folder") ops.push_back(MoveOp(id, holders[Pick(holders.size())], PosIn(&host, holders[Pick(holders.size())])));
        }
      }
    }
    if (snoozes) {  // the phone snoozes or wakes a pin or two, now and then a Favorite (which it should not)
      for (size_t k = Pick(3); k > 0; --k) {
        const std::vector<std::string> pins = of_type({"pin"});
        if (pins.empty()) break;
        const std::string id = pins[Pick(pins.size())];
        const Json content = ParseJson(hub.at(id).content);
        ops.push_back(SnoozeOp(id, S(content, "url"), S(content, "title"), Pick(3) ? kWake + static_cast<int64_t>(Pick(1000)) : 0));
      }
    }
    if (!ops.empty()) Check(host.Command(PhoneCommand(ops)), what + ": the phone's command");
    // Sometimes the browser changed something of its own meanwhile.
    const bool browser_changed = Pick(4) == 0;
    if (browser_changed) {
      std::vector<size_t> movable;
      for (size_t i = 0; i < snap.nodes.size(); ++i) if (snap.nodes[i].type == "pin") movable.push_back(i);
      const size_t kind = Pick(snoozes ? 6 : 4);
      if (profile_names && Pick(3) == 0) {  // the browser renames the Profile meanwhile: that stands over the phone's rename
        PublishNode* profile = Find(&snap, "p1");
        if (profile) profile->name = "Desk Profile " + std::to_string(++next);
      } else if (kind >= 4 && !movable.empty()) {
        PublishNode& pin = snap.nodes[movable[Pick(movable.size())]];
        if (pin.parent.rfind("fav:", 0) != 0) pin.snooze = Pick(3) ? kLater + static_cast<int64_t>(Pick(1000)) : 0;
      } else if (kind == 0 || movable.empty()) {
        const std::string n = std::to_string(++next);
        const std::string home = HomeOf(snap);
        if (!home.empty()) snap.nodes.push_back(Pin("p1_br" + n, home, "https://example.com/br" + n, "Mine"));
        if (snoozes && !home.empty()) snap.nodes.back().snooze = 0;
      } else if (kind == 1) {
        snap.nodes.erase(snap.nodes.begin() + static_cast<long>(movable[Pick(movable.size())]));
      } else if (kind == 2) {
        snap.nodes[movable[Pick(movable.size())]].title = "Desk " + std::to_string(++next);
      } else {
        PublishNode moved = snap.nodes[movable[Pick(movable.size())]];
        snap.nodes.erase(std::find_if(snap.nodes.begin(), snap.nodes.end(), [&](const PublishNode& x) { return x.id == moved.id; }));
        moved.parent = Pick(3) == 0 || HomeOf(snap).empty() ? "fav:p1" : HomeOf(snap);
        if (moved.snooze && moved.parent == "fav:p1") moved.snooze = 0;  // making a Favorite wakes it
        snap.nodes.insert(snap.nodes.begin() + static_cast<long>(Pick(snap.nodes.size() + 1)), moved);
      }
    }
    const bool failing = Pick(6) == 0;
    const ApplyPlan plan = Apply(&host, &snap, &record, failing ? std::function<bool(const ApplyAction&)>([](const ApplyAction&) { return Pick(3) == 0; }) : nullptr);
    applied += plan.actions.size();
    for (const ApplyAction& a : plan.actions) Check(a.kind != ApplyAction::Kind::kUnpin && a.id.rfind("held", 0) != 0, what + ": no open tab of this device is acted on");
    for (const ApplyAction& a : plan.actions) spaces_removed += a.kind == ApplyAction::Kind::kRemove && a.type == "space";
    for (const ApplySkip& s : plan.skipped) {
      if (s.reason == "KEPT" || s.reason == "KEPT_PURGED") { echo = true; ++kept; }
      if (s.reason == "BROWSER_CHANGED" || s.reason == "CYCLE") echo = true;
    }
    for (const ApplySkip& s : plan.skipped) Check(s.reason != "NOT_REPRESENTED" && s.reason != "OTHER_PROFILE", what + ": a phone that stays in what the browser holds is never refused (" + s.id + " " + s.reason + ")");
    size_t sent = Publish(&host, snap, &record, what);
    if (failing || (snoozes && browser_changed)) {  // what failed is tried again on the next pass, and is then in the browser; so is the half of a pin the other side changed
      Apply(&host, &snap, &record);
      sent += Publish(&host, snap, &record, what + " (again)");
    }
    if (!browser_changed && !failing && !echo) {
      ++quiet_rounds;
      Check(sent == 0, what + ": only the phone changed things, so nothing is sent back (" + std::to_string(sent) + " ops)");
    }
    CheckMirror(&host, snap, what);
    for (const ApplyAction& a : plan.actions) {
      if (a.snooze_changed) ++(a.snooze ? slept : woken);
    }
    if (g_failures) {  // what the failing round did, to find it again
      std::fprintf(stderr, "round: phone %s, browser changed %d, failing %d, sent %zu\n", CanonicalJson(PhoneCommand(ops)).c_str(), browser_changed, failing, sent);
      for (const ApplyAction& a : plan.actions) std::fprintf(stderr, "  action %d %s %s under %s\n", static_cast<int>(a.kind), a.id.c_str(), a.type.c_str(), a.parent.c_str());
      for (const ApplySkip& s : plan.skipped) std::fprintf(stderr, "  skipped %s %s\n", s.id.c_str(), s.reason.c_str());
      for (const auto& [id, n] : host.Nodes()) std::fprintf(stderr, "  hub %s %s under %s at %s\n", id.c_str(), n.type.c_str(), n.parent.c_str(), n.pos.c_str());
      for (const PublishNode& n : snap.nodes) std::fprintf(stderr, "  browser %s under %s\n", n.id.c_str(), n.parent.c_str());
      return;
    }
    if (round % 50 == 0) record = Published::Parse(record.Serialize());
  }
  if (spaces_go) {
    // A Space goes only where the browser changed nothing in it, so in a run of this length some went and some stayed.
    size_t spaces_left = 0;
    for (const PublishNode& n : snap.nodes) spaces_left += n.type == "space";
    Check(spaces_left >= 1, "a Profile keeps at least one Space");
    Check(spaces_removed > 3, "the run removed " + std::to_string(spaces_removed) + " Spaces another device deleted");
  }
  Check(quiet_rounds > 200 && applied > 500 && (spaces_go || kept > 0), "the run had " + std::to_string(quiet_rounds) + " quiet rounds, " + std::to_string(applied) + " actions, " + std::to_string(kept) + " kept nodes");
  g_options.device.clear();
  if (snoozes) Check(slept > 50 && woken > 20, "the run brought in " + std::to_string(slept) + " snoozes and " + std::to_string(woken) + " wakes");
}

// A Profile's name under the rule every synced name has (ApplyOptions::profile_names; docs/design/mac-to-mac-sync.md section 5): the Hub's is taken when the browser has not changed its own,
// the browser's stands and is sent when both did, and the emoji the browser keeps its own.
void ProfileNames() {
  g_scenario = "Profile names";
  g_options = ApplyOptions();
  g_options.profile_names = true;
  Host host;
  PublishSnapshot snap = Basic();
  Published record;
  Publish(&host, snap, &record, "first publish");
  // A phone renames the Profile: taken, and not sent back.
  Check(host.Command(PhoneCommand({MetaOp("p1", "Renamed on a phone")})), "the phone renames the Profile");
  ApplyPlan plan = ApplyAndCheck(&host, &snap, &record, "phone's rename");
  Check(plan.actions.size() == 1 && plan.actions[0].kind == ApplyAction::Kind::kSetMeta && plan.actions[0].type == "profile" && plan.actions[0].id == "p1" && plan.actions[0].profile == "p1" &&
            plan.actions[0].name == "Renamed on a phone" && Find(&snap, "p1")->name == "Renamed on a phone",
        "a rename the browser has not changed is taken: one kSetMeta of type profile");
  // The browser renames it: sent, and nothing to take.
  Find(&snap, "p1")->name = "Renamed here";
  plan = Apply(&host, &snap, &record);
  Check(plan.actions.empty() && plan.skipped.empty(), "a rename of the browser's own is nothing to apply");
  Check(Publish(&host, snap, &record, "own rename") == 1 && S(ParseJson(host.Nodes().at("p1").meta), "name") == "Renamed here", "and is sent");
  CheckMirror(&host, snap, "own rename");
  // Both rename it before either hears of the other's: the browser's stands, the publisher sends it over the phone's, and the phone's later rename is then taken.
  Check(host.Command(PhoneCommand({MetaOp("p1", "Phone, at the same time")})), "the phone renames it again");
  Find(&snap, "p1")->name = "Desk, at the same time";
  plan = Apply(&host, &snap, &record);
  Check(plan.actions.empty() && Skipped(plan, "p1", "BROWSER_CHANGED"), "both renamed: the browser's stands");
  Publish(&host, snap, &record, "the browser's win");
  CheckMirror(&host, snap, "both renamed");
  Check(host.Command(PhoneCommand({MetaOp("p1", "The phone's last word")})), "the Hub orders the phone's rename last");
  plan = ApplyAndCheck(&host, &snap, &record, "the later one wins");
  Check(plan.actions.size() == 1 && Find(&snap, "p1")->name == "The phone's last word", "the later one in the Hub's order is taken");
  // A name that is not one is skipped, as for any other node.
  Check(host.Command(PhoneCommand({MetaOp("p1", "  ")})), "a blank name");
  Check(Skipped(PlanApply(snap, record, host.Nodes(), g_options), "p1", "NO_NAME"), "a blank Profile name is skipped");
  Check(host.Command(PhoneCommand({MetaOp("p1", "The phone's last word")})), "back");
  // Only the emoji changed on the Hub: the browser keeps its own, the record follows the Hub, and a rename after that is sent over the Hub's emoji and not undoing it.
  Json emoji = Json::MakeObject();
  emoji.Set("op", "node.setMeta");
  emoji.Set("id", "p1");
  emoji.Set("meta", MetaOf("The phone's last word", "star", ""));
  Check(host.Command(PhoneCommand({emoji})), "the Hub's emoji");
  plan = ApplyAndCheck(&host, &snap, &record, "an emoji");
  Check(plan.actions.empty() && !plan.record.empty() && !Skipped(plan, "p1", "NOT_REPRESENTED"), "an emoji of the Hub's is a change of the record alone");
  Find(&snap, "p1")->name = "Named after the emoji";
  Publish(&host, snap, &record, "rename after the emoji");
  Check(S(ParseJson(host.Nodes().at("p1").meta), "name") == "Named after the emoji" && S(ParseJson(host.Nodes().at("p1").meta), "icon") == "star", "the rename went over the Hub's emoji, which stayed");
  // A Profile the snapshot does not cover is not renamed.
  Check(host.Command(PhoneCommand({MetaOp("p1", "While closed")})), "renamed while the Profile has no window");
  PublishSnapshot closed = snap;
  closed.covered = {"nobody"};
  Check(PlanApply(closed, record, host.Nodes(), g_options).actions.empty(), "nothing is planned for a Profile with no window");
  g_options = ApplyOptions();
}

}  // namespace


// The Hub Mac's Profile made with "Add Profile" has no Space yet, so what the Hub holds for it is the Space the Hub Mac made up ("home-<profile>") with the pin under it. A joined Mac whose
// starter Space is bound to the Hub Profile's first Space has a REAL Space with that very id (real two-Mac run, 2026-12-06: the pin never arrived, and nothing said so). Only the host's own
// list of what it made up (PublishSnapshot::made_up_spaces) tells the two apart.
void ARealSpaceHasTheMadeUpHomesId() {
  g_scenario = "a real Space with the made-up Home's id";
  Host host;
  PublishSnapshot hub_mac;  // the Hub Mac: no Space in the Profile, so the collector makes the Home up
  hub_mac.nodes = {Group("pn", "profile", "root", "Added Fresh"), Group("home-pn", "space", "pn", "Home"), Pin("pn_x", "home-pn", "https://example.org/fresh", "Fresh")};
  hub_mac.made_up_spaces = {"home-pn"};
  hub_mac.covered = {"pn"};
  Published hub_record;
  Check(Publish(&host, hub_mac, &hub_record, "the Hub Mac's first send") > 0, "the Hub has the Profile, its Home and the pin");

  // The joined Mac: its starter Space is the Hub's first (the same node: its id is "home-pn"), and the link seeded the record with what it has.
  PublishSnapshot snap;
  snap.nodes = {Group("pn", "profile", "root", "Added Fresh"), Group("home-pn", "space", "pn", "Home")};
  snap.covered = {"pn"};
  const LinkResult linked = LinkBaseline("", "pn", snap, host.Nodes());
  Check(linked.error.empty(), "the link is made");
  Published record = Published::Parse(linked.record);

  // Before the host said which Spaces it made up, this one was taken for a made-up Home: the Hub's page was skipped with NO_PARENT, for ever.
  {
    PublishSnapshot taken_for_made_up = snap;
    taken_for_made_up.made_up_spaces = {"home-pn"};
    const ApplyPlan stuck = PlanApply(taken_for_made_up, record, host.Nodes(), g_options);
    Check(Count(stuck, ApplyAction::Kind::kCreate) == 0 && Skipped(stuck, "pn_x", "NO_PARENT"), "a made-up Home holds nothing: the page is skipped (the contrast)");
  }
  const ApplyPlan plan = ApplyAndCheck(&host, &snap, &record, "the page comes into the real Space");
  Check(Count(plan, ApplyAction::Kind::kCreate) == 1 && plan.skipped.empty(), "the Hub's page is made, and nothing is skipped");
  const PublishNode* page = Find(&snap, "pn_x");
  Check(page && page->parent == "home-pn", "it is in the Space that has the made-up Home's id");

  // A Favorite and a second Space of the Hub come in too (before: "a Profile with no Space of its own yet").
  Check(host.Command(PhoneCommand({CreateOp("pn_fav", "pin", "fav:pn", PosIn(&host, "fav:pn"), Content("https://example.org/fav", "Fav")),
                                   CreateOp("pn_s2", "space", "pn", PosIn(&host, "pn"), Meta("Reading"))})), "the Hub gets a Favorite and a Space");
  const ApplyPlan more = ApplyAndCheck(&host, &snap, &record, "a Favorite and a Space");
  Check(Count(more, ApplyAction::Kind::kCreate) == 2 && Find(&snap, "pn_fav") && Find(&snap, "pn_s2"), "both are made in the browser");

  // And a page made in the browser goes up under it: the Hub Mac's own Home id is the page's parent on the Hub.
  snap.nodes.push_back(Pin("pn_mine", "home-pn", "https://example.org/mine", "Mine"));
  Check(Publish(&host, snap, &record, "the joined Mac's page") > 0, "the page is sent");
  Check(host.Nodes().at("pn_mine").parent == "home-pn", "it is under the Hub's first Space");
  CheckMirror(&host, snap, "the Hub and the joined Mac agree");

  // The Hub Mac that still has no Space of its own: the Hub's pages are still NOT placed in its made-up Home (nothing of the browser stands behind it).
  PublishSnapshot still = hub_mac;
  Published still_record = hub_record;
  const ApplyPlan none = PlanApply(still, still_record, host.Nodes(), g_options);
  Check(Count(none, ApplyAction::Kind::kCreate) == 0 && Skipped(none, "pn_mine", "NO_PARENT"), "a Profile with no Space of its own still takes nothing under its made-up Home");
  Check(none.skipped.size() >= 1, "and says so: the skip is in the plan");

  // The Hub Mac makes its first real Space (a window opened for the Profile): the made-up Home goes, the real Space is new, and the page moves.
  PublishSnapshot real = hub_mac;
  real.made_up_spaces.clear();
  real.nodes = {Group("pn", "profile", "root", "Added Fresh"), Group("pn_u1", "space", "pn", "Home"), Pin("pn_x", "pn_u1", "https://example.org/fresh", "Fresh")};
  Published real_record = hub_record;
  Publish(&host, real, &real_record, "the Hub Mac's first real Space");
  CheckMirror(&host, real, "the Hub follows the Hub Mac's own first Space", {"pn_mine", "pn_fav", "pn_s2", "home-pn"});
}


// The Home an older build made up for a Profile with no Space ("home-<profile>") is a place, not a Space. A pristine one (named Home, nothing in it, no icon or theme, no Today or Archive row) is never made a Space
// on another computer (real two-Mac run, 2026-12-14: a MacBook deleted the Profile's last Space, and the Mac mini, a Hub, got a new empty "Home" in it); one somebody renamed, restyled or filled is a Space like
// any other. No browser trashes it on its own initiative, and one that the person deletes stays deleted.
bool RemovesSpace(const ApplyPlan& plan, const std::string& id) {
  return std::any_of(plan.actions.begin(), plan.actions.end(), [&](const ApplyAction& a) { return a.kind == ApplyAction::Kind::kRemove && a.id == id; });
}

void APristineHomeIsNeverMadeASpace() {
  g_scenario = "the Hub's Home";
  const ApplyOptions saved = g_options;
  g_options = ApplyOptions();
  g_options.spaces_follow_trash = true;
  // An older build's computer, whose Profile has no Space: it publishes the Profile with its made-up Home.
  Host host;
  PublishSnapshot old_mac;
  old_mac.nodes = {Group("p1", "profile", "root", "Personal"), Group("home-p1", "space", "p1", "Home")};
  old_mac.made_up_spaces = {"home-p1"};
  old_mac.covered = {"p1"};
  Published old_record;
  Publish(&host, old_mac, &old_record, "an older build's first send");
  Check(host.Nodes().count("home-p1"), "the Hub has the Home");

  // A computer whose Profile has a Space of its own: nothing is made of the pristine Home, and the skip is not one the person is told about.
  PublishSnapshot mac;
  mac.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_s1", "space", "p1", "Work")};
  mac.covered = {"p1"};
  Published record = Published::Parse(LinkBaseline("", "p1", mac, host.Nodes()).record);
  const ApplyPlan plan = PlanApply(mac, record, host.Nodes(), g_options);
  Check(Count(plan, ApplyAction::Kind::kCreate) == 0 && Skipped(plan, "home-p1", "EMPTY_MADE_UP_HOME"), "a pristine Home is not made a Space, and says why with a reason that does not count as a page with no place");
  Check(PlanApply(mac, record, host.Nodes(), g_options).actions.empty(), "round after round");

  // Anything that claims it makes it a Space like any other: a rename, an icon, a pin, a folder, a Today row, an Archive row.
  const std::map<std::string, HubNode> plain = host.Nodes();
  auto claimed = [&](const std::string& what, const std::function<void(std::map<std::string, HubNode>*)>& change) {
    std::map<std::string, HubNode> nodes = plain;
    change(&nodes);
    const ApplyPlan made = PlanApply(mac, record, nodes, g_options);
    Check(Count(made, ApplyAction::Kind::kCreate) >= 1 && std::any_of(made.actions.begin(), made.actions.end(), [](const ApplyAction& a) { return a.kind == ApplyAction::Kind::kCreate && a.id == "home-p1"; }) &&
              !Skipped(made, "home-p1", "EMPTY_MADE_UP_HOME"), what);
    return made;
  };
  const ApplyPlan renamed = claimed("a renamed Home is made a Space (under its new name)", [](auto* n) { n->at("home-p1").meta = "{\"name\":\"Reading\"}"; });
  Check(std::any_of(renamed.actions.begin(), renamed.actions.end(), [](const ApplyAction& a) { return a.id == "home-p1" && a.name == "Reading"; }), "with the name it was given");
  claimed("a Home with an icon is made a Space", [](auto* n) { n->at("home-p1").meta = "{\"icon\":\"star\",\"name\":\"Home\"}"; });
  claimed("a Home with a theme is made a Space", [](auto* n) { n->at("home-p1").meta = "{\"name\":\"Home\",\"theme\":\"aurora\"}"; });
  claimed("a Home with a Today row of another computer is made a Space", [](auto* n) {
    HubNode tab;
    tab.type = "tab"; tab.parent = "today:home-p1"; tab.pos = "a"; tab.held_device = "dev00001"; tab.held_at = 1'800'000'000'000;
    (*n)["tab-x"] = tab;
  });
  claimed("a Home with an Archive row is made a Space", [](auto* n) {
    HubNode row;
    row.type = "tab"; row.parent = "archive:home-p1"; row.pos = "a";
    (*n)["row-x"] = row;
  });
  // The one rule, for a Mac that links as well: a joining Mac does not bind its starter Space to a pristine Home.
  Check(IsPristineHome("home-p1", plain) && !IsPristineHome("p1", plain) && !IsPristineHome("nothing", plain), "IsPristineHome: the Home is, a Profile and a missing id are not");
  {
    std::map<std::string, HubNode> nodes = plain;
    nodes.at("home-p1").meta = "{\"name\":\"Reading\"}";
    Check(!IsPristineHome("home-p1", nodes), "a renamed one is not");
    nodes = plain;
    HubNode row;
    row.type = "tab"; row.parent = "archive:home-p1"; row.pos = "a";
    nodes["row-x"] = row;
    Check(!IsPristineHome("home-p1", nodes), "one with an Archive row is not");
  }
  // A pin a phone put into it: it is made, with the pin in it, in the same pass.
  Check(host.Command(PhoneCommand({CreateOp("pin-x", "pin", "home-p1", PosIn(&host, "home-p1"), Content("https://example.org/x", "X"))})), "a phone puts a pin in the Home");
  PublishSnapshot with_pin = mac;
  Published with_pin_record = record;
  const ApplyPlan made = ApplyAndCheck(&host, &with_pin, &with_pin_record, "the Home holds a pin", /*echo=*/true);  // (the Mac's own Space "Work" was never sent: that is the one op)
  Check(Count(made, ApplyAction::Kind::kCreate) == 2 && Find(&with_pin, "home-p1") && Find(&with_pin, "home-p1")->type == "space" && Find(&with_pin, "pin-x") && Find(&with_pin, "pin-x")->parent == "home-p1" && made.skipped.empty(),
        "the Home is made as a Space with the pin in it, and nothing is skipped");

  // A computer whose Profile has no Space makes none from what the Hub has (its registry has nowhere to put one: a Profile with no Space stays with none until the person makes one).
  {
    PublishSnapshot none;
    none.nodes = {Group("p1", "profile", "root", "Personal")};
    none.covered = {"p1"};
    Published none_rec = Published::Parse(LinkBaseline("", "p1", none, host.Nodes()).record);
    const ApplyPlan stays = PlanApply(none, none_rec, host.Nodes(), g_options);
    Check(Count(stays, ApplyAction::Kind::kCreate) == 0 && Skipped(stays, "p1_s1", "NOT_REPRESENTED") && Skipped(stays, "home-p1", "NOT_REPRESENTED"), "a Profile with no Space on this computer stays with none");
  }
  g_options = saved;
}

// A browser that stops listing "home-<profile>" does not trash it: an upgrade (the new collector makes none up) or a first real Space of its own is "not claimed any more", and whatever another device put in or
// on the Home stays live. Only a Space of the browser's that is bound to that id and that the person deleted goes to the Trash, and it stays gone.
void AHomeIsNotTrashedByTheBrowserThatStoppedClaimingIt() {
  const ApplyOptions saved = g_options;
  g_options = ApplyOptions();
  g_options.spaces_follow_trash = true;
  g_options.last_space_follows_trash = true;
  PublishSnapshot old_mac;
  old_mac.nodes = {Group("p1", "profile", "root", "Personal"), Group("home-p1", "space", "p1", "Home")};
  old_mac.made_up_spaces = {"home-p1"};
  old_mac.covered = {"p1"};
  PublishSnapshot profile_alone;
  profile_alone.nodes = {Group("p1", "profile", "root", "Personal")};
  profile_alone.covered = {"p1"};

  g_scenario = "an upgrade over a Home a phone put a pin in";
  {
    Host real;
    Published record;
    Publish(&real, old_mac, &record, "the older build's send");
    Check(real.Command(PhoneCommand({CreateOp("pin-ph", "pin", "home-p1", PosIn(&real, "home-p1"), Content("https://example.org/phone", "Phone"))})), "a phone puts a pin in the Home");
    Publish(&real, profile_alone, &record, "the new build's send");
    const std::map<std::string, HubNode> after = real.Nodes();
    Check(after.count("home-p1") && after.at("home-p1").parent == "p1" && after.at("pin-ph").parent == "home-p1", "the Home and the phone's pin are still live on the Hub");
    Check(Publish(&real, profile_alone, &record, "and the next send") == 0 && !record.entries.count("home-p1"), "nothing more is sent, and the record has let go of the Home");
  }
  g_scenario = "an upgrade over a folder in the Home a phone pinned into";
  {
    Host real;
    Published record;
    PublishSnapshot older = old_mac;
    older.nodes.push_back(Group("fold1", "folder", "home-p1", "Saved"));
    older.nodes.push_back(Pin("pin1", "fold1", "https://example.org/mine", "Mine"));
    Publish(&real, older, &record, "the older build's send, with a folder");
    Check(real.Command(PhoneCommand({CreateOp("pin-ph", "pin", "fold1", PosIn(&real, "fold1"), Content("https://example.org/phone", "Phone"))})), "a phone pins into the folder");
    Publish(&real, profile_alone, &record, "the new build's send");
    const std::map<std::string, HubNode> after = real.Nodes();
    Check(after.at("home-p1").parent == "p1" && after.at("fold1").parent == "home-p1" && after.at("pin-ph").parent == "fold1" && after.at("pin1").parent == "fold1", "the Home, the folder and both pins are still live: nothing under the Home is trashed");
    Check(!record.entries.count("fold1") && !record.entries.count("pin1") && Publish(&real, profile_alone, &record, "and the next send") == 0, "the record let go of all of it, and nothing more is sent");
  }
  g_scenario = "an upgrade over a Home somebody renamed";
  {
    Host real;
    Published record;
    Publish(&real, old_mac, &record, "the older build's send");
    Check(real.Command(PhoneCommand({MetaOp("home-p1", "Reading")})), "a phone renames the Home");
    Publish(&real, profile_alone, &record, "the new build's send");
    Check(real.Nodes().at("home-p1").parent == "p1", "the renamed Home is still live");
  }
  g_scenario = "an upgrade over a Home with nothing in it";
  {
    Host real;
    Published record;
    Publish(&real, old_mac, &record, "the older build's send");
    Publish(&real, profile_alone, &record, "the new build's send");
    Check(real.Nodes().at("home-p1").parent == "p1", "an empty Home is not trashed either: nothing trashes it on the browser's own initiative");
    // No computer makes a Space of it, and a computer that has a Space of its own says nothing about it.
    PublishSnapshot mac;
    mac.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_s1", "space", "p1", "Work")};
    mac.covered = {"p1"};
    Published mac_record = Published::Parse(LinkBaseline("", "p1", mac, real.Nodes()).record);
    Check(Count(PlanApply(mac, mac_record, real.Nodes(), g_options), ApplyAction::Kind::kCreate) == 0, "and no computer makes it a Space");
  }
  g_scenario = "a first real Space over a Home";
  {
    Host real;
    Published record;
    Publish(&real, old_mac, &record, "the older build's send");
    PublishSnapshot first_space;
    first_space.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_u1", "space", "p1", "Home")};
    first_space.covered = {"p1"};
    Publish(&real, first_space, &record, "the first real Space");
    Check(real.Nodes().at("home-p1").parent == "p1" && real.Nodes().count("p1_u1"), "the Hub keeps the Home it was told about, beside the new Space");
  }
  g_scenario = "a Home the person deleted";
  for (const bool as_last : {true, false}) {
    Host real;
    PublishSnapshot mini;  // a real Space of the browser's bound to the Home's id (the host's id binding says so)
    mini.nodes = {Group("p1", "profile", "root", "Personal"), Group("home-p1", "space", "p1", "Home")};
    if (!as_last) mini.nodes.push_back(Group("p1_s2", "space", "p1", "Work"));
    mini.covered = {"p1"};
    mini.bound_homes = {"home-p1"};
    Published record;
    Publish(&real, mini, &record, "the Mac's first send");
    PublishSnapshot deleted = mini;
    deleted.nodes.erase(std::remove_if(deleted.nodes.begin(), deleted.nodes.end(), [](const PublishNode& n) { return n.id == "home-p1"; }), deleted.nodes.end());
    if (as_last) deleted.removed_spaces = {{"home-p1", "p1"}};
    Publish(&real, deleted, &record, "the Home is deleted");
    Check(real.Nodes().at("home-p1").parent == "trash", as_last ? "a deleted last Home goes to the Trash" : "a deleted Home goes to the Trash");
    // Nobody brings it back: the Mac that deleted it and another one plan nothing of it.
    const ApplyPlan back = PlanApply(deleted, record, real.Nodes(), g_options);
    Check(std::none_of(back.actions.begin(), back.actions.end(), [](const ApplyAction& a) { return a.id == "home-p1"; }), "and the Mac that deleted it does not get it back");
    PublishSnapshot other;
    other.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_s3", "space", "p1", "Third")};
    other.covered = {"p1"};
    Published other_record = Published::Parse(LinkBaseline("", "p1", other, real.Nodes()).record);
    const ApplyPlan elsewhere = PlanApply(other, other_record, real.Nodes(), g_options);
    Check(std::none_of(elsewhere.actions.begin(), elsewhere.actions.end(), [](const ApplyAction& a) { return a.id == "home-p1"; }), "and another computer makes nothing of it");
  }
  g_options = saved;
}

// A Profile's last Space: the Hub's Trash has the Space, or nothing is deleted; and a deletion is named for the Profile it was made in, end to end.
void AProfilesLastSpaceNeedsTheHubsTrash() {
  const ApplyOptions saved = g_options;
  g_options = ApplyOptions();
  g_options.spaces_follow_trash = true;
  g_options.last_space_follows_trash = true;
  Host host;
  PublishSnapshot first;
  first.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_s1", "space", "p1", "Only"), Pin("p1_a", "p1_s1", "https://example.com/a", "A")};
  first.covered = {"p1"};
  Published record;
  Publish(&host, first, &record, "first publish");
  PublishSnapshot other = first;
  Published other_record = record;
  PublishSnapshot gone;
  gone.nodes = {Group("p1", "profile", "root", "Personal")};
  gone.covered = {"p1"};
  gone.removed_spaces = {{"p1_s1", "p1"}};
  Publish(&host, gone, &record, "the Space is deleted");
  const std::map<std::string, HubNode> full = host.Nodes();

  // A tree that shows the Profile and not the Space (a stale or rolled-back read, a tree cut short): not evidence of anything. The Space is in the Trash on the full tree, and only there.
  g_scenario = "a partial Hub tree and a Profile's last Space";
  std::map<std::string, HubNode> partial;
  partial["p1"] = full.at("p1");
  Check(!RemovesSpace(PlanApply(other, other_record, partial, g_options), "p1_s1"), "a Hub tree with only the Profile does not delete the last Space");
  Check(!RemovesSpace(PlanApply(other, other_record, {{"other", full.at("p1")}}, g_options), "p1_s1"), "nor does a tree of another Profile");
  const ApplyPlan whole = PlanApply(other, other_record, full, g_options);
  Check(RemovesSpace(whole, "p1_s1") && whole.actions[0].may_be_last, "the complete tree, with the Space in the Trash, does");

  // Right before the Space is deleted (after the window has moved) the host reads the Profile again: it has to be READ (covered) and have the Space, as named; a pin or folder the plan did not know of, made since, a
  // rename or a new icon stops the deletion.
  g_scenario = "a change while the window moves";
  {
    const ApplyAction& removal = whole.actions[0];
    const std::set<std::string> known(removal.covers.begin(), removal.covers.end());
    Check(known == std::set<std::string>({"p1_a"}) && removal.name == "Only" && removal.icon.empty(), "the plan names what it removes with the Space, and the name and icon it has");
    auto holds = [&](const PublishSnapshot& now) { return SpaceHoldsOnlyWhatThePlanKnew(now, "p1", "p1_s1", removal.name, removal.icon, known); };
    PublishSnapshot read = other;
    read.covered = {"p1"};
    Check(holds(read), "the Space as it was: nothing new");
    PublishSnapshot more = read;
    more.nodes.push_back(Pin("p1_new", "p1_s1", "https://example.com/new", "New"));
    Check(!holds(more), "a pin made since is not among them");
    more.nodes.back().parent = "p1_f";
    more.nodes.insert(more.nodes.begin() + 2, Group("p1_f", "folder", "p1_s1", "Folder"));
    Check(!holds(more), "nor is a folder, or a pin in one");
    PublishSnapshot elsewhere = read;
    elsewhere.nodes.push_back(Group("p1_s2", "space", "p1", "Other"));
    elsewhere.nodes.push_back(Pin("p1_o", "p1_s2", "https://example.com/o", "O"));
    elsewhere.nodes.push_back(Pin("p1_fav", "fav:p1", "https://example.com/f", "F"));
    Check(holds(elsewhere), "what is in another Space or in the Favorites is not this Space's");
    PublishSnapshot renamed = read;
    Find(&renamed, "p1_s1")->name = "Renamed meanwhile";
    Check(!holds(renamed), "a rename in another window keeps the Space");
    PublishSnapshot restyled = read;
    Find(&restyled, "p1_s1")->icon = "star";
    Check(!holds(restyled), "and so does a new icon");
    Check(!holds(PublishSnapshot()), "a snapshot that holds nothing (the Profile could not be read) does not authorize the deletion");
    PublishSnapshot listed = read;
    listed.covered.clear();
    Check(!holds(listed), "nor does a Profile that is only listed, not read");
    PublishSnapshot without = read;
    without.nodes.erase(std::remove_if(without.nodes.begin(), without.nodes.end(), [](const PublishNode& n) { return n.id == "p1_s1" || n.id == "p1_a"; }), without.nodes.end());
    Check(!holds(without), "nor does a read Profile that lacks the Space");
  }

  // A name longer than the wire's 256 bytes: the removal carries the browser's own, so the commit-time look compares like with like.
  g_scenario = "a long Space name";
  {
    const std::string long_name(300, 'n');
    Host lh;
    PublishSnapshot longer;
    longer.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_s1", "space", "p1", long_name), Pin("p1_a", "p1_s1", "https://example.com/a", "A")};
    longer.covered = {"p1"};
    Published lrec;
    Publish(&lh, longer, &lrec, "first publish");
    PublishSnapshot lgone;
    lgone.nodes = {Group("p1", "profile", "root", "Personal")};
    lgone.covered = {"p1"};
    lgone.removed_spaces = {{"p1_s1", "p1"}};
    Published other_lrec = lrec;
    Publish(&lh, lgone, &lrec, "the Space is deleted elsewhere");
    const ApplyPlan p = PlanApply(longer, other_lrec, lh.Nodes(), g_options);
    const auto removal = std::find_if(p.actions.begin(), p.actions.end(), [](const ApplyAction& a) { return a.kind == ApplyAction::Kind::kRemove && a.id == "p1_s1"; });
    Check(removal != p.actions.end(), "the Space is removed (its name is longer than the wire's)");
    if (removal != p.actions.end()) {
      Check(removal->name == long_name, "the removal carries the full name");
      const std::set<std::string> known(removal->covers.begin(), removal->covers.end());
      Check(SpaceHoldsOnlyWhatThePlanKnew(longer, "p1", "p1_s1", removal->name, removal->icon, known), "and the look at commit time finds the Space as planned");
    }
  }

  // Open pages follow the ordinary rules of a removal: a page the Hub has no row for goes with the Space (the host's Delete Space puts every page of the Space, Today tabs included, in the Archive).
  g_scenario = "a last Space and an open page";
  for (const bool sharing : {false, true}) {
    PublishSnapshot tabbed = other;
    tabbed.open_tabs = sharing;
    PublishNode tab;
    tab.id = "t1"; tab.type = "tab"; tab.parent = "today:p1_s1"; tab.url = "https://example.com/today"; tab.title = "Today";
    tabbed.nodes.push_back(tab);
    Check(RemovesSpace(PlanApply(tabbed, other_record, full, g_options), "p1_s1"), sharing ? "an open page not sent goes with the Space (tabs shared)" : "an open page not sent goes with the Space (tabs not shared)");
  }
  // A pin of the Mac's own that the Hub was never told of keeps the Space, as it keeps any Space that is removed.
  {
    PublishSnapshot own = other;
    own.nodes.push_back(Pin("p1_own", "p1_s1", "https://example.com/own", "Own"));
    const ApplyPlan kept = PlanApply(own, other_record, full, g_options);
    Check(!RemovesSpace(kept, "p1_s1") && Skipped(kept, "p1_s1", "KEPT"), "a pin the Hub was never told of keeps the Space");
  }

  // The deletion is named for a Profile: a Space of another Profile with the same id is not it, in the planner and in the publisher.
  g_scenario = "a deletion in one Profile and a Space in another";
  {
    PublishSnapshot mine;
    mine.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_keep", "space", "p1", "Kept")};
    mine.covered = {"p1"};
    mine.removed_spaces = {{"shared_id", "p2"}};  // deleted from Profile p2 here
    Host two;
    PublishSnapshot hubside = mine;
    hubside.nodes.push_back(Group("shared_id", "space", "p1", "Same id, another Profile"));
    hubside.nodes.push_back(Pin("shared_pin", "shared_id", "https://example.com/s", "S"));
    Published two_record;
    Publish(&two, hubside, &two_record, "the Hub has a Space");
    Published mine_record = Published::Parse(LinkBaseline("", "p1", mine, two.Nodes()).record);
    const ApplyPlan made = PlanApply(mine, mine_record, two.Nodes(), g_options);
    Check(Count(made, ApplyAction::Kind::kCreate) == 2 && !Skipped(made, "shared_id", "DELETED_HERE"), "a Space named as deleted from another Profile is made here, with its page");
    mine.removed_spaces = {{"shared_id", "p1"}};
    const ApplyPlan quiet = PlanApply(mine, mine_record, two.Nodes(), g_options);
    Check(Count(quiet, ApplyAction::Kind::kCreate) == 0 && Skipped(quiet, "shared_id", "DELETED_HERE"), "and one named as deleted from this Profile is not");
  }
  {
    // The publisher: Profile p1 (no window: listed, not covered) has a Space "s" with a pin; Profile p2's window deleted ITS last Space, which has the same id here by a move, and says so.
    Host both;
    PublishSnapshot snap;
    snap.nodes = {Group("p1", "profile", "root", "One"), Group("s", "space", "p1", "Shared"), Pin("x", "s", "https://example.com/x", "X"), Group("p2", "profile", "root", "Two"), Group("p2_s", "space", "p2", "Own")};
    snap.covered = {"p1", "p2"};
    Published both_record;
    Publish(&both, snap, &both_record, "both Profiles");
    PublishSnapshot later;
    later.nodes = {Group("p1", "profile", "root", "One"), Group("p2", "profile", "root", "Two"), Group("p2_s", "space", "p2", "Own")};
    later.covered = {"p2"};
    later.removed_spaces = {{"s", "p2"}};  // named for p2: it says nothing of p1's Space "s"
    Publish(&both, later, &both_record, "p1 has no window now");
    Check(both.Nodes().at("s").parent == "p1" && both.Nodes().at("x").parent == "s", "a deletion named for another Profile trashes nothing of this one's");
    later.removed_spaces = {{"s", "p1"}};
    Publish(&both, later, &both_record, "the deletion is p1's");
    Check(both.Nodes().at("s").parent == "trash", "named for its own Profile, it does");
  }
  g_options = saved;
}

// ---- Another computer's open tabs (SPEC 6.10) ----
// A held row of another device is made by hand in the Hub's node map (the Hub of this test has one device); crescent_sync_e2e_test does it with two real devices.
HubNode HeldRow(const HubNode& from, const std::string& device, const std::string& space, const std::string& pos = "a") {
  HubNode n = from;
  n.type = "tab";
  n.parent = "today:" + space;
  n.pos = pos;
  n.held_device = device;
  n.held_at = 1'800'000'000'000;
  n.meta.clear();
  return n;
}

void AnotherComputerUnpinsAPin() {
  g_scenario = "another computer's open tab: a pin of this computer unpinned elsewhere";
  Host host;
  PublishSnapshot snap = Basic();
  Published record;
  Publish(&host, snap, &record, "first publish");
  ApplyOptions options;
  options.device = "desk0001";
  std::map<std::string, HubNode> hub = host.Nodes();
  hub["p1_a"] = HeldRow(hub.at("p1_a"), "phone001", "p1_s1");  // the phone unpinned A: the Hub moved the node under Today, held by the phone

  ApplyPlan plan = PlanApply(snap, record, hub, options);
  Check(plan.error.empty() && plan.actions.size() == 1 && plan.actions[0].kind == ApplyAction::Kind::kUnpin && plan.actions[0].id == "p1_a" && plan.actions[0].profile == "p1", "the plan unpins the pin here: one action");
  Check(plan.skipped.empty() || !Skipped(plan, "p1_a", "NOT_REPRESENTED"), "and does not leave it a pin as before");
  Check(plan.record.size() == 1 && plan.record[0].forget && plan.record[0].id == "p1_a", "the record is to forget the pin once it is done");
  // What the browser does: the pin leaves Pinned, stays open in Today, under an id of its own.
  PublishSnapshot browser = snap;
  std::vector<bool> done = {Execute(&browser, plan.actions[0])};
  Published after = RecordAfterApply(plan, record, done);
  Check(!after.entries.count("p1_a") && after.entries.count("p1_b"), "the record forgets the pin and only it");
  Check(Find(&browser, "p1_a") == nullptr && Find(&browser, "p1_a-here") && Find(&browser, "p1_a-here")->type == "tab" && Find(&browser, "p1_a-here")->parent == "today:p1_s1", "the page is an open tab in the same Space, under its own id");
  // A refused action leaves the record as it was (and the plan is made again).
  Check(RecordAfterApply(plan, record, {false}).entries.count("p1_a"), "an action that was not made leaves the record as it was");
  // Planning again, with the browser as it is now, plans nothing: no echo.
  browser.open_tabs = true;
  browser.device = "desk0001";
  const ApplyPlan again = PlanApply(browser, after, hub, options);
  Check(again.actions.empty(), "planning again plans nothing");

  // The publisher, meanwhile: nothing is trashed (the other computer holds it), the page is one new row, and the Hub's row is not touched.
  const std::map<std::string, std::string> parents = [&] { std::map<std::string, std::string> m; for (const auto& [id, n] : hub) m[id] = n.parent; return m; }();
  const PublishPlan sent = PlanPublish(browser, after, "br0wser1", &parents, &hub);
  size_t creates = 0, touches_a = 0;
  for (const Json& c : sent.commands) for (const Json& op : c.Get("ops")->items()) {
    if (S(op, "op") == "node.create" && S(op, "type") == "tab") ++creates;
    if (S(op, "id") == "p1_a") ++touches_a;
  }
  Check(creates == 1 && touches_a == 0, "the publisher makes one row for the page, under its own id, and sends nothing for the other computer's row");
  Check(sent.after.tabs.size() == 1 && sent.after.tabs.count("p1_a-here"), "so there is one row of this computer's for the page, never two");

  // The browser that never unpinned (the person closed the pin meanwhile): it is not trashed, and the apply side does nothing about a row it holds no pin for.
  PublishSnapshot closed = snap;
  closed.nodes.erase(std::remove_if(closed.nodes.begin(), closed.nodes.end(), [](const PublishNode& n) { return n.id == "p1_a"; }), closed.nodes.end());
  closed.device = "desk0001";
  const PublishPlan gone = PlanPublish(closed, record, "br0wser1", &parents, &hub);
  size_t trashes = 0;
  for (const Json& c : gone.commands) for (const Json& op : c.Get("ops")->items()) trashes += S(op, "op") == "node.trash" && S(op, "id") == "p1_a";
  Check(trashes == 0 && gone.released.count("p1_a") && !gone.after.entries.count("p1_a"), "a pin closed here that the other computer holds is not trashed");
  Published let_go = gone.after;
  Check(PlanApply(closed, let_go, hub, options).actions.empty(), "and nothing is brought in for the other computer's row");
}

void OtherDevicesRowsAreNeverActedOn() {
  g_scenario = "other devices' open tabs are never an action";
  Host host;
  PublishSnapshot snap = Basic();
  Published record;
  Publish(&host, snap, &record, "first publish");
  ApplyOptions options;
  options.device = "desk0001";
  std::map<std::string, HubNode> hub = host.Nodes();
  // Another device's open tabs, in both Spaces, with ids the browser has nothing of.
  HubNode page;
  page.content = "{\"title\":\"T\",\"url\":\"https://example.com/t\"}";
  hub["ph-1"] = HeldRow(page, "phone001", "p1_s1", "a");
  hub["ph-2"] = HeldRow(page, "phone001", "p1_s2", "b");
  hub["ph-3"] = HeldRow(page, "tablet01", "p1_s1", "c");
  // This device's own rows coming back (the same ids as the browser's open tabs).
  hub["mine-1"] = HeldRow(page, "desk0001", "p1_s1", "d");
  // A shared Today row, held by nobody (the old way of unpinning): not represented, as it always was.
  hub["shared-1"] = page;
  hub["shared-1"].type = "tab"; hub["shared-1"].parent = "today:p1_s1"; hub["shared-1"].pos = "e";
  ApplyPlan plan = PlanApply(snap, record, hub, options);
  Check(plan.actions.empty() && plan.record.empty(), "no row of another device, nor of this one, becomes an action");
  Check(!Skipped(plan, "ph-1", "NOT_REPRESENTED") && !Skipped(plan, "mine-1", "NOT_REPRESENTED"), "held rows are not even noted as unrepresented");
  Check(Skipped(plan, "shared-1", "NOT_REPRESENTED"), "a shared Today row is not represented, as before");
  // Without the device's id nothing is acted on, even a row with a pin's id.
  hub["p1_a"] = HeldRow(hub.at("p1_a"), "phone001", "p1_s1");
  options.device.clear();
  Check(PlanApply(snap, record, hub, options).actions.empty(), "with no device id of its own the plan acts on no open tab");
  options.device = "desk0001";
  // The row with a pin's id that this device holds itself (its own tab, the pin Cmd+D'd and not yet confirmed) is no one's to unpin.
  hub["p1_a"].held_device = "desk0001";
  Check(PlanApply(snap, record, hub, options).actions.empty(), "a row of this device's own, with a pin's id, is left alone");
  // A row of another device with the id of a page the browser has open (a tab it still has under that id): the browser gives its tab an id of its own.
  PublishSnapshot open = snap;
  open.open_tabs = true;
  open.nodes.push_back(PublishNode());
  open.nodes.back().id = "tab-x"; open.nodes.back().type = "tab"; open.nodes.back().parent = "today:p1_s1"; open.nodes.back().url = "https://example.com/x";
  hub["tab-x"] = HeldRow(page, "phone001", "p1_s1", "f");
  plan = PlanApply(open, record, hub, options);
  size_t unpins = 0;
  for (const ApplyAction& a : plan.actions) unpins += a.kind == ApplyAction::Kind::kUnpin && a.id == "tab-x";
  Check(unpins == 1 && plan.actions.size() == 1 && plan.record.empty(), "an open tab of the browser's that has another computer's row's id is given an id of its own: one action, nothing in the record");
}

// Who the sidebar's "On your other computers" may show tabs of: the active founder and ordinary members of the chain a local "status" answer lists, except the reader itself. A Recovery
// Kit's key and a revoked device (not in the list the chain gives) are never in it, and a status that is not an answer with a member list gives nothing at all (nothing is shown).
void WhoMayBeShown() {
  g_scenario = "who may be shown";
  const auto status = [](const std::string& self, const std::string& members) {
    return "{\"ok\":true,\"device\":\"" + self + "\",\"members\":[" + members + "]}";
  };
  const auto member = [](const std::string& device, const std::string& role) { return "{\"device\":\"" + device + "\",\"role\":\"" + role + "\"}"; };
  const std::string chain = member("host", "founder") + "," + member("kit", "recovery") + "," + member("a", "member") + "," + member("b", "member");
  std::string self;
  auto shown = OtherWritersOfStatus(status("a", chain), &self);
  Check(shown && *shown == std::set<std::string>({"host", "b"}) && self == "a", "read by an ordinary member: the founder and the other member, not itself, not the Recovery Kit's key");
  shown = OtherWritersOfStatus(status("host", chain), &self);
  Check(shown && *shown == std::set<std::string>({"a", "b"}) && self == "host", "read by the founder: the other members");
  shown = OtherWritersOfStatus(status("a", member("host", "founder") + "," + member("a", "member")), nullptr);
  Check(shown && *shown == std::set<std::string>({"host"}), "a device the chain no longer lists (revoked) is not there");
  shown = OtherWritersOfStatus(status("a", member("a", "member")), nullptr);
  Check(shown && shown->empty(), "alone: an empty set, which is not the same as not knowing");
  Check(!OtherWritersOfStatus("{\"ok\":true,\"device\":\"a\"}", &self) && self == "a", "no member list: nothing is known");
  Check(!OtherWritersOfStatus("{\"ok\":false,\"error\":\"NOT_READY\"}", &self) && self.empty(), "not an ok answer: nothing is known");
  Check(!OtherWritersOfStatus("not json", &self) && !OtherWritersOfStatus("", nullptr) && !OtherWritersOfStatus("[]", nullptr), "not an answer: nothing is known");
  shown = OtherWritersOfStatus(status("a", "5," + member("", "member") + "," + member("x", "other") + "," + member("y", "member")), nullptr);
  Check(shown && *shown == std::set<std::string>({"y"}), "a malformed entry, one with no id and one with an unknown role are left out");
  // The tabs of the others, from a tree answer alone: this computer's own rows are out, and a tree that is not an answer has none.
  const std::string tree =
      "{\"ok\":true,\"state\":{\"nodes\":[{\"id\":\"p\",\"type\":\"profile\",\"parent\":\"root\",\"pos\":\"i\"},{\"id\":\"s\",\"type\":\"space\",\"parent\":\"p\",\"pos\":\"i\"},"
      "{\"id\":\"t1\",\"type\":\"tab\",\"parent\":\"today:s\",\"pos\":\"a\",\"content\":{\"url\":\"https://example.com/1\",\"title\":\"One\"},\"held\":{\"device\":\"a\",\"at\":5}},"
      "{\"id\":\"t2\",\"type\":\"tab\",\"parent\":\"today:s\",\"pos\":\"b\",\"content\":{\"url\":\"https://example.com/2\",\"title\":\"Two\"},\"held\":{\"device\":\"b\",\"at\":6}}],"
      "\"collections\":{}}}";
  const std::vector<OtherSpaceTabs> mine = OtherTabsOfAnswer(tree, "a");
  Check(mine.size() == 1 && mine[0].devices.size() == 1 && mine[0].devices[0].device == "b", "read by a: only b's tab");
  Check(OtherTabsOfAnswer(tree, "b").at(0).devices.at(0).device == "a", "read by b: only a's tab");
  Check(OtherTabsOfAnswer("{\"ok\":false}", "a").empty() && OtherTabsOfAnswer("not json", "a").empty() && OtherTabsOfAnswer("", "a").empty(), "not a tree: none");
}


// ---- Removals without questions (docs/plans/removals-without-questions.md, section 7) ----

Json MarkedTrashOp(const std::string& id, const std::string& deletion) {
  Json op = TrashOp(id);
  op.Set("pos", MakeRemovalPos(deletion, "p1"));
  return op;
}
// What the plan makes of the Hub's tree with the evidence of its confirmed state (a host that reads it); `evidence` replaces it when given.
ApplyPlan PlanWithEvidence(Host* host, const PublishSnapshot& snap, const Published& record, ApplyOptions options, const std::optional<RemovalEvidence>& evidence = std::nullopt) {
  options.evidence = evidence ? evidence : std::optional<RemovalEvidence>(RemovalEvidenceOf(host->Tree()));
  return PlanApply(snap, record, host->Nodes(), options);
}
bool Forgets(const ApplyPlan& plan, const std::string& id) {
  return std::any_of(plan.record.begin(), plan.record.end(), [&](const ApplyRecordChange& c) { return c.id == id && c.forget; });
}

// 7.7: something is removed here only on evidence in the confirmed state: in the Trash there, purged, or removed by tab.close. What is merely absent is kept, let go of by the record, and sent again.
void AbsenceIsNotRemoval() {
  g_scenario = "absence is not removal";
  g_options = ApplyOptions();
  g_options.spaces_follow_trash = true;
  const PublishSnapshot full = Basic();
  // A vault that lost a create (STATE_FULL), or was restored: the Hub's tree lacks what the record says it was given.
  Host restored;
  PublishSnapshot partial = full;
  std::erase_if(partial.nodes, [](const PublishNode& n) { return n.id == "p1_a" || n.id == "p1_f1" || n.id == "p1_c" || n.id == "p1_s2" || n.id == "p1_w"; });
  Published record;
  Publish(&restored, partial, &record, "the vault has part of it");
  {
    Host again;
    Published whole;
    Publish(&again, full, &whole, "all of it");
    record = whole;  // the record says the Hub was given everything
  }
  PublishSnapshot snap = full;
  ApplyPlan plan = PlanWithEvidence(&restored, snap, record, g_options);
  Check(Count(plan, ApplyAction::Kind::kRemove) == 0, "with the evidence nothing is removed for being absent");
  for (const char* id : {"p1_a", "p1_f1", "p1_c", "p1_s2", "p1_w"}) Check(Skipped(plan, id, "ABSENT") && Forgets(plan, id), std::string(id) + ": kept, and the record lets go of it");
  Check(plan.publish_owed, "the host sends at once");
  std::vector<bool> done(plan.actions.size(), true);
  record = RecordAfterApply(plan, record, done);
  const size_t ops = Publish(&restored, snap, &record, "sent again");
  Check(ops >= 5, "the publisher sends them again (" + std::to_string(ops) + " ops)");
  CheckMirror(&restored, snap, "everything is back on the Hub");
  // Without the evidence (a host that does not read it) an absent node is a removed one, as it was.
  Host old_host;
  Published old_record;
  Publish(&old_host, partial, &old_record, "part");
  {
    Host again;
    Published whole;
    Publish(&again, full, &whole, "all");
    old_record = whole;
  }
  plan = PlanApply(full, old_record, old_host.Nodes(), g_options);
  Check(Count(plan, ApplyAction::Kind::kRemove) >= 1 && !Skipped(plan, "p1_a", "ABSENT"), "no evidence passed: an absent node is removed, as before");

  // Evidence: in the Trash, purged, closed.
  Host host;
  PublishSnapshot snap2 = full;
  Published rec2;
  Publish(&host, snap2, &rec2, "first");
  Check(host.Command(PhoneCommand({TrashOp("p1_b")})), "a phone trashes p1_b");
  plan = PlanWithEvidence(&host, snap2, rec2, g_options);
  Check(Count(plan, ApplyAction::Kind::kRemove) == 1 && plan.actions[0].id == "p1_b", "in the Trash in the confirmed state: removed");
  RemovalEvidence unconfirmed = RemovalEvidenceOf(host.Tree());
  unconfirmed.hidden.clear();  // the Trash is this computer's own command still waiting
  plan = PlanWithEvidence(&host, snap2, rec2, g_options, unconfirmed);
  Check(Count(plan, ApplyAction::Kind::kRemove) == 0 && Skipped(plan, "p1_b", "KEPT"), "in the Trash only in a command still waiting: kept, and the Hub gets it back");
  Check(host.Command(PhoneCommand({PurgeOp("p1_b")})), "purged");
  plan = PlanWithEvidence(&host, snap2, rec2, g_options);
  Check(Count(plan, ApplyAction::Kind::kRemove) == 1 && plan.actions[0].id == "p1_b", "purged: removed");
  RemovalEvidence nothing;
  nothing.known = true;
  plan = PlanWithEvidence(&host, snap2, rec2, g_options, nothing);
  Check(Count(plan, ApplyAction::Kind::kRemove) == 0 && Skipped(plan, "p1_b", "ABSENT"), "a purge the evidence does not show: absent, kept");
  RemovalEvidence closed = nothing;
  closed.closed = {{"p1_b", ""}};
  plan = PlanWithEvidence(&host, snap2, rec2, g_options, closed);
  Check(Count(plan, ApplyAction::Kind::kRemove) == 1, "an id another device's tab.close removed: removed");
  // A folder and what is in it, absent: all kept, all let go of.
  Host folder;
  Published rec3;
  PublishSnapshot snap3 = full;
  Publish(&folder, snap3, &rec3, "first");
  Host empty;
  PublishSnapshot only_profile;
  only_profile.nodes = {Group("p1", "profile", "root", "Personal"), Group("p1_s1", "space", "p1", "Home")};
  Published tiny;
  Publish(&empty, only_profile, &tiny, "a small vault");
  plan = PlanWithEvidence(&empty, snap3, rec3, g_options);
  Check(Count(plan, ApplyAction::Kind::kRemove) == 0 && Forgets(plan, "p1_f1") && Forgets(plan, "p1_c") && Forgets(plan, "p1_s2"), "a folder, its pin and a Space the vault lacks: kept and let go of");
  // ProfilesGoneFromHub.
  std::map<std::string, HubNode> hub = host.Nodes();
  const std::set<std::string> linked = {"p1", "p2"};
  Check(ProfilesGoneFromHub(linked, hub) == std::set<std::string>{"p2"}, "no evidence passed: a Profile the tree lacks is gone, as before");
  Check(ProfilesGoneFromHub(linked, hub, &nothing).empty(), "with evidence, one that is merely absent is not");
  RemovalEvidence purged = nothing;
  purged.purged = {"p2"};
  Check(ProfilesGoneFromHub(linked, hub, &purged) == std::set<std::string>{"p2"}, "one that was purged is");
  hub["p2"] = hub["p1"];
  hub["p2"].parent = "trash";
  Check(ProfilesGoneFromHub(linked, hub, &nothing).empty(), "one in the Trash that the confirmed state does not show there is not");
  RemovalEvidence hidden = nothing;
  hidden.hidden = {"p2"};
  Check(ProfilesGoneFromHub(linked, hub, &hidden) == std::set<std::string>{"p2"} && ProfilesGoneFromHub(linked, hub) == std::set<std::string>{"p2"}, "one that is in the confirmed Trash is, and with no evidence passed too");
}

// 7.10: a removal with a mark is the person's: applied at once at any size, not counted for the mass-removal hold. An unmarked one is held as before.
void MarkedRemovalsAreNotHeld() {
  g_scenario = "marked removals are not held";
  g_options = ApplyOptions();
  g_options.spaces_follow_trash = true;
  g_options.hold_mass_removals = true;
  for (const bool marked : {false, true}) {
    Host host;
    PublishSnapshot snap = Many(60);
    Published record;
    Publish(&host, snap, &record, "first publish");
    std::vector<Json> ops;
    for (int i = 0; i < 40; ++i) ops.push_back(marked ? MarkedTrashOp("p1_n" + std::to_string(i), "deletion-" + std::to_string(i) + "-aaaaaa") : TrashOp("p1_n" + std::to_string(i)));
    Check(host.Command(PhoneCommand(ops)), "40 of 60 pages thrown away");
    ApplyOptions with_evidence = g_options;
    with_evidence.evidence = RemovalEvidenceOf(host.Tree());
    const ApplyPlan plan = PlanApply(snap, record, host.Nodes(), with_evidence);
    if (marked) Check(plan.held.empty() && Count(plan, ApplyAction::Kind::kRemove) == 40, "marked: all 40 are removed at once, nothing is asked");
    else Check(plan.held.size() == 1 && Count(plan, ApplyAction::Kind::kRemove) == 0, "unmarked: held, as before");
  }
  // A Space with 30 pages thrown away with one mark: the pages go with it, unasked.
  Host host;
  PublishSnapshot snap = Many(60);
  snap.nodes.push_back(Group("p1_s3", "space", "p1", "Later"));
  Published record;
  Publish(&host, snap, &record, "first");
  Check(host.Command(PhoneCommand({MarkedTrashOp("p1_s2", "space-deleted-0001")})), "a Space deleted, marked, with its pages not (they are orphans)");
  ApplyOptions with_evidence = g_options;
  with_evidence.evidence = RemovalEvidenceOf(host.Tree());
  const ApplyPlan plan = PlanApply(snap, record, host.Nodes(), with_evidence);
  Check(plan.held.empty() && Count(plan, ApplyAction::Kind::kRemove) == 0, "orphans never count, and nothing is removed for them");
  // Mixed: 20 marked and 20 unmarked of 60 pages: only the unmarked count (not enough to hold).
  Host mix;
  PublishSnapshot snap2 = Many(60);
  Published rec2;
  Publish(&mix, snap2, &rec2, "first");
  std::vector<Json> ops;
  for (int i = 0; i < 20; ++i) ops.push_back(MarkedTrashOp("p1_n" + std::to_string(i), "deletion-" + std::to_string(i) + "-bbbbbb"));
  for (int i = 20; i < 40; ++i) ops.push_back(TrashOp("p1_n" + std::to_string(i)));
  Check(mix.Command(PhoneCommand(ops)), "20 marked, 20 not");
  ApplyOptions mixed_options = g_options;
  mixed_options.evidence = RemovalEvidenceOf(mix.Tree());
  const ApplyPlan mixed = PlanApply(snap2, rec2, mix.Nodes(), mixed_options);
  Check(mixed.held.empty() && Count(mixed, ApplyAction::Kind::kRemove) == 40, "20 unmarked are not a mass removal: all 40 go");
}

// The receiving side (removals-own-mark.md, point 6): a thing trashed with its own mark is removed here, also when it was moved or renamed here; contents first, and a container only when the host finds it empty
// (kRemoveEmpty). What is under a container that is in the Trash with a mark is an orphan: nobody deleted it, it is neither removed nor brought back, and the container stays until it is gone.
void OwnMarksAndOrphansHere() {
  g_scenario = "own marks and orphans";
  g_with_evidence = true;
  g_options = ApplyOptions();
  g_options.spaces_follow_trash = true;
  Host host;
  PublishSnapshot snap = Basic();
  snap.removals_noted = snap.pins_kept = true;
  snap.nodes.push_back(Pin("p1_d", "p1_f1", "https://example.com/d", "D"));
  Published record;
  Publish(&host, snap, &record, "first");
  // The person deleted the folder elsewhere: its pins, then the folder, each with its own mark. Here the pin p1_c was renamed and moved, and not sent.
  Find(&snap, "p1_c")->title = "Renamed here";
  Find(&snap, "p1_c")->parent = "p1_s2";
  Check(host.Command(PhoneCommand({MarkedTrashOp("p1_c", "del-c"), MarkedTrashOp("p1_d", "del-d"), MarkedTrashOp("p1_f1", "del-f")})), "contents first, then the container");
  const ApplyPlan plan = Apply(&host, &snap, &record);
  std::vector<std::string> order;
  for (const ApplyAction& a : plan.actions) if (a.kind == ApplyAction::Kind::kRemove || a.kind == ApplyAction::Kind::kRemoveEmpty) order.push_back(a.id + (a.kind == ApplyAction::Kind::kRemoveEmpty ? "!" : ""));
  Check(order == (std::vector<std::string>{"p1_c", "p1_d", "p1_f1!"}), "each on its own, contents first, the container as an action that the host does only when it finds it empty");
  Check(!Find(&snap, "p1_c") && !Find(&snap, "p1_d") && !Find(&snap, "p1_f1"), "the pin that was moved and renamed here goes too: the person's deletion stands");
  // An orphan: a late page under the folder on the Hub; the folder stays here until it is gone, and is not brought back.
  Host orphans;
  PublishSnapshot snap2 = Basic();
  snap2.removals_noted = snap2.pins_kept = true;
  Published rec2;
  Publish(&orphans, snap2, &rec2, "first");
  snap2.nodes.push_back(Pin("p1_d", "p1_f1", "https://example.com/d", "D"));
  Publish(&orphans, snap2, &rec2, "a second page in the folder");
  Check(orphans.Command(PhoneCommand({MarkedTrashOp("p1_c", "del-c"), MarkedTrashOp("p1_f1", "del-f")})), "the folder and one page are deleted; the other page is an orphan");
  ApplyPlan again = Apply(&orphans, &snap2, &rec2);
  Check(!Find(&snap2, "p1_c") && Find(&snap2, "p1_f1") && Find(&snap2, "p1_d") && Skipped(again, "p1_f1", "WAITING") && Count(again, ApplyAction::Kind::kRemoveEmpty) == 0, "the folder waits, and the orphan is not removed");
  Check(orphans.Nodes().at("p1_f1").parent == "trash" && !again.publish_owed, "and nothing is sent to bring it back");
  Check(Publish(&orphans, snap2, &rec2, "published") == 0, "the publisher sends nothing for it");
  Check(orphans.Command(PhoneCommand({MoveOp("p1_d", "p1_s1", "t")})), "somebody moves the orphan out");
  Apply(&orphans, &snap2, &rec2);
  Check(Find(&snap2, "p1_d") && Find(&snap2, "p1_d")->parent == "p1_s1" && !Find(&snap2, "p1_f1"), "it comes here, in its place, and the folder goes");
  // The host finds something in the container: not done, and tried again; the record is right.
  Host busy;
  PublishSnapshot snap3 = Basic();
  snap3.removals_noted = snap3.pins_kept = true;
  Published rec3;
  Publish(&busy, snap3, &rec3, "first");
  Check(busy.Command(PhoneCommand({MarkedTrashOp("p1_c", "del-c"), MarkedTrashOp("p1_f1", "del-f")})), "the folder is deleted");
  const std::string text_before = rec3.Serialize();
  const ApplyPlan not_done = Apply(&busy, &snap3, &rec3, [](const ApplyAction& a) { return a.kind == ApplyAction::Kind::kRemove; });
  Check(Find(&snap3, "p1_f1") && Count(not_done, ApplyAction::Kind::kRemoveEmpty) == 1 && rec3.Serialize() == text_before, "the pin could not go: the folder is not removed, and the record is as it was");
  Apply(&busy, &snap3, &rec3);
  Check(!Find(&snap3, "p1_f1"), "the next round does both");
  // Something added here and not sent, in a container the Hub deleted: the publisher sends it at the live place, and apply brings it there on this screen; then the container goes.
  Host added;
  PublishSnapshot snap4 = Basic();
  snap4.removals_noted = snap4.pins_kept = true;
  Published rec4;
  Publish(&added, snap4, &rec4, "first");
  snap4.nodes.push_back(Pin("p1_new", "p1_f1", "https://example.com/new", "New"));
  Check(added.Command(PhoneCommand({MarkedTrashOp("p1_c", "del-c"), MarkedTrashOp("p1_f1", "del-f")})), "the folder is deleted elsewhere");
  Apply(&added, &snap4, &rec4);
  Check(Find(&snap4, "p1_f1") != nullptr, "first the folder stays: the new page is in it");
  const size_t sent = Publish(&added, snap4, &rec4, "the page is sent");
  Check(sent > 0 && added.Nodes().at("p1_new").parent == "p1_s1" && added.Nodes().at("p1_f1").parent == "trash", "it is sent at the live place");
  Apply(&added, &snap4, &rec4);
  Check(Find(&snap4, "p1_new") && Find(&snap4, "p1_new")->parent == "p1_s1" && !Find(&snap4, "p1_f1"), "the ordinary move brings it there on this screen, and the folder goes");
  Check(Publish(&added, snap4, &rec4, "again") == 0, "and nothing is sent back");
  CheckMirror(&added, snap4, "the page is where the Hub put it");
  // A host that notes removals and has no evidence plans no deletion of a container, and says why.
  Host blind;
  PublishSnapshot snap5 = Basic();
  snap5.removals_noted = snap5.pins_kept = true;
  Published rec5;
  Publish(&blind, snap5, &rec5, "first");
  Check(blind.Command(PhoneCommand({MarkedTrashOp("p1_c", "del-c"), MarkedTrashOp("p1_f1", "del-f")})), "the folder is deleted");
  g_with_evidence = false;
  const ApplyPlan unseen = Apply(&blind, &snap5, &rec5);
  Check(Skipped(unseen, "p1_f1", "NO_EVIDENCE") && Find(&snap5, "p1_f1"), "the container is not removed, and the plan says NO_EVIDENCE: no old behaviour");
  // A host that does not note removals at all keeps the folder whole, as before.
  Host old;
  PublishSnapshot snap6 = Basic();
  Published rec6;
  Publish(&old, snap6, &rec6, "first");
  snap6.nodes.push_back(Pin("p1_q", "p1_f1", "https://example.com/q", "Q"));
  Check(old.Command(PhoneCommand({MarkedTrashOp("p1_f1", "folder-deleted-0004")})), "A deletes the folder, marked");
  const ApplyPlan whole = Apply(&old, &snap6, &rec6);
  Check(whole.actions.empty() && Skipped(whole, "p1_f1", "KEPT") && Find(&snap6, "p1_c"), "without the flag and the evidence the folder is kept whole, as before");
}

// A marked parent does not carry off what is held: 40 pages thrown away one by one with no mark are asked about, and the folder that was thrown away after them, with a mark, stays with them.
void AMarkedParentDoesNotBypassTheHold() {
  g_scenario = "a marked parent and the hold";
  g_with_evidence = true;
  g_options = ApplyOptions();
  g_options.spaces_follow_trash = true;
  g_options.hold_mass_removals = true;
  Host host;
  PublishSnapshot snap = Basic();
  snap.nodes.push_back(Group("p1_big", "folder", "p1_s1", "Big"));
  for (int i = 0; i < 40; ++i) snap.nodes.push_back(Pin("p1_k" + std::to_string(i), "p1_big", "https://example.com/k" + std::to_string(i), "K"));
  Published record;
  Publish(&host, snap, &record, "first");
  std::vector<Json> ops;
  for (int i = 0; i < 40; ++i) ops.push_back(TrashOp("p1_k" + std::to_string(i)));
  ops.push_back(MarkedTrashOp("p1_big", "folder-deleted-0005"));
  Check(host.Command(PhoneCommand(ops)), "40 pages, then their folder, marked");
  const ApplyPlan plan = Apply(&host, &snap, &record);
  Check(plan.held.size() == 1 && plan.held[0].removed == 40, "the 40 pages are asked about");
  Check(Count(plan, ApplyAction::Kind::kRemove) == 0 && Find(&snap, "p1_big") && Find(&snap, "p1_k0"), "and the folder, which would take them, stays");
  g_with_evidence = false;
}

// A Profile the Hub lacks (a vault restored to before it existed): the record lets go of it with what is in it, and the publisher makes it first. A joined computer sends nothing until the Hub has it.
void AMissingProfileIsMadeAgain() {
  g_scenario = "a missing Profile";
  g_options = ApplyOptions();
  g_options.spaces_follow_trash = true;
  PublishSnapshot snap = Basic();
  snap.nodes.push_back(Group("p0", "profile", "root", "Other"));
  Host old;
  Published record;
  Publish(&old, snap, &record, "everything");
  Host restored;  // a vault from before Personal existed
  PublishSnapshot only_other;
  only_other.nodes = {Group("p0", "profile", "root", "Other")};
  Published ignored;
  Publish(&restored, only_other, &ignored, "the older vault");
  ApplyOptions options = g_options;
  options.evidence = RemovalEvidenceOf(restored.Tree());
  const ApplyPlan plan = PlanApply(snap, record, restored.Nodes(), options);
  Check(plan.actions.empty() && Skipped(plan, "p1", "ABSENT") && Forgets(plan, "p1") && Forgets(plan, "p1_a"), "nothing is removed; the record lets go of the Profile and what is in it");
  std::vector<bool> done(plan.actions.size(), true);
  record = RecordAfterApply(plan, record, done);
  const size_t ops = Publish(&restored, snap, &record, "made again");
  Check(ops >= 9, "the Profile is made first, and then what is in it (" + std::to_string(ops) + " ops)");
  CheckMirror(&restored, snap, "the Hub has it all again");
  // A joined computer: the Hub has no Profile, so nothing is sent.
  Host joined;
  Published rec2;
  Publish(&joined, only_other, &rec2, "older");
  PublishSnapshot mine = snap;
  mine.keep_profile_places = true;
  Published full;
  Publish(&old, snap, &full, "x");
  const Json tree = joined.Tree();
  const std::map<std::string, std::string> parents = HubParents(tree);
  const std::map<std::string, HubNode> nodes = HubNodes(tree);
  const PublishPlan sent = PlanPublish(mine, full, "br0wser1", &parents, &nodes);
  Check(sent.ops == 0 && sent.commands.empty(), "a joined computer sends nothing until the Hub has the Profile");
  Check(!PlanApply(mine, full, nodes, options).actions.size() && !Forgets(PlanApply(mine, full, nodes, options), "p1"), "and does not let go of it");
}

// 7.6: a thing the host placed elsewhere (`displaced`) is not read as the person's change. Once its own place is here, it is moved there by an ordinary action; without the note nothing happens.
void DisplacedThingsComeBack() {
  g_scenario = "displaced things come back";
  g_options = ApplyOptions();
  PublishSnapshot snap = Basic();
  Host host;
  Published record;
  Publish(&host, snap, &record, "everything");
  PublishSnapshot shown = snap;  // the pin of the folder is shown in the other Space
  for (PublishNode& n : shown.nodes)
    if (n.id == "p1_c") n.parent = "p1_s2";
  ApplyPlan plan = PlanApply(shown, record, host.Nodes(), g_options);
  Check(plan.actions.empty(), "without the note nothing is taken (the publisher's business)");
  shown.displaced = {"p1_c"};
  plan = PlanApply(shown, record, host.Nodes(), g_options);
  Check(Count(plan, ApplyAction::Kind::kMove) == 1, "with the note it goes back to its place: " + std::to_string(Count(plan, ApplyAction::Kind::kMove)));
  for (const ApplyAction& action : plan.actions)
    if (action.kind == ApplyAction::Kind::kMove) Check(action.id == "p1_c" && action.parent == "p1_f1", "to the Hub's place: " + action.id + " " + action.parent);
  // A thing that is shown where its place is: nothing to do.
  shown.displaced = {"p1_c"};
  PublishSnapshot home = snap;
  home.displaced = {"p1_c"};
  Check(PlanApply(home, record, host.Nodes(), g_options).actions.empty(), "in its own place the note changes nothing");
}

// 7.6: a stand-in Space does not count as a real one, and the Hub's Spaces are made all the same; a host that does not say which Space is the stand-in is refused as before.
void AStandInSpaceIsNotARealOne() {
  g_scenario = "stand-in space";
  g_options = ApplyOptions();
  PublishSnapshot snap = Basic();
  Host host;
  Published record;
  Publish(&host, snap, &record, "everything");
  PublishSnapshot browser;  // a Profile with only its stand-in Home
  browser.nodes = {Group("p1", "profile", "root", "Personal"), Group("stand", "space", "p1", "Home")};
  const std::map<std::string, HubNode> nodes = host.Nodes();
  Check(FirstLiveSpaceOf("p1", nodes) == "p1_s1", "the stand-in takes the first live Hub Space: " + FirstLiveSpaceOf("p1", nodes));
  browser.made_up_spaces = {"stand"};
  browser.stand_in_spaces = {"stand"};
  const Published fresh;  // (this computer has told the Hub nothing yet)
  const ApplyPlan with = PlanApply(browser, fresh, nodes, g_options);
  size_t spaces = 0;
  for (const ApplyAction& action : with.actions)
    if (action.kind == ApplyAction::Kind::kCreate && action.type == "space") ++spaces;
  Check(spaces >= 1 && !Skipped(with, "p1_s2", "NOT_REPRESENTED"), "the other Spaces are made");
  browser.stand_in_spaces.clear();
  const ApplyPlan without = PlanApply(browser, fresh, nodes, g_options);
  Check(Skipped(without, "p1_s2", "NOT_REPRESENTED") || without.actions.size() < with.actions.size(), "an older host that does not name its stand-in is refused as before");
}

// A thing the Hub has directly in the Trash was deleted itself, marked or not (an older version trashes with no mark): it goes on its own, and the container with its mark goes after it (kRemoveEmpty).
// And with no entry in the record at all (a lost record), what the Hub has in the Trash with a mark is removed here all the same: the mark is the person's deletion, nobody is asked.
void UnmarkedAndUnrecordedDeletions() {
  g_scenario = "unmarked contents, lost record";
  g_with_evidence = true;
  g_options = ApplyOptions();
  g_options.spaces_follow_trash = true;
  g_options.hold_mass_removals = true;
  Host host;
  PublishSnapshot snap = Basic();
  snap.removals_noted = snap.pins_kept = true;
  snap.nodes.push_back(Pin("p1_d", "p1_f1", "https://example.com/d", "D"));
  Published record;
  Publish(&host, snap, &record, "first");
  Check(host.Command(PhoneCommand({TrashOp("p1_c"), MarkedTrashOp("p1_d", "del-d"), MarkedTrashOp("p1_f1", "del-f")})), "a page trashed with no mark, then its folder with one");
  const ApplyPlan plan = Apply(&host, &snap, &record);
  std::vector<std::string> order;
  for (const ApplyAction& a : plan.actions) if (a.kind == ApplyAction::Kind::kRemove || a.kind == ApplyAction::Kind::kRemoveEmpty) order.push_back(a.id + (a.kind == ApplyAction::Kind::kRemoveEmpty ? "!" : ""));
  Check(order == (std::vector<std::string>{"p1_c", "p1_d", "p1_f1!"}), "the page with no mark goes on its own, then the marked one, then the folder");
  Check(!Find(&snap, "p1_c") && !Find(&snap, "p1_d") && !Find(&snap, "p1_f1"), "all of it is gone here");
  // A lost record: everything the browser has that the Hub has in the Trash with a mark goes, contents first, and nobody is asked.
  Host other;
  PublishSnapshot snap3 = Basic();
  snap3.removals_noted = snap3.pins_kept = true;
  snap3.nodes.push_back(Pin("p1_d", "p1_f1", "https://example.com/d", "D"));
  Published record3;
  Publish(&other, snap3, &record3, "first");
  Check(other.Command(PhoneCommand({MarkedTrashOp("p1_c", "del-c"), MarkedTrashOp("p1_d", "del-d"), MarkedTrashOp("p1_f1", "del-f")})), "all three deleted with marks");
  Published nothing;
  ApplyOptions with_evidence = g_options;
  with_evidence.evidence = RemovalEvidenceOf(other.Tree());
  const ApplyPlan blind = PlanApply(snap3, nothing, other.Nodes(), with_evidence);
  std::vector<std::string> order2;
  for (const ApplyAction& a : blind.actions) if (a.kind == ApplyAction::Kind::kRemove || a.kind == ApplyAction::Kind::kRemoveEmpty) order2.push_back(a.id + (a.kind == ApplyAction::Kind::kRemoveEmpty ? "!" : ""));
  Check(order2 == (std::vector<std::string>{"p1_c", "p1_d", "p1_f1!"}) && blind.held.empty(), "with no record entry: what is marked goes, contents first, without a question");
  // The opposite: the person brought it back here (the record says it was dropped): not removed.
  Published brought_back = record3;
  brought_back.entries["p1_d"].gone_at = 7;
  const ApplyPlan kept = PlanApply(snap3, brought_back, other.Nodes(), with_evidence);
  bool removes_d = false;
  for (const ApplyAction& a : kept.actions) removes_d = removes_d || (a.id == "p1_d" && a.kind == ApplyAction::Kind::kRemove);
  Check(!removes_d, "a thing the record says was dropped and is here again is the person's undo: not removed");
}

// A deletion with another mark than this computer's own stands here too (the thing was brought back and deleted again elsewhere); the same mark is the person's undo.
// And a host that notes removals but shows no evidence removes nothing on absence, a pin included.
void AnotherMarkAndNoEvidence() {
  g_scenario = "another mark, no evidence";
  g_with_evidence = true;
  g_options = ApplyOptions();
  g_options.spaces_follow_trash = true;
  Host host;
  PublishSnapshot snap = Basic();
  snap.removals_noted = snap.pins_kept = true;
  Published record;
  Publish(&host, snap, &record, "first");
  PublishSnapshot gone = snap;
  gone.nodes.erase(std::remove_if(gone.nodes.begin(), gone.nodes.end(), [](const PublishNode& n) { return n.id == "p1_b"; }), gone.nodes.end());
  gone.removals["p1_b"] = {"mine-0001", "p1"};
  Publish(&host, gone, &record, "this computer deletes p1_b");
  Check(record.entries.at("p1_b").gone_at != 0 && record.entries.at("p1_b").mark == "mine-0001", "(its own deletion, with its marker)");
  // The browser has it again (an old state). The Hub has it in the Trash with the same mark: the person's undo, left alone.
  ApplyOptions with_evidence = g_options;
  with_evidence.evidence = RemovalEvidenceOf(host.Tree());
  ApplyPlan same = PlanApply(snap, record, host.Nodes(), with_evidence);
  bool removes = false;
  for (const ApplyAction& a : same.actions) removes = removes || (a.id == "p1_b" && a.kind == ApplyAction::Kind::kRemove);
  Check(!removes, "the same mark: its own undo, not removed");
  // Somebody restores it and deletes it again with a mark of their own.
  Check(host.Command(PhoneCommand({MoveOp("p1_b", "p1_s1", "q")})), "somebody restores it");
  Check(host.Command(PhoneCommand({MarkedTrashOp("p1_b", "other-9999")})), "and deletes it again, with another mark");
  with_evidence.evidence = RemovalEvidenceOf(host.Tree());
  ApplyPlan other = PlanApply(snap, record, host.Nodes(), with_evidence);
  removes = false;
  for (const ApplyAction& a : other.actions) removes = removes || (a.id == "p1_b" && a.kind == ApplyAction::Kind::kRemove);
  Check(removes, "another mark: that deletion stands here too");
  // No evidence: a pin the Hub lacks is not removed.
  Host bare;
  PublishSnapshot flagged = Basic();
  flagged.removals_noted = flagged.pins_kept = true;
  Published bare_record;
  Publish(&bare, flagged, &bare_record, "first");
  std::map<std::string, HubNode> tree = bare.Nodes();
  tree.erase("p1_a");
  ApplyOptions none = g_options;
  none.evidence.reset();
  const ApplyPlan plan = PlanApply(flagged, bare_record, tree, none);
  bool pin_removed = false;
  for (const ApplyAction& a : plan.actions) pin_removed = pin_removed || (a.id == "p1_a" && (a.kind == ApplyAction::Kind::kRemove || a.kind == ApplyAction::Kind::kRemoveEmpty));
  Check(!pin_removed && Skipped(plan, "p1_a", "NO_EVIDENCE"), "no evidence: nothing is removed on absence, and the plan says why");
}

// An outstanding marker: the thing is never made again by apply, whatever the record says, and the publisher sends the deletion again while the Hub still has it live.
void APendingDeletionIsNotUndone() {
  g_scenario = "a pending deletion is not undone";
  g_with_evidence = true;
  g_options = ApplyOptions();
  g_options.spaces_follow_trash = true;
  for (const bool entry_kept : {true, false}) {
    Host host;
    PublishSnapshot snap = Basic();
    snap.removals_noted = snap.pins_kept = true;
    Published record;
    Publish(&host, snap, &record, "first");
    const Published before = record;
    PublishSnapshot gone = snap;
    std::erase_if(gone.nodes, [](const PublishNode& n) { return n.id == "p1_f1" || n.id == "p1_c"; });
    gone.removals = {{"p1_f1", {"m-folder-0001", "p1"}}, {"p1_c", {"m-pin-0001", "p1"}}};
    // The deletion is planned and the record is saved, but the commands are lost with the store: the Hub never got them.
    {
      const Json tree = host.Tree();
      const std::map<std::string, std::string> parents = HubParents(tree);
      const std::map<std::string, HubNode> nodes = HubNodes(tree);
      record = PlanPublish(gone, before, "br0wser1", &parents, &nodes).after;
    }
    if (!entry_kept) { record.entries.erase("p1_f1"); record.entries.erase("p1_c"); }
    const ApplyPlan plan = Apply(&host, &gone, &record);
    Check(Count(plan, ApplyAction::Kind::kCreate) == 0 && !Find(&gone, "p1_f1") && Skipped(plan, "p1_f1", "REMOVED_HERE"), std::string(entry_kept ? "the record says dropped" : "the record has no entry") + ": the folder is not made again");
    const Json tree = host.Tree();
    const std::map<std::string, std::string> parents = HubParents(tree);
    const std::map<std::string, HubNode> nodes = HubNodes(tree);
    const PublishPlan again = PlanPublish(gone, record, "br0wser1", &parents, &nodes);
    size_t trashes = 0;
    for (const Json& command : again.commands) for (const Json& op : command.Get("ops")->items()) trashes += S(op, "op") == "node.trash";
    Check(trashes >= 1, std::string(entry_kept ? "dropped in the record" : "no entry") + ": the deletion is sent again");
    for (const Json& command : again.commands) Check(host.Command(command), "the Hub takes it");
    Check(host.Nodes().at("p1_f1").parent == "trash", "and the folder is in the Trash");
  }
  g_with_evidence = false;
}


int main() {
  if (std::getenv("CRESCENT_ONLY_REMOVALS")) {  // the removals-without-questions scenarios alone
    AbsenceIsNotRemoval();
    MarkedRemovalsAreNotHeld();
    OwnMarksAndOrphansHere();
    AMarkedParentDoesNotBypassTheHold();
    AMissingProfileIsMadeAgain();
    DisplacedThingsComeBack();
    AStandInSpaceIsNotARealOne();
    UnmarkedAndUnrecordedDeletions();
    AnotherMarkAndNoEvidence();
    APendingDeletionIsNotUndone();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
  }
  WhoMayBeShown();
  NothingChanged();
  AsText();
  AChangeRightAfterAnApply();
  TextChanges();
  ProfileNames();
  Moves();
  TwoProfiles();
  Creates();
  Removals();
  SpaceDeletion();
  AProfileKeptWithNoSpaces();
  MassRemoval();
  Conflicts();
  WhatTheBrowserCannotHold();
  KeptWhole();
  Failures();
  Snoozes();
  SnoozesThatCross();
  SnoozesAndFavorites();
  SnoozesTheBrowserCannotHold();
  ASnoozeFromBefore();
  ARealSpaceHasTheMadeUpHomesId();
  APristineHomeIsNeverMadeASpace();
  AHomeIsNotTrashedByTheBrowserThatStoppedClaimingIt();
  AProfilesLastSpaceNeedsTheHubsTrash();
  AnotherComputerUnpinsAPin();
  OtherDevicesRowsAreNeverActedOn();
  AbsenceIsNotRemoval();
  MarkedRemovalsAreNotHeld();
  OwnMarksAndOrphansHere();
  AMarkedParentDoesNotBypassTheHold();
  AMissingProfileIsMadeAgain();
  DisplacedThingsComeBack();
  AStandInSpaceIsNotARealOne();
  UnmarkedAndUnrecordedDeletions();
  AnotherMarkAndNoEvidence();
  APendingDeletionIsNotUndone();
  for (uint64_t seed : {0x2545f4914f6cdd1dull, 0x9e3779b97f4a7c15ull, 0xd1b54a32d192ed03ull}) Random(seed);
  for (uint64_t seed : {0x2545f4914f6cdd1dull, 0x9e3779b97f4a7c15ull, 0xd1b54a32d192ed03ull}) Random(seed, /*snoozes=*/true);
  for (uint64_t seed : {0x2545f4914f6cdd1dull, 0x9e3779b97f4a7c15ull, 0xd1b54a32d192ed03ull}) Random(seed, /*snoozes=*/false, /*spaces_go=*/true);
  Random(0x2545f4914f6cdd1dull, /*snoozes=*/true, /*spaces_go=*/true);
  for (uint64_t seed : {0x2545f4914f6cdd1dull, 0xd1b54a32d192ed03ull}) Random(seed, /*snoozes=*/false, /*spaces_go=*/true, /*profile_names=*/false, /*held_tabs=*/true);
  for (uint64_t seed : {0x2545f4914f6cdd1dull, 0x9e3779b97f4a7c15ull, 0xd1b54a32d192ed03ull}) Random(seed, /*snoozes=*/false, /*spaces_go=*/true, /*profile_names=*/true);
  g_options = ApplyOptions();
  // More random runs when asked (CRESCENT_APPLY_SEEDS=N): each from a seed of its own.
  if (const char* more = std::getenv("CRESCENT_APPLY_SEEDS")) {
    for (uint64_t i = 1, n = std::strtoull(more, nullptr, 10); i <= n && !g_failures; ++i) {
      Random(0x9e3779b97f4a7c15ull * i + 0x632be59bd9b4e019ull);
      Random(0x9e3779b97f4a7c15ull * i + 0x632be59bd9b4e019ull, /*snoozes=*/true);
      Random(0x9e3779b97f4a7c15ull * i + 0x632be59bd9b4e019ull, /*snoozes=*/false, /*spaces_go=*/true);
    }
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
