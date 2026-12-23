// Copyright 2026 Crescent Authors. MIT License.
// removals.json (docs/plans/removals-without-questions.md, 7.2 and 7.4): what has come of the markers, kept beside the sync data of this role and vault. Read before anything is sent or applied.
#ifndef CRESCENT_REMOVAL_LEDGER_H_
#define CRESCENT_REMOVAL_LEDGER_H_

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "crescent/removal_file.h"

class PrefService;

namespace crescent {

inline constexpr char kRemovalsFile[] = "removals.json";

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

#endif  // CRESCENT_REMOVAL_LEDGER_H_
