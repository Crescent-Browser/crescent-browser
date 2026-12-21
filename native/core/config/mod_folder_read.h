// Copyright 2026 Crescent Authors. MIT License.
// A mod's folder read from disk (v0.2 step 7, PR 13): the one reader that `crescent mods validate`, `crescent mods list` and the browser's mods service share, so that they cannot
// disagree about what a folder holds. It lists a folder and reads every file in it into the data native/core/config/mod_manifest.h wants (ReadModFolder), and keeps the bytes
// it read: the browser stages a mod from those bytes, never by copying the folder again.
//
// Everything is asked of an open folder by the entry's name, never by a path, so what was looked at is what is opened: a link, a hard link, a file that grew, a file that
// went while the folder was read, are all told apart and none is followed. A reading that the file system would not give whole is no reading: it has no hash and no item.
//
// POSIX only (it uses the file layer, native/core/fs/fs.h); the Windows build leaves this file out.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "native/core/config/code_item.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/fs/fs.h"

namespace crescent::config {

// The files of one folder as they were read. `files` hold views into `storage`, so a ModFolderFiles is moved, never copied.
struct ModFolderFiles {
  ModFolderFiles() = default;
  ModFolderFiles(const ModFolderFiles&) = delete;
  ModFolderFiles& operator=(const ModFolderFiles&) = delete;
  ModFolderFiles(ModFolderFiles&&) = default;
  ModFolderFiles& operator=(ModFolderFiles&&) = default;

  std::deque<std::string> storage;  // the bytes the views in `files` point into
  std::vector<CodeFileInput> files;  // every entry looked at that is not a folder; a hidden one has no bytes
  std::vector<std::string> fs_problems;  // what the file system would not say: a path and a reason
  uint64_t bytes = 0;
  // The most bytes that are read in all: kMaxModBytes for a mod's folder. A staged copy is read back with exactly the bytes it is to have.
  uint64_t byte_limit = kMaxModBytes;
  // The most bytes the file manifest.json may have. A staged copy's manifest is the mod's with the generated fields added, so it is read back with the length it was made with
  // (the caller sets both limits from what the copy is to be), not with the limit of the source.
  uint64_t manifest_limit = kMaxModManifestBytes;
  size_t counted = 0;  // files and links that are not hidden
  size_t visited = 0;  // every entry looked at: files, folders and hidden ones, against kMaxModEntriesVisited
  bool stopped = false;
};

// Reads `root` and, below it, every folder that is not hidden. The walk stops once there are more files than a mod may have, more bytes, or more entries of any kind than
// kMaxModEntriesVisited: the problem says so, and nothing more is read, listed or kept. The manifest is looked at first.
void ReadFolderFiles(const fs::Folder& root, ModFolderFiles* out);

// A reading of a folder that the file system would not give whole is no reading: whatever it came to, it has no hash and no item (so no preview), and it is not ok.
void DropIfIncomplete(const ModFolderFiles& read, ModReading* reading);

// "512 bytes", "3 KB", "2 MB".
std::string SizeText(uint64_t bytes);

// One folder of mods/, read and checked.
struct ModDiskRead {
  ModDiskRead() = default;
  ModDiskRead(const ModDiskRead&) = delete;
  ModDiskRead& operator=(const ModDiskRead&) = delete;
  ModDiskRead(ModDiskRead&&) = default;
  ModDiskRead& operator=(ModDiskRead&&) = default;

  std::string folder;     // the folder's name
  std::string not_read;   // why the folder was not read at all ("it is a link, which is not loaded", "it is not a folder"); empty when it was
  std::vector<std::string> fs_problems;  // what the file system would not say, of the folder or of mods/ (a path and a reason)
  ModReading reading;     // the answer of ReadModFolder, made not ok when the file system gave a problem
  ModFolderFiles files;   // what was read
  // The folder was read whole and the mod is valid.
  bool Ok() const { return not_read.empty() && fs_problems.empty() && reading.ok; }
};

// Reads the mod `id` of `mods_folder` (the open folder mods/): what the entry is is asked of the open folder, a link or a file in its place is `not_read`, and what the file
// system would not say is in `fs_problems`. `mods_path` is only for the words of those problems.
ModDiskRead ReadModFromDisk(const fs::Folder& mods_folder, const std::string& id, const std::string& mods_path);

}  // namespace crescent::config
