// Copyright 2026 Crescent Authors. MIT License.
// What the record of deletions keeps beside the sync data, removals.json (docs/plans/removals-without-questions.md, 7.2 and 7.4), and which markers a send may use. Pure: standard library and the sync core's
// removals.h only. Apart from removal_markers.h because the core's headers are only on the include path of the files that build with the sync core.
#ifndef CRESCENT_REMOVAL_FILE_H_
#define CRESCENT_REMOVAL_FILE_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "crescent/removal_markers.h"

namespace crescent::removals {

// How many finished markers removals.json keeps (the newest).
inline constexpr size_t kFinishedKept = 4096;

// What the file removals.json holds: the ids of markers that are finished (carried out, withdrawn; the newest kFinishedKept, oldest first). It belongs to one vault: a file of another is of no use.
struct File {
  std::string vault;
  std::vector<std::string> finished;
  // The Hub id each marker of a Profile that is not loaded was bound to (marker id -> Hub id): such a Profile has no preferences to write, so the binding is kept here, and is on disk before the
  // marker is used in a send.
  std::map<std::string, std::string> bound;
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
    file->bound.erase(id);
    if (id.empty() || file->IsFinished(id)) continue;
    file->finished.push_back(id);
    added = true;
  }
  if (file->finished.size() > kFinishedKept) file->finished.erase(file->finished.begin(), file->finished.begin() + static_cast<std::ptrdiff_t>(file->finished.size() - kFinishedKept));
  return added;
}
// The markers a snapshot may use (PublishSnapshot::removals: by the Hub id of the thing, the marker's id).
//   - one in `file` as finished does nothing;
//   - one made for another vault does nothing (and is dropped after a new pairing);
//   - one that has a Hub id that the ids of this run do not give for the thing contradicts it: it is not used (never a trash for an id that is missing or changed), and is told in `contradicted`;
//   - with no vault known (nothing is sent either) none is used.
// `hub_of` gives the Hub's id for the browser's id of a thing (the node ids as they are now).
struct Use {
  std::map<std::string, std::string> removals;  // Hub id -> marker id
  std::map<std::string, std::pair<std::string, std::string>> moved;  // Hub id -> the id the thing has in the Profile it was moved to, and that Profile (Marker::to, ::to_profile)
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
    if (!m.to.empty()) use.moved[hub] = {m.to, m.to_profile};
  }
  return use;
}
// What the collector needs of the record of deletions, and what it learned (phone_sync_collect.h: AppendProfile). `on` false: the snapshot does not note removals (a look that is no send).
struct Noted {
  bool on = false;
  std::string vault;
  File file;
  Use use;                          // out: what the markers of the Profiles read came to
  std::set<std::string> withdrawn;  // out: the markers whose thing is in the lists again
};

}  // namespace crescent::removals

#endif  // CRESCENT_REMOVAL_FILE_H_
