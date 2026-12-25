// Copyright 2026 Crescent Authors. MIT License.
// Writing a file that a person's other programs (an editor, a sync tool, a dotfile manager) may touch at the same moment: the one way every write of the theme templates
// goes to disk (chromium/crescent/themed_engine.cc, v0.2 step 6, docs/plans/v0.2/themes-boosts-mods.md A2, "The writing rules"). POSIX only, like fs.h.
//
// What one call does, in order, all inside one open folder (never a path again, so a link put above the folder afterwards leads nowhere):
//   1. Looks at the entry without following a link (lstat), and says what it is. A link, a folder, a pipe, a device, a socket, a file with more than one name, a file of
//      another user, a file with a setuid, setgid or sticky bit, and an entry whose type cannot be learned are refused. A file is read through its own descriptor.
//   2. Compares it with what the caller judged: nothing there (`expect_absent`), or bytes the caller accepts (`expects`). Anything else is `kChanged`: it is not what was
//      judged, so nothing is written.
//   3. Writes the new bytes to a temporary file made exclusively in the same folder, with the permission bits it will keep set on its descriptor before it is flushed (an
//      old file's ordinary bits are kept, a new file gets `new_mode`). On macOS the old file's ACL and extended attributes are copied to it.
//   4. Looks at the entry again, exactly as in 1 and 2, now; a change of its permission bits since step 1 is a change too. (`before_rename`, for tests, runs just before.)
//   5. A file that was not there is put in its place only if nothing is there still (renameatx_np RENAME_EXCL, renameat2 RENAME_NOREPLACE, else link and unlink), so a file
//      that appeared meanwhile is kept and reported as `kChanged`. A file of Crescent's own (`exchange` false) is replaced by a rename.
//   6. A person's file is **exchanged** with the temporary file (renameatx_np RENAME_SWAP, renameat2 RENAME_EXCHANGE): both names are always there, and the file that was
//      there is now under the temporary name. It is looked at: its type, identity (device and inode), owner, permission bits and bytes must be what step 4 saw. If not, the
//      two are exchanged back, the person's file is as it was (bytes, mode, inode) and the answer is `kChanged`. What comes back is looked at too: if it is not the new file, a
//      program saved once more in between. Then neither is removed: the later save has the name, and `leftover` names the other one. When all is as expected the old file is removed, or with `back_up` renamed to
//      `backup_name` without replacing (an existing backup was refused in step 1; one that appeared meanwhile puts everything back: `kBackupExists`). Where the system or
//      the file system cannot exchange, the answer is `kNoExchange`: nothing is written, and a plain rename is never tried.
//      With `keep_displaced` nothing is removed once the two were exchanged: an editor may have opened either file while it had the name, and write into it later. `displaced` says
//      that the file under the temporary name is the caller's to put somewhere.
//   With a `side` folder (PublishFile's third argument, on the same volume) the temporary file is made there and not beside the file, and the exchange goes across the two folders. So
//      the file that was there is in `side` from the very moment it is replaced, and a stop leaves nothing in the person's folder but the old file or the new one. `backup_name` is
//      then a name in `side`, and `side` is flushed before the answer: if that fails everything is put back, for a file that is on the disk nowhere for certain is no backup.
//   Any failure removes the temporary file, and leaves the entry as it was. It is removed only while its name still has the very file that was written (device and inode): what else has
//   the name by then is somebody's, stays, and is named in `leftover`. A clean-up that fails (the old file cannot be removed) is not a failure of the write: the new file is in place,
//   and `cleanup_failed` and `leftover` say what is left over.
//
// The window that is left: a program that changes the file after the last look and before the exchange is seen when the displaced file is looked at (a change of its
// bytes, bits or identity, a swap for a link), and put back. What is not seen is a change that leaves bytes, bits and identity alone. For a moment (the exchange to
// the exchange back) the name holds the new bytes; a program that reads then sees them. A file that did not exist cannot be clobbered at all. The folder itself is not
// flushed after the rename: a crash then leaves the old file or the new one, never a mixture.
#pragma once

#include <cstddef>
#include <functional>
#include <string>

#include "native/core/fs/fs.h"

namespace crescent::fs {

enum class PublishVerdict {
  kWritten,
  kChanged,       // what is there is not what the caller judged (also: a file appeared, or one went); nothing was written
  kRefused,       // see PublishWhy
  kBackupExists,  // `back_up` and the backup name is taken; nothing was changed
  kNoExchange,    // `exchange` and this system or file system cannot swap two files; nothing was written, and there is no fallback to a plain rename
  kFailed,        // a call failed (the errno is in PublishResult::error); the entry is as it was
};

enum class PublishWhy {
  kNone,
  kNotRegular,  // a link, a folder, a pipe, a device, a socket, or a file with more than one name
  kUnknownType, // the entry could not be looked at
  kOtherOwner,
  kSpecialBits,  // setuid, setgid or sticky
  kReadOnly,     // its owner may not write to it, and `refuse_read_only` is set
};

struct PublishRequest {
  PublishRequest();
  PublishRequest(const PublishRequest&);
  PublishRequest(PublishRequest&&);
  PublishRequest& operator=(const PublishRequest&);
  PublishRequest& operator=(PublishRequest&&);
  ~PublishRequest();

