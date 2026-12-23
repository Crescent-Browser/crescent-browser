// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/removals.h"

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include "native/core/sync/json.h"
#include "native/core/sync/pos.h"
#include "native/core/sync/publisher.h"

namespace crescent::sync {
namespace {

constexpr char kMarkPrefix[] = "rmark";
constexpr size_t kMarkPrefixSize = sizeof(kMarkPrefix) - 1;
constexpr size_t kMinIdBytes = 10, kMaxIdBytes = 29;  // 5 + 2n + 1 is longer than a made position's 24-character key from 10 bytes, and at most the 64 a position may have at 29

bool IdChar(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }
int Nibble(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? 10 + (c - 'a') : -1; }

std::string StrOf(const Json& o, const char* key) {
  const Json* v = o.Get(key);
  return v && v->is_string() ? v->as_string() : std::string();
}
std::set<std::string> IdsOf(const Json& o, const char* key) {
  std::set<std::string> out;
  const Json* list = o.Get(key);
  if (!list || !list->is_array()) return out;
  for (const Json& id : list->items()) {
    if (id.is_string()) out.insert(id.as_string());
  }
  return out;
}

}  // namespace

std::string MakeRemovalPos(const std::string& deletion_id) {
  if (deletion_id.empty() || deletion_id.size() > kMaxIdBytes) return std::string();
  for (char c : deletion_id) {
    if (!IdChar(c)) return std::string();
  }
  std::string bytes = deletion_id;
  bytes.resize(std::max(bytes.size(), kMinIdBytes), '\0');  // (padded with NULs, which no id has: ReadRemovalPos strips them)
  static const char kHex[] = "0123456789abcdef";
  std::string pos = kMarkPrefix;
  for (unsigned char c : bytes) {
    pos += kHex[c >> 4];
    pos += kHex[c & 15];
  }
  pos += 'z';  // (a key never ends in 0, and the bytes may)
  return pos;
}

std::optional<std::string> ReadRemovalPos(const std::string& pos) {
  if (pos.size() < kMarkPrefixSize + 2 * kMinIdBytes + 1 || pos.size() > kMarkPrefixSize + 2 * kMaxIdBytes + 1) return std::nullopt;
  if (pos.compare(0, kMarkPrefixSize, kMarkPrefix) != 0 || pos.back() != 'z') return std::nullopt;
  const size_t digits = pos.size() - kMarkPrefixSize - 1;
  if (digits % 2 != 0) return std::nullopt;
  std::string id;
  for (size_t i = 0; i < digits; i += 2) {
    const int hi = Nibble(pos[kMarkPrefixSize + i]), lo = Nibble(pos[kMarkPrefixSize + i + 1]);
    if (hi < 0 || lo < 0) return std::nullopt;
    id += static_cast<char>((hi << 4) | lo);
  }
  while (!id.empty() && id.back() == '\0') id.pop_back();
  if (id.empty()) return std::nullopt;
  for (char c : id) {
    if (!IdChar(c)) return std::nullopt;
  }
  return id;
}

std::string WatchesToJson(const std::vector<RemovalWatch>& watches) {
  Json list = Json::MakeArray();
  for (const RemovalWatch& w : watches) {
    Json one = Json::MakeObject();
    one.Set("root", w.root);
    one.Set("deletion", w.deletion);
    one.Set("profile", w.profile);
    Json chain = Json::MakeArray();
    for (const std::string& id : w.chain) chain.Push(Json(id));
    one.Set("chain", std::move(chain));
    if (w.at) one.Set("at", w.at);
    if (w.in_trash) one.Set("inTrash", 1);
    Json went = Json::MakeArray();
    for (const std::string& id : w.went) went.Push(Json(id));
    one.Set("went", std::move(went));
    list.Push(std::move(one));
  }
  return CanonicalJson(list, 64);
}

std::vector<RemovalWatch> WatchesFromJson(const std::string& text) {
  std::vector<RemovalWatch> out;
  try {
    const Json list = ParseJson(text);
    if (!list.is_array()) return out;
    for (const Json& one : list.items()) {
      if (!one.is_object()) continue;
      RemovalWatch w;
      w.root = StrOf(one, "root");
      w.deletion = StrOf(one, "deletion");
      w.profile = StrOf(one, "profile");
      if (const Json* chain = one.Get("chain"); chain && chain->is_array()) for (const Json& id : chain->items()) if (id.is_string()) w.chain.push_back(id.as_string());
      if (const Json* at = one.Get("at"); at && at->is_int()) w.at = at->as_int();
      if (const Json* seen = one.Get("inTrash"); seen && seen->is_int() && seen->as_int() == 1) w.in_trash = true;
      w.went = IdsOf(one, "went");
      if (!w.root.empty() && !w.deletion.empty() && !w.profile.empty()) out.push_back(std::move(w));
    }
  } catch (...) {
    out.clear();
  }
  return out;
}

RemovalEvidence RemovalEvidenceOf(const Json& tree) {
  RemovalEvidence out;
  try {
    const Json* evidence = tree.Get("evidence");
    if (!evidence || !evidence->is_object()) return out;
    out.hidden = IdsOf(*evidence, "hidden");
    out.purged = IdsOf(*evidence, "purged");
    out.closed = IdsOf(*evidence, "closed");
    out.known = true;
  } catch (...) {
    out = RemovalEvidence();
  }
  return out;
}

RemovalEvidence RemovalEvidenceOfAnswer(const std::string& tree_answer) {
  try {
    const Json answer = ParseJson(tree_answer);  // kept in a variable: a member of a temporary is freed with it
    const Json* ok = answer.is_object() ? answer.Get("ok") : nullptr;
    if (!ok || !ok->is_bool() || !ok->as_bool()) return RemovalEvidence();
    return RemovalEvidenceOf(answer);
  } catch (...) {
    return RemovalEvidence();
  }
}


// ---- Strangers (publisher.h: RescueIndex) ----

namespace {
bool IsPage(const HubNode& node) { return node.type == "pin" || node.type == "split"; }
bool Held(const HubNode& node) { return node.type == "tab" || !node.held_device.empty(); }
std::string Hex16(uint64_t v) {
  static const char kHex[] = "0123456789abcdef";
  std::string out(16, '0');
  for (int i = 15; i >= 0; --i, v >>= 4) out[static_cast<size_t>(i)] = kHex[v & 15];
  return out;
}
Json CommandOf(Json ops) {
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  actor.Set("name", "browser");
  Json command = Json::MakeObject();
  command.Set("actor", std::move(actor));
  command.Set("ops", std::move(ops));
  return command;
}
}  // namespace

RescueIndex::RescueIndex(const std::map<std::string, HubNode>& t) : tree(&t) {
  for (const auto& [id, node] : t) kids[node.parent].push_back(id);
  for (auto& [parent, list] : kids) {
    std::sort(list.begin(), list.end(), [&t](const std::string& a, const std::string& b) {
      const HubNode &x = t.at(a), &y = t.at(b);
      return x.pos != y.pos ? x.pos < y.pos : a < b;
    });
  }
}
const std::vector<std::string>& RescueIndex::Kids(const std::string& key) const {
  static const std::vector<std::string> kNone;
  const auto found = kids.find(key);
  return found != kids.end() ? found->second : kNone;
}
bool RescueIndex::Live(const std::string& id) const {
  std::string at = id;
  for (size_t step = 0; step <= tree->size(); ++step) {
    const auto node = tree->find(at);
    if (node == tree->end()) return false;
    const std::string& up = node->second.parent;
    if (up == "trash") return false;
    if (up == "root") return true;
    const size_t colon = up.find(':');
    at = colon == std::string::npos ? up : up.substr(colon + 1);
  }
  return false;
}

std::string RescuedFolderId(const std::string& folder, const std::string& deletion) {
  uint64_t h = 1469598103934665603ull;  // FNV-1a: a fixed function, the same on every computer
  for (const char c : folder + "/" + deletion) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
  return "rf-" + Hex16(h);
}

std::vector<std::string> StrangersUnder(const RescueIndex& index, const std::string& root, const std::function<bool(const std::string&)>& known, std::set<std::string>* visited) {
  std::vector<std::string> out;
  std::vector<std::string> stack = {root};
  while (!stack.empty()) {
    const std::string at = stack.back();
    stack.pop_back();
    for (const std::string& kid : index.Kids(at)) {
      const HubNode& node = index.tree->at(kid);
      if (Held(node) || (node.type != "pin" && node.type != "folder" && node.type != "split")) continue;
      bool mine = known(kid);
      if (node.type == "split" && !mine) {  // a split the person had holds a page of theirs
        for (const std::string& page : index.Kids(kid)) mine = mine || known(page);
      }
      if (mine) {
        if (visited) visited->insert(kid);
        stack.push_back(kid);
      } else {
        out.push_back(kid);
      }
    }
  }
  return out;
}

std::string RescuePlace(const RescueIndex& index, bool root_is_space, const std::string& profile, const std::vector<std::string>& chain, const std::set<std::string>& excluded, const std::string& root) {
  const auto usable = [&](const std::string& id) {
    const auto node = index.tree->find(id);
    return node != index.tree->end() && id != root && !excluded.count(id) && index.Live(id);
  };
  if (root_is_space) {
    for (const std::string& id : index.Kids(profile)) {
      if (index.tree->at(id).type == "space" && usable(id)) return id;
    }
    return std::string();
  }
  for (const std::string& id : chain) {
    const auto node = index.tree->find(id);
    if (node != index.tree->end() && (node->second.type == "folder" || node->second.type == "space") && usable(id)) return id;
  }
  return std::string();
}

namespace {
// The position after what is already last under `parent`.
std::string AppendPos(const RescueIndex& index, const std::string& parent, const std::string& suffix, std::map<std::string, std::string>* tails) {
  std::string last;
  if (const auto t = tails->find(parent); t != tails->end()) {
    last = t->second;
  } else {
    for (const std::string& id : index.Kids(parent)) last = index.tree->at(id).pos;  // (in order: the last one)
  }
  std::string pos;
  try {
    pos = PosBetween(last.empty() ? nullptr : &last, nullptr, suffix);
  } catch (const ProtocolError&) {
    pos = PosBetween(nullptr, nullptr, suffix);  // no room after the last: a position of its own, which the reducer orders by id among equals
  }
  (*tails)[parent] = pos;
  return pos;
}
void Rescue(const RescueIndex& index, const std::string& node_id, const std::string& place, bool cross_space, const std::string& deletion, const std::string& suffix,
            std::map<std::string, std::string>* tails, const std::function<bool(const std::string&)>& skip, std::vector<Json>* ops) {
  const HubNode& node = index.tree->at(node_id);
  if (node.type == "folder" && cross_space) {
    std::string fresh = RescuedFolderId(node_id, deletion);
    const bool made_and_gone = index.tree->count(fresh) > 0 && !index.Live(fresh);  // the person deleted the new folder since: what comes late goes to the place itself, not into it
    if (made_and_gone) fresh = place;
    if (!made_and_gone && !index.tree->count(fresh) && !skip(fresh)) {
      Json op = Json::MakeObject();
      op.Set("op", "node.create");
      op.Set("id", fresh);
      op.Set("type", "folder");
      op.Set("parent", place);
      op.Set("pos", AppendPos(index, place, suffix, tails));
      try { op.Set("meta", ParseJson(node.meta.empty() ? std::string("{\"name\":\"Folder\"}") : node.meta)); } catch (const ProtocolError&) { op.Set("meta", ParseJson("{\"name\":\"Folder\"}")); }
      ops->push_back(std::move(op));
    }
    for (const std::string& kid : index.Kids(node_id)) {
      const HubNode& inner = index.tree->at(kid);
      if (Held(inner)) continue;
      if (inner.type == "folder") {
        Rescue(index, kid, fresh, true, deletion, suffix, tails, skip, ops);
      } else if ((IsPage(inner)) && !skip(kid)) {
        Json op = Json::MakeObject();
        op.Set("op", "node.move");
        op.Set("id", kid);
        op.Set("parent", fresh);
        op.Set("pos", AppendPos(index, fresh, suffix, tails));
        ops->push_back(std::move(op));
      }
    }
    return;
  }
  if (skip(node_id)) return;
  Json op = Json::MakeObject();
  op.Set("op", "node.move");
  op.Set("id", node_id);
  op.Set("parent", place);
  op.Set("pos", AppendPos(index, place, suffix, tails));
  ops->push_back(std::move(op));
}
}  // namespace

void RescueOps(const RescueIndex& index, const std::string& stranger, const std::string& place, bool cross_space, const std::string& deletion, const std::string& pos_suffix,
               std::map<std::string, std::string>* tails, const std::function<bool(const std::string&)>& skip, std::vector<Json>* ops) {
  Rescue(index, stranger, place, cross_space, deletion, pos_suffix, tails, skip, ops);
}

RepairResult RepairRemovals(const std::vector<RemovalWatch>& watches, const std::map<std::string, HubNode>& confirmed, const std::map<std::string, HubNode>* optimistic, const std::string& pos_suffix) {
  RepairResult result;
  if (confirmed.empty()) {  // a tree that could not be read says nothing: every watch waits
    result.watches = watches;
    return result;
  }
  const RescueIndex index(confirmed);
  std::set<std::string> roots;
  for (const RemovalWatch& watch : watches) roots.insert(watch.root);
  // What this computer has queued already: a node the view has elsewhere than the confirmed state does, or a node only the view has.
  const auto queued = [&](const std::string& id) {
    if (!optimistic) return false;
    const auto there = optimistic->find(id), here = confirmed.find(id);
    if (there == optimistic->end()) return false;
    return here == confirmed.end() || there->second.parent != here->second.parent;
  };
  Json ops = Json::MakeArray();
  std::map<std::string, std::string> tails;
  for (RemovalWatch watch : watches) {
    const auto root = confirmed.find(watch.root);
    if (root == confirmed.end()) {  // purged
      result.ended.push_back(watch.root);
      continue;
    }
    const auto mark = ReadRemovalPos(root->second.pos);
    if (root->second.parent == "trash") {
      if (!mark || *mark != watch.deletion) {  // another deletion's (or none): a later deletion by someone else stands
        result.ended.push_back(watch.root);
        continue;
      }
      watch.in_trash = true;
    } else {
      if (watch.in_trash) {  // live again
        result.ended.push_back(watch.root);
        continue;
      }
      // The trash is still on its way (a command waiting in an outbox), and the root may have been moved meanwhile: the places above it are brought up to date.
      watch.chain.clear();
      std::string at = root->second.parent;
      for (size_t step = 0; step <= confirmed.size(); ++step) {
        const size_t colon = at.find(':');
        const std::string owner = colon == std::string::npos ? at : at.substr(colon + 1);
        const auto up = confirmed.find(owner);
        if (up == confirmed.end()) break;
        watch.chain.push_back(owner);
        if (up->second.type == "profile") { watch.profile = owner; break; }
        at = up->second.parent;
      }
      result.watches.push_back(std::move(watch));
      continue;
    }
    // In the Trash with this deletion's mark: whatever is under it that did not go with it is somebody else's, and is moved to the nearest live place.
    std::set<std::string> visited;
    const std::vector<std::string> strangers = StrangersUnder(index, watch.root, [&](const std::string& id) { return watch.went.count(id) > 0; }, &visited);
    const bool space = root->second.type == "space";
    const std::string place = strangers.empty() ? std::string() : RescuePlace(index, space, watch.profile, watch.chain, roots, watch.root);
    if (!strangers.empty()) result.waiting.insert(watch.root);
    if (!place.empty()) {
      for (const std::string& stranger : strangers) {
        if (queued(stranger)) continue;
        std::vector<Json> moves;
        RescueOps(index, stranger, place, space, watch.deletion, pos_suffix, &tails, [&](const std::string& id) { return queued(id) || (optimistic && optimistic->count(id) > 0 && !confirmed.count(id)); }, &moves);
        for (Json& op : moves) {
          if (ops.items().size() >= kMaxPublishOps) {
            result.commands.push_back(CommandOf(std::move(ops)));
            ops = Json::MakeArray();
          }
          ops.Push(std::move(op));
        }
      }
    }
    result.watches.push_back(std::move(watch));
  }
  if (!ops.items().empty()) result.commands.push_back(CommandOf(std::move(ops)));
  return result;
}

}  // namespace crescent::sync
