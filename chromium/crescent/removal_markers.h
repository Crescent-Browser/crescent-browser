// Copyright 2026 Crescent Authors. MIT License.
// The record of what the person deleted (docs/plans/removals-without-questions.md, 7.1 and 7.2). Pure rules: standard library only (removal_file.h has the part that needs the sync core).
//
// A MARKER is one deletion the person made here: a pin, a folder or a Space. The operation that deletes writes it, in the same change of preferences as the list the thing left, and the sync
// send reads it: only a thing with a marker is trashed on the other computers, and a thing that is merely missing (preferences damaged, rolled back, a restore of part of a session) is brought
// back. A marker is an errand, not a history: it ends when the Hub shows the thing in the Trash or purged (carried out), when the thing is here again (withdrawn), or when the Hub keeps it
// (7.4). The ends are written to removals.json, beside the sync data, before the marker is dropped from the preferences.
#ifndef CRESCENT_REMOVAL_MARKERS_H_
#define CRESCENT_REMOVAL_MARKERS_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace crescent::removals {

inline constexpr char kPin[] = "pin";
inline constexpr char kFolder[] = "folder";
inline constexpr char kSpace[] = "space";


// Why a thing leaves a list of the browser (the registry of Spaces, the folders, the pins). The caller of every function that can drop an id says which, with no default: only kPersonDeleted
// writes a marker. The others are named so that a check can tell an id that went on purpose from one that was lost.
enum class Why {
  kPersonDeleted,   // the person deleted it here, or a command made for them (also a move that makes the thing again under a new id: the old id is deleted)
  kApplied,         // the apply round took what another computer removed or moved
  kMoveTakenBack,   // a move that was taken back
  kLinking,         // linking a Profile to the Hub's, or the link's undo
  kImported,        // an import, or its rollback
  kDraft,           // a Space that was still being made
  kRepaired,        // the host put a list right (a stand-in, an id made again)
};
constexpr bool WritesMarker(Why why) { return why == Why::kPersonDeleted; }
constexpr const char* WhyName(Why why) {
  switch (why) {
    case Why::kPersonDeleted: return "deleted";
    case Why::kApplied: return "applied";
    case Why::kMoveTakenBack: return "move-taken-back";
    case Why::kLinking: return "linking";
    case Why::kImported: return "imported";
    case Why::kDraft: return "draft";
    case Why::kRepaired: return "repaired";
  }
  return "";
}

struct Marker {
  std::string id;     // 1-20 of A-Za-z0-9_-: random; it is the deletion's id in the Trash position (removals.h MakeRemovalPos)
  std::string thing;  // the browser's own id of the thing (a pin's identity, a folder's or Space's id)
  std::string type;   // kPin, kFolder or kSpace
  // Set by the first round that reads the marker, and never changed after (so that an older ids.json cannot point the marker at another thing): the vault it was made for and the Hub's id of the thing.
  std::string vault, hub;
  // The person moved the thing to another Profile, where it was made again: the id it has there, and that Profile's id. The deletion is not sent before the Hub has the copy (publisher.h: PublishSnapshot::Removal::to).
  // Written with the marker, never changed; both or neither. (A version from before this ignores them, and drops them when it writes the list: the deletion is sent at once, as it was then.)
  std::string to = {}, to_profile = {};
};

// (The sync core's own validator, native/core/sync/removals.h, is the rule; this one cannot include it and must say the same: mac_sync_smoke checks that both agree. "-" is reserved there: it never names a deletion.)
inline bool ValidMarkerId(const std::string& id) {
  if (id.empty() || id.size() > 20 || id == "-") return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; });
}
inline bool ValidMarkerType(const std::string& type) { return type == kPin || type == kFolder || type == kSpace; }
// A marker is whole when its id, type and thing can be used; a Hub id and a vault come together or not at all.
inline bool MarkerIsWhole(const Marker& m) {
  return ValidMarkerId(m.id) && ValidMarkerType(m.type) && !m.thing.empty() && m.thing.size() <= 128 && (m.vault.empty() == m.hub.empty());
}
// Where the thing went, as an entry says it: nothing when it is not whole (the marker counts all the same, as one of a thing that was deleted).
inline void SetMovedTo(Marker* m, const std::string& to, const std::string& to_profile) {
  if (to.empty() || to_profile.empty() || to.size() > 128 || to_profile.size() > 128 || to == m->thing) return;
  m->to = to;
  m->to_profile = to_profile;
}

