// Copyright 2026 Crescent Authors. MIT License.
// What download rules ask of macOS. It blocks.
#ifndef CRESCENT_DOWNLOAD_RULES_MAC_H_
#define CRESCENT_DOWNLOAD_RULES_MAC_H_

#include "base/files/file_path.h"
#include "crescent/download_cleanup.h"

namespace crescent {

// Moves the record's file to the Trash, from where it can be put back. Never deletes. The file is held by a file reference URL from the look to the move, so a file put
// at the path in between is not the one that goes. `test_folder`, when not empty, stands in for the Trash (the live test).
TrashResult MoveDownloadToTrash(const config::CleanupRecord& record, const base::FilePath& test_folder);

}  // namespace crescent

#endif  // CRESCENT_DOWNLOAD_RULES_MAC_H_
