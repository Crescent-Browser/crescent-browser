// Copyright 2026 Crescent Authors. MIT License.
// The reducer of protocol v2 (SPEC 6). packages/protocol/src/model.mjs is the reference; vectors/reducer.json and vectors/rebase.json hold both to
// the same results, byte for byte.
#include "native/core/sync/model.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace crescent::sync {
namespace {

constexpr size_t kName = 256, kIcon = 64, kTheme = 64, kUrl = 8192, kTitle = 2048, kValueBytes = 4096;
constexpr size_t kSplitPanes = 4;
constexpr int64_t kRatioTotal = 10000;
constexpr size_t kMaxConflicts = 200;

// `devices` (a device's own label, SPEC 6.10) counts only in a command that says it needs reader version 4.
const std::set<std::string> kCollections = {"settings", "extensions", "shortcuts", "routes", "boosts", "history", "devices"};
const std::set<std::string> kActors = {"user", "import", "sync", "script", "agent"};
const std::set<std::string> kNodeTypes = {"profile", "space", "folder", "pin", "split", "tab"};

bool IdOk(const std::string& s) {
  if (s.empty() || s.size() > 128) return false;
  for (unsigned char c : s) if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  return true;
}
// `root` and `trash` name containers: no node may take them as its id (they stay legal as parent references).
bool NodeIdOk(const std::string& s) { return IdOk(s) && s != "root" && s != "trash"; }
bool PosOk(const std::string& s) {
  if (s.empty() || s.size() > 64) return false;
  const size_t dot = s.find('.');
  const std::string key = s.substr(0, dot);
  auto digit = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z'); };
  if (key.empty() || key.back() == '0') return false;
  for (char c : key) if (!digit(c)) return false;
  if (dot == std::string::npos) return true;
  const std::string suffix = s.substr(dot + 1);
  if (suffix.size() < 4 || suffix.size() > 8) return false;
  for (char c : suffix) if (!digit(c)) return false;
  return true;
}
// today:X / fav:X / archive:X
bool VirtualRef(const std::string& s, std::string* kind, std::string* owner) {
  const size_t colon = s.find(':');
  if (colon == std::string::npos) return false;
  const std::string k = s.substr(0, colon);
  if (k != "today" && k != "fav" && k != "archive") return false;
  const std::string rest = s.substr(colon + 1);
  if (!IdOk(rest)) return false;
  if (kind) *kind = k;
  if (owner) *owner = rest;
  return true;
}
bool ParentRefOk(const std::string& s) {
  if (s.size() > 140) return false;
  return s == "root" || s == "trash" || IdOk(s) || VirtualRef(s, nullptr, nullptr);
}

bool OnlyKeys(const Json& obj, std::initializer_list<const char*> allowed) {
  for (const auto& m : obj.members()) {
    bool found = false;
    for (const char* a : allowed) if (m.first == a) { found = true; break; }
    if (!found) return false;
  }
  return true;
}
bool IsStr(const Json* v, size_t max, size_t min = 0) { return v && v->is_string() && v->as_string().size() >= min && v->as_string().size() <= max; }
bool IsIdStr(const Json* v) { return v && v->is_string() && IdOk(v->as_string()); }
bool IsNodeIdStr(const Json* v) { return v && v->is_string() && NodeIdOk(v->as_string()); }

bool ValidMeta(const Json* m) {
  return m && m->is_object() && OnlyKeys(*m, {"name", "icon", "theme"}) && IsStr(m->Get("name"), kName, 1) &&
         (!m->Has("icon") || IsStr(m->Get("icon"), kIcon)) && (!m->Has("theme") || IsStr(m->Get("theme"), kTheme));
}
// A pin's snooze (SPEC 6.1): when it wakes, in milliseconds since the Unix epoch; after 1970 and before 2100, as the desktop keeps it.
constexpr int64_t kSnoozeBefore = 4102444800000LL;
bool IsSnooze(const Json* v) { return v && v->is_int() && v->as_int() > 0 && v->as_int() < kSnoozeBefore; }
bool ValidContent(const Json* c) {
  return c && c->is_object() && OnlyKeys(*c, {"url", "title", "icon", "snooze"}) && IsStr(c->Get("url"), kUrl) && IsStr(c->Get("title"), kTitle) &&
         (!c->Has("icon") || IsStr(c->Get("icon"), kIcon)) && (!c->Has("snooze") || IsSnooze(c->Get("snooze")));
}
// 64 lower-case hex digits
bool IsHash(const Json* v) {
  if (!v || !v->is_string() || v->as_string().size() != 64) return false;
  for (char ch : v->as_string()) if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false;
  return true;
}
// 32 bytes in canonical base64 (SPEC 2.2): 43 characters and one '=', the last character before it leaving no stray bits
bool IsKey32(const Json* v) {
  if (!v || !v->is_string() || v->as_string().size() != 44) return false;
  const std::string& k = v->as_string();
  auto b64 = [](char ch) { return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '+' || ch == '/'; };
  for (size_t i = 0; i < 42; ++i) if (!b64(k[i])) return false;
  static const std::string kLast = "AEIMQUYcgkosw048";
  return kLast.find(k[42]) != std::string::npos && k[43] == '=';
}

// A layout is a tree (SPEC 6.5): branches with an orientation, children (a member id or another branch) and one ratio per child; the root also names
// the focused member. At most four leaves in all, branches nested at most kSplitDepth deep below the root.
size_t LeafCount(const Json& branch) {
  size_t n = 0;
  for (const Json& c : branch.Get("children")->items()) n += c.is_string() ? 1 : LeafCount(c);
  return n;
}
bool ValidBranch(const Json* b, int depth, bool root) {
  if (!b || !b->is_object()) return false;
  const bool keys = root ? OnlyKeys(*b, {"orientation", "children", "ratios", "focus"}) : OnlyKeys(*b, {"orientation", "children", "ratios"});
  if (!keys) return false;
  const Json* o = b->Get("orientation");
  if (!o || !o->is_string() || (o->as_string() != "horizontal" && o->as_string() != "vertical")) return false;
  const Json* ch = b->Get("children");
  const Json* ra = b->Get("ratios");
  if (!ch || !ch->is_array() || ch->items().size() > kSplitPanes || !ra || !ra->is_array() || ra->items().size() > kSplitPanes) return false;
  for (const Json& r : ra->items()) if (!r.is_int() || r.as_int() < 0 || r.as_int() > 1000000) return false;
  for (const Json& c : ch->items()) {
    if (c.is_string()) { if (!NodeIdOk(c.as_string())) return false; }
    else if (depth >= kSplitDepth || !ValidBranch(&c, depth + 1, false)) return false;
  }
  if (!root) return true;
  const Json* fo = b->Get("focus");
  return fo && (fo->is_null() || IsNodeIdStr(fo));
}
bool ValidLayout(const Json* l) { return ValidBranch(l, 0, true) && LeafCount(*l) <= kSplitPanes; }

int DepthOf(const Json& v) {
  int deepest = 0;
  if (v.is_array()) { for (const Json& i : v.items()) deepest = std::max(deepest, DepthOf(i)); return 1 + deepest; }
  if (v.is_object()) { for (const auto& m : v.members()) deepest = std::max(deepest, DepthOf(m.second)); return 1 + deepest; }
  return 0;
}

// ---- the state budget (SPEC 6.8) ----
int64_t Len(const Json& v) { return static_cast<int64_t>(CanonicalJson(v).size()); }
int64_t NodeBytes(const Node& n) {
  int64_t b = static_cast<int64_t>(n.id.size() + n.type.size() + n.parent.size() + n.pos.size()) + 64;
  if (n.meta) b += Len(*n.meta);
  if (n.content) b += Len(*n.content);
  if (n.layout) b += Len(*n.layout);
  if (n.capture) b += Len(*n.capture);
  if (n.held) b += Len(*n.held);
  return b;
}
int64_t RecordBytes(const std::string& key, const Json& value, const std::string& scope) { return static_cast<int64_t>(key.size() + scope.size()) + Len(value) + 32; }
int64_t TombstoneBytes(const std::string& id) { return static_cast<int64_t>(id.size()) + 4; }
void Resize(State* state, Node* node) {
  const int64_t b = NodeBytes(*node);
  state->bytes += b - node->size;
  node->size = b;
}

struct ParentInfo { std::string kind, owner; bool ok = false; };
ParentInfo ParentKind(const State& state, const std::string& ref) {
  if (ref == "root") return {"root", "", true};
  if (ref == "trash") return {"trash", "", true};
  std::string kind, owner;
  if (VirtualRef(ref, &kind, &owner)) {
    auto it = state.nodes.find(owner);
    const char* want = kind == "fav" ? "profile" : "space";
    if (it != state.nodes.end() && it->second.type == want) return {kind, owner, true};
    return {};
  }
  auto it = state.nodes.find(ref);
  if (it == state.nodes.end()) return {};
  return {it->second.type, it->second.id, true};
}

bool Allowed(const std::string& type, const std::string& kind) {
  static const std::map<std::string, std::set<std::string>> table = {
      {"profile", {"root", "trash"}},
      {"space", {"profile", "trash"}},
      {"folder", {"space", "folder", "archive", "trash"}},
      {"pin", {"space", "folder", "split", "fav", "archive", "trash"}},
      {"tab", {"today", "split", "archive", "trash"}},
      {"split", {"space", "folder", "today", "archive", "trash"}},
  };
  auto it = table.find(type);
  return it != table.end() && it->second.count(kind) > 0;
}

bool IsPage(const std::string& type) { return type == "pin" || type == "tab"; }

// ---- a device's open tabs (SPEC 6.10) ----
// The `held` group a device's open tab gets from an op of its own device: the device from the envelope, never from the op; `at` from the command, for display.
// A command without `at` keeps the time the tab had.
Json HeldNow(const std::string& device, const Json& command, const std::optional<Json>& previous) {
  Json held = Json::MakeObject();
  held.Set("device", device);
  if (const Json* at = command.Get("at")) held.Set("at", *at);
  else if (previous) if (const Json* before = previous->Get("at")) held.Set("at", *before);
  return held;
}
bool HeldBy(const Node& node, const std::string& device) { return node.held && node.held->Get("device")->as_string() == device; }
// Would `device`'s open tabs stay within their limits if `next` took the place of the node `id` ("" for a node that is not there yet)?
// Counts every node, as the reference does: a port may keep counters instead.
bool HeldFits(const State& state, const std::string& device, const std::string& id, const Node& next) {
  size_t count = 1, in_space = 1;
  int64_t bytes = NodeBytes(next);
  for (const auto& kv : state.nodes) {
    const Node& n = kv.second;
    if (!HeldBy(n, device) || n.id == id) continue;
    ++count;
    bytes += n.size;
    if (n.parent == next.parent) ++in_space;
  }
  return count <= kHeldPerDevice && in_space <= kHeldPerSpace && bytes <= kHeldBytesPerDevice;
}
// Removes a node that is a device's open tab. No tombstone: only its own device ever writes it, in deviceSeq order, so no late op can bring it back.
void DropHeld(State* state, const std::string& id) {
  auto it = state->nodes.find(id);
  state->bytes -= it->second.size;
  state->nodes.erase(it);
}

bool ByPos(const Node* a, const Node* b) {
  if (a->pos != b->pos) return a->pos < b->pos;
  return a->id < b->id;
}

}  // namespace

