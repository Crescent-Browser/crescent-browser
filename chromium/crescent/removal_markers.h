// Copyright 2026 Crescent Authors. MIT License.
// The record of what the person deleted (docs/plans/removals-without-questions.md, 7.1 and 7.2). Pure rules: standard library and the sync core's removals.h only.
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

#include <native/core/sync/removals.h>

namespace crescent::removals {

inline constexpr char kPin[] = "pin";
inline constexpr char kFolder[] = "folder";
inline constexpr char kSpace[] = "space";

// How many finished markers removals.json keeps (the newest), and how long a watch is kept.
inline constexpr size_t kFinishedKept = 4096;
inline constexpr int64_t kWatchKeptMs = 30LL * 24 * 60 * 60 * 1000;

// Why a thing leaves a list of the browser (the registry of Spaces, the folders, the pins). The caller of every function that can drop an id says which, with no default: only kPersonDeleted
// writes a marker. The others are named so that a check can tell an id that went on purpose from one that was lost.
enum class Why {
  kPersonDeleted,   // the person deleted it here, or a command made for them (also a move that makes the thing again under a new id: the old id is deleted)
  kApplied,         // the apply round took what another computer removed or moved
  kSameIdElsewhere, // the same Hub id lives on in another list (the journaled Space move)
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
    case Why::kSameIdElsewhere: return "same-id-elsewhere";
    case Why::kMoveTakenBack: return "move-taken-back";
    case Why::kLinking: return "linking";
    case Why::kImported: return "imported";
    case Why::kDraft: return "draft";
    case Why::kRepaired: return "repaired";
  }
  return "";
}

struct Marker {
  std::string id;     // 1-29 of A-Za-z0-9_-: random; it is the deletion's id in the Trash position (removals.h MakeRemovalPos)
  std::string thing;  // the browser's own id of the thing (a pin's identity, a folder's or Space's id)
  std::string type;   // kPin, kFolder or kSpace
  // Set by the first round that reads the marker, and never changed after (so that an older ids.json cannot point the marker at another thing): the vault it was made for and the Hub's id of the thing.
  std::string vault, hub;
};

inline bool ValidMarkerId(const std::string& id) {
  if (id.empty() || id.size() > 29) return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; });
}
inline bool ValidMarkerType(const std::string& type) { return type == kPin || type == kFolder || type == kSpace; }
// A marker is whole when its id, type and thing can be used; a Hub id and a vault come together or not at all.
inline bool MarkerIsWhole(const Marker& m) {
  return ValidMarkerId(m.id) && ValidMarkerType(m.type) && !m.thing.empty() && m.thing.size() <= 128 && (m.vault.empty() == m.hub.empty());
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

// What the file removals.json holds: the ids of markers that are finished (carried out, withdrawn, kept; the newest kFinishedKept, oldest first) and the watches (removals.h), kept apart from them
// because a delayed command can outlive any number of later deletions. It belongs to one vault: a file of another is of no use.
struct File {
  std::string vault;
  std::vector<std::string> finished;
  std::vector<sync::RemovalWatch> watches;
  bool IsFinished(const std::string& id) const { return std::find(finished.begin(), finished.end(), id) != finished.end(); }
};
// The file as it is for `vault`: a file of another vault (a new pairing, another Hub) is an empty one.
inline File ForVault(File file, const std::string& vault) {
  if (file.vault != vault) {
    file = File();
    file.vault = vault;
  }
  return file;
}
// Adds ids to the finished ones (oldest dropped past kFinishedKept). True when anything was added.
inline bool Finish(File* file, const std::set<std::string>& ids) {
  bool added = false;
  for (const std::string& id : ids) {
    if (id.empty() || file->IsFinished(id)) continue;
    file->finished.push_back(id);
    added = true;
  }
  if (file->finished.size() > kFinishedKept) file->finished.erase(file->finished.begin(), file->finished.begin() + static_cast<std::ptrdiff_t>(file->finished.size() - kFinishedKept));
  return added;
}
// Keeps `watches` (the plan's, or the repair's rest): one for a root and deletion is the newest told.
inline void KeepWatches(File* file, const std::vector<sync::RemovalWatch>& watches) {
  for (const sync::RemovalWatch& add : watches) {
    bool replaced = false;
    for (sync::RemovalWatch& have : file->watches) {
      if (have.root == add.root && have.deletion == add.deletion) {
        have = add;
        replaced = true;
      }
    }
    if (!replaced) file->watches.push_back(add);
  }
}
// Ends the watches older than kWatchKeptMs (`at` 0: one made with no time: kept until it is told it is over). True when any ended.
inline bool ExpireWatches(File* file, int64_t now_ms) {
  const size_t before = file->watches.size();
  std::erase_if(file->watches, [&](const sync::RemovalWatch& w) { return w.at != 0 && now_ms - w.at > kWatchKeptMs; });
  return file->watches.size() != before;
}

// The markers a snapshot may use (PublishSnapshot::removals: by the Hub id of the thing, the marker's id).
//   - one in `file` as finished does nothing;
//   - one made for another vault does nothing (and is dropped after a new pairing);
//   - one that has a Hub id that the ids of this run do not give for the thing contradicts it: it is not used (never a trash for an id that is missing or changed), and is told in `contradicted`;
//   - with no vault known (nothing is sent either) none is used.
// `hub_of` gives the Hub's id for the browser's id of a thing (the node ids as they are now).
struct Use {
  std::map<std::string, std::string> removals;  // Hub id -> marker id
  std::set<std::string> finished;               // markers that are in the file as finished: to be dropped from the preferences
  std::set<std::string> other_vault;            // markers made for another vault: dropped after a new pairing
  std::set<std::string> contradicted;
};
inline Use UseMarkers(const std::vector<Marker>& markers, const std::string& vault, const File& file, const std::function<std::string(const std::string& type, const std::string& thing)>& hub_of) {
  Use use;
  for (const Marker& m : markers) {
    if (!MarkerIsWhole(m)) continue;
    if (file.IsFinished(m.id)) {
      use.finished.insert(m.id);
      continue;
    }
    if (vault.empty()) continue;
    if (!m.vault.empty() && m.vault != vault) {
      use.other_vault.insert(m.id);
      continue;
    }
    const std::string hub = hub_of(m.type, m.thing);
    if (hub.empty() || (!m.hub.empty() && m.hub != hub)) {
      use.contradicted.insert(m.id);
      continue;
    }
    use.removals[hub] = m.id;
  }
  return use;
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
// What the collector needs of the record of deletions, and what it learned (phone_sync_collect.h: AppendProfile). `on` false: the snapshot does not note removals (a look that is no send).
struct Noted {
  bool on = false;
  std::string vault;
  File file;
  Use use;                          // out: what the markers of the Profiles read came to
  std::set<std::string> withdrawn;  // out: the markers whose thing is in the lists again
};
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