// Whether some of the markers are of things that were moved to another Profile, and are not over: the Hub has not let go of the old thing yet. These preferences are all that says so, and a Profile is not deleted meanwhile:
// the Hub would keep the thing in its old place too, or trash it before it has the copy.
inline bool HoldsMovedThings(const std::vector<Marker>& markers, const std::function<bool(const std::string& id)>& ended) {
  return std::any_of(markers.begin(), markers.end(), [&](const Marker& m) { return !m.to.empty() && !ended(m.id); });
}

// Adds `marker` (its id already made). One marker for a thing is enough: the older one stays. True when it was added.
inline bool AddMarker(std::vector<Marker>* markers, const Marker& marker) {
  if (!MarkerIsWhole(marker)) return false;
  for (const Marker& have : *markers)
    if (have.thing == marker.thing && have.type == marker.type) return false;
  markers->push_back(marker);
  return true;
}

// What is in the lists now, by type.
struct Present {
  std::set<std::string> pins, folders, spaces;
  bool Has(const Marker& m) const {
    const std::set<std::string>& of = m.type == kPin ? pins : m.type == kFolder ? folders : spaces;
    return of.count(m.thing) > 0;
  }
};
// Drops the markers whose thing is here again (withdrawn); the ids of those dropped go to `withdrawn`. `check_pins`/`check_folders`/`check_spaces` false leave that type alone: a list that could
// not be read says nothing of what is in it.
inline size_t DropPresent(std::vector<Marker>* markers, const Present& present, bool check_pins, bool check_folders, bool check_spaces, std::set<std::string>* withdrawn = nullptr) {
  size_t dropped = 0;
  for (auto it = markers->begin(); it != markers->end();) {
    const bool check = it->type == kPin ? check_pins : it->type == kFolder ? check_folders : check_spaces;
    if (check && present.Has(*it)) {
      if (withdrawn) withdrawn->insert(it->id);
      it = markers->erase(it);
      ++dropped;
    } else {
      ++it;
    }
  }
  return dropped;
}

// The markers that lack the vault and the Hub id, and the ones they get: the first round that reads a marker adds both, before any send. `hub_of` as above.
inline size_t BindMarkers(std::vector<Marker>* markers, const std::string& vault, const std::function<std::string(const std::string& type, const std::string& thing)>& hub_of) {
  size_t bound = 0;
  if (vault.empty()) return bound;
  for (Marker& m : *markers) {
    if (!ValidMarkerId(m.id) || !ValidMarkerType(m.type) || m.thing.empty() || !m.vault.empty() || !m.hub.empty()) continue;
    const std::string hub = hub_of(m.type, m.thing);
    if (hub.empty()) continue;
    m.vault = vault;
    m.hub = hub;
    ++bound;
  }
  return bound;
}
// The markers a collection may use: each is bound first (BindMarkers) when `can_bind`; one that has no Hub id still (it could not be bound: the ids are being made again and their Hub ids are guesses, or the preferences that
// would keep the binding cannot be written) waits, and is left out, so that nothing is sent for a thing under an id that was only guessed. Returns how many wait.
inline size_t BindOrWait(std::vector<Marker>* markers, bool can_bind, const std::string& vault, const std::function<std::string(const std::string& type, const std::string& thing)>& hub_of) {
  if (can_bind) BindMarkers(markers, vault, hub_of);
  const size_t before = markers->size();
  std::erase_if(*markers, [](const Marker& m) { return m.hub.empty(); });
  return before - markers->size();
}
// The ids of `markers` whose marker is in `ended`, dropped. Returns what was dropped.
inline size_t DropEnded(std::vector<Marker>* markers, const std::set<std::string>& ended) {
  const size_t before = markers->size();
  std::erase_if(*markers, [&](const Marker& m) { return ended.count(m.id) > 0; });
  return before - markers->size();
}

// The check that every id that leaves a list has a marker or a named reason. `before` and `after` are the ids the list held, `marked` the things that have a marker (of that list's type) now,
// `declared` whether the writer named a reason. The ids that went with neither.
inline std::set<std::string> UndeclaredDrops(const std::set<std::string>& before, const std::set<std::string>& after, const std::set<std::string>& marked, bool declared) {
  std::set<std::string> out;
  if (declared) return out;
  for (const std::string& id : before)
    if (!after.count(id) && !marked.count(id)) out.insert(id);
  return out;
}

}  // namespace crescent::removals

#endif  // CRESCENT_REMOVAL_MARKERS_H_
