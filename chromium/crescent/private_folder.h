// Copyright 2026 Crescent Authors. MIT License.
// A folder only this person can get into, for what sync keeps: keys, the library, the account session. Proved on Windows by private_folder_smoke.cc.
#ifndef CRESCENT_PRIVATE_FOLDER_H_
#define CRESCENT_PRIVATE_FOLDER_H_

#include "base/files/file_path.h"
#include "build/build_config.h"

namespace crescent {

// Makes `folder`, and what is missing above it, and closes it to everyone else; a folder that is there already is closed the same way. False: nothing of a
// person's may be written there. Blocks.
//
// macOS and Linux: mode 0700. A caller that has always gone on when the mode could not be set passes `mode_required` false.
//
// Windows: inherited rights are not enough (a Profile on a second drive is usually open to every signed-in user). The folder gets an access list of its own,
// protected from the folders above it, with this user, SYSTEM and the Administrators, inherited by what is made in it. Refused, with no access list changed: a
// folder that is a link, another person's, under a link another person owns, on a disk without access lists, or holding a link or something another person made
// or was given by itself. True only when the folder and everything in it, read back, let in nobody else. `mode_required` does not change this.
[[nodiscard]] bool MakePrivateFolder(const base::FilePath& folder, bool mode_required = true);

#if BUILDFLAG(IS_WIN)
// Gives a file that is there an access list of its own, protected from the folder's: this Windows account's, and nobody else's. False when it cannot.
bool MakePrivateFile(const base::FilePath& file);
#endif

}  // namespace crescent

#endif  // CRESCENT_PRIVATE_FOLDER_H_
