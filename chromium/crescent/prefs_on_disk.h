// Copyright 2026 Crescent Authors. MIT License.
// A commit of preferences that says whether they are on disk. CommitPendingWrite's reply comes after the write, also after one that failed (a full disk, a file another program
// holds open), so a sync record written on that reply could name pins the file lacks; the next start reads a pin the record names and the list lacks as removed, and sync would
// trash it on every device (native/core/sync/publisher.h: PublishSnapshot::pins_kept).
#ifndef CRESCENT_PREFS_ON_DISK_H_
#define CRESCENT_PREFS_ON_DISK_H_

#include <set>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/time/time.h"
#include "base/values.h"

class PrefService;

namespace crescent {

// One preference store and the file it is kept in.
struct StoredPrefs {
  raw_ptr<PrefService> prefs = nullptr;
  base::FilePath file;
};

// Marks the list or dictionary at `key` as changed although its value is the same, so that the next commit writes the store again: what a write that failed needs.
void MarkForWriting(PrefService* prefs, const std::string& key);

// What the file must hold of `keys` once `prefs` is written: the value of each one that is set, and none of each one that is not. A preference not registered is left out.
// Read by the value, whatever its type: the kept and removed pins are lists, and asking for a list as a dictionary ends the browser.
void ExpectOnDisk(const PrefService& prefs, const std::vector<std::string>& keys, base::DictValue* present, std::vector<std::string>* absent);

// Writes every store now and reads the files back. `then` gets the files that do not hold the named preferences as they were at this call, or hold one that had no value then: empty when
// everything is on disk. Each named list or dictionary is marked for writing first, so that a write that failed before is made again by this one. A preference not registered is left out.
// `then` is always run, and once: a store that has not answered after `patience` (its Profile went away in the middle of it) counts as not written; the others are looked at then.
inline constexpr base::TimeDelta kCommitPatience = base::Seconds(20);
void CommitAndCheckOnDisk(const std::vector<StoredPrefs>& stores, const std::vector<std::string>& keys, base::OnceCallback<void(std::set<base::FilePath>)> then,
                          base::TimeDelta patience = kCommitPatience);

// Writes one store now, and has `look` (on another thread) say of the file, read back whole, whether it holds what the caller needs: for one who asks after a few records of its own, whatever else is changed in the same
// lists meanwhile. The lists and dictionaries of `keys` are marked for writing first. `then` is always run, and once: false when the file cannot be read or `look` says no, nothing when it has not answered after `patience`.
void CommitAndLook(PrefService* prefs, const base::FilePath& file, const std::vector<std::string>& keys, base::OnceCallback<bool(const base::DictValue& preferences)> look, base::OnceCallback<void(std::optional<bool>)> then,
                   base::TimeDelta patience = kCommitPatience);

}  // namespace crescent

#endif  // CRESCENT_PREFS_ON_DISK_H_
