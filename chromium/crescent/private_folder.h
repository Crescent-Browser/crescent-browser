// Copyright 2026 Crescent Authors. MIT License.
// A folder only this person can get into, for what sync keeps: keys, the library, the account session. Proved on Windows by private_folder_smoke.cc.
#ifndef CRESCENT_PRIVATE_FOLDER_H_
#define CRESCENT_PRIVATE_FOLDER_H_

#include "base/files/file_path.h"

namespace crescent {

// Makes `folder`, and what is missing above it, and closes it to everyone else; a folder that is there already is closed the same way. False: nothing of a
// person's may be written there. Blocks.
//
// macOS and Linux: mode 0700. A caller that has always gone on when the mode could not be set passes `mode_required` false.
//
// Windows: inherited rights are not enough (a Profile on a second drive is usually open to every signed-in user). The folder gets an access list of its own,
// protected from the folders above it, with this user, SYSTEM and the Administrators, inherited by what is made in it. True only when the folder and everything
// already in it, read back, belong to one of those three and let in nobody else: a folder that is a link, another person's, on a disk without access lists, or
// holding something another person made or was given, is refused. `mode_required` does not change this.
[[nodiscard]] bool MakePrivateFolder(const base::FilePath& folder, bool mode_required = true);

}  // namespace crescent

#endif  // CRESCENT_PRIVATE_FOLDER_H_