std::string NamedFile(const Node& node) {
  const Json* hash = node.capture ? node.capture->Get("hash") : nullptr;
  return hash && hash->is_string() ? hash->as_string() : std::string();
}

std::vector<const Node*> Children(const State& state, const std::string& parent) {
  std::vector<const Node*> out;
  for (const auto& kv : state.nodes) if (kv.second.parent == parent) out.push_back(&kv.second);
  std::sort(out.begin(), out.end(), ByPos);
  return out;
}

bool ValidCapture(const Json* c) {
  if (!c || !c->is_object() || !OnlyKeys(*c, {"hash", "bytes", "key", "capturedAt", "mode"}) || !IsHash(c->Get("hash")) || !IsKey32(c->Get("key")) || !IsSnooze(c->Get("capturedAt"))) return false;
  const Json* bytes = c->Get("bytes");
  const Json* mode = c->Get("mode");
  return bytes && bytes->is_int() && bytes->as_int() >= 1 && bytes->as_int() <= kBlobBytes && mode && mode->is_string() && (mode->as_string() == "page" || mode->as_string() == "reader");
}

// A device's open tab (SPEC 6.10): which device has it, set by the reducer from the envelope's `device`, and when it last changed it (display only).
bool ValidHeld(const Json* h) {
  if (!h || !h->is_object() || !OnlyKeys(*h, {"device", "at"}) || !IsIdStr(h->Get("device"))) return false;
  const Json* at = h->Get("at");
  return !at || (at->is_int() && at->as_int() >= 0 && at->as_int() <= kMaxSafeInteger);
}

// A device's own label (SPEC 6.10): the name the person sees on the other devices, and the kind of device.
bool ValidDeviceRecord(const Json* v) {
  if (!v || !v->is_object() || !OnlyKeys(*v, {"name", "platform"}) || !IsStr(v->Get("name"), kDeviceName, 1)) return false;
  const Json* platform = v->Get("platform");
  if (!platform) return true;
  if (!platform->is_string()) return false;
  const std::string& p = platform->as_string();
  if (p.empty() || p.size() > 32) return false;
  for (unsigned char c : p) if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
  return true;
}

int64_t RequiredReaderVersion(const Json& command) {
  const Json* ops = command.is_object() ? command.Get("ops") : nullptr;
  if (!ops || !ops->is_array()) return 2;
  int64_t needs = 2;
  for (const Json& op : ops->items()) {
    if (!op.is_object()) continue;
    if (op.Has("hold")) return 4;
    const Json* kind = op.Get("op");
    if (!kind || !kind->is_string()) continue;
    const std::string& name = kind->as_string();
    if (name == "tab.close" || name == "tab.forget") return 4;
    if (name == "collection.put" || name == "collection.delete") {
      const Json* collection = op.Get("collection");
      if (collection && collection->is_string() && collection->as_string() == "devices") return 4;
    }
    if (name == "node.setCapture" || (name == "node.create" && op.Has("capture"))) needs = 3;
  }
  return needs;
}

int64_t RequiredStateReaderVersion(const Json& state) {
  const Json* nodes = state.is_object() ? state.Get("nodes") : nullptr;
  if (!nodes || !nodes->is_array()) return 2;
  for (const Json& n : nodes->items()) if (n.is_object() && n.Has("held")) return 4;
  // The key itself is what a version-3 reader chokes on (an unknown collection), so an empty `devices` counts as much as a full one.
  const Json* collections = state.Get("collections");
  if (collections && collections->is_object() && collections->Has("devices")) return 4;
  for (const Json& n : nodes->items()) if (n.is_object() && n.Has("capture")) return 3;
  return 2;
}

void Measure(State* state) {
  state->bytes = 0;
  for (auto& kv : state->nodes) { kv.second.size = NodeBytes(kv.second); state->bytes += kv.second.size; }
  for (auto& c : state->collections) for (auto& r : c.second) { r.second.size = RecordBytes(r.first, r.second.value, r.second.scope); state->bytes += r.second.size; }
  for (const std::string& t : state->tombstones) state->bytes += TombstoneBytes(t);
}

