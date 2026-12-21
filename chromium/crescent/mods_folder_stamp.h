// Copyright 2026 Crescent Authors. MIT License.
// A short fingerprint of the mods/ folder of the config folder (v0.2 step 7, PR 13): the config service looks at it after every folder event, and tells the mods service when
// it is not what it was, so that a mod edited, added or removed is read again. It says nothing of what a mod holds: the reader (native/core/config/mod_folder_read.h) does.
#ifndef CRESCENT_MODS_FOLDER_STAMP_H_
#define CRESCENT_MODS_FOLDER_STAMP_H_

#include <string>

#include "base/files/file_path.h"

namespace crescent {

// The stamp of `mods_folder` (native/core/config/mods_stamp.h, where it is made and tested): every entry below it with its kind, size, inode, modification time and change
// time to the nanosecond, links shown as links and never followed, the walk bounded as it goes. Empty when the folder is not there. The same folder in the same state gives
// the same stamp, and any entry added, removed, renamed, rewritten or touched gives another one. Windows has no mods: always empty.
std::string ModsFolderStamp(const base::FilePath& mods_folder);
// Whether the stamp is of a mods/ that was not looked at whole (too many entries, or too deep). Such a stamp cannot say that nothing changed, so the config service tells the
// mods service at every look, and the mods service reads the mods it tracks again by name.
bool ModsFolderStampIsPartial(const std::string& stamp);

}  // namespace crescent

#endif  // CRESCENT_MODS_FOLDER_STAMP_H_
