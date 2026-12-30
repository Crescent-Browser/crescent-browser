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

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/values.h"
#include "crescent/removal_markers.h"
#include "crescent/workspace_registry.h"

class PrefService;

namespace crescent {

// (kRemovalMarkersPref, in workspace_registry.h: the Profile's list of {"id","thing","type"[,"vault","hub"]}, the deletions the person made here that sync has not finished with.)
// The markers as the Profile has them (an entry that is not whole is left out).
std::vector<removals::Marker> ReadRemovalMarkers(PrefService* prefs);
// How many entries of the list were not whole when it was last read: they are kept as they are, not used, and told in the log. 0 when all were.
size_t InvalidMarkerCount();
// Whether this computer syncs at all, as far as it is known (a deletion marker is an errand for the Hub; with no Hub there is none, and markers would pile up for good, rewritten every time). Unknown until the start
// has looked at the disk: markers are written then. `NoteThisComputerDoesNotSync`: no pairing of any account is on disk (none set aside or signed out either) and no Hub of its own: markers written early are cleared and
// none are written, until `NoteSyncInUse` (a role starts: sticky for the run, a Profile that joins later has nothing the Hub misses). An unlinked Profile on a computer that does sync keeps at most kMaxMarkers (oldest go).
inline constexpr size_t kMaxMarkers = 4096;
void NoteThisComputerDoesNotSync();
void NoteSyncInUse();
bool MarkersAreWanted();
// Runs `then` once MarkersAreWanted is an answer and no longer only the careful one: at once when it is, else as soon as the disk was looked at (mac_sync.h starts that look: mac_sync::WhenSyncIsKnown).
void WhenSyncIsKnown(base::OnceClosure then);
// Writes the list (no commit). An entry of the stored list that is not a whole marker stays in it.
void WriteRemovalMarkers(PrefService* prefs, const std::vector<removals::Marker>& markers);

// A marker for a thing the person deleted (its id made now: a pin removed this moment gets its marker written with the next pass of the kept pins).
// `of`: the preferences of the Profile the thing was in.
removals::Marker NewMarker(const char* type, const std::string& thing, const PrefService* of = nullptr);
// While it lives, a marker that is made for one of these things of `from` says where it went: things the person moved to another Profile, by the id each has there (space_menu.cc: the last steps of a move).
class ScopedMovedAway {
 public:
  ScopedMovedAway(const PrefService* from, const std::map<std::string, std::string>& to, const std::string& to_profile);
  ScopedMovedAway(const ScopedMovedAway&) = delete;
  ScopedMovedAway& operator=(const ScopedMovedAway&) = delete;
  ~ScopedMovedAway();

 private:
  std::set<std::pair<const PrefService*, std::string>> things_;  // (two Profiles made by the same import can have things with the same ids)
};
// Adds the markers (a thing that has one already gets no second); no commit: the caller commits with the list the things left.
void AddMarkers(PrefService* prefs, const std::vector<removals::Marker>& markers);

// The import's library (kImportedLibraryPref) written by a way that can delete pages, with the reason (an empty `library` clears it). The pages of the import that waited to become pins here (the Hub may have them as
// pins) and are removed or gone in `library` get a marker each, in the same write, when `why` is the person's own deletion. A removal made by the apply round (kApplied) or a rollback (kImported) gets none.
void SetImportedLibrary(PrefService* prefs, base::DictValue library, removals::Why why);

// The lists that can drop an id, written with the reason. A marker is written for each id that left, when `why` is the person's own deletion; the markers of things that are in the new list are
// dropped. The write is committed at once when a marker was written. There is no default for the reason.
void SetSpaceRegistry(PrefService* prefs, base::DictValue registry, removals::Why why);
void SetSidebarFolders(PrefService* prefs, base::DictValue folders, removals::Why why);

// While one lives, what is taken from the lists of `prefs` (the two above, the import's library, the kept pins) and the markers of it are not written one by one, but in one write at its end. For a thing in several lists:
// a browser that ends before it has lost nothing of the thing, and one that ends after it has all of it.
class ScopedOneRemoval {
 public:
  explicit ScopedOneRemoval(PrefService* prefs);
  ScopedOneRemoval(const ScopedOneRemoval&) = delete;
  ScopedOneRemoval& operator=(const ScopedOneRemoval&) = delete;
  ~ScopedOneRemoval();

 private:
  const raw_ptr<PrefService> prefs_;
};
// Writes a removal now, not with the next lazy write (a crash in between would bring the thing back), or with the rest of its ScopedOneRemoval.
void CommitRemoval(PrefService* prefs);

// The check of 7.1: every id that leaves a list has a marker or a named reason. On with --crescent-check-removals and in QA runs of sync (--crescent-phone-sync-qa); it logs and counts, and never
// stops the browser. `CheckRemovals` looks at the Profile's two lists against what was seen of them last (call it once for each look). The pins have a list of their own: a caller that lets one go for a
// named reason says so (`DeclareDropped`), and the one that writes the list asks whether each id that left it has a marker or a reason (`CheckDropped`).
bool CheckingRemovals();
void CheckRemovals(PrefService* prefs);
void DeclareDropped(PrefService* prefs, const std::set<std::string>& ids);
void CheckDropped(PrefService* prefs, const std::set<std::string>& dropped, const std::set<std::string>& marked);
int UndeclaredDropCount();

// A marker has ended (carried out, or withdrawn): removals.json says so first, then the marker is dropped from the loaded Profiles' preferences (removal_ledger.h).
void EndMarkers(const std::set<std::string>& ids);

}  // namespace crescent

#endif  // CRESCENT_REMOVAL_PREFS_H_
