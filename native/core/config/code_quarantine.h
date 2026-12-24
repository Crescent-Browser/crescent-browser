// Copyright 2026 Crescent Authors. MIT License.
// Quarantine on disk, and the copy an approval makes (docs/plans/v0.2/themes-boosts-mods.md, B5). The rules (names, limits, origin.json, what may be approved) are
// code_trust.h; this puts them on a file system.
//
//   <data folder>/Crescent Sync/incoming/<kind>.<id>/<hash>/              the item's files, exactly the hashed ones (0600; folders 0700)
//   <data folder>/Crescent Sync/incoming/<kind>.<id>/<hash>.manifest.json   the item's manifest, which says which files may be run: the only record of an exec bit,
//                                                                          since the files themselves are never executable
//   <data folder>/Crescent Sync/incoming/<kind>.<id>/<hash>.origin.json     where it came from
//
// A version is there when its folder is: the two files beside it are written first and the folder is renamed into place last, so a crash leaves a file with no folder
// (swept) and never a folder with no origin. Every version that is read back is built again from the files that are there, and its hash must be its folder's name: what is
// approved is what the hash says, never what a file beside it claims.
//
// Every call works in folders that were opened and by names, never by paths (fs.h): a link put anywhere above, after a folder was opened, leads nowhere that is written. Files are
// made with exclusive creation. POSIX only, like the file layer; the Windows build has no quarantine yet (mods are POSIX only too).
//
// Nothing here is called by a loader, the mods staging, the hook runner or the watcher, and none of them is given the data folder.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "native/core/config/code_trust.h"
#include "native/core/fs/fs.h"

namespace crescent::config {

// ---- Putting an item in quarantine ----

struct QuarantinePut {
  bool ok = false;
  bool already_there = false;  // this version was in quarantine already: nothing was written (its origin stays the first one)
  std::string hash;
  std::string name;                   // what to call it
  std::vector<std::string> problems;  // when not ok: why not, as sentences
  std::vector<std::string> warnings;
  size_t evicted = 0;                 // older versions removed to make room
};
// What a caller may ask on top. The default is what a folder or a clone gets.
struct QuarantinePutRules {
  // False: refuse the put when a version that waits would have to go: to make room, or because it is this one and does not read back whole.
  bool may_evict = true;
  // When not empty: the hash the item has to have. It is compared with what was read and built here, before anything in quarantine is swept, removed or written.
  std::string expected_hash;
};
// The one transport of this version: a local folder (a script: one file). `source` is read through its open descriptor without following a link inside it, and the item is
// built again from what was read, so `kind` and `id` are the sender's claim and nothing else. `approved_hashes` are the "<item>/<hash>" pairs (QuarantineApprovedKey) of what
// is approved now: those versions are never removed. `now` is the time put in origin.json (its `at` is set from it; the rest of `origin` is the caller's).
QuarantinePut PutFolderInQuarantine(const std::string& data_folder, CodeKind kind, const std::string& id, const std::string& source, CodeOrigin origin, int64_t now,
                                    const std::vector<std::string>& approved_hashes, const QuarantinePutRules& rules = QuarantinePutRules());

// The id a mod's folder says it has (crescent.id of its manifest.json), for naming what `PutFolderInQuarantine` is to take: empty, with `why`, when it says none that can be
// taken from elsewhere. It decides nothing else: the put reads and checks the whole folder again.
std::string ModIdOfFolder(const std::string& source, std::string* why);

// The scratch folder a `mods add` clones into: <data>/Crescent Sync/fetch/<name>, mode 0700. The parents are opened one from the other without following a link, the folder
// itself has to be new, and only it is ever removed, from the parent that was opened, while its name still leads to it. Removed when this goes (a crash or a quit in the middle
// leaves it).
class FetchFolder {
 public:
  FetchFolder();
  ~FetchFolder();
  FetchFolder(const FetchFolder&) = delete;
  FetchFolder& operator=(const FetchFolder&) = delete;
  // False, with `why` a sentence: a link or something else on the way, or `name` is taken. `name` is one path part that nothing has had.
  bool Make(const std::string& data_folder, const std::string& name, std::string* why);
  const std::string& path() const { return path_; }  // empty before a Make that succeeded
  // Makes the folder `name` in it, mode 0700.
  bool MakeChild(const std::string& name);
  // Removes `entry`, and everything in it, from the folder `child` of this one. True also when there is none.
  bool RemoveIn(const std::string& child, const std::string& entry);

