// Copyright 2026 Crescent Authors. MIT License.
// The files under the theme templates (themed_engine.cc): one folder opened once, and everything done to a file in it through that folder, so a link or a rename above
// it after it was opened leads nowhere (v0.2 step 6, docs/plans/v0.2/themes-boosts-mods.md A2, "The writing rules").
//
// POSIX: a ThemedFolder holds an open descriptor (native/core/fs/fs.h, Folder), looks at an entry with lstat and reads it through its own descriptor, and writes with
// native/core/fs/publish.h: a temporary file in the folder, a last look, then, for a file of the person's, an exchange with the old file that is looked at before the old
// file is removed or kept as the backup, and, for a file that was not there, a rename that never clobbers.
// Windows: only Crescent's own folder, themed/out/, is written. It is opened from a handle (the folder is held open and may not be renamed or removed meanwhile), no
// component below the config folder may be a reparse point (a link or a junction), and a file is written with SaveToUserPath (user_file_save.h). No target of the
// person's is written on Windows in this version (the core refuses every one, NOT_ON_THIS_SYSTEM), so there is no code here for replacing a file of theirs.
//
// Identity: the volume and the number of a file or folder (device and inode; volume serial and file index), whatever it is called or reached by.
#ifndef CRESCENT_THEMED_FILES_H_
#define CRESCENT_THEMED_FILES_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_POSIX)
#include <native/core/fs/fs.h>
#else
#include "base/win/scoped_handle.h"
#endif

namespace crescent {

using ThemedFileId = std::pair<uint64_t, uint64_t>;

// The identity of the file or folder at `path`, a link at the end followed. False when there is none.
bool ThemedIdOf(const base::FilePath& path, ThemedFileId* id);
// The identity of the folder at `path` (links followed) and of each folder above it to the root, by what they are. False when it cannot be opened. Nothing is made.
bool ThemedLineageOf(const base::FilePath& path, std::vector<ThemedFileId>* chain);

// What is at a name of a folder, looked at without following a link.
struct ThemedFileLook {
  ThemedFileLook();
  ThemedFileLook(const ThemedFileLook&);
  ThemedFileLook(ThemedFileLook&&);
  ThemedFileLook& operator=(const ThemedFileLook&);
  ThemedFileLook& operator=(ThemedFileLook&&);
  ~ThemedFileLook();

  bool present = false;
  bool plain = true;     // a regular file with one name, not a link; meaningful when `present`. Anything else (a link, a folder, a pipe, a device, a second name): false
  bool unsafe = false;   // another user's file, or one with a setuid, setgid or sticky bit
  bool unknown = false;  // its type could not be learned (the look failed); counts as unsafe
  bool readable = true;  // `bytes` hold the file; false when it could not be read or is over the limit
  bool too_large = false;
  std::string bytes;
  ThemedFileId id;       // when present
};

enum class ThemedWriteVerdict {
  kWritten,
  kChanged,        // what is there is not what was judged, or a file appeared where none was: nothing was written
  kLink,           // a link, a folder, a pipe, a device or a file with a second name is there now
  kUnsafe,         // another user's file, or a setuid, setgid or sticky one
  kBackupExists,
  kNoExchange,     // the file system cannot swap two files at once, and a file of the person's is not replaced in any other way
  kFailed,
};

struct ThemedWriteSpec {
  ThemedWriteSpec();
  ThemedWriteSpec(const ThemedWriteSpec&);
  ThemedWriteSpec(ThemedWriteSpec&&);
  ThemedWriteSpec& operator=(const ThemedWriteSpec&);
  ThemedWriteSpec& operator=(ThemedWriteSpec&&);
  ~ThemedWriteSpec();

