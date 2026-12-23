// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/removals.h"

#include <algorithm>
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
    one.Set("parent", w.parent);
    one.Set("pos", w.pos);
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
      w.parent = StrOf(one, "parent");
      w.pos = StrOf(one, "pos");
      if (const Json* at = one.Get("at"); at && at->is_int()) w.at = at->as_int();
      if (const Json* seen = one.Get("inTrash"); seen && seen->is_int() && seen->as_int() == 1) w.in_trash = true;
      w.went = IdsOf(one, "went");
      if (!w.root.empty() && !w.deletion.empty() && !w.parent.empty() && !w.pos.empty()) out.push_back(std::move(w));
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

// ---- The repair (publisher.h: RepairRemovals) ----

namespace {
Json TrashOp(const std::string& id, const std::string& pos) {
  Json op = Json::MakeObject();
  op.Set("op", "node.trash");
  op.Set("id", id);
  if (!pos.empty()) op.Set("pos", pos);
  return op;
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
// Whether `id` is in the Trash or under something that is.
bool HiddenInTrash(const std::map<std::string, HubNode>& tree, const std::string& id) {
  std::string at = id;
  for (size_t step = 0; step <= tree.size(); ++step) {
    const auto node = tree.find(at);
    if (node == tree.end()) return false;
    if (node->second.parent == "trash") return true;
    at = node->second.parent.rfind("fav:", 0) == 0 ? node->second.parent.substr(4) : node->second.parent;
  }
  return false;
}
// A page, folder or split under a Space or folder that the Hub holds there itself. Open tabs and Today's rows are under a Today list, not under the node, and are never among them.
bool IsContent(const HubNode& node) { return node.type == "pin" || node.type == "folder" || node.type == "split"; }
}  // namespace

RepairResult RepairRemovals(const std::vector<RemovalWatch>& watches, const std::map<std::string, HubNode>& confirmed) {
  RepairResult result;
  if (confirmed.empty()) {  // a tree that could not be read says nothing: every watch waits
    result.watches = watches;
    return result;
  }
  std::map<std::string, std::vector<std::string>> kids;  // the real parents only: Today, Archive and Favorites lists are other keys
  for (const auto& [id, node] : confirmed) kids[node.parent].push_back(id);
  Json cleaning = Json::MakeArray();
  std::vector<Json> restores;
  for (RemovalWatch watch : watches) {
    const auto root = confirmed.find(watch.root);
    const auto mark = root != confirmed.end() ? ReadRemovalPos(root->second.pos) : std::nullopt;
    // The trash is not in the confirmed state yet (this computer's own command is still waiting to be delivered): the root is where it was. Nothing to do but wait. (Once it has been seen in the
    // Trash, the root at its place again is the repair done, or someone's own putting back.)
    if (root != confirmed.end() && root->second.parent == watch.parent && root->second.pos == watch.pos && !watch.in_trash) {
      result.watches.push_back(watch);
      continue;
    }
    // Over: purged or gone; no longer in the Trash (put back, or inside something that went); or in the Trash by another deletion (or none).
    if (root == confirmed.end() || root->second.parent != "trash" || !mark || *mark != watch.deletion) {
      result.ended.push_back(watch.root);
      continue;
    }
    watch.in_trash = true;
    // What is under it that did not go with it, and the nodes on the way to each such thing.
    std::set<std::string> path = {watch.root}, fresh;
    std::vector<std::pair<std::string, std::vector<std::string>>> walk = {{watch.root, {watch.root}}};
    while (!walk.empty()) {
      const auto [at, above] = walk.back();
      walk.pop_back();
      const auto under = kids.find(at);
      if (under == kids.end()) continue;
      for (const std::string& kid : under->second) {
        const HubNode& node = confirmed.at(kid);
        if (!IsContent(node)) continue;
        std::vector<std::string> chain = above;
        chain.push_back(kid);
        if (!watch.went.count(kid)) {
          fresh.insert(kid);
          path.insert(above.begin(), above.end());
          continue;  // (what is inside a new node is new with it)
        }
        walk.push_back({kid, chain});
      }
    }
    // A folder that went and holds something new is on the way too: found by its new child (above), and walked into for its own children.
    if (fresh.empty()) {
      result.watches.push_back(watch);  // nothing yet: a late command may still come
      continue;
    }
    // Where the root goes back: only where something still lives.
    const auto parent = confirmed.find(watch.parent);
    const bool parent_lives = parent != confirmed.end() && parent->second.parent != "trash" && !HiddenInTrash(confirmed, watch.parent);
    if (!parent_lives) {
      result.ended.push_back(watch.root);
      continue;
    }
    std::vector<std::string> to_clean;
    for (const std::string& node : path) {
      const auto under = kids.find(node);
      if (under == kids.end()) continue;
      for (const std::string& kid : under->second) {
        if (watch.went.count(kid) && !path.count(kid) && IsContent(confirmed.at(kid))) to_clean.push_back(kid);
      }
    }
    const std::string pos = MakeRemovalPos(watch.deletion);
    if (!to_clean.empty()) {
      for (const std::string& id : to_clean) {
        if (cleaning.items().size() >= kMaxPublishOps) {
          result.commands.push_back(CommandOf(std::move(cleaning)));
          cleaning = Json::MakeArray();
        }
        cleaning.Push(TrashOp(id, pos));
      }
    } else {
      Json move = Json::MakeObject();
      move.Set("op", "node.move");
      move.Set("id", watch.root);
      move.Set("parent", watch.parent);
      move.Set("pos", watch.pos);
      Json ops = Json::MakeArray();
      ops.Push(std::move(move));
      restores.push_back(CommandOf(std::move(ops)));
    }
    result.watches.push_back(watch);
  }
  if (!cleaning.items().empty()) result.commands.push_back(CommandOf(std::move(cleaning)));
  // The roots go back only when nothing is left to clean anywhere in this call: one watch's restore does not wait on another's, but a watch with cleaning to do has no restore.
  for (Json& restore : restores) result.commands.push_back(std::move(restore));
  return result;
}

}  // namespace crescent::sync
