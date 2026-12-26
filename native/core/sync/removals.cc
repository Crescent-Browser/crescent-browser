// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/removals.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "native/core/sync/apply.h"
#include "native/core/sync/json.h"
#include "native/core/sync/pos.h"
#include "native/core/sync/publisher.h"

namespace crescent::sync {
namespace {

constexpr char kMarkPrefix[] = "rmark";
constexpr size_t kMarkPrefixSize = sizeof(kMarkPrefix) - 1;
constexpr size_t kMinIdBytes = 10, kTagDigits = 16;  // (a key longer than 24 characters from 10 bytes on; 5 + 2 * 20 + 16 + 1 is at most the 64 a position may have)

bool IdChar(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }
int Nibble(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? 10 + (c - 'a') : -1; }
std::string Hex(const std::string& bytes) {
  static const char kHex[] = "0123456789abcdef";
  std::string out;
  for (unsigned char c : bytes) {
    out += kHex[c >> 4];
    out += kHex[c & 15];
  }
  return out;
}

// SHA-256 (FIPS 180-4), only to name a Profile in a position: the same digits on every computer and in the phone's Swift.
std::string Sha256(const std::string& text) {
  static const uint32_t k[64] = {0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74,
                                 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d,
                                 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e,
                                 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
                                 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  std::string data = text;
  const uint64_t bits = static_cast<uint64_t>(text.size()) * 8;
  data += static_cast<char>(0x80);
  while (data.size() % 64 != 56) data += '\0';
  for (int i = 7; i >= 0; --i) data += static_cast<char>((bits >> (8 * i)) & 0xff);
  const auto rotr = [](uint32_t x, int n) { return (x >> n) | (x << (32 - n)); };
  for (size_t block = 0; block < data.size(); block += 64) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
      const unsigned char* p = reinterpret_cast<const unsigned char*>(data.data()) + block + 4 * static_cast<size_t>(i);
      w[i] = (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | uint32_t{p[3]};
    }
    for (int i = 16; i < 64; ++i) {
      const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t v[8];
    std::memcpy(v, h, sizeof(v));
    for (int i = 0; i < 64; ++i) {
      const uint32_t s1 = rotr(v[4], 6) ^ rotr(v[4], 11) ^ rotr(v[4], 25), ch = (v[4] & v[5]) ^ (~v[4] & v[6]), t1 = v[7] + s1 + ch + k[i] + w[i];
      const uint32_t s0 = rotr(v[0], 2) ^ rotr(v[0], 13) ^ rotr(v[0], 22), maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]), t2 = s0 + maj;
      v[7] = v[6]; v[6] = v[5]; v[5] = v[4]; v[4] = v[3] + t1; v[3] = v[2]; v[2] = v[1]; v[1] = v[0]; v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; ++i) h[i] += v[i];
  }
  std::string out;
  for (uint32_t x : h) for (int i = 3; i >= 0; --i) out += static_cast<char>((x >> (8 * i)) & 0xff);
  return out;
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

std::string ProfileTag(const std::string& profile_hub_id) {
  if (profile_hub_id.empty()) return std::string();
  return Hex(Sha256(profile_hub_id)).substr(0, kTagDigits);
}

bool ValidMarkerId(const std::string& id) {
  if (id.empty() || id.size() > kMaxMarkerId || id == "-") return false;
  return std::all_of(id.begin(), id.end(), IdChar);
}

std::string BoundedId(const std::string& prefix, const std::string& text) {
  constexpr size_t kMaxNodeId = 128;
  if (prefix.size() + text.size() <= kMaxNodeId) return prefix + text;
  return prefix + Hex(Sha256(text)).substr(0, 32);
}

std::string MakeRemovalPos(const std::string& deletion_id, const std::string& profile_hub_id) {
  if (!ValidMarkerId(deletion_id) || profile_hub_id.empty()) return std::string();
  std::string bytes = deletion_id;
  bytes.resize(std::max(bytes.size(), kMinIdBytes), '\0');  // (padded with NULs, which no id has: ReadRemovalPos strips them)
  return kMarkPrefix + Hex(bytes) + ProfileTag(profile_hub_id) + "z";  // ("z": a key never ends in 0, and the digits may)
}

namespace {
// The parts of a mark: the id's digits and the Profile's tag.
bool SplitMark(const std::string& pos, std::string* id_digits, std::string* tag) {
  if (pos.size() < kMarkPrefixSize + 2 * kMinIdBytes + kTagDigits + 1 || pos.size() > kMarkPrefixSize + 2 * kMaxMarkerId + kTagDigits + 1 + 2 * (kMinIdBytes - 1)) return false;
  if (pos.compare(0, kMarkPrefixSize, kMarkPrefix) != 0 || pos.back() != 'z') return false;
  const size_t digits = pos.size() - kMarkPrefixSize - kTagDigits - 1;
  if (digits % 2 != 0) return false;
  *id_digits = pos.substr(kMarkPrefixSize, digits);
  *tag = pos.substr(kMarkPrefixSize + digits, kTagDigits);
  for (char c : *tag) if (Nibble(c) < 0) return false;
  return true;
}
}  // namespace

std::optional<std::string> ReadRemovalPos(const std::string& pos) {
  std::string digits, tag;
  if (!SplitMark(pos, &digits, &tag)) return std::nullopt;
  std::string id;
  for (size_t i = 0; i < digits.size(); i += 2) {
    const int hi = Nibble(digits[i]), lo = Nibble(digits[i + 1]);
    if (hi < 0 || lo < 0) return std::nullopt;
    id += static_cast<char>((hi << 4) | lo);
  }
  while (!id.empty() && id.back() == '\0') id.pop_back();
  if (!ValidMarkerId(id)) return std::nullopt;
  return id;
}

std::optional<std::string> RemovalPosProfileTag(const std::string& pos) {
  std::string digits, tag;
  if (!ReadRemovalPos(pos) || !SplitMark(pos, &digits, &tag)) return std::nullopt;
  return tag;
}

Json TrashedInToJson(const std::map<std::string, std::string>& trashed_in) {
  Json out = Json::MakeArray();
  for (const auto& [id, profile] : trashed_in) {
    Json one = Json::MakeObject();
    one.Set("id", id);
    one.Set("profile", profile);
    out.Push(std::move(one));
  }
  return out;
}

std::map<std::string, std::string> TrashedInOf(const Json& list) {
  std::map<std::string, std::string> out;
  if (!list.is_array()) return out;
  for (const Json& one : list.items()) {
    const Json* id = one.is_object() ? one.Get("id") : nullptr;
    const Json* profile = one.is_object() ? one.Get("profile") : nullptr;
    if (id && id->is_string() && profile && profile->is_string()) out[id->as_string()] = profile->as_string();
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
    const Json *closed = evidence->Get("closed"), *by = evidence->Get("closedBy"), *device = evidence->Get("device");
    if (closed && closed->is_array()) {
      for (size_t i = 0; i < closed->items().size(); ++i) {
        if (!closed->items()[i].is_string()) continue;
        const bool said = by && by->is_array() && i < by->items().size() && by->items()[i].is_string();
        out.closed[closed->items()[i].as_string()] = said ? by->items()[i].as_string() : std::string();
      }
    }
    if (device && device->is_string()) out.device = device->as_string();
    out.others = IdsOf(*evidence, "others");
    if (const Json* in = evidence->Get("in")) out.trashed_in = TrashedInOf(*in);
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

// ---- Orphans (publisher.h: RescueOrphans) ----

namespace {
bool HeldOrTab(const HubNode& node) { return node.type == "tab" || !node.held_device.empty(); }
bool Page(const HubNode& node) { return node.type == "pin" || node.type == "split"; }

// The tree as an index: children by parent in (pos, id) order, and whether a node is live (not in the Trash, nor under something that is).
struct Tree {
  const std::map<std::string, HubNode>& nodes;
  std::map<std::string, std::vector<std::string>> kids;
  explicit Tree(const std::map<std::string, HubNode>& t) : nodes(t) {
    for (const auto& [id, node] : t) kids[node.parent].push_back(id);
    for (auto& [parent, list] : kids) {
      std::sort(list.begin(), list.end(), [&t](const std::string& a, const std::string& b) {
        const HubNode &x = t.at(a), &y = t.at(b);
        return x.pos != y.pos ? x.pos < y.pos : a < b;
      });
    }
  }
  const std::vector<std::string>& Kids(const std::string& key) const {
    static const std::vector<std::string> kNone;
    const auto found = kids.find(key);
    return found != kids.end() ? found->second : kNone;
  }
  bool Live(const std::string& id) const {
    std::string at = id;
    for (size_t step = 0; step <= nodes.size(); ++step) {
      const auto node = nodes.find(at);
      if (node == nodes.end()) return false;
      const std::string& up = node->second.parent;
      if (up == "trash") return false;
      if (up == "root") return true;
      const size_t colon = up.find(':');
      at = colon == std::string::npos ? up : up.substr(colon + 1);
    }
    return false;
  }
  std::string ProfileOf(const std::string& id) const {  // the Profile `id` is in (or is): by the tree itself, whatever any record says
    std::string at = id;
    for (size_t step = 0; step <= nodes.size(); ++step) {
      const auto node = nodes.find(at);
      if (node == nodes.end()) return std::string();
      if (node->second.type == "profile") return at;
      const std::string& up = node->second.parent;
      if (up == "root" || up == "trash") return std::string();
      const size_t colon = up.find(':');
      at = colon == std::string::npos ? up : up.substr(colon + 1);
    }
    return std::string();
  }
  std::string SpaceOf(const std::string& id) const {  // the Space `id` is in or is
    std::string at = id;
    for (size_t step = 0; step <= nodes.size(); ++step) {
      const auto node = nodes.find(at);
      if (node == nodes.end() || node->second.type == "profile") return std::string();
      if (node->second.type == "space") return at;
      at = node->second.parent;
    }
    return std::string();
  }
};

std::string AppendPos(const Tree& tree, const std::string& parent, const std::string& suffix, std::map<std::string, std::string>* tails) {
  std::string last;
  if (const auto t = tails->find(parent); t != tails->end()) {
    last = t->second;
  } else {
    for (const std::string& id : tree.Kids(parent)) last = tree.nodes.at(id).pos;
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
Json MoveOp(const std::string& id, const std::string& parent, const std::string& pos) {
  Json op = Json::MakeObject();
  op.Set("op", "node.move");
  op.Set("id", id);
  op.Set("parent", parent);
  op.Set("pos", pos);
  return op;
}
}  // namespace

struct PlaceFinder::Impl {
  const std::map<std::string, HubNode>& nodes;
  const std::set<std::string>& purged;
  Tree tree;
  Impl(const std::map<std::string, HubNode>& n, const std::set<std::string>& p) : nodes(n), purged(p), tree(n) {}
};
PlaceFinder::PlaceFinder(const std::map<std::string, HubNode>& tree, const std::set<std::string>& purged) : impl_(std::make_unique<Impl>(tree, purged)) {}
PlaceFinder::~PlaceFinder() = default;

std::string PlaceFinder::Above(const Published& record, const std::string& container, const std::string& profile) const {
  const Tree& tree = impl_->tree;
  // The closest folder or Space above the container as this computer's own record knows it, else the first eligible live Space of the Profile (never a made-up or untouched Home). The record only
  // orders the candidates: a place counts when the tree itself has it live and under this Profile (a Space moved to another Profile since is no place for this one's things).
  std::string at = container;
  for (size_t step = 0; step <= record.entries.size(); ++step) {
    const auto known = record.entries.find(at);
    if (known == record.entries.end()) break;
    at = known->second.parent;
    const auto node = impl_->nodes.find(at);
    if (node != impl_->nodes.end() && (node->second.type == "folder" || node->second.type == "space") && tree.Live(at) && tree.ProfileOf(at) == profile) return at;
  }
  for (const std::string& id : tree.Kids(profile)) {
    if (IsHubSpaceOf(id, profile, impl_->nodes) && tree.Live(id)) return id;
  }
  return std::string();
}

std::string PlaceFinder::Home(const std::string& profile, bool* create) const {
  // A live Home that nothing is in is taken as it is (what is put in it makes it real). One in the Trash, or purged, or that is not the Profile's is not used: a new Space is made under an id taken
  // from the Profile and the first number free in the tree and among the purged ids, so that two computers that read the same tree make the same one.
  const std::map<std::string, HubNode>& nodes = impl_->nodes;
  const std::string home = BoundedId("home-", profile);
  const auto old = nodes.find(home);
  if (old != nodes.end() && old->second.type == "space" && old->second.parent == profile && impl_->tree.Live(home) && impl_->tree.ProfileOf(home) == profile) {
    if (create) *create = false;
    return home;
  }
  std::string id = home;
  for (int n = 1; nodes.count(id) || impl_->purged.count(id); ++n) id = BoundedId("rescued-home-" + std::to_string(n) + "-", profile);
  if (create) *create = true;
  return id;
}

std::string LivePlaceAbove(const std::map<std::string, HubNode>& nodes, const Published& record, const std::string& container, const std::string& profile) {
  const std::set<std::string> none;
  return PlaceFinder(nodes, none).Above(record, container, profile);
}

std::string OnlyProfileOf(const std::map<std::string, HubNode>& nodes) {
  std::string only;
  for (const auto& [id, node] : nodes) {
    if (node.type != "profile") continue;
    if (!only.empty()) return std::string();
    only = id;
  }
  return only;
}

std::string RescueHome(const std::map<std::string, HubNode>& nodes, const std::set<std::string>& purged, const std::string& profile, bool* create) {
  return PlaceFinder(nodes, purged).Home(profile, create);
}

RescueResult RescueOrphans(const std::map<std::string, HubNode>& confirmed, const std::map<std::string, HubNode>& optimistic, const Published& record, const std::set<std::string>& profiles,
                           int64_t now_ms, RescueState* state, const RemovalEvidence& evidence, const std::string& pos_suffix) {
  RescueResult result;
  if (confirmed.empty() || !state) return result;  // a tree that could not be read says nothing
  const Tree tree(confirmed);
  const PlaceFinder finder(confirmed, evidence.purged);
  std::map<std::string, std::string> by_tag;  // the Profiles this computer publishes, by the tag a mark carries
  for (const std::string& profile : profiles) by_tag[ProfileTag(profile)] = profile;
  const auto pending = [&](const std::string& id) {  // a command of this computer already moves it (the view has it elsewhere than the confirmed state)
    const auto there = optimistic.find(id), here = confirmed.find(id);
    return there != optimistic.end() && here != confirmed.end() && there->second.parent != here->second.parent;
  };
  std::set<std::string> seen_now;
  std::vector<Json> ops;
  std::map<std::string, std::string> tails;
  std::set<std::string> made_home;
  std::vector<Json> home_ops;  // (the Spaces to make, before anything is moved into them)
  for (const auto& [container, node] : confirmed) {
    if (node.parent != "trash" || (node.type != "space" && node.type != "folder" && node.type != "split")) continue;
    const auto tag = RemovalPosProfileTag(node.pos);
    const auto owner = tag ? by_tag.find(*tag) : by_tag.end();
    std::string profile;
    if (const auto was = evidence.trashed_in.find(container); was != evidence.trashed_in.end() && (tag || (node.type == "split" && tree.Kids(container).size() < 2))) {
      if (profiles.count(was->second)) profile = was->second;  // where it was live when it went, whatever Profile the mark names
    } else if (owner != by_tag.end()) {
      profile = owner->second;
    } else if (!tag && node.type == "split" && tree.Kids(container).size() < 2) {
      // A split with fewer than two members in the Trash and no mark: the reducer dissolved it when its pages were deleted (each with a mark), and what a late page put in it is left under it. Its Profile is
      // the one the record knows it or its page in, else the vault's, when the vault has only one. That this computer publishes only one says nothing: the page may be another Profile's.
      const auto known = record.entries.find(container);
      if (known != record.entries.end() && profiles.count(known->second.owner)) profile = known->second.owner;
      else if (const auto page = tree.Kids(container).empty() ? record.entries.end() : record.entries.find(tree.Kids(container)[0]); page != record.entries.end() && profiles.count(page->second.owner)) profile = page->second.owner;
      else if (const std::string only = OnlyProfileOf(confirmed); profiles.count(only)) profile = only;
    }
    if (profile.empty()) continue;  // not marked, or a Profile this computer does not publish: nothing here is its business
    std::string place;
    bool place_known = false;
    for (const std::string& orphan : tree.Kids(container)) {
      const HubNode& o = confirmed.at(orphan);
      if (HeldOrTab(o) || (o.type != "pin" && o.type != "folder" && o.type != "split")) continue;
      seen_now.insert(orphan);
      const int64_t first = state->first_seen.emplace(orphan, now_ms).first->second;
      if (now_ms - first < kOrphanWaitMs || pending(orphan)) continue;  // an older version that is just applying the deletion must not take the move for its own page; the rest of the deletion may be on its way
      // Asked before against the same tree: wait longer each time.
      const std::string stamp = o.parent + "|" + std::to_string(tree.Kids(orphan).size());
      RescueState::Asked& asked = state->asked[orphan];
      if (asked.tree == stamp && now_ms - asked.at < kOrphanWaitMs * (int64_t{1} << std::min(asked.times, 10))) continue;
      if (!place_known) {
        place = finder.Above(record, container, profile);
        place_known = true;
        if (place.empty()) {
          // No Space of the Profile can take it: its Home (RescueHome).
          bool create = false;
          place = finder.Home(profile, &create);
          if (create && !optimistic.count(place) && made_home.insert(place).second) {
            Json op = Json::MakeObject();
            op.Set("op", "node.create");
            op.Set("id", place);
            op.Set("type", "space");
            op.Set("parent", profile);
            op.Set("pos", AppendPos(tree, profile, pos_suffix, &tails));
            op.Set("meta", ParseJson("{\"name\":\"Home\"}"));
            home_ops.push_back(std::move(op));
          }
        }
      }
      const std::string target = place;
      std::vector<Json> mine;
      // A folder moves whole when it stays in its Space; when it would have to change its Space, its pages and splits move to the place itself, side by side, and the folders that are empty by then
      // (in the confirmed state) are trashed with a mark: a desktop cannot follow a folder that changes Space.
      const bool whole = o.type != "folder" || (node.type != "space" && !tree.SpaceOf(target).empty() && [&] {
        std::string at = container;
        for (size_t step = 0; step <= record.entries.size(); ++step) {
          const auto known = record.entries.find(at);
          if (known == record.entries.end()) return false;
          if (known->second.type == "space") return at == tree.SpaceOf(target);
          at = known->second.parent;
        }
        return false;
      }());
      if (whole) {
        mine.push_back(MoveOp(orphan, target, AppendPos(tree, target, pos_suffix, &tails)));
      } else {
        std::vector<std::string> stack = {orphan}, order;
        while (!stack.empty()) {
          const std::string at = stack.back();
          stack.pop_back();
          order.push_back(at);
          for (const std::string& kid : tree.Kids(at)) {
            const HubNode& k = confirmed.at(kid);
            if (HeldOrTab(k)) continue;
            if (Page(k)) {
              if (!pending(kid)) mine.push_back(MoveOp(kid, target, AppendPos(tree, target, pos_suffix, &tails)));
            } else if (k.type == "folder") {
              stack.push_back(kid);
            }
          }
        }
        for (auto it = order.rbegin(); it != order.rend(); ++it) {  // the folders, deepest first, that have nothing in them now
          const std::vector<std::string>& under = tree.Kids(*it);
          const bool empty = std::all_of(under.begin(), under.end(), [&](const std::string& kid) { return HeldOrTab(confirmed.at(kid)); });
          const std::string pos = MakeRemovalPos("rescue" + ProfileTag(*it).substr(0, 8), profile);
          if (empty && !pending(*it) && !pos.empty()) {
            Json op = Json::MakeObject();
            op.Set("op", "node.trash");
            op.Set("id", *it);
            op.Set("pos", pos);
            mine.push_back(std::move(op));
          }
        }
      }
      if (mine.empty()) continue;
      asked.times = asked.tree == stamp ? asked.times + 1 : 0;
      asked.tree = stamp;
      asked.at = now_ms;
      for (Json& op : mine) ops.push_back(std::move(op));
    }
  }
  for (auto it = state->first_seen.begin(); it != state->first_seen.end();) it = seen_now.count(it->first) ? std::next(it) : state->first_seen.erase(it);
  for (auto it = state->asked.begin(); it != state->asked.end();) it = seen_now.count(it->first) ? std::next(it) : state->asked.erase(it);
  // Commands go by the publisher's rules: at most 256 operations and a size well under what a command may be.
  Json list = Json::MakeArray();
  size_t bytes = 0;
  const auto flush = [&]() {
    if (list.items().empty()) return;
    Json actor = Json::MakeObject();
    actor.Set("type", "user");
    actor.Set("name", "browser");
    Json command = Json::MakeObject();
    command.Set("actor", std::move(actor));
    command.Set("ops", std::move(list));
    result.commands.push_back(std::move(command));
    list = Json::MakeArray();
    bytes = 0;
  };
  ops.insert(ops.begin(), std::make_move_iterator(home_ops.begin()), std::make_move_iterator(home_ops.end()));
  for (Json& op : ops) {
    const size_t size = CanonicalJson(op).size() + 1;
    if (!list.items().empty() && (list.items().size() >= kMaxPublishOps || bytes + size > kRescueCommandBytes)) flush();
    list.Push(std::move(op));
    bytes += size;
  }
  flush();
  result.waiting = seen_now.size();
  return result;
}

}  // namespace crescent::sync