  std::string name;  // the entry, UTF-8, no separator
  std::string text;
  uint32_t new_mode = 0644;
  bool keep_mode = true;  // an existing file keeps its ordinary permission bits
  bool expect_absent = false;
  // For a file that is there: whether its bytes are what was judged. Called with the bytes at the last look.
  base::RepeatingCallback<bool(const std::string&)> expects;
  size_t max_old_bytes = 1024u * 1024u;  // an old file over this is not what was judged
  bool own = false;      // a file of Crescent's own (an output): replaced by a plain rename. Else a person's: exchanged, and looked at before the old one goes
  bool back_up = false;  // keep the old file once as <name>.crescent-bak (the very file, renamed), never over another; refused before anything is written if one is there
  // Tests only: runs between the write of the temporary file and the last look, with the path the file will have. False fails the write there.
  base::RepeatingCallback<bool(const base::FilePath&)> before_rename;
  // Tests only: runs after the last look and just before the file takes its place (the exchange, for a person's file).
  base::RepeatingCallback<bool(const base::FilePath&)> before_publish;
};

struct ThemedWriteOutcome {
  ThemedWriteOutcome();
  ThemedWriteOutcome(const ThemedWriteOutcome&);
  ThemedWriteOutcome(ThemedWriteOutcome&&);
  ThemedWriteOutcome& operator=(const ThemedWriteOutcome&);
  ThemedWriteOutcome& operator=(ThemedWriteOutcome&&);
  ~ThemedWriteOutcome();

  ThemedWriteVerdict verdict = ThemedWriteVerdict::kFailed;
  bool backed_up = false;
  std::string detail;  // for a message: what failed, and in what state the file is
  // The write stands but a file is left over that should not be (the old file could not be removed; or, when the person's file could not be put back, it is the one
  // under that name): its name in the folder. The status says so; the next pass accepts the target all the same.
  std::string leftover;
  // `leftover` is a second name of the new file itself, which a pass would refuse as a file with two names: the caller remembers it, and takes it away with DropSecondName.
  bool second_name = false;
};

enum class ThemedOpenFailure { kNone, kMissing, kNotFolder, kLink, kFailed };

class ThemedFolder {
 public:
  ThemedFolder();
  ThemedFolder(const ThemedFolder&) = delete;
  ThemedFolder& operator=(const ThemedFolder&) = delete;
  ThemedFolder(ThemedFolder&&);
  ThemedFolder& operator=(ThemedFolder&&);
  ~ThemedFolder();

  // The folder at `path`, a link at the end followed (a person may keep the folder elsewhere and link it). Nothing is made. (Windows: never ok; no target is written there.)
  static ThemedFolder Open(const base::FilePath& path, ThemedOpenFailure* failure);
  // `base` as it is (links followed: it is the person's own folder), then each component below it, none of them a link (on Windows: none of them a reparse point); with
  // `create` a missing one is made (0700 on POSIX).
  // On failure `failed_at` is the index of the component that did.
  static ThemedFolder OpenBelow(const base::FilePath& base, const std::vector<std::string>& components, bool create, ThemedOpenFailure* failure, size_t* failed_at);

  bool ok() const { return ok_; }
  const base::FilePath& path() const { return path_; }
  // The identity of this very folder, then of each folder above it to the root, found from the open folder and not by name.
  bool Lineage(std::vector<ThemedFileId>* chain) const;
  ThemedFileLook Look(const std::string& name, size_t max_bytes) const;
  ThemedWriteOutcome Write(const ThemedWriteSpec& spec) const;
  // Takes the second name of the file `name` away (ThemedWriteOutcome::second_name), when it is one still. False: it is there and could not be removed. (Windows: there is none.)
  bool DropSecondName(const std::string& name, const std::string& second) const;

 private:
  bool ok_ = false;
  base::FilePath path_;
#if BUILDFLAG(IS_POSIX)
  fs::Folder folder_;
#else
  base::win::ScopedHandle handle_;  // held open without sharing delete: the folder cannot be renamed or removed while it is used
#endif
};

}  // namespace crescent

#endif  // CRESCENT_THEMED_FILES_H_