namespace {

bool CreatesCycle(const State& state, const std::string& id, const std::string& ref) {
  std::string at = ref;
  std::set<std::string> seen;  // the state has no cycle, so this only stops a walk through a state that somehow has one
  for (;;) {
    const ParentInfo info = ParentKind(state, at);
    if (!info.ok || info.owner.empty()) return false;
    if (info.owner == id || !seen.insert(info.owner).second) return true;
    auto it = state.nodes.find(info.owner);
    if (it == state.nodes.end()) return false;
    at = it->second.parent;
  }
}

const Node* FirstMember(const State& state, const std::string& split_id) {
  const Node* first = nullptr;
  for (const auto& kv : state.nodes) {
    if (kv.second.parent != split_id) continue;
    if (!first || ByPos(&kv.second, first)) first = &kv.second;
  }
  return first;
}
// What a split holds, from where it sits: "pin" under a Space or folder, "tab" under Today, whatever it already holds (or "") in the Archive or Trash.
std::string SplitHolds(const State& state, const Node& split) {
  const ParentInfo info = ParentKind(state, split.parent);
  if (info.kind == "space" || info.kind == "folder") return "pin";
  if (info.kind == "today") return "tab";
  const Node* first = FirstMember(state, split.id);
  return first ? first->type : std::string();
}
bool SplitAccepts(const State& state, const std::string& split_id, const std::string& member_type) {
  const std::string holds = SplitHolds(state, state.nodes.at(split_id));
  return holds.empty() || holds == member_type;
}
// Where a page lives decides what it is (SPEC 6.2): the type a pin or tab takes when it is moved under `parent_ref`.
std::string PageTypeFor(const State& state, const ParentInfo& info, const std::string& parent_ref, const std::string& current) {
  if (info.kind == "space" || info.kind == "folder" || info.kind == "fav") return "pin";
  if (info.kind == "today") return "tab";
  if (info.kind == "split") { const std::string holds = SplitHolds(state, state.nodes.at(parent_ref)); return holds.empty() ? current : holds; }
  return current;
}
std::string MembersTypeFor(const std::string& kind) { return (kind == "space" || kind == "folder") ? "pin" : kind == "today" ? "tab" : std::string(); }

}  // namespace

bool ValidateCommand(const Json& c) {
  if (!c.is_object() || !OnlyKeys(c, {"v", "id", "actor", "cause", "at", "ops"})) return false;
  const Json* v = c.Get("v");
  if (!v || !v->is_int() || v->as_int() != 2 || !IsIdStr(c.Get("id"))) return false;
  const Json* actor = c.Get("actor");
  if (!actor || !actor->is_object() || !OnlyKeys(*actor, {"type", "name"})) return false;
  const Json* type = actor->Get("type");
  if (!type || !type->is_string() || !kActors.count(type->as_string())) return false;
  if (actor->Has("name") && !IsStr(actor->Get("name"), 64)) return false;
  if (!IsIdStr(c.Get("cause"))) return false;
  // `at` is a safe integer of milliseconds, 0 to 2^53-1, as the reference checks (Number.isSafeInteger): a parsed command never exceeds it, one built in memory might
  if (const Json* at = c.Get("at")) if (!at->is_int() || at->as_int() < 0 || at->as_int() > kMaxSafeInteger) return false;
  const Json* ops = c.Get("ops");
  return ops && ops->is_array() && !ops->items().empty() && ops->items().size() <= 256;
}