  std::string name;   // the entry of the folder
  std::string text;   // what it is to hold
  unsigned new_mode = 0644;
  bool keep_mode = true;  // an existing file keeps its permission bits (0777); false: `new_mode` for it too
  bool refuse_read_only = false;  // an existing file without the owner's write bit is refused, at both looks (steps 2 and 4)
  bool expect_absent = false;
  // For an entry that is there: whether its bytes are what the caller judged. Called with them, twice (steps 2 and 4).
  std::function<bool(const std::string& bytes)> expects;
  size_t max_old_bytes = 1024u * 1024u;  // a file larger than this is not what was judged
  // The old file is a person's: it is replaced by an exchange (see PublishFile), and with `back_up` the file that was there is kept as `backup_name`, itself, renamed and
  // never over another (an editor that still holds it open can still change it: it is the person's own file). false: a file of Crescent's own, replaced by a plain rename;
  // `back_up` does nothing then.
  bool exchange = true;
  bool back_up = false;
  std::string backup_name;
  bool keep_displaced = false;  // with `exchange` and without `back_up`: see step 6
  // When the exchange is taken back, the new file had the name for a moment, and a program may have it open: it is not removed, `leftover` names it and `withdrawn` says so.
  bool keep_withdrawn = false;
  bool flush_to_drive = false;  // the new file is flushed as far as Folder::Flush goes, for a caller to whom the order on the disk matters
  bool may_link = true;         // step 5 may link and unlink where there is no rename that does not replace. false: `kNoExchange`, and nothing is written
  // Runs after the last look and just before the exchange, rename or no-replace rename, with the temporary file's name. False makes the call fail there: for a caller whose reason to write
  // can go until then, and for tests.
  std::function<bool(const std::string& temp_name)> before_publish;
  // Runs after the temporary file is written, with its name, before step 4. False makes the call fail there (`kFailed`, the entry as it was). For a caller that must have on
  // record what is about to happen, and under which name (native/core/sync/entry_files.cc), and for tests.
  std::function<bool(const std::string& temp_name)> before_rename;
};

struct PublishResult {
  PublishResult();
  PublishResult(const PublishResult&);
  PublishResult(PublishResult&&);
  PublishResult& operator=(const PublishResult&);
  PublishResult& operator=(PublishResult&&);
  ~PublishResult();

  PublishVerdict verdict = PublishVerdict::kFailed;
  PublishWhy why = PublishWhy::kNone;
  int error = 0;
  bool backed_up = false;          // the old file was kept as `backup_name`
  bool cleanup_failed = false;     // a file is left that should not be: `leftover` names it (in the folder); the verdict is still the answer for the target
  std::string leftover;
  bool displaced = false;          // `keep_displaced`: the two were exchanged, and the file that has the name `leftover` now was left there
  bool withdrawn = false;          // `keep_withdrawn`: the exchange was taken back, and `leftover` is the new file
  bool second_name = false;        // kWritten, and `leftover` is another name of the new file itself: it was put in place by a link, and the first name could not be removed
  bool attributes_copied = false;  // the ACL and extended attributes of the old file are on the new one (macOS)
  bool done_anyway = false;        // not kWritten, and yet the new file has the name (for TakeFileAway: nothing has it), because what was there could not be put back. It is `leftover`
  std::string detail;              // the step that failed, for a message
};

PublishResult PublishFile(const Folder& folder, const PublishRequest& request);
// With `side`, see above: `exchange` has to be set, and `may_link` does nothing.
PublishResult PublishFile(const Folder& folder, const PublishRequest& request, const Folder& side);

// The same for a file that is to go: it is moved to `side` as `backup_name`, the same file, by one rename that replaces nothing, and looked at there. If it is not the one that was judged
// (steps 1, 2 and 4: `expects`, `refuse_read_only`, `max_old_bytes`), or `side` cannot be flushed, it is renamed back, again only if nothing has the name: a file that was saved there
// meanwhile keeps it, and `leftover` names the other one in `side`. kWritten: it is gone from `folder` and is in `side`. `before_rename` is called with `backup_name`.
PublishResult TakeFileAway(const Folder& folder, const PublishRequest& request, const Folder& side);

// A name for a temporary file, that IsPublishTempName knows.
std::string PublishTempName();

// Whether `name` is one that PublishFile gives its temporary file (".crescent-tmp-" and 16 hex digits). For sweeping a folder that is Crescent's own after a stop; in a person's folder
// a name proves nothing.
bool IsPublishTempName(const std::string& name);

// Takes `second` away when it is a name PublishFile gives and another name of the very file `name` (PublishResult::second_name), and does nothing else. False: it is there and could not
// be removed, or that could not be told.
bool DropSecondName(const Folder& folder, const std::string& name, const std::string& second);

// What a file, or its absence, is, as steps 1 and 2 judge it. For the caller that wants the facts before it decides (and for tests).
struct Existing {
  Existing();
  Existing(const Existing&);
  Existing(Existing&&);
  Existing& operator=(const Existing&);
  Existing& operator=(Existing&&);
  ~Existing();

  bool present = false;
  PublishWhy why = PublishWhy::kNone;  // not kNone: refused (the entry is there and is not a file that may be replaced)
  bool too_large = false;
  bool readable = true;  // `bytes` hold the file
  unsigned mode = 0;     // the permission bits (07777)
  Identity identity;
  std::string bytes;
};
Existing LookAtEntry(const Folder& folder, const std::string& name, size_t max_bytes);

}  // namespace crescent::fs
