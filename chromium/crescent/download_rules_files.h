// Copyright 2026 Crescent Authors. MIT License.
// What the download rules (native/core/config/downloads_map.h) need from the disk: the folder a rule names, checked and made; the second look at it; and what a
// finished file has to show before a record is made of it. Everything here blocks: never on the UI thread. A dangling link, an I/O error and "not there" are three
// answers, and every doubt refuses.
//
// POSIX only. Elsewhere no identity is read, so a rule's folder is never used and no file is recorded.
#ifndef CRESCENT_DOWNLOAD_RULES_FILES_H_
#define CRESCENT_DOWNLOAD_RULES_FILES_H_

#include <cstdint>
#include <optional>
#include <string>

#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/platform_file.h"
#include <native/core/config/downloads_map.h>

namespace crescent {

// The largest download a record is made of: the file is read whole to show that it is the one that was downloaded. About two seconds from memory on an Apple
// Silicon Mac, and as long as reading the file takes from a disk.
inline constexpr int64_t kMaxRecordedDownloadBytes = int64_t{2} << 30;
inline constexpr char kDownloadTooLargeToOpen[] = "the file is larger than 2 GiB";

// Whether the file is on a volume that macOS calls local (MNT_LOCAL: a disk of this computer or one plugged into it, not one on the network). False when that cannot be
// told, and on other systems, which open nothing. On a volume whose server does not answer this may never return, so ask it where nobody waits.
bool IsOnLocalVolume(const base::FilePath& file);

// What is at a path, following no link. `exists` is false when it is not there, and also when it could not be looked at.
config::FileFacts LookAtDownloadFile(const base::FilePath& path);
// `folder` with every link followed, and its identity. Nothing when it is not a folder that exists.
std::optional<config::ResolvedFolder> ResolveDownloadFolder(const base::FilePath& folder);

// One download a rule matched, as the browser knows it before the folder has been looked at.
struct DownloadTargetRequest {
  DownloadTargetRequest();
  DownloadTargetRequest(DownloadTargetRequest&&);
  DownloadTargetRequest& operator=(DownloadTargetRequest&&);
  ~DownloadTargetRequest();

  config::DownloadsResolved rules;
  config::DownloadSubject subject;
  config::PlaceInputs places;
  config::DownloadFolderInputs folder_inputs;  // paths as they are written; they are resolved here
  base::FilePath directory;                    // what Chromium chose
  base::FilePath file_name;
  bool folder_managed = false;                 // a policy sets the folder: a rule does not move it
};

struct DownloadTarget {
  DownloadTarget();
  DownloadTarget(const DownloadTarget&);
  DownloadTarget(DownloadTarget&&);
  DownloadTarget& operator=(const DownloadTarget&);
  DownloadTarget& operator=(DownloadTarget&&);
  ~DownloadTarget();

  // The rule that is in force for this download; nothing when none matched or the winning one cannot be used.
  std::optional<config::DownloadPlan> plan;
  base::FilePath directory;  // where to save and as what; Chromium's own when the rule leaves them
  base::FilePath file_name;
  bool folder_set = false;
  bool name_set = false;
  std::string notice;        // why the rule does nothing, for the person; empty when there is nothing to say
};

// Plans the download, checks the rule's folder on its real path, makes the missing folders, and checks what was made (the steps of the core's contract).
DownloadTarget DecideDownloadTarget(DownloadTargetRequest request);

// The second look, right before the path is reserved. False when the folder is not the one that was checked; `notice` then says why.
bool RecheckDownloadFolder(config::DownloadPlan plan, std::string* notice);

// A completed download whose folder or name a rule gave.
struct FinishedDownload {
  FinishedDownload();
  FinishedDownload(const FinishedDownload&);
  FinishedDownload(FinishedDownload&&);
  FinishedDownload& operator=(const FinishedDownload&);
  FinishedDownload& operator=(FinishedDownload&&);
  ~FinishedDownload();

  base::FilePath file;    // where the download ended up
  base::FilePath folder;  // where it was to go: the rule's folder, or Chromium's when the rule gave only a name
  std::string sha256;     // the download's own, as raw bytes (download::DownloadItem::GetHash)
  int64_t size = -1;      // how many bytes it received
};

struct DownloadRecordLook {
  DownloadRecordLook();
  DownloadRecordLook(const DownloadRecordLook&);
  DownloadRecordLook(DownloadRecordLook&&);
  DownloadRecordLook& operator=(const DownloadRecordLook&);
  DownloadRecordLook& operator=(DownloadRecordLook&&);
  ~DownloadRecordLook();

  std::optional<config::CleanupRecord> record;  // without completed_ms
  std::string notice;                           // why there is none, when the person should know
};

// The record clean-up keeps of this download, or none: the plan does not clean up, the file is not where it was to go, the folder is not the one that was checked, or
// what is at the path is not, byte for byte, what was downloaded. The file is read through one handle, and its identity, size and times have to be the same before and
// after. The folder is judged after that.
DownloadRecordLook LookAtFinishedDownload(const config::DownloadPlan& plan, const FinishedDownload& download);

// Reads `size` bytes from the start of `file`, and that it ends there: false when it is shorter, longer or cannot be read. The bytes' hash goes to `sha256`, as raw
// bytes, and the bytes to `content`, which may be null.
bool ReadDownloadedBytes(base::File* file, int64_t size, config::DownloadContentCheck* content, std::string* sha256);

// A finished download, read whole through one handle that stays open, so that what opens it can be tied to that file and not to a path.
struct DownloadToOpen {
  DownloadToOpen();
  DownloadToOpen(DownloadToOpen&&);
  DownloadToOpen& operator=(DownloadToOpen&&);
  ~DownloadToOpen();

  config::DownloadOpenFacts facts;  // as given, with what the disk says filled in. What it does not say keeps the answer that refuses
  std::string refusal;              // a reason that is about the folder or the size; empty: ask config::DecideDownloadOpen
  base::FilePath path;              // the file, its folder resolved
  base::ScopedPlatformFile file;    // the handle the bytes were read through; not valid when they are not what was downloaded
};
// What the disk says about a finished download a rule may open: it is byte for byte what was downloaded and is still at its path; its folder is `download.folder`
// and the one that was checked (an empty `download.folder` is a place the person chose, which is not looked at); its execute bits, its quarantine mark, and whether what
// is in it, seen in the one read that makes the hash, is what its name says.
DownloadToOpen LookAtDownloadToOpen(const config::DownloadPlan& plan, const FinishedDownload& download, const config::DownloadOpenFacts& facts);

// True while what is at `path` is a regular file with the identity, size and times of the record.
bool HasRecordedFacts(const config::CleanupRecord& record, const base::FilePath& path);
// HasRecordedFacts at the record's own path, in the record's own folder.
bool IsRecordedDownloadFile(const config::CleanupRecord& record);

}  // namespace crescent

#endif  // CRESCENT_DOWNLOAD_RULES_FILES_H_
