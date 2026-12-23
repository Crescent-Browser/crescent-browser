// Copyright 2026 Crescent Authors. MIT License.
// Clean-after (docs/plans/v0.2/files-and-rules.md, (g)): the records of files a rule with `clean_after_days` placed, kept in one file in the Profile, and the sweep
// that moves a due one to the Trash. The decisions are the core's (downloads_map.h); this reads the disk and keeps the file. A file is only ever moved, by the mover the
// caller gives, never deleted. Everything here blocks but SetDownloadCleanupRules, and one lock makes two calls at once take turns.
#ifndef CRESCENT_DOWNLOAD_CLEANUP_H_
#define CRESCENT_DOWNLOAD_CLEANUP_H_

#include <cstdint>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "crescent/download_rules_files.h"
#include <native/core/config/downloads_map.h>

namespace crescent {

inline constexpr char kDownloadCleanupFileName[] = "Crescent Download Cleanup";
inline constexpr size_t kMaxTrashedDownloads = 500;

// A download whose file a sweep moved, for the Library's mark.
struct TrashedDownload {
  TrashedDownload();
  TrashedDownload(std::string guid, std::string rule_id);
  TrashedDownload(const TrashedDownload&);
  TrashedDownload(TrashedDownload&&);
  TrashedDownload& operator=(const TrashedDownload&);
  TrashedDownload& operator=(TrashedDownload&&);
  ~TrashedDownload();

  std::string guid;
  std::string rule_id;
  bool operator==(const TrashedDownload&) const = default;
};

struct CleanupOutcome {
  CleanupOutcome();
  CleanupOutcome(const CleanupOutcome&);
  CleanupOutcome(CleanupOutcome&&);
  CleanupOutcome& operator=(const CleanupOutcome&);
  CleanupOutcome& operator=(CleanupOutcome&&);
  ~CleanupOutcome();

  std::vector<std::string> moved;  // "name (rule id)", for the person
  std::vector<TrashedDownload> trashed;  // every one remembered, not only this sweep's
};

enum class TrashResult {
  kMoved,
  kNotTheFile,  // what is there is no longer the recorded file: the record goes
  kFailed,      // tried again a day later
};
// Moves the record's file to the Trash, after looking once more at what it is about to move.
using TrashFile = base::RepeatingCallback<TrashResult(const config::CleanupRecord&)>;

// The rules as they read now. A sweep that is running ends when they change. Any thread.
void SetDownloadCleanupRules(config::DownloadsResolved rules);
// Keeps the record of a finished download (LookAtFinishedDownload, with completed_ms set).
bool RecordDownloadForCleanup(const base::FilePath& store, config::CleanupRecord record, const std::string& guid);
// One sweep, by the rules as they read now. `now_ms` is the wall clock. With no store nothing is written.
CleanupOutcome SweepDownloadCleanup(const base::FilePath& store, int64_t now_ms, const TrashFile& trash);
std::vector<TrashedDownload> ReadTrashedDownloads(const base::FilePath& store);

}  // namespace crescent

#endif  // CRESCENT_DOWNLOAD_CLEANUP_H_