std::vector<int64_t> NormalizeRatios(const std::vector<int64_t>& ratios, size_t count) {
  if (count == 0) return {};
  std::vector<int64_t> weights(ratios.begin(), ratios.begin() + std::min(ratios.size(), count));
  bool bad = weights.size() != count;
  for (int64_t r : weights) if (!(r > 0)) bad = true;
  if (bad) weights.assign(count, 1);
  int64_t sum = 0;
  for (int64_t r : weights) sum += r;
  std::vector<int64_t> scaled(count);
  std::vector<std::pair<int64_t, size_t>> frac;  // (fractional part, index)
  int64_t used = 0;
  for (size_t i = 0; i < count; ++i) {
    scaled[i] = (weights[i] * kRatioTotal) / sum;
    used += scaled[i];
    frac.emplace_back((weights[i] * kRatioTotal) % sum, i);
  }
  std::sort(frac.begin(), frac.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
  int64_t left = kRatioTotal - used;
  for (const auto& f : frac) { if (left <= 0) break; ++scaled[f.second]; --left; }
  return scaled;
}

namespace {

// Reconciles one branch of a layout with the members that exist, depth first; `seen` is shared so each member appears once (first occurrence).
// node is empty when nothing is left, a string Json for a collapsed leaf, or a branch object. A branch whose children changed restarts its weights.
struct Normalized { std::optional<Json> node; bool changed = false; };
std::vector<int64_t> RatiosOf(const Json& branch) {
  std::vector<int64_t> r;
  for (const Json& x : branch.Get("ratios")->items()) r.push_back(x.as_int());
  return r;
}
Json RatiosJson(const std::vector<int64_t>& r) { Json a = Json::MakeArray(); for (int64_t x : r) a.Push(Json(x)); return a; }
Normalized NormalizeBranch(const Json& branch, const std::set<std::string>& members, std::set<std::string>* seen, bool is_root) {
  bool changed = false;
  std::vector<Json> kids;
  for (const Json& c : branch.Get("children")->items()) {
    if (c.is_string()) {
      if (members.count(c.as_string()) && !seen->count(c.as_string())) { seen->insert(c.as_string()); kids.push_back(c); } else changed = true;
    } else {
      Normalized r = NormalizeBranch(c, members, seen, false);
      if (r.changed) changed = true;
      if (!r.node) continue;
      if (r.node->is_string()) changed = true;  // a branch with one child collapsed into it
      kids.push_back(*r.node);
    }
  }
  if (kids.empty()) return {std::nullopt, true};
  bool valid = branch.Get("ratios")->items().size() == branch.Get("children")->items().size();
  for (int64_t r : RatiosOf(branch)) if (!(r > 0)) valid = false;
  const std::vector<int64_t> ratios = NormalizeRatios(changed || !valid ? std::vector<int64_t>() : RatiosOf(branch), kids.size());
  if (kids.size() == 1 && !is_root) return {kids[0], true};
  Json out = Json::MakeObject();
  out.Set("orientation", branch.Get("orientation")->as_string() == "vertical" ? "vertical" : "horizontal");
  Json children = Json::MakeArray();
  for (Json& k : kids) children.Push(std::move(k));
  out.Set("children", std::move(children));
  out.Set("ratios", RatiosJson(ratios));
  return {out, changed};
}
void Leaves(const Json& node, std::vector<std::string>* out) {
  if (node.is_string()) { out->push_back(node.as_string()); return; }
  for (const Json& c : node.Get("children")->items()) Leaves(c, out);
}

void Report(const ApplyObserver* observer, const State& state, ApplyObserver::Change change) {
  if (observer && observer->changed) observer->changed(state, change);
}
// What differs between a node as it was and as it is now (the node's own fields; a node that left, or was made, is reported by its op).
ApplyObserver::Change Differ(const Node& before, const Node& after) {
  ApplyObserver::Change c;
  c.id = after.id;
  c.placement = before.parent != after.parent || before.pos != after.pos;
  c.type = before.type != after.type;
  c.meta = !(before.meta == after.meta);
  c.content = !(before.content == after.content);
  c.layout = !(before.layout == after.layout);
  c.capture = !(before.capture == after.capture);
  c.held = before.held.has_value() != after.held.has_value();
  c.holder = before.held && after.held && !(*before.held == *after.held);
  c.was_parent = before.parent;
  c.was_pos = before.pos;
  return c;
}
bool Changed(const ApplyObserver::Change& c) { return c.placement || c.type || c.meta || c.content || c.layout || c.capture || c.held || c.holder; }
// Reports a node that an op or the normalization may have changed, when it did.
void ReportDiff(const ApplyObserver* observer, const State& state, const Node& before, const Node& after) {
  const ApplyObserver::Change c = Differ(before, after);
  if (Changed(c)) Report(observer, state, c);
}

void NormalizeSplit(State* state, const std::string& id, const ApplyObserver* observer) {
  auto it = state->nodes.find(id);
  if (it == state->nodes.end() || it->second.type != "split") return;
  Node& split = it->second;
  const Node split_before = split;
  const std::vector<const Node*> mem = Children(*state, id);
  std::vector<std::string> ids;
  std::set<std::string> id_set;
  for (const Node* m : mem) { ids.push_back(m->id); id_set.insert(m->id); }
  const Json old = *split.layout;
  std::set<std::string> seen;
  Normalized root = NormalizeBranch(old, id_set, &seen, true);
  Json tree;
  if (root.node) {
    tree = *root.node;
  } else {
    tree = Json::MakeObject();
    tree.Set("orientation", old.Get("orientation")->as_string() == "vertical" ? "vertical" : "horizontal");
    tree.Set("children", Json::MakeArray());
    tree.Set("ratios", Json::MakeArray());
  }
  bool changed = root.changed;
  bool missing = false;
  for (const std::string& m : ids) if (!seen.count(m)) { tree.Get("children")->Push(Json(m)); missing = true; }
  if (missing) changed = true;
  // a root that holds a single branch is that branch
  while (tree.Get("children")->items().size() == 1 && !tree.Get("children")->items()[0].is_string()) { Json inner = tree.Get("children")->items()[0]; tree = inner; changed = false; }  // the promoted branch keeps its own reconciled weights
  const size_t count = tree.Get("children")->items().size();
  bool valid = tree.Get("ratios")->items().size() == count;
  int64_t sum = 0;
  for (int64_t r : RatiosOf(tree)) { if (!(r > 0)) valid = false; sum += r; }
  if (sum != kRatioTotal) valid = false;
  const std::vector<int64_t> ratios = NormalizeRatios(changed || !valid ? std::vector<int64_t>() : RatiosOf(tree), count);
  std::vector<std::string> order;
  Leaves(tree, &order);
  Json layout = Json::MakeObject();
  layout.Set("orientation", tree.Get("orientation")->as_string() == "vertical" ? "vertical" : "horizontal");
  layout.Set("children", *tree.Get("children"));
  layout.Set("ratios", RatiosJson(ratios));
  const Json* focus = old.Get("focus");
  const bool focus_ok = focus && focus->is_string() && std::find(order.begin(), order.end(), focus->as_string()) != order.end();
  layout.Set("focus", focus_ok ? Json(focus->as_string()) : (order.empty() ? Json() : Json(order[0])));
  split.layout = std::move(layout);
  Resize(state, &split);
  ReportDiff(observer, *state, split_before, split);  // (its layout, when normalizing changed it)
  if (split.parent == "trash") return;
  if (order.size() < 2) {
    if (order.size() == 1) {
      Node& only = state->nodes.at(order[0]);
      const std::string was_parent = only.parent, was_pos = only.pos;
      only.parent = split.parent;
      only.pos = split.pos;
      Resize(state, &only);
      Report(observer, *state, {only.id, false, false, true, false, false, was_parent, was_pos});
    }
    const std::string was_parent = split.parent, was_pos = split.pos;
    split.parent = "trash";
    split.pos = "i";
    Resize(state, &split);
    Report(observer, *state, {split.id, false, false, true, false, false, was_parent, was_pos});
  }
}

}  // namespace

// The shape rules of one op, with no state: the reducer uses them on every op it replays, and a device uses them on the ops it is about to author
// (a device must not seal and send an op that every reducer, itself included, will refuse). nullptr: well formed. "UNKNOWN_OP": a name this version
// does not know (replayed ops of this kind are tolerated, authored ones are not).
const char* CheckOpShape(const Json& op, int64_t reader_version) {
  const bool v3 = reader_version >= 3;
  const bool v4 = reader_version >= 4;  // open tabs and device labels count only in a command that says it needs reader version 4
  const Json* kind = op.is_object() ? op.Get("op") : nullptr;
  if (!kind || !kind->is_string()) return "INVALID_OP";
  const std::string& name = kind->as_string();
  auto str = [&](const char* key) { const Json* v = op.Get(key); return v && v->is_string(); };
  auto pos_ok = [&](const char* key) { return str(key) && PosOk(op.Get(key)->as_string()); };
  if (name == "node.create") {
    const bool keys = v4 ? OnlyKeys(op, {"op", "id", "type", "parent", "pos", "meta", "content", "layout", "capture", "hold"})
                    : v3 ? OnlyKeys(op, {"op", "id", "type", "parent", "pos", "meta", "content", "layout", "capture"}) : OnlyKeys(op, {"op", "id", "type", "parent", "pos", "meta", "content", "layout"});
    if (!keys || !IsNodeIdStr(op.Get("id")) || !str("type") ||
        !kNodeTypes.count(op.Get("type")->as_string()) || !str("parent") || !ParentRefOk(op.Get("parent")->as_string()) || !pos_ok("pos")) return "INVALID_OP";
    const std::string type = op.Get("type")->as_string();
    if (op.Has("capture") && (!IsPage(type) || !ValidCapture(op.Get("capture")))) return "INVALID_OP";
    // `hold: true` makes the tab this device's open tab (SPEC 6.10); only a tab
    if (op.Has("hold") && (!op.Get("hold")->is_bool() || !op.Get("hold")->as_bool() || type != "tab")) return "INVALID_OP";
    const bool wants_meta = type == "profile" || type == "space" || type == "folder", wants_content = type == "pin" || type == "tab", wants_layout = type == "split";
    if ((wants_meta ? !ValidMeta(op.Get("meta")) : op.Has("meta")) || (wants_content ? !ValidContent(op.Get("content")) : op.Has("content")) ||
        (wants_layout ? !ValidLayout(op.Get("layout")) : op.Has("layout"))) return "INVALID_OP";
    return nullptr;
  }
  if (name == "node.move") {
    const bool keys = v4 ? OnlyKeys(op, {"op", "id", "parent", "pos", "hold"}) : OnlyKeys(op, {"op", "id", "parent", "pos"});
    const Json* hold = op.Get("hold");
    return (keys && IsNodeIdStr(op.Get("id")) && str("parent") && ParentRefOk(op.Get("parent")->as_string()) && pos_ok("pos") && (!hold || (hold->is_bool() && hold->as_bool()))) ? nullptr : "INVALID_OP";
  }
  if (name == "node.trash") {
    return (OnlyKeys(op, {"op", "id", "pos"}) && IsNodeIdStr(op.Get("id")) && (!op.Has("pos") || pos_ok("pos"))) ? nullptr : "INVALID_OP";
  }
  if (name == "node.purge") return (OnlyKeys(op, {"op", "id"}) && IsNodeIdStr(op.Get("id"))) ? nullptr : "INVALID_OP";
  if (name == "node.setMeta" || name == "node.setContent") {
    const bool meta = name == "node.setMeta";
    return (OnlyKeys(op, {"op", "id", meta ? "meta" : "content"}) && IsNodeIdStr(op.Get("id")) && (meta ? ValidMeta(op.Get("meta")) : ValidContent(op.Get("content")))) ? nullptr : "INVALID_OP";
  }
  if (name == "node.setCapture") {
    if (!v3) return "UNKNOWN_OP";  // what a version-2 reader makes of it
    const Json* capture = op.Get("capture");
    return (OnlyKeys(op, {"op", "id", "capture"}) && IsNodeIdStr(op.Get("id")) && capture && (capture->is_null() || ValidCapture(capture))) ? nullptr : "INVALID_OP";
  }
  if (name == "tab.close") {  // its own device closed one of its open tabs (SPEC 6.10)
    if (!v4) return "UNKNOWN_OP";  // what a version-3 reader makes of it
    return (OnlyKeys(op, {"op", "id"}) && IsNodeIdStr(op.Get("id"))) ? nullptr : "INVALID_OP";
  }
  if (name == "tab.forget") {  // every open tab of one device leaves the lists (SPEC 6.10)
    if (!v4) return "UNKNOWN_OP";
    return (OnlyKeys(op, {"op", "device"}) && IsIdStr(op.Get("device"))) ? nullptr : "INVALID_OP";
  }
  if (name == "split.setLayout") return (OnlyKeys(op, {"op", "id", "layout"}) && IsNodeIdStr(op.Get("id")) && ValidLayout(op.Get("layout"))) ? nullptr : "INVALID_OP";
  if (name == "collection.put" || name == "collection.delete") {
    const bool put = name == "collection.put";
    const Json* collection = op.Get("collection");
    const Json* key = op.Get("key");
    if (!OnlyKeys(op, put ? std::initializer_list<const char*>{"op", "collection", "key", "value", "scope"} : std::initializer_list<const char*>{"op", "collection", "key"}) ||
        !collection || !collection->is_string() || !kCollections.count(collection->as_string()) || !key || !key->is_string() || !KeyAllowed(key->as_string())) return "INVALID_OP";
    const bool devices = collection->as_string() == "devices";
    if (!put) return devices && !v4 ? "INVALID_OP" : nullptr;
    const Json* scope = op.Get("scope");
    if (!op.Has("value") || (scope && !(scope->is_string() && (scope->as_string() == "all" || scope->as_string() == "phones")))) return "INVALID_OP";
    // a device's label (SPEC 6.10): from reader version 4, the shape is fixed and it has no scope. (That only the device itself writes its own is the reducer's rule.)
    if (devices && (!v4 || !ValidDeviceRecord(op.Get("value")) || scope)) return "INVALID_OP";
    std::string canonical;
    try { canonical = CanonicalJson(*op.Get("value")); } catch (const ProtocolError&) { return "INVALID_OP"; }
    // a value sits four levels below the root of the serialized state, so its own nesting is limited more tightly than a command allows
    if (canonical.size() > kValueBytes || DepthOf(*op.Get("value")) > kValueDepth) return "INVALID_OP";
    return nullptr;
  }
  return "UNKNOWN_OP";
}

bool ValidateAuthoredOps(const Json& command) {
  const Json* ops = command.Get("ops");
  if (!ops || !ops->is_array()) return false;
  for (const Json& op : ops->items()) if (CheckOpShape(op)) return false;
  return true;
}

void ApplyCommand(State* state, const Json& command, const ApplyContext& ctx, const ApplyObserver* observer) {
  const std::string command_id = (command.is_object() && command.Get("id") && command.Get("id")->is_string()) ? command.Get("id")->as_string() : "";
  auto note = [&](int index, const std::string& code, std::vector<std::pair<std::string, Json>> extra = {}) {
    if (!ctx.track) return;
    state->conflicts.push_back({ctx.seq, command_id, index, code, std::move(extra)});
    if (state->conflicts.size() > kMaxConflicts) state->conflicts.erase(state->conflicts.begin());
  };
  if (ctx.seq > state->last_seq) state->last_seq = ctx.seq;
  if (!ValidateCommand(command)) { note(-1, "INVALID_COMMAND"); return; }
  std::set<std::string> dirty;
  auto stamp = [&](Node& node, int group, int index) {
    WriteStamp& w = node.writes[group];
    if (ctx.track && w.set && w.device != ctx.device && ctx.base_seq < w.seq) {
      static const char* names[] = {"p", "m", "c", "l", "x"};
      note(index, "CONCURRENT_OVERWRITE", {{"id", Json(node.id)}, {"field", Json(names[group])}});
    }
    w.seq = ctx.seq; w.device = ctx.device; w.set = true;
  };
  auto missing = [&](const std::string& id) { return state->tombstones.count(id) ? "TOMBSTONED" : "NODE_MISSING"; };
  // The ids this command has removed with no tombstone (tab.close, tab.forget; SPEC 6.10): a node made under one of them later in the same command is refused, so that what a reader of the
  // journal learns by comparing the tree before and after the command (a node there only after was made, one there only before was removed) is never ambiguous. (A purge tombstones its ids.)
  std::set<std::string> removed;

  int index = -1;
  for (const Json& op : command.Get("ops")->items()) {
    ++index;
    auto bad = [&](const std::string& code, std::vector<std::pair<std::string, Json>> extra = {}) { note(index, code, std::move(extra)); };
    if (const char* shape_error = CheckOpShape(op, ctx.min_reader_version)) { bad(shape_error); continue; }
    const std::string& name = op.Get("op")->as_string();
    auto idx = [&](const std::string& id) { return std::vector<std::pair<std::string, Json>>{{"id", Json(id)}}; };

    if (name == "node.create") {
      const std::string id = op.Get("id")->as_string(), type = op.Get("type")->as_string(), parent = op.Get("parent")->as_string(), pos = op.Get("pos")->as_string();
      const bool wants_meta = type == "profile" || type == "space" || type == "folder", wants_content = type == "pin" || type == "tab", wants_layout = type == "split";
      const bool hold = op.Has("hold");  // true: CheckOpShape refused anything else, and any type but a tab
      if (hold && !IdOk(ctx.device)) { bad("INVALID_OP"); continue; }  // only a device can hold a tab
      if (state->tombstones.count(id)) { bad("TOMBSTONED", idx(id)); continue; }
      if (state->nodes.count(id)) { bad("ALREADY_EXISTS", idx(id)); continue; }
      if (removed.count(id)) { bad("REMOVED_IN_COMMAND", idx(id)); continue; }  // an open tab this command closed or forgot: its id is not made again in it (SPEC 6.10)
      const ParentInfo info = ParentKind(*state, parent);
      if (!info.ok) { bad("PARENT_MISSING", idx(id)); continue; }
      if (!Allowed(type, info.kind)) { bad("BAD_PARENT_TYPE", idx(id)); continue; }
      // an open tab lives directly under Today (a split under Today included is no place for it); this decides before any split's room does
      if (hold && info.kind != "today") { bad("BAD_PARENT_TYPE", idx(id)); continue; }
      if (info.kind == "split" && !SplitAccepts(*state, parent, type)) { bad("BAD_PARENT_TYPE", idx(id)); continue; }
      if (info.kind == "split" && Children(*state, parent).size() >= kSplitPanes) { bad("SPLIT_FULL", idx(id)); continue; }
      Node node;
      node.id = id; node.type = type; node.parent = parent; node.pos = pos;
      if (wants_meta) node.meta = *op.Get("meta");
      if (wants_content) node.content = *op.Get("content");
      if (wants_layout) node.layout = *op.Get("layout");
      if (op.Has("capture")) node.capture = *op.Get("capture");
      if (hold) node.held = HeldNow(ctx.device, command, std::nullopt);
      node.writes[0] = {ctx.seq, ctx.device, true};
      if (node.held && !HeldFits(*state, ctx.device, std::string(), node)) { bad("OPEN_TABS_FULL", idx(id)); continue; }
      if (state->bytes + NodeBytes(node) > kStateBudget) { bad("STATE_FULL", idx(id)); continue; }
      Node& stored = state->nodes.emplace(id, std::move(node)).first->second;
      Resize(state, &stored);
      {
        ApplyObserver::Change made;
        made.id = id;
        made.created = made.placement = true;
        made.capture = stored.capture.has_value();
        made.held = stored.held.has_value();
        made.meta = stored.meta.has_value();
        made.content = stored.content.has_value();
        made.layout = stored.layout.has_value();
        made.type = true;
        Report(observer, *state, made);
      }
      if (info.kind == "split") dirty.insert(parent);
      if (wants_layout) dirty.insert(id);
    } else if (name == "node.move") {
      const std::string id = op.Get("id")->as_string(), parent = op.Get("parent")->as_string(), pos = op.Get("pos")->as_string();
      const bool hold = op.Has("hold");  // true: CheckOpShape refused anything else
      if (hold && !IdOk(ctx.device)) { bad("INVALID_OP"); continue; }  // only a device can hold a tab
      auto it = state->nodes.find(id);
      if (it == state->nodes.end()) { bad(missing(id), idx(id)); continue; }
      Node& node = it->second;
      if (node.held && !HeldBy(node, ctx.device)) { bad("NOT_OWNER", idx(id)); continue; }  // another device's open tab is shown, never moved (SPEC 6.10)
      const ParentInfo info = ParentKind(*state, parent);
      if (!info.ok) { bad("PARENT_MISSING", idx(id)); continue; }
      const bool is_page = node.type == "pin" || node.type == "tab";
      if (hold && !is_page) { bad("WRONG_TYPE", idx(id)); continue; }
      const std::string new_type = is_page ? PageTypeFor(*state, info, parent, node.type) : node.type;
      if (!Allowed(new_type, info.kind)) { bad("BAD_PARENT_TYPE", idx(id)); continue; }
      // An open tab stays one only directly under Today; `hold` makes a page one only there. Its own device may not put it into a split under Today
      // (a split's tabs are shared, SPEC 6.10); anywhere else (a Space, a folder, Favorites, the Archive, the Trash) it stops being one.
      if (hold && info.kind != "today") { bad("BAD_PARENT_TYPE", idx(id)); continue; }
      if (node.held && info.kind == "split" && ParentKind(*state, state->nodes.at(parent).parent).kind == "today") { bad("BAD_PARENT_TYPE", idx(id)); continue; }  // only a split that sits under Today
      if (parent == id || CreatesCycle(*state, id, parent)) { bad("CYCLE", idx(id)); continue; }
      if (info.kind == "split" && parent != node.parent && Children(*state, parent).size() >= kSplitPanes) { bad("SPLIT_FULL", idx(id)); continue; }
      auto old = state->nodes.find(node.parent);
      if (old != state->nodes.end() && old->second.type == "split") dirty.insert(old->first);
      if (info.kind == "split") dirty.insert(parent);
      std::optional<Json> held;
      if (info.kind == "today" && (hold || node.held)) held = HeldNow(ctx.device, command, node.held);
      {
        Node trial = node;
        trial.parent = parent; trial.pos = pos; trial.type = new_type; trial.held = held;
        if (held && !HeldFits(*state, ctx.device, id, trial)) { bad("OPEN_TABS_FULL", idx(id)); continue; }
        const int64_t delta = NodeBytes(trial) - node.size;
        const bool touches_split = info.kind == "split" || node.type == "split";  // normalization follows, and may grow a layout
        if (touches_split ? state->bytes + std::max<int64_t>(delta, 0) > kStateBudget : (delta > 0 && state->bytes + delta > kStateBudget)) { bad("STATE_FULL", idx(id)); continue; }
      }
      stamp(node, 0, index);
      const Node before = node;
      node.parent = parent;
      node.pos = pos;
      node.type = new_type;
      node.held = std::move(held);
      std::vector<std::pair<std::string, Node>> retyped;  // the pages of a split that took another kind of parent: (id, as they were)
      if (node.type == "split") {
        const std::string want = MembersTypeFor(info.kind);
        if (!want.empty()) {
          std::vector<std::string> member_ids;
          for (const Node* m : Children(*state, node.id)) member_ids.push_back(m->id);
          for (const std::string& mid : member_ids) {
            Node& m = state->nodes.at(mid);
            retyped.emplace_back(mid, m);
            m.type = want;
            Resize(state, &m);
          }
        }
        dirty.insert(node.id);  // a split rescued from the Trash is normalized again
      }
      Resize(state, &node);
      ReportDiff(observer, *state, before, node);
      for (const auto& [mid, was] : retyped) ReportDiff(observer, *state, was, state->nodes.at(mid));
    } else if (name == "node.trash") {
      const std::string id = op.Get("id")->as_string();
      auto it = state->nodes.find(id);
      if (it == state->nodes.end()) { bad(missing(id), idx(id)); continue; }
      Node& node = it->second;
      if (node.held && !HeldBy(node, ctx.device)) { bad("NOT_OWNER", idx(id)); continue; }
      auto old = state->nodes.find(node.parent);
      if (old != state->nodes.end() && old->second.type == "split") dirty.insert(old->first);
      {
        Node trial = node;
        trial.parent = "trash"; trial.pos = op.Has("pos") ? op.Get("pos")->as_string() : "i";
        trial.held.reset();
        const int64_t delta = NodeBytes(trial) - node.size;
        if (delta > 0 && state->bytes + delta > kStateBudget) { bad("STATE_FULL", idx(id)); continue; }
      }
      stamp(node, 0, index);
      const Node before = node;
      node.parent = "trash";
      node.pos = op.Has("pos") ? op.Get("pos")->as_string() : "i";
      node.held.reset();  // its own device trashed it: it is a page in the Trash like any other
      Resize(state, &node);
      ReportDiff(observer, *state, before, node);
    } else if (name == "node.purge") {
      const std::string id = op.Get("id")->as_string();
      auto it = state->nodes.find(id);
      if (it == state->nodes.end()) { bad(missing(id), idx(id)); continue; }
      if (it->second.parent != "trash") { bad("NOT_IN_TRASH", idx(id)); continue; }
      std::set<std::string> doomed = {id};
      for (bool grew = true; grew;) {
        grew = false;
        for (const auto& kv : state->nodes) {
          if (doomed.count(kv.first)) continue;
          const ParentInfo info = ParentKind(*state, kv.second.parent);
          if (info.ok && !info.owner.empty() && doomed.count(info.owner)) { doomed.insert(kv.first); grew = true; }
        }
      }
      for (const std::string& d : doomed) {
        state->bytes -= state->nodes.at(d).size;
        state->nodes.erase(d);
        if (state->tombstones.insert(d).second) state->bytes += TombstoneBytes(d);
        dirty.erase(d);
        Report(observer, *state, {d, false, true, false, false, false, std::string(), std::string()});
      }
    } else if (name == "node.setMeta" || name == "node.setContent") {
      const bool meta = name == "node.setMeta";
      const std::string id = op.Get("id")->as_string();
      auto it = state->nodes.find(id);
      if (it == state->nodes.end()) { bad(missing(id), idx(id)); continue; }
      Node& node = it->second;
      const bool fits = meta ? (node.type == "profile" || node.type == "space" || node.type == "folder") : (node.type == "pin" || node.type == "tab");
      if (!fits) { bad("WRONG_TYPE", idx(id)); continue; }
      if (node.held && !HeldBy(node, ctx.device)) { bad("NOT_OWNER", idx(id)); continue; }  // setMeta never gets here: only a tab is held, and a tab has no meta
      Node trial = node;
      if (meta) trial.meta = *op.Get("meta"); else trial.content = *op.Get("content");
      if (trial.held) trial.held = HeldNow(ctx.device, command, node.held);  // its holder changed it just now
      if (trial.held && !HeldFits(*state, ctx.device, id, trial)) { bad("OPEN_TABS_FULL", idx(id)); continue; }
      const int64_t delta = NodeBytes(trial) - node.size;
      if (delta > 0 && state->bytes + delta > kStateBudget) { bad("STATE_FULL", idx(id)); continue; }
      stamp(node, meta ? 1 : 2, index);
      const Node before = node;
      if (meta) node.meta = *op.Get("meta"); else node.content = *op.Get("content");
      node.held = std::move(trial.held);
      Resize(state, &node);
      ReportDiff(observer, *state, before, node);
    } else if (name == "node.setCapture") {
      const std::string id = op.Get("id")->as_string();
      auto it = state->nodes.find(id);
      if (it == state->nodes.end()) { bad(missing(id), idx(id)); continue; }
      Node& node = it->second;
      if (!IsPage(node.type)) { bad("WRONG_TYPE", idx(id)); continue; }
      if (node.held && !HeldBy(node, ctx.device)) { bad("NOT_OWNER", idx(id)); continue; }
      const Json* capture = op.Get("capture");
      Node trial = node;
      if (trial.held) trial.held = HeldNow(ctx.device, command, node.held);  // its holder changed it just now
      if (capture->is_null()) trial.capture.reset(); else trial.capture = *capture;
      if (trial.held && !HeldFits(*state, ctx.device, id, trial)) { bad("OPEN_TABS_FULL", idx(id)); continue; }
      const int64_t delta = NodeBytes(trial) - node.size;
      if (delta > 0 && state->bytes + delta > kStateBudget) { bad("STATE_FULL", idx(id)); continue; }
      stamp(node, 4, index);
      const Node before = node;
      node.capture = trial.capture;
      node.held = std::move(trial.held);
      Resize(state, &node);
      ReportDiff(observer, *state, before, node);
    } else if (name == "split.setLayout") {
      const std::string id = op.Get("id")->as_string();
      auto it = state->nodes.find(id);
      if (it == state->nodes.end()) { bad(missing(id), idx(id)); continue; }
      Node& node = it->second;
      if (node.type != "split") { bad("WRONG_TYPE", idx(id)); continue; }
      {
        Node trial = node;
        trial.layout = *op.Get("layout");
        const int64_t delta = NodeBytes(trial) - node.size;
        if (state->bytes + std::max<int64_t>(delta, 0) > kStateBudget) { bad("STATE_FULL", idx(id)); continue; }
      }
      stamp(node, 3, index);
      const Node before = node;
      node.layout = *op.Get("layout");
      Resize(state, &node);
      ReportDiff(observer, *state, before, node);
      dirty.insert(id);
    } else if (name == "collection.put") {
      const Json* collection = op.Get("collection");
      const Json* key = op.Get("key");
      const Json* scope = op.Get("scope");
      // only a device writes its own label (SPEC 6.10)
      if (collection->as_string() == "devices" && key->as_string() != ctx.device) { bad("NOT_OWNER", {{"collection", *collection}, {"key", *key}}); continue; }
      auto& map = state->collections[collection->as_string()];
      auto earlier = map.find(key->as_string());
      const std::string scope_text = scope ? scope->as_string() : "";
      const int64_t added = RecordBytes(key->as_string(), *op.Get("value"), scope_text);
      const int64_t before = earlier == map.end() ? 0 : earlier->second.size;
      if (added - before > 0 && state->bytes + added - before > kStateBudget) { bad("STATE_FULL", {{"collection", *collection}, {"key", *key}}); continue; }
      if (ctx.track && earlier != map.end() && earlier->second.device != ctx.device && ctx.base_seq < earlier->second.seq)
        note(index, "CONCURRENT_OVERWRITE", {{"collection", *collection}, {"key", *key}});
      CollectionRecord rec;
      rec.value = *op.Get("value");
      rec.scope = scope_text;
      rec.seq = ctx.seq; rec.device = ctx.device; rec.size = added;
      state->bytes += added - before;
      map[key->as_string()] = std::move(rec);
    } else if (name == "collection.delete") {
      const Json* collection = op.Get("collection");
      const Json* key = op.Get("key");
      auto it = state->collections.find(collection->as_string());
      if (it != state->collections.end()) {
        auto rec = it->second.find(key->as_string());
        if (rec != it->second.end()) { state->bytes -= rec->second.size; it->second.erase(rec); }
      }
    } else if (name == "tab.close") {
      // its own device closed one of its open tabs (SPEC 6.10): it leaves the lists the other devices show. Never a tab of another device.
      const std::string id = op.Get("id")->as_string();
      auto it = state->nodes.find(id);
      if (it == state->nodes.end()) { bad(missing(id), idx(id)); continue; }
      if (!it->second.held) { bad("WRONG_TYPE", idx(id)); continue; }
      if (!HeldBy(it->second, ctx.device)) { bad("NOT_OWNER", idx(id)); continue; }
      DropHeld(state, id);
      removed.insert(id);
      ApplyObserver::Change closed;
      closed.id = id;
      closed.removed = true;
      closed.closed_by = ctx.device;
      Report(observer, *state, closed);
    } else if (name == "tab.forget") {
      // every open tab of `device` leaves the lists (SPEC 6.10): a device that stops sharing them, or one that was revoked or has long been silent
      const std::string device = op.Get("device")->as_string();
      std::vector<std::string> doomed;
      for (const auto& kv : state->nodes) if (HeldBy(kv.second, device)) doomed.push_back(kv.first);
      for (const std::string& id : doomed) {
        DropHeld(state, id);
        removed.insert(id);
        Report(observer, *state, {id, false, true, false, false, false, std::string(), std::string()});
      }
    } else {
      bad("UNKNOWN_OP");
    }
  }
  for (const std::string& id : dirty) NormalizeSplit(state, id, observer);
}

Json SerializeState(const State& state) {
  Json out = Json::MakeObject();
  out.Set("v", 2);
  Json nodes = Json::MakeArray();
  for (const auto& kv : state.nodes) {  // std::map: by id
    const Node& n = kv.second;
    Json o = Json::MakeObject();
    o.Set("id", n.id); o.Set("type", n.type); o.Set("parent", n.parent); o.Set("pos", n.pos);
    if (n.meta) o.Set("meta", *n.meta);
    if (n.content) o.Set("content", *n.content);
    if (n.layout) o.Set("layout", *n.layout);
    if (n.capture) o.Set("capture", *n.capture);
    if (n.held) o.Set("held", *n.held);
    nodes.Push(std::move(o));
  }
  out.Set("nodes", std::move(nodes));
  Json collections = Json::MakeObject();
  for (const auto& c : state.collections) {
    if (c.second.empty()) continue;
    Json entries = Json::MakeObject();
    for (const auto& r : c.second) {
      Json e = Json::MakeObject();
      e.Set("value", r.second.value);
      if (!r.second.scope.empty()) e.Set("scope", r.second.scope);
      entries.Set(r.first, std::move(e));
    }
    collections.Set(c.first, std::move(entries));
  }
  out.Set("collections", std::move(collections));
  Json tombs = Json::MakeArray();
  for (const std::string& t : state.tombstones) tombs.Push(Json(t));
  out.Set("tombstones", std::move(tombs));
  return out;
}

void ValidateSerializedState(const Json& s) {
  auto bad = [](const char* why) { throw ProtocolError("BAD_SNAPSHOT", std::string("state: ") + why); };
  if (!s.is_object() || !s.Get("v") || !s.Get("v")->is_int() || s.Get("v")->as_int() != 2 || !s.Get("nodes") || !s.Get("nodes")->is_array() || !s.Get("collections") ||
      !s.Get("collections")->is_object() || !s.Get("tombstones") || !s.Get("tombstones")->is_array()) bad("shape");
  std::set<std::string> ids;
  for (const Json& n : s.Get("nodes")->items()) {
    if (!n.is_object() || !IsNodeIdStr(n.Get("id")) || !n.Get("type") || !n.Get("type")->is_string() || !kNodeTypes.count(n.Get("type")->as_string()) || !n.Get("parent") || !n.Get("parent")->is_string() ||
        !ParentRefOk(n.Get("parent")->as_string()) || !n.Get("pos") || !n.Get("pos")->is_string() || !PosOk(n.Get("pos")->as_string()) || !ids.insert(n.Get("id")->as_string()).second) bad("node");
    const std::string type = n.Get("type")->as_string();
    const bool wants_meta = type == "profile" || type == "space" || type == "folder", wants_content = type == "pin" || type == "tab", wants_layout = type == "split";
    if (wants_meta ? !ValidMeta(n.Get("meta")) : n.Has("meta")) bad("node meta");
    if (wants_content ? !ValidContent(n.Get("content")) : n.Has("content")) bad("node content");
    if (wants_layout ? !ValidLayout(n.Get("layout")) : n.Has("layout")) bad("node layout");
    if (n.Has("capture") && (!IsPage(type) || !ValidCapture(n.Get("capture")))) bad("node capture");
    if (n.Has("held") && (type != "tab" || n.Get("parent")->as_string().rfind("today:", 0) != 0 || !ValidHeld(n.Get("held")))) bad("node held");
  }
  for (const auto& c : s.Get("collections")->members()) {
    if (!kCollections.count(c.first) || !c.second.is_object()) bad("collection");
    for (const auto& e : c.second.members()) {
      const Json* scope = e.second.Get("scope");
      if (!KeyAllowed(e.first) || !e.second.is_object() || !e.second.Has("value") || (scope && !(scope->is_string() && (scope->as_string() == "all" || scope->as_string() == "phones")))) bad("collection entry");
    }
    // a device's label (SPEC 6.10): the shape is fixed and it has no scope
    if (c.first == "devices") for (const auto& e : c.second.members()) if (!ValidDeviceRecord(e.second.Get("value")) || e.second.Has("scope")) bad("device label");
  }
  for (const Json& t : s.Get("tombstones")->items()) if (!IsNodeIdStr(&t) || ids.count(t.as_string())) bad("tombstone");
  // relationships a valid command stream could produce: every parent exists and may hold its child, no cycles, splits hold what their place says
  std::map<std::string, std::pair<std::string, std::string>> by_id;  // id -> (type, parent)
  for (const Json& n : s.Get("nodes")->items()) by_id[n.Get("id")->as_string()] = {n.Get("type")->as_string(), n.Get("parent")->as_string()};
  auto kind_of = [&](const std::string& ref, std::string* owner) -> std::string {  // "" when the reference does not resolve
    if (ref == "root" || ref == "trash") { owner->clear(); return ref; }
    std::string kind, who;
    if (VirtualRef(ref, &kind, &who)) {
      auto it = by_id.find(who);
      if (it == by_id.end() || it->second.first != (kind == "fav" ? "profile" : "space")) return std::string();
      *owner = who;
      return kind;
    }
    auto it = by_id.find(ref);
    if (it == by_id.end()) return std::string();
    *owner = ref;
    return it->second.first;
  };
  std::set<std::string> acyclic;
  for (const auto& kv : by_id) {
    std::string owner;
    const std::string kind = kind_of(kv.second.second, &owner);
    if (kind.empty() || !Allowed(kv.second.first, kind)) bad("parent");
    // no cycle, however deep the tree: walk up until a node already known to reach the root, or a node seen on this walk
    std::set<std::string> walk;
    for (std::string at = kv.first; !acyclic.count(at);) {
      if (!walk.insert(at).second) bad("cycle");
      std::string up_owner;
      const std::string up_kind = kind_of(by_id.at(at).second, &up_owner);
      if (up_kind.empty() || up_owner.empty()) break;
      at = up_owner;
    }
    acyclic.insert(walk.begin(), walk.end());
    if (kind == "split") {
      std::string split_parent_owner;
      const std::string holds_kind = kind_of(by_id.at(owner).second, &split_parent_owner);
      if (((holds_kind == "space" || holds_kind == "folder") && kv.second.first != "pin") || (holds_kind == "today" && kv.second.first != "tab")) bad("split member");
    }
  }
  // the same limits the reducer applies to what it accepts
  int64_t size = 0;
  for (const auto& c : s.Get("collections")->members()) {
    for (const auto& e : c.second.members()) {
      const Json& value = *e.second.Get("value");
      std::string canonical;
      try { canonical = CanonicalJson(value); } catch (const ProtocolError&) { bad("collection value"); }
      if (canonical.size() > kValueBytes || DepthOf(value) > kValueDepth) bad("collection value");
      const Json* scope = e.second.Get("scope");
      size += static_cast<int64_t>(e.first.size() + (scope ? scope->as_string().size() : 0) + canonical.size()) + 32;
    }
  }
  struct DeviceTabs { size_t count = 0; int64_t bytes = 0; std::map<std::string, size_t> spaces; };
  std::map<std::string, DeviceTabs> held;  // each device's open tabs (SPEC 6.10)
  for (const Json& n : s.Get("nodes")->items()) {
    int64_t node_bytes = static_cast<int64_t>(n.Get("id")->as_string().size() + n.Get("type")->as_string().size() + n.Get("parent")->as_string().size() + n.Get("pos")->as_string().size()) + 64;
    for (const char* g : {"meta", "content", "layout", "capture", "held"}) if (const Json* grp = n.Get(g)) node_bytes += static_cast<int64_t>(CanonicalJson(*grp).size());
    size += node_bytes;
    if (const Json* h = n.Get("held")) {
      DeviceTabs& d = held[h->Get("device")->as_string()];
      ++d.count; d.bytes += node_bytes; ++d.spaces[n.Get("parent")->as_string()];
    }
  }
  for (const auto& kv : held) {
    bool crowded = kv.second.count > kHeldPerDevice || kv.second.bytes > kHeldBytesPerDevice;
    for (const auto& sp : kv.second.spaces) if (sp.second > kHeldPerSpace) crowded = true;
    if (crowded) bad("open tabs over their limits");
  }
  for (const Json& t : s.Get("tombstones")->items()) size += static_cast<int64_t>(t.as_string().size()) + 4;
  if (size > kStateBudget + kStateSlack) bad("over the state budget");
}

State LoadState(const Json& s, int64_t up_to) {
  ValidateSerializedState(s);
  State state;
  state.last_seq = up_to;
  if (const Json* nodes = s.Get("nodes")) {
    for (const Json& n : nodes->items()) {
      Node node;
      node.id = n.Get("id")->as_string(); node.type = n.Get("type")->as_string(); node.parent = n.Get("parent")->as_string(); node.pos = n.Get("pos")->as_string();
      if (const Json* m = n.Get("meta")) node.meta = *m;
      if (const Json* c = n.Get("content")) node.content = *c;
      if (const Json* l = n.Get("layout")) node.layout = *l;
      if (const Json* x = n.Get("capture")) node.capture = *x;
      if (const Json* h = n.Get("held")) node.held = *h;
      state.nodes.emplace(node.id, std::move(node));
    }
  }
  if (const Json* collections = s.Get("collections")) {
    for (const auto& c : collections->members()) {
      for (const auto& e : c.second.members()) {
        CollectionRecord rec;
        rec.value = *e.second.Get("value");
        if (const Json* sc = e.second.Get("scope")) rec.scope = sc->as_string();
        state.collections[c.first][e.first] = std::move(rec);
      }
    }
  }
  if (const Json* t = s.Get("tombstones")) for (const Json& id : t->items()) state.tombstones.insert(id.as_string());
  Measure(&state);
  return state;
}

}  // namespace crescent::sync
