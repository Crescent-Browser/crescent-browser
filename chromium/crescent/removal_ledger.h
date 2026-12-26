// Copyright 2026 Crescent Authors. MIT License.
// removals.json (docs/plans/removals-without-questions.md, 7.2 and 7.4): what has come of the markers, kept beside the sync data of this role and vault. Read before anything is sent or applied.
#ifndef CRESCENT_REMOVAL_LEDGER_H_
#define CRESCENT_REMOVAL_LEDGER_H_

#include <cstdint>
#include <optional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "crescent/removal_file.h"

class PrefService;

namespace crescent {

inline constexpr char kRemovalsFile[] = "removals.json";

// removals.json: what has come of the markers (the ids of the finished ones), one file for the sync data of this role and vault. The ledger is read before anything is sent or applied;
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
  // The last write failed (a full or locked disk): a deletion made in a Profile that is not loaded waits for it (KeepBindings).
  bool write_failed() const { return write_failed_; }

  // These markers have ended (carried out, or withdrawn). The file is written first; then the markers are dropped from the loaded Profiles' preferences, and only those whose id is on disk
  // (a marker that was ended and whose write is still going or failed stays, and is ended again by the next look). Asked before the ledger is ready, they wait.
  void Ended(const std::set<std::string>& ids);
  // Keeps the Hub ids that markers of a Profile that is not loaded were bound to (removal_file.h: File::bound). Such a marker is used once the file that has its binding is on disk.
  void KeepBindings(const std::map<std::string, std::string>& bindings);
  // Whether some were written since this was last asked: the deletion that waited for it can be sent now, and nothing else would say so.
  bool TakeBound() { return std::exchange(bound_, false); }
  // Whether the marker has ended, written or not: it stands for nothing any more, so a new deletion of the same thing is a new marker, not this one (AddMarkers).
  bool IsEnded(const std::string& id) const { return file_.IsFinished(id) || ending_.count(id) > 0; }

 private:
  friend class base::NoDestructor<RemovalLedger>;
  RemovalLedger();
  ~RemovalLedger();
  void OnRead(uint64_t generation, base::FilePath file, std::string vault, std::optional<std::string> text);
  void Write(removals::File content, base::OnceCallback<void(bool)> then);
  void OnWritten(uint64_t generation, removals::File written, std::set<std::string> ids, bool ok);
  void DropEnded(const std::set<std::string>& ids);

  base::FilePath path_;
  std::string reading_vault_;
  removals::File file_;               // what is ON DISK: a marker is finished here only once its write was made
  std::set<std::string> ending_;      // ended and not on disk yet (being written, or the write failed)
  std::set<std::string> writing_;     // of those, the ones in a write that is going
  void OnBound(uint64_t generation, removals::File written, bool ok);
  std::map<std::string, std::string> binding_;  // bindings asked for that are not on disk yet
  bool ready_ = false, unreadable_ = false;
  uint64_t generation_ = 0;
  bool write_failed_ = false;
  bool bound_ = false;
  int failed_writes_ = 0;  // writes that failed in a row: the wait before the next try
  std::set<std::string> waiting_ended_;
  base::WeakPtrFactory<RemovalLedger> weak_factory_{this};
};

}  // namespace crescent

#endif  // CRESCENT_REMOVAL_LEDGER_H_
