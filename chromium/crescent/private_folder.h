// Copyright 2026 Crescent Authors. MIT License.
// A folder only this person can get into, for what sync keeps: keys, the library, the account session. Proved on Windows by private_folder_smoke.cc.
#ifndef CRESCENT_PRIVATE_FOLDER_H_
#define CRESCENT_PRIVATE_FOLDER_H_

#include "base/files/file_path.h"
#include "base/files/file_util.h"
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
//
// A new access list does not take back what was opened under the old one: a handle keeps the rights it was given. So a folder that others could get into is not
// closed where it is. What is in it is copied into a new folder that was closed from the moment it was made, the copy is read back against it, and the new one
// takes its name; the old one (`<name>.crescent-old`, then deleted) is all that an earlier handle reaches. Refused while something in it is held open. Cut short
// at any point, one of the two is whole, and the next call, or RecoverPrivateFolders, finishes or drops the copy (`<name>.crescent-new`).
[[nodiscard]] bool MakePrivateFolder(const base::FilePath& folder, bool mode_required = true);

// The folder `from` takes the name `to` on the same disk, or stays where it is: what every move of a pairing, a Hub or a staged copy uses. On Windows
// base::Move answers a refused rename (a file inside is held open) by copying the folder and deleting what it can, which leaves part of it under each
// name; base::ReplaceFile only renames. A name that is taken is the caller's to refuse first. Blocks.
inline bool RenameFolder(const base::FilePath& from, const base::FilePath& to) {
#if BUILDFLAG(IS_WIN)
  return base::ReplaceFile(from, to, nullptr);
#else
  return base::Move(from, to);
#endif
}

#if BUILDFLAG(IS_WIN)
// Gives a file that is there an access list of its own, protected from the folder's: this Windows account's, and nobody else's. False when it cannot.
bool MakePrivateFile(const base::FilePath& file);

// Finishes what a stopped browser left of the replacement of a folder directly under `parent`. For the start, before anything looks whether a folder is there:
// one that was between its two names is not. Blocks.
void RecoverPrivateFolders(const base::FilePath& parent);

// private_folder_smoke only: where a replacement is stopped as a crash would stop it, with nothing tidied, when `at` answers true. Null: nowhere.
enum class ReplaceStep { kCopying, kCopied, kOldAside, kNewInPlace };
void CrashPrivateFolderForTesting(bool (*at)(ReplaceStep));
#endif

}  // namespace crescent

#endif  // CRESCENT_PRIVATE_FOLDER_H_
