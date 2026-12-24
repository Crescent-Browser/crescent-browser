// Copyright 2026 Crescent Authors. MIT License.
// A short fingerprint of the mods/ folder of the config folder (v0.2 step 7, PR 13): the config service looks at it after every folder event, and tells the mods service when
// it is not what it was, so that a mod edited, added or removed is read again. It says nothing of what a mod holds: the reader (mod_folder_read.h) does.
//
// The walk is bounded as it goes: no folder is listed past what is left of the budget, and at most kModsStampMaxEntries lines are ever held, however large mods/ is. Each
// entry is stamped with its kind, size, inode, modification time and change time to the nanosecond (where the file system keeps them), so an edit that keeps the size and
// happens within a millisecond of the last one is still seen. Nothing is followed: a link is stamped as a link.
//
// POSIX only, like the file layer under it.
#pragma once

#include <cstddef>
#include <string>

#include "native/core/fs/fs.h"

namespace crescent::config {

// The most entries looked at, in all. A folder with more says so in its stamp, which then ends in kModsStampPartialMark (the reader refuses it anyway).
inline constexpr size_t kModsStampMaxEntries = 10000;
// How deep the walk goes below mods/. A mod's own folders are no deeper than this (kMaxFolderDepth), and a deeper one is stamped as a folder that was not entered.
inline constexpr int kModsStampMaxDepth = 40;

// The end of a stamp of a folder that was not looked at whole (more entries than the budget, or folders deeper than the walk goes).
inline constexpr char kModsStampPartialMark = '~';

// The stamp of the folder at `mods_path`: empty when it is not there, "link" for a link and "file" for anything that is not a folder (so that a change from one to another is
// seen), else "<number of lines>:<hash>". The same folder in the same state gives the same stamp; any entry added, removed, renamed, rewritten or touched gives another.
std::string ModsStamp(const std::string& mods_path);
// What a walk could not look at: a stamp is made all the same, and is then of the error and not of what is behind it.
struct ModsStampTrouble {
  int error = 0;     // 0: everything was looked at, as far as the bounds go
  std::string path;  // the first one, below the folder; empty for the folder itself
};
// The stamp of the folder that is open, whatever has its name by now. For the same folder it is the one that ModsStamp gives, with or without `trouble`.
std::string ModsStampOf(const fs::Folder& folder, ModsStampTrouble* trouble = nullptr);
// Whether the stamp is of a folder that was not looked at whole. Such a stamp cannot say that nothing changed: an edit past the budget leaves it as it was. The caller looks at
// the mods it tracks again whenever it looks (the mods service reads each of them by name, however big mods/ is).
bool ModsStampIsPartial(const std::string& stamp);

}  // namespace crescent::config
