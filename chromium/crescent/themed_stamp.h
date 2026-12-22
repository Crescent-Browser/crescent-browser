// Copyright 2026 Crescent Authors. MIT License.
// A short fingerprint of what the theme templates read from the config folder (v0.2 step 6, A2): the files directly in themed/ (never themed/out/, which Crescent writes
// itself) and local/themed.toml. The config service looks at it after every folder event, and tells the themed service when it is not what it was, so that a template or the
// targets file that was edited, added or removed is rendered again.
#ifndef CRESCENT_THEMED_STAMP_H_
#define CRESCENT_THEMED_STAMP_H_

#include <string>

#include "base/files/file_path.h"

namespace crescent {

// "name size modified" for each file of themed/ (a link is followed, so a template that is a link shows its target's size and time; at most 1,024 entries are looked at, and
// a longer folder says so), then the same for local/themed.toml ("none" when it is not there). Folders, themed/out/ among them, are not part of it. The same files in the same
// state give the same stamp, and any file added, removed, renamed, rewritten or touched gives another. Empty when `config_folder` is empty. May block.
std::string ThemedStamp(const base::FilePath& config_folder);

}  // namespace crescent

#endif  // CRESCENT_THEMED_STAMP_H_
