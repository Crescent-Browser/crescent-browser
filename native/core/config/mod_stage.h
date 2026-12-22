// Copyright 2026 Crescent Authors. MIT License.
// Staging a mod (v0.2 step 7, PR 13): what runs is a copy that Crescent made of what it read, not the person's folder. A copy is made from the files that were read
// (mod_folder_read.h), never by copying the folder again, in `<staging root>/<id>/<content hash>/`, with the manifest the loader changes (StagedManifestText: the key, the
// runtime defaults, a history mod's page policy). Before it is used, a copy is read back and must be exactly what was read: the same files, the same bytes, nothing more,
// no link, no file with another name. A copy that differs is removed and made again, and when it still differs the mod does not load.
//
// The staging root is a folder of the Profile ("Crescent Mods"). Only Crescent writes it. The Profile's folder is opened once (a link at its end is followed: it is the person's
// folder), the staging root below it is opened without following a link, and from then on every call below works in folders that were opened and by names, never by paths: a
// link put anywhere above, after the folder was opened, leads nowhere that is written to or removed from. Every file is made with exclusive creation, and a finished copy is
// read-only: files 0444, folders 0555, no link, no file with another name. What is removed is only what has the name of something that is staged here (a mod's id, a content
// hash, a content hash with ".partial"); a file or a folder of any other name is not ours and is left alone.
//
// POSIX only, like the file layer under it. The decisions about what a staged copy means (is it on, did it change) are in mods_state.h, which is pure.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/code_item.h"
#include "native/core/config/mod_folder_read.h"
#include "native/core/config/mod_manifest.h"
#include "native/core/config/mods_state.h"
#include "native/core/fs/fs.h"