 private:
  fs::Folder parent_;
  fs::Folder folder_;
  std::string name_;
  std::string path_;
};

// ---- Looking at it ----

struct QuarantineListing {
  std::vector<QuarantinedVersion> versions;  // every version whose folder, origin and manifest are there, whatever they hold
  std::vector<std::string> problems;         // what could not be listed
  bool whole = true;                         // false: some of incoming/ could not be looked at, so nothing in `versions` says the rest is absent
};
QuarantineListing ListQuarantine(const std::string& data_folder);

// A version read back.
struct QuarantinedItem {
  QuarantineKey key;
  std::string hash;
  std::string name;
  CodeItem item;
  CodeOrigin origin;
  std::vector<ApprovalFileBytes> files;  // path and bytes, by path
  uint64_t bytes = 0;
};
struct QuarantineRead {
  bool ok = false;
  bool absent = false;  // there is no such version
  std::string error;
  QuarantinedItem value;
};
// Reads a version and builds it again: it has to pass every rule and its hash has to be `hash`, the folder's name.
QuarantineRead ReadQuarantined(const std::string& data_folder, CodeKind kind, const std::string& id, const std::string& hash);

// Removes the version (its folder and the two files beside it). True when it is gone, also when it never was.
bool RemoveQuarantined(const std::string& data_folder, CodeKind kind, const std::string& id, const std::string& hash);

// ---- What an approval copies ----

struct InstallResult {
  bool ok = false;
  bool replaced = false;  // something was at the destination, and was moved aside after `keep_copy` kept it
  bool stopped = false;   // a test stopped the install after a step, as a crash would: nothing was undone
  std::string error;
};
// The names an install makes, chosen (random) and written down by the caller before anything changes, so that recovery acts on exactly these and on nothing else
// (TrustTransaction). `crash_after` is for tests: the install returns right after that step with `stopped` set.
enum class InstallStep { kNone, kStaged, kKept, kParked, kPublished, kVerified };
struct InstallPlan {
  std::string staged;  // StagedName(...)
  std::string parked;  // ParkedName(...)
  InstallStep crash_after = InstallStep::kNone;
};
// Copies exactly the files of `item` into the config folder: mods/<id>/, superboosts/<id>/ or scripts/<id> (ConfigDestination). Files are 0644 (0755 where the approved
// manifest says exec), folders 0755. The new copy is made whole beside the destination under `plan.staged` (a name the mods and boosts scans leave out), read back, and only then
// put in place. `keep_copy` is called, with the destination's name ("mods/<id>"), whether something is there or not, and must return true (KeepConfigCopy says so for an item that is
// not there too); the old one is renamed to `plan.parked`, the new one named, and what is now at the destination is read once more and has to be the item, or it is taken
// back. The old copy is removed only after that. Nothing is changed when any step before the renames fails. The config folder, mods/, superboosts/ and scripts/ are opened as
// themselves: a link at any of them is never followed, and one at the destination is never replaced. Nothing else in the folder is looked at or touched; nothing is said to
// the mods engine or any other service: they find the files as they find any others.
InstallResult InstallApprovedItem(const std::string& config_folder, const QuarantinedItem& item, const InstallPlan& plan, const std::function<bool(const std::string& item_name)>& keep_copy);

// What an approval that was interrupted left, acting on the names in its transaction record and on nothing else (a name like ".approving-draft" is a person's own).
//   kCommitted: the destination holds the new version, read back from where it is. What was set aside and what was staged are removed.
//   kRolledBack: the new version is not in place. When the old copy was set aside and the destination is missing, it is put back (when it is the copy that was there). The
//     staged copy is removed. Whatever is at the destination when nothing was set aside (a link, a file in the way, an edited copy, nothing) is what was there before: the
//     install changes nothing before it moves the old copy. A mods/, superboosts/ or scripts/ that is missing or is not a folder holds nothing of the approval either.
//   kStuck: only when the old copy is set aside and cannot be put back (the destination is not empty, or what is set aside is not the copy that was there), or a name cannot be
//     looked at, or the config folder or the parent is a link. Nothing is changed; `paths` names what a person has to look at. The rule is DecideRecovery (code_trust.h).
struct TransactionRecovery {
  enum class Outcome { kCommitted, kRolledBack, kStuck };
  Outcome outcome = Outcome::kStuck;
  std::vector<std::string> paths;  // kStuck: relative to the config folder
  std::string said;                // a sentence, when there is something to say
};
TransactionRecovery RecoverTransaction(const std::string& config_folder, const TrustTransaction& transaction);

// The content hash of what the config folder holds for the item now (read the way an item is read from quarantine), or none when it is not there or is not a valid item.
// An approved item whose hash here is not the approved one has been edited: it is local from then on.
std::optional<std::string> ConfigItemHash(const std::string& config_folder, CodeKind kind, const std::string& id);

}  // namespace crescent::config
