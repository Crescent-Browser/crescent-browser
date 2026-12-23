// Copyright 2026 Crescent Authors. MIT License.
// The record of deletions in the browser (docs/plans/removals-without-questions.md, 7.1 and 7.2): the markers a Profile keeps in its preferences, the two lists that can drop an id (the registry
// of Spaces and the folders) written with the reason, and removals.json, which holds what has come of the markers. The rules are removal_markers.h.
#ifndef CRESCENT_REMOVAL_PREFS_H_
#define CRESCENT_REMOVAL_PREFS_H_

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/values.h"
#include "crescent/removal_markers.h"
#include "crescent/workspace_registry.h"

class PrefService;

namespace crescent {

// (kRemovalMarkersPref, in workspace_registry.h: the Profile's list of {"id","thing","type"[,"vault","hub"]}, the deletions the person made here that sync has not finished with.)
inline constexpr char kRemovalsFile[] = "removals.json";

// The markers as the Profile has them (an entry that is not whole is left out).
std::vector<removals::Marker> ReadRemovalMarkers(PrefService* prefs);
// Writes the list (no commit).
void WriteRemovalMarkers(PrefService* prefs, const std::vector<removals::Marker>& markers);

// The person deleted these things (`type`: removals::kPin, kFolder or kSpace): a marker for each, in the same change of preferences as the list the things left, committed at once. A thing
// that has a marker already gets no second.
void NoteDeleted(PrefService* prefs, const char* type, const std::set<std::string>& things);
// The same for a marker made in advance (a pin removed now and written with the next pass of the kept pins): the ids it will have.
removals::Marker NewMarker(const char* type, const std::string& thing);
void AddMarkers(PrefService* prefs, const std::vector<removals::Marker>& markers);

// The ids of the Spaces and folders the Profile has now, and the pins it keeps.
removals::Present PresentIn(PrefService* prefs);

// The lists that can drop an id, written with the reason. A marker is written for each id that left, when `why` is the person's own deletion; the markers of things that are in the new list are
// dropped. The write is committed at once when a marker was written. There is no default for the reason.
void SetSpaceRegistry(PrefService* prefs, base::DictValue registry, removals::Why why);
void SetSidebarFolders(PrefService* prefs, base::DictValue folders, removals::Why why);

// The check of 7.1: every id that leaves a list has a marker or a named reason. On with --crescent-check-removals and in QA runs of sync (--crescent-phone-sync-qa); it logs and counts, and never
// stops the browser. `CheckRemovals` looks at the Profile's two lists against what was seen of them last (call it once for each look); `NoteDropped` is for the pins, which have a list of their own.
bool CheckingRemovals();
void CheckRemovals(PrefService* prefs);
void NoteDropped(PrefService* prefs, const std::set<std::string>& ids, bool declared);
int UndeclaredDropCount();

// removals.json: what has come of the markers (finished ones, and the watches of 7.4), one file for the sync data of this role and vault. The ledger is read before anything is sent or applied;
// a marker is dropped from the preferences only after the file that says it is finished is written.
class RemovalLedger {
 public:
  using PrefsSource = base::RepeatingCallback<std::vector<PrefService*>()>;
  static RemovalLedger* Get();
  // Where the loaded Profiles' preferences are found (the host that reads the Profiles sets it once).
  static void SetLoadedPrefsSource(PrefsSource source);

  // This role keeps its sync data in `file`'s folder and is in `vault` ("" while that is not known). Read again when either changes. The file is read on a thread that may block; ready() when it has been.
  void Bind(const base::FilePath& file, const std::string& vault);
  // This role has stopped: nothing is sent or applied by it.
  void Unbind();
  bool ready() const { return ready_; }
  const std::string& vault() const { return file_.vault; }
  const removals::File& file() const { return file_; }
  // A file that was there and could not be read (it is then taken for an empty one, which loses nothing: a marker still in the preferences does what it did).
  bool unreadable() const { return unreadable_; }

  // These markers have ended (carried out, or withdrawn). The file is written first; then the markers are dropped from the loaded Profiles' preferences. Asked before the ledger is ready, they wait.
  void Ended(const std::set<std::string>& ids);
  // The watches of the plan, and what is left of them after a repair (a repair asks for the whole list).
  void AddWatches(const std::vector<sync::RemovalWatch>& watches, int64_t now_ms);
  // A repair that was asked about `asked` left `rest` (RepairRemovals): the watches added since it was asked stay. The ones that are older than 30 days are let go of.
  void WatchesRepaired(const std::vector<sync::RemovalWatch>& asked, std::vector<sync::RemovalWatch> rest, int64_t now_ms);
  const std::vector<sync::RemovalWatch>& watches() const { return file_.watches; }

 private:
  friend class base::NoDestructor<RemovalLedger>;
  RemovalLedger();
  ~RemovalLedger();
  void OnRead(uint64_t generation, base::FilePath file, std::string vault, std::optional<std::string> text);
  void Write(base::OnceClosure then);
  void DropEnded(const std::set<std::string>& ids);

  base::FilePath path_;
  std::string reading_vault_;
  removals::File file_;
  bool ready_ = false, unreadable_ = false;
  uint64_t generation_ = 0;
  std::set<std::string> waiting_ended_;
  base::WeakPtrFactory<RemovalLedger> weak_factory_{this};
};

}  // namespace crescent

#endif  // CRESCENT_REMOVAL_PREFS_H_