namespace crescent::config {

inline constexpr char kStagedPartialSuffix[] = ".partial";  // a copy that is being written: "<hash>.partial"

// What a staged copy has to be: the item's files, with the manifest as the loader writes it.
struct StagedCopySpec {
  std::vector<CodeFile> files;  // sorted by path; manifest.json is the staged manifest's (its sha256 and size)
  bool operator==(const StagedCopySpec&) const = default;
};
// The spec of an item staged with `staged_manifest` as its manifest.json.
StagedCopySpec MakeStagedCopySpec(const CodeItem& item, std::string_view staged_manifest);

// The permission bits of a finished staged copy.
inline constexpr unsigned kStagedFileMode = 0444;
inline constexpr unsigned kStagedFolderMode = 0555;

// Reads the folder back and says why it is not exactly the spec, or "" when it is: a file missing, one too many (a hidden file or an empty folder included), a file with other
// bytes (the read is sized from the spec, not from the limits of a mod's source), a link, a hard link, a file the file system would not read whole, a file or folder that is
// not read-only, one that someone else owns.
std::string VerifyStagedFolder(const fs::Folder& folder, const StagedCopySpec& spec);
// The same for `<staging root>/<id>/<hash>`, reached from the Profile's folder without following a link below it.
std::string VerifyStagedMod(const std::string& staging_root, const std::string& id, const std::string& hash, const StagedCopySpec& spec);

// Opens the staging root: the folder above it is opened once (a link at its end is followed), and the root below it is opened without following a link (made, with mode 0700,
// when `create` and it is not there).
fs::Folder OpenStagingRoot(const std::string& path, bool create, std::string* error);

struct StageResult {
  bool ok = false;
  bool already_there = false;  // it was staged before and read back as it should be: nothing was written
  std::string path;            // <root>/<id>/<hash>, when ok
  std::string error;           // when not ok: one sentence
  StagedCopySpec spec;         // what the copy is, when ok
};

// Stages the mod that `read` holds (it must be Ok()) below `staging_root` (the open folder, at `staging_root_path`). The copy is written as "<hash>.partial", read back, and
// renamed into place; a copy of that hash that is there already is read back and used when it is right, and removed and made again when it is not.
StageResult StageMod(const fs::Folder& staging_root, const std::string& staging_root_path, const ModDiskRead& read);

// Removes `name` (a folder or a file or a link) of `parent` with everything in it, without following a link. A read-only folder of a finished copy is made writable first. 0 or
// the errno of the first call that failed.
int RemoveTreeOf(const fs::Folder& parent, const std::string& name);

// Removes from the open staging root what is not wanted: a folder named like a mod's id (a link or a file with such a name too) that is not in `keep`, and in the folder of an id,
// every entry named like a copy ("<64 hex digits>" or that with ".partial") that is not among the names kept for it. An entry of any other name is not ours and stays. `keep`
// maps an id to the content hashes whose copies stay. Returns the number of entries removed; what could not be removed is in `problems`.
size_t SweepStagedMods(const fs::Folder& staging_root, const std::map<std::string, std::set<std::string>>& keep, std::vector<std::string>* problems);
// The same for the staging root at `staging_root_path`, opened as OpenStagingRoot does (not made).
size_t SweepStagedMods(const std::string& staging_root_path, const std::map<std::string, std::set<std::string>>& keep, std::vector<std::string>* problems);

// ---- A scan of mods/ ----

enum class ScanKind {
  kValid,       // read whole and valid; staged unless `stage_error` says why not
  kInvalid,     // read whole and it breaks a rule: `reason` says which, in the first error's words
  kNeedsNewer,  // crescent.v is a later number than this Crescent reads
  kUnreadable,  // the file system would not give the folder whole, or it is not a folder: nothing is known of its content
};

struct ScannedMod {
  std::string folder;  // mods/<folder>
  ScanKind kind = ScanKind::kUnreadable;
  std::string reason;  // one line, when the mod is not valid
  std::string name, version;
  std::vector<ModKind> kinds;
  std::string hash;              // the content hash, when valid
  std::string permissions_hash;  // CodePermissionsHash of the item, when valid
  std::vector<std::string> asks;  // ModAskKeys of the item, when valid
  size_t file_count = 0;
  size_t error_count = 0, warning_count = 0;
  std::vector<std::string> warnings;  // the first few warnings, as "KEY: message"
  StagedCopySpec spec;                // what the staged copy has to be, when valid
  std::string staged_path;            // the copy's folder, when it was staged and read back
  std::string stage_error;            // why a valid mod is not staged
};

struct ModsScan {
  // What is known of mods/: kRead (listed), kMissing (the config folder is there and has no mods/), kUnknown (the config folder is not there, or mods/ could not be opened or
  // listed: nothing is known, so nothing may be taken to be gone).
  enum class Folder { kRead, kMissing, kUnknown } mods_folder = Folder::kUnknown;
  std::string mods_problem;  // why mods/ could not be read, when kUnknown
  std::vector<ScannedMod> mods;  // in byte order of the folder names
  std::vector<ModFolderSkip> skipped;
  std::vector<std::string> fs_problems;  // what the file system would not say about mods/
  // mods/ was read, and not every folder in it was looked at (more entries than a Profile reads, more mods than it keeps, or names that were only counted). A mod that is not in
  // `mods` is then not known to be gone.
  bool incomplete = false;
  // Ids that were asked for by name (ScanMods' `also_read`) and found not to be in mods/. Unlike a mod that is merely not among the folders listed, these are known to be gone.
  std::set<std::string> absent;
  bool Known() const { return mods_folder != Folder::kUnknown; }
};

// Reads mods/ in `config_folder` (the config folder is opened once, a link at its end followed; mods/ and every mod below it are never reached through a link), checks each
// folder that SelectModFolders chooses, and stages each valid mod below `staging_root_path` (made when missing). Nothing here turns anything on.
// `also_read` are ids of mods that the caller has a reason to look at whatever the listing says (a mod that is on, or that is staged): each is looked at by name, so a mod
// that the listing was cut short of is still read, or found to be gone (`absent`). At most kMaxModsReadByName are looked at this way.
inline constexpr size_t kMaxModsReadByName = 256;
ModsScan ScanMods(const std::string& config_folder, const std::string& staging_root_path, const std::vector<std::string>& also_read = {});

}  // namespace crescent::config
