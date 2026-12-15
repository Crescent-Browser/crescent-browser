// Copyright 2026 Crescent Authors. MIT License.
// Where a Profile's snapshots are kept (docs/page-snapshots.md section 6): "Crescent Snapshots/" in the Profile's folder, a file per snapshot
// ("<id>.html") and index.json, written on one sequence off the UI thread. Local only for now: the phone-sync Hub serves the same files later.
#ifndef CRESCENT_SNAPSHOT_STORE_H_
#define CRESCENT_SNAPSHOT_STORE_H_

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "crescent/snapshot_cleanup_policy.h"
#include "crescent/snapshot_policy.h"

class Profile;

namespace crescent {

base::FilePath SnapshotFolder(Profile* profile);

struct SnapshotSaveResult {
  SnapshotSpace space = SnapshotSpace::kFits;
  bool written = false;  // false with kFits: the disk refused the write
};

// Keeps a new snapshot: checks the space (the Profile's limit, the disk floor), writes the file and adds it to the index. `entry.id` names it.
void SaveSnapshot(Profile* profile, std::string html, SnapshotEntry entry, base::OnceCallback<void(SnapshotSaveResult)> done);

// The file's bytes, or nothing when it isn't kept (any more).
void ReadSnapshot(Profile* profile, std::string id, base::OnceCallback<void(std::optional<std::string>)> done);

struct SnapshotListing {
  std::vector<SnapshotEntry> entries;  // newest first
  int64_t used = 0;
  int64_t disk_free = -1;
};
void ListSnapshots(Profile* profile, base::OnceCallback<void(SnapshotListing)> done);

// Every snapshot file in the folder with when it was last written, for the cleanup of files nothing uses
// (crescent/snapshot_cleanup_policy.h). Files only: the index is not read.
void ListSnapshotFiles(Profile* profile, base::OnceCallback<void(std::vector<SnapshotFileFact>)> done);

// Removes the files named (all of them when `ids` is empty and `all` is set) and their index entries.
void DeleteSnapshots(Profile* profile, std::vector<std::string> ids, bool all, base::OnceClosure done);

// A new random id (IsSnapshotId).
std::string NewSnapshotId();

}  // namespace crescent

#endif  // CRESCENT_SNAPSHOT_STORE_H_
