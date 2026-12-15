// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/command/inverse.h"

#include <algorithm>
#include <set>

namespace crescent::command {
namespace {

using crescent::sync::Node;
using crescent::sync::State;

bool Same(const std::optional<Json>& a, const std::optional<Json>& b) { return a.has_value() == b.has_value() && (!a || *a == *b); }

// How many containers a node sits in, in `state` (a cycle-free tree; the bound only protects against a state that is not one).
int Depth(const State& state, const std::string& id) {
  int depth = 0;
  std::string at = id;
  for (int n = 0; n < 1000; ++n) {
    auto it = state.nodes.find(at);
    if (it == state.nodes.end()) break;
    ++depth;
    at = it->second.parent;
  }
  return depth;
}

// The Space a container belongs to: a Space, a folder in one, or a virtual container of one ("today:S", "archive:S"). "" when there is none (the Trash).
std::string SpaceOwning(const State& state, const std::string& ref) {
  for (const char* prefix : {"today:", "archive:"}) {
    const std::string p(prefix);
    if (ref.compare(0, p.size(), p) == 0) return ref.substr(p.size());
  }
  std::string at = ref;
  for (int hops = 0; hops < 1000; ++hops) {
    auto it = state.nodes.find(at);
    if (it == state.nodes.end()) return std::string();
    if (it->second.type == "space") return it->second.id;
    at = it->second.parent;
    for (const char* prefix : {"today:", "archive:"}) {
      const std::string p(prefix);
      if (at.compare(0, p.size(), p) == 0) return at.substr(p.size());
    }
  }
  return std::string();
}

}  // namespace

Inverse InverseBetween(const State& before, const State& after) {
  Inverse inverse;
  inverse.undoable = after.tombstones == before.tombstones;  // a purge adds a tombstone, and nothing takes one away
  std::vector<std::pair<int, Json>> moves;
  std::vector<Json> creates, sets, layouts;
  for (const auto& entry : after.nodes) {
    const Node& now = entry.second;
    auto was = before.nodes.find(entry.first);
    if (was == before.nodes.end()) {  // made by the command
      Json trash = Json::MakeObject();
      trash.Set("op", "node.trash"); trash.Set("id", now.id);
      creates.push_back(std::move(trash));
      inverse.touched.push_back(now.id);
      continue;
    }
    const Node& old = was->second;
    bool changed = false;
    if (old.parent != now.parent || old.pos != now.pos || old.type != now.type) {
      const int depth = Depth(before, old.id);
      if (old.type != now.type && (old.type == "tab" || old.type == "pin")) {
        // A page's type follows the container it is in, except in the Archive and the Trash, which keep what it was. Moved from there into a Space or Today it
        // changed type, and moving it back alone would not change it back: go through a container that gives the old type first.
        std::string space = SpaceOwning(after, now.parent);
        if (space.empty()) {  // Favorites belong to a Profile, not a Space: any Space will do to stage the type
          for (const auto& candidate : after.nodes) if (candidate.second.type == "space") { space = candidate.first; break; }
        }
        if (!space.empty()) {
          Json through = Json::MakeObject();
          through.Set("op", "node.move"); through.Set("id", old.id); through.Set("parent", old.type == "tab" ? "today:" + space : space); through.Set("pos", "i");
          moves.emplace_back(depth, std::move(through));
        }
      }
      Json back = Json::MakeObject();
      back.Set("op", "node.move"); back.Set("id", old.id); back.Set("parent", old.parent); back.Set("pos", old.pos);
      moves.emplace_back(depth, std::move(back));
      changed = true;
    }
    if (!Same(old.meta, now.meta) && old.meta) {
      Json back = Json::MakeObject();
      back.Set("op", "node.setMeta"); back.Set("id", old.id); back.Set("meta", *old.meta);
      sets.push_back(std::move(back));
      changed = true;
    }
    if (!Same(old.content, now.content) && old.content) {
      Json back = Json::MakeObject();
      back.Set("op", "node.setContent"); back.Set("id", old.id); back.Set("content", *old.content);
      sets.push_back(std::move(back));
      changed = true;
    }
    if (!Same(old.layout, now.layout) && old.layout) {
      Json back = Json::MakeObject();
      back.Set("op", "split.setLayout"); back.Set("id", old.id); back.Set("layout", *old.layout);
      layouts.push_back(std::move(back));
      changed = true;
    }
    if (changed) inverse.touched.push_back(old.id);
  }
  std::stable_sort(moves.begin(), moves.end(), [](const auto& a, const auto& b) { return a.first < b.first; });  // containers before what goes into them
  for (Json& op : creates) inverse.ops.push_back(std::move(op));
  for (auto& move : moves) inverse.ops.push_back(std::move(move.second));
  for (Json& op : sets) inverse.ops.push_back(std::move(op));
  for (Json& op : layouts) inverse.ops.push_back(std::move(op));

  std::set<std::string> collections;
  for (const auto& c : before.collections) collections.insert(c.first);
  for (const auto& c : after.collections) collections.insert(c.first);
  for (const std::string& name : collections) {
    std::set<std::string> keys;
    auto b = before.collections.find(name);
    auto a = after.collections.find(name);
    if (b != before.collections.end()) for (const auto& r : b->second) keys.insert(r.first);
    if (a != after.collections.end()) for (const auto& r : a->second) keys.insert(r.first);
    for (const std::string& key : keys) {
      const crescent::sync::CollectionRecord* was = nullptr;
      const crescent::sync::CollectionRecord* now = nullptr;
      if (b != before.collections.end()) { auto r = b->second.find(key); if (r != b->second.end()) was = &r->second; }
      if (a != after.collections.end()) { auto r = a->second.find(key); if (r != a->second.end()) now = &r->second; }
      if (was && now && was->value == now->value && was->scope == now->scope) continue;
      Json back = Json::MakeObject();
      back.Set("collection", name); back.Set("key", key);
      if (was) {
        back.Set("op", "collection.put"); back.Set("value", was->value);
        if (!was->scope.empty()) back.Set("scope", was->scope);
      } else {
        back.Set("op", "collection.delete");
      }
      inverse.ops.push_back(std::move(back));
      inverse.touched.push_back(name + "/" + key);
    }
  }
  return inverse;
}

}  // namespace crescent::command
