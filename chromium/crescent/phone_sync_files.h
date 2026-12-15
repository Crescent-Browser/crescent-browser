// Copyright 2026 Crescent Authors. MIT License.
// Reading phone sync's own files, the publisher's record and the ids of what a phone made. A file that is not there yet (the first run) is not one that cannot be read:
// taken for none, the browser's whole state would be set over the changes a phone has made.
#ifndef CRESCENT_PHONE_SYNC_FILES_H_
#define CRESCENT_PHONE_SYNC_FILES_H_

#include <optional>
#include <string>

#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"

namespace crescent::phone_sync {

// The text of the file at `path`; "" when there is none; nullopt when there is, or may be, one that cannot be read, or it is empty (what is written here is written whole,
// and never empty). Blocks.
inline std::optional<std::string> ReadSyncFile(const base::FilePath& path) {
  const base::File file(path, base::File::FLAG_OPEN | base::File::FLAG_READ);
  if (!file.IsValid()) {
    if (file.error_details() == base::File::FILE_ERROR_NOT_FOUND) {
      return std::string();
    }
    return std::nullopt;
  }
  std::string text;
  if (!base::ReadFileToString(path, &text) || text.empty()) {
    return std::nullopt;
  }
  return text;
}

}  // namespace crescent::phone_sync

#endif  // CRESCENT_PHONE_SYNC_FILES_H_
