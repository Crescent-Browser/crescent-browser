// Copyright 2026 Crescent Authors. MIT License.
// When crash files were written, for the crash note (crash_note.h). Only the names and the times of the folder's entries are looked at. A crash file is never opened, read,
// copied or moved: it holds parts of the browser's memory. (That is also why Chromium's own list, CreateCrashUploadList, is not asked: on macOS it opens each file.)
#ifndef CRESCENT_CRASH_NOTE_FILES_H_
#define CRESCENT_CRASH_NOTE_FILES_H_

#include <cstddef>
#include <optional>
#include <vector>

#include "base/files/file_path.h"
#include "base/time/time.h"

namespace crescent {

// How many entries of the folder's parts are read, of any kind and in all. The scan stops at this one, and the list is then not complete: a folder of any size costs no more
// time and memory than this.
inline constexpr size_t kMostCrashEntries = 5000;

// The times of the crash files in `folder` (where the crash reporter keeps them), the newest first. Only the parts that Crashpad has on this system are looked into. Only regular files count; a link or a folder with such a name does not.
// None ("not known", which is something else than no crash file) when the folder cannot be opened for any reason, or when it or a part of it is itself a link: a link is not
// followed. A link higher up is followed, as everywhere else: a data folder that is kept on another disk is an ordinary setup.
// `complete` is false when a part or an entry is there and could not be looked at, or when kMostCrashEntries were read: there may be others then. May block.
std::optional<std::vector<base::Time>> CrashFileTimes(const base::FilePath& folder, bool& complete);

}  // namespace crescent

#endif  // CRESCENT_CRASH_NOTE_FILES_H_
