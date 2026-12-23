// Copyright 2026 Crescent Authors. MIT License.
// A commit of preferences that says whether they are on disk. CommitPendingWrite's reply comes after the write, also after one that failed (a full disk, a file another program
// holds open), so a sync record written on that reply could name pins the file lacks; the next start reads a pin the record names and the list lacks as removed, and sync would
// trash it on every device (native/core/sync/publisher.h: PublishSnapshot::pins_kept).
#ifndef CRESCENT_PREFS_ON_DISK_H_
#define CRESCENT_PREFS_ON_DISK_H_

#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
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

// Writes every store now and reads the files back. `then(true)` when each file holds the named preferences as they were at this call, and none of those that had no value
// then. Each named list or dictionary is marked for writing first, so that a write that failed before is made again by this one. A preference not registered is left out.
void CommitAndCheckOnDisk(const std::vector<StoredPrefs>& stores, const std::vector<std::string>& keys, base::OnceCallback<void(bool)> then);

}  // namespace crescent

#endif  // CRESCENT_PREFS_ON_DISK_H_
