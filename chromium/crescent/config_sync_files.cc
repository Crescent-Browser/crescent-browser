// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/config_sync_files.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_util.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "build/build_config.h"
#include "crescent/sync_backups.h"

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <native/core/fs/fs.h>

#endif

namespace crescent {

#if BUILDFLAG(IS_POSIX)
namespace {

using sync_files::Is;
using sync_files::Look;
using sync_files::Looked;
using sync_files::UsableConfigFolder;

constexpr size_t kMaxMarkerBytes = 128;
constexpr size_t kTempRandomBytes = 8;
// A folder a copy is made in, before it gets its name: not named as a copy, so it is never counted, removed or taken for one.
constexpr char kStagingPrefix[] = ".keep-";
constexpr size_t kStagingChars = 6;
// `item`: one name, or two (a folder kind and an entry), never deeper.
constexpr size_t kMaxItemNames = 2;
// What an item may hold and still be copied whole.
constexpr size_t kMaxCopiedFileBytes = 16 * 1024 * 1024;
constexpr size_t kMaxCopiedBytes = 64 * 1024 * 1024;
constexpr size_t kMaxCopiedEntries = 2000;
constexpr size_t kMaxCopiedDepth = 8;

// A new file that nothing has the name of, with `mode` less the umask, written whole and flushed (fs::WriteNewFile: no link is followed at the end). *made: the file was created, so
// that a caller whose write failed knows whether there is a file of its own to remove.
bool CreateExclusive(const base::FilePath& path, mode_t mode, const std::string& text, bool* made = nullptr) { return fs::WriteNewFile(path.value(), mode, text, made) == 0; }

// ---- The item as one read ----
// A file, or a folder with what is in it, read once: the same read is compared with the newest copy and written.
struct TreeEntry {
  std::vector<std::string> names;  // below the item; none for the item itself
  bool folder = false;
  std::string bytes;  // a file's
};
using Tree = std::vector<TreeEntry>;

// Reads `path` and what is below it. False when anything cannot be copied exactly: a link, a file with a second name, a special file, an entry that cannot be looked at or read, a
// folder that cannot be listed whole, or more than the limits above.
bool Gather(const base::FilePath& path, const std::vector<std::string>& names, size_t depth, Tree* tree, size_t* total) {
  if (tree->size() >= kMaxCopiedEntries || depth > kMaxCopiedDepth) return false;
  switch (Look(path).is) {
    case Is::kFile: {
      std::string bytes;
      // The file itself: a link at the end, or a file with another name, is not read (ReadOwnRegularFile), and neither is one that cannot be read to its end.
      if (fs::ReadOwnRegularFile(path.value(), kMaxCopiedFileBytes, &bytes) != fs::ReadOutcome::kOk) return false;
      *total += bytes.size();
      if (*total > kMaxCopiedBytes) return false;
      tree->push_back(TreeEntry{names, false, std::move(bytes)});
      return true;
    }
    case Is::kFolder: {
      tree->push_back(TreeEntry{names, true, std::string()});
      const fs::Listing listing = fs::ListEntries(path.value());
      if (listing.error != 0) return false;
      for (const std::string& name : listing.names) {
        std::vector<std::string> below = names;
        below.push_back(name);
        if (!Gather(path.Append(name), below, depth + 1, tree, total)) return false;
      }
      return true;
    }
    case Is::kAbsent:  // gone since the listing: not a whole item
    case Is::kLink:
    case Is::kOther:
    case Is::kUnknown:
      return false;
  }
  return false;
}

enum class ItemRead { kOk, kAbsent, kRefused };
ItemRead ReadItem(const base::FilePath& path, Tree* tree) {
  if (Look(path).is == Is::kAbsent) return ItemRead::kAbsent;
  size_t total = 0;
  if (!Gather(path, {}, 0, tree, &total)) return ItemRead::kRefused;
  // A folder comes before what is in it, and two reads of the same files are in the same order.
  std::sort(tree->begin(), tree->end(), [](const TreeEntry& a, const TreeEntry& b) { return a.names < b.names; });
  return ItemRead::kOk;
}

bool SameTree(const Tree& a, const Tree& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i].names != b[i].names || a[i].folder != b[i].folder || a[i].bytes != b[i].bytes) return false;
  }
  return true;
}

// Writes the tree as `dest` (the item itself) into a folder that exists: folders 0700, files 0600.
bool WriteTree(const base::FilePath& dest, const Tree& tree) {
  for (const TreeEntry& entry : tree) {
    base::FilePath path = dest;
    for (const std::string& name : entry.names) path = path.Append(name);
    if (entry.folder ? mkdir(path.value().c_str(), 0700) != 0 : !CreateExclusive(path, 0600, entry.bytes)) return false;
  }
  return true;
}

// The two places of MoveToConfigBackups in config-backups/.
constexpr char kReplacedFolder[] = "replaced";
constexpr char kSavesFolder[] = "saves";

// The names of an item, or none when `item` is not one: one or two names of ASCII letters, digits, `.`, `_` and `-`, none empty or starting with a dot (so never `.` or `..`),
// and the first not `config-backups` or one of the places above.
std::optional<std::vector<std::string>> ParseItem(const std::string& item) {
  std::vector<std::string> names;
  size_t start = 0;
  while (true) {
    const size_t slash = item.find('/', start);
    names.push_back(item.substr(start, slash == std::string::npos ? std::string::npos : slash - start));
    if (slash == std::string::npos) break;
    start = slash + 1;
  }
  if (names.size() > kMaxItemNames) return std::nullopt;
  for (const std::string& name : names) {
    if (name.empty() || name.size() > 255 || name.front() == '.') return std::nullopt;
    if (!std::all_of(name.begin(), name.end(), [](char c) { return base::IsAsciiAlphaNumeric(c) || c == '.' || c == '_' || c == '-'; })) return std::nullopt;
  }
  if (names.front() == sync::kConfigBackupsFolderName || names.front() == kReplacedFolder || names.front() == kSavesFolder) return std::nullopt;
  return names;
}

// <config folder>/config-backups/<item>, made if need be; empty when it cannot be used: a link, a file in the way, or something that cannot be looked at, at any of its levels.
base::FilePath BackupsOf(const base::FilePath& config_folder, const std::vector<std::string>& item) {
  base::FilePath path = config_folder.AppendASCII(sync::kConfigBackupsFolderName);
  for (size_t level = 0; level <= item.size(); ++level) {
    if (level > 0) path = path.AppendASCII(item[level - 1]);
    const Is is = Look(path).is;
    if (is != Is::kAbsent && is != Is::kFolder) return {};
  }
  return base::CreateDirectory(path) ? path : base::FilePath();
}

// The names in `folder` are on the disk. A file system that cannot say so is no failure here: entry sync does not write on one.
bool Flushed(const fs::Folder& folder) {
  const int error = folder.Flush();
  return error == 0 || error == ENOTSUP;
}

// The marker as text, or empty: only what ReadFolderMarker reads back as this marker. A generation of 16 digits or more (or a folder that is no id) would be read as no marker at all.
std::string MarkerText(const sync::RecordMarker& marker) {
  if (marker.empty()) return {};
  const std::string text = sync::FormatRecordMarker(marker);
  const std::optional<sync::RecordMarker> back = sync::ParseRecordMarker(text);
  return back && *back == marker ? text : std::string();
}
std::string MarkerTempName() { return sync::kConfigMarkerTempPrefix + base::HexEncode(base::RandBytesAsVector(kTempRandomBytes)); }

// What the read of the marker says of it.
FolderMarkerRead MarkerRead(fs::ReadOutcome outcome, const std::string& text, int error) {
  FolderMarkerRead read;
  read.kind = FolderMarkerRead::Kind::kError;
  read.error = error;
  switch (outcome) {
    case fs::ReadOutcome::kOk:
      if (std::optional<sync::RecordMarker> parsed = sync::ParseRecordMarker(text)) {
        read.kind = FolderMarkerRead::Kind::kPresent;
        read.marker = std::move(*parsed);
      } else {
        read.kind = FolderMarkerRead::Kind::kNotAMarker;
      }
      break;
    case fs::ReadOutcome::kAbsent:
      read.kind = FolderMarkerRead::Kind::kAbsent;
      break;
    case fs::ReadOutcome::kNotRegular:
    case fs::ReadOutcome::kTooLarge:
    case fs::ReadOutcome::kFailed:
      break;
  }
  return read;
}

// config-backups/ of the open config folder and each of `names` below it, the last one last, made if need be. Empty when one cannot be used: a link, a file in the way, or one that cannot be
// looked at. Nothing is made then that was not there, but for the folders above it.
std::vector<fs::Folder> OpenBackups(const fs::Folder& config, const std::vector<std::string>& names) {
  std::vector<fs::Folder> chain;
  for (size_t level = 0; level <= names.size(); ++level) {
    const std::string name = level == 0 ? std::string(sync::kConfigBackupsFolderName) : names[level - 1];
    const fs::Folder& above = level == 0 ? config : chain.back();
    fs::OpenResult opened = fs::OpenResult::kFailed;
    fs::Folder folder = above.OpenChild(name, &opened);
    if (opened == fs::OpenResult::kMissing && above.MakeFolder(name, 0700) == 0) folder = above.OpenChild(name, &opened);
    if (!folder.ok()) return {};
    chain.push_back(std::move(folder));
  }
  return chain;
}

}  // namespace
#endif  // BUILDFLAG(IS_POSIX)

FolderMarkerRead ReadFolderMarker(const base::FilePath& config_folder) {
#if BUILDFLAG(IS_POSIX)
  // A config folder that is a link (or cannot be looked at) says nothing of which folder this is: the folder it leads to may be another's.
  if (UsableConfigFolder(config_folder)) {
    std::string text;
    int error = 0;
    // The file itself: a link, or a file with another name, is not read for the marker of this folder (it answers for another one).
    const fs::ReadOutcome outcome = fs::ReadOwnRegularFile(config_folder.AppendASCII(sync::kConfigMarkerName).value(), kMaxMarkerBytes, &text, &error);
    return MarkerRead(outcome, text, error);
  }
#else
  (void)config_folder;
#endif
  FolderMarkerRead read;
  read.kind = FolderMarkerRead::Kind::kError;
  return read;
}

FolderMarkerRead ReadFolderMarker(const fs::Folder& folder) {
#if BUILDFLAG(IS_POSIX)
  if (folder.ok()) {  // no link was followed to it (fs::Folder::Open)
    std::string text;
    int error = 0;
    unsigned long names = 0;
    unsigned long long size = 0;
    const fs::ReadOutcome outcome = folder.ReadEntry(sync::kConfigMarkerName, kMaxMarkerBytes, &text, &error, &names, &size);
    return MarkerRead(outcome, text, error);
  }
#else
  (void)folder;
#endif
  FolderMarkerRead read;
  read.kind = FolderMarkerRead::Kind::kError;
  return read;
}

bool WriteFolderMarker(const base::FilePath& config_folder, const sync::RecordMarker& marker) {
#if BUILDFLAG(IS_POSIX)
  if (marker.empty() || !UsableConfigFolder(config_folder) || Look(config_folder).is != Is::kFolder) return false;  // not there, a link, not a folder, or not looked at
  const std::string text = MarkerText(marker);
  if (text.empty()) return false;
  const base::FilePath name = config_folder.AppendASCII(sync::kConfigMarkerName);
  // What ReadFolderMarker would call an error is not written over: a link may lead to another folder's marker, a second name is a copy in a folder that is not this one.
  const Looked there = Look(name);
  if (there.is != Is::kAbsent && !(there.is == Is::kFile && there.names == 1)) return false;
  // Written beside its name and then renamed over it (one rename), so a name this code owns is what a cut-short write leaves. The name is this call's own (made new, never
  // shared): what another writer, or a crash, left is not this call's to remove, and is not renamed into place.
  const base::FilePath temp = config_folder.AppendASCII(MarkerTempName());
  bool made = false;
  if (!CreateExclusive(temp, 0644, text, &made) || fs::Rename(temp.value(), name.value()) != 0) {
    if (made) base::DeleteFile(temp);  // the file this call made
    return false;
  }
  return true;
#else
  (void)config_folder;
  (void)marker;
  return false;
#endif
}

bool WriteFolderMarker(const fs::Folder& folder, const sync::RecordMarker& marker) {
#if BUILDFLAG(IS_POSIX)
  const std::string text = MarkerText(marker);
  if (text.empty() || !folder.ok()) return false;
  // As above: a link, a second name, or one that cannot be read is not written over.
  std::string there;
  int error = 0;
  unsigned long names = 0;
  unsigned long long size = 0;
  const fs::ReadOutcome found = folder.ReadEntry(sync::kConfigMarkerName, kMaxMarkerBytes, &there, &error, &names, &size);
  if (found != fs::ReadOutcome::kOk && found != fs::ReadOutcome::kAbsent) return false;
  const std::string temp = MarkerTempName();
  bool made = false;
  if (folder.WriteNewFile(temp, 0644, text, &made) != 0 || folder.RenameEntry(temp, sync::kConfigMarkerName) != 0) {
    if (made) folder.Unlink(temp);
    return false;
  }
  return true;
#else
  (void)folder;
  (void)marker;
  return false;
#endif
}

bool FolderIsAt(const fs::Folder& folder, const base::FilePath& path) {
#if BUILDFLAG(IS_POSIX)
  const std::optional<fs::Identity> id = folder.Id();
  fs::OpenResult opened = fs::OpenResult::kFailed;
  return id && fs::Folder::Open(path.value(), &opened).Id() == id;
#else
  (void)folder;
  (void)path;
  return false;
#endif
}

bool RenewFolderMarker(const base::FilePath& config_folder, const std::optional<sync::RecordMarker>& found, const std::string& fresh_id, sync::RecordMemory* memory) {
#if BUILDFLAG(IS_POSIX)
  // The marker is read again here, as the theme host does before it renews (MarkerFirst): `found` is what an earlier read said, and the folder may have been replaced or its marker
  // changed since. Written only over what that read said: no marker (or a file that is no marker) for none, the same marker for one. An error (a link, a file that is too
  // large or cannot be read) is never written over.
  const FolderMarkerRead now = ReadFolderMarker(config_folder);
  if (now.kind == FolderMarkerRead::Kind::kError || now.Found() != found) return false;
  // The count has no more places to go: the next generation would not be read back (WriteFolderMarker refuses it), and NextRecordMarker could not add one.
  if (memory->marker.generation == std::numeric_limits<int64_t>::max()) return false;
  const sync::RecordMarker next = sync::NextRecordMarker(*memory, found, fresh_id);
  if (!WriteFolderMarker(config_folder, next)) return false;
  memory->marker = next;
  return true;
#else
  (void)config_folder;
  (void)found;
  (void)fresh_id;
  (void)memory;
  return false;
#endif
}

ConfigCopy KeepConfigCopy(const base::FilePath& config_folder, const std::string& item, base::Time now, const fs::Folder* in) {
  ConfigCopy result;  // kFailed
#if BUILDFLAG(IS_POSIX)
  const std::optional<std::vector<std::string>> names = ParseItem(item);
  if (!names || !UsableConfigFolder(config_folder)) return result;
  auto elsewhere = [&] { return in && !FolderIsAt(*in, config_folder); };
  if (elsewhere()) return result;

  // The folders above the item are folders, or not there (then there is nothing to keep). A link, a file or a folder that cannot be looked at is never read through.
  base::FilePath source = config_folder;
  for (size_t level = 0; level < names->size(); ++level) {
    source = source.AppendASCII((*names)[level]);
    if (level + 1 == names->size()) break;
    switch (Look(source).is) {
      case Is::kFolder:
        break;
      case Is::kAbsent:
        result.kind = ConfigCopy::Kind::kNothingToKeep;
        return result;
      case Is::kFile:
      case Is::kLink:
      case Is::kOther:
      case Is::kUnknown:
        return result;
    }
  }

  // One read of the item: that is what is compared and what is written.
  Tree tree;
  switch (ReadItem(source, &tree)) {
    case ItemRead::kOk:
      break;
    case ItemRead::kAbsent:
      result.kind = ConfigCopy::Kind::kNothingToKeep;
      return result;
    case ItemRead::kRefused:
      return result;
  }

  if (elsewhere()) return result;
  const base::FilePath backups = BackupsOf(config_folder, *names);
  if (backups.empty()) return result;
  const std::optional<std::vector<sync_files::BackupName>> there = sync_files::ListBackups(backups);
  if (!there) return result;  // what is kept could not be told: no copy is made over it
  // False when the newest copy could not be compared with the item (it could not be read whole): the copy made may repeat it, so the copies there are not "ten distinct ones and
  // one more", and none may be dropped for it.
  bool sure = true;
  if (!there->empty()) {
    const sync_files::BackupName& newest = there->back();
    Tree kept;
    switch (ReadItem(backups.AppendASCII(newest.text()).AppendASCII(names->back()), &kept)) {
      case ItemRead::kOk:
        if (SameTree(kept, tree)) {
          result.kind = ConfigCopy::Kind::kAlreadyKept;
          result.name = newest.text();
          return result;
        }
        break;
      case ItemRead::kAbsent:  // a folder named as a copy that holds no such item: a different one
        break;
      case ItemRead::kRefused:
        sure = false;
        break;
    }
  }

  const base::FilePath path = sync_files::NewBackupPath(backups, now);
  if (path.empty()) return result;
  // Made whole under a name that is no copy's, then given its own with one rename: a copy cut short is never listed.
  const base::FilePath staging = backups.AppendASCII(kStagingPrefix + base::HexEncode(base::RandBytesAsVector(kStagingChars / 2)));
  if (mkdir(staging.value().c_str(), 0700) != 0) return result;
  if (!WriteTree(staging.AppendASCII(names->back()), tree) || fs::Rename(staging.value(), path.value()) != 0) {
    base::DeletePathRecursively(staging);  // this code's own folder, from the line above
    return result;
  }
  fs::OpenResult opened = fs::OpenResult::kFailed;
  const fs::Folder all = fs::Folder::Open(backups.value(), &opened);
  if (!all.ok()) sure = false;
  if (elsewhere()) return result;  // else `all` is of the caller's folder
  if (sure) sync_files::DropOldBackups(backups, path, sync::kConfigBackupsKept, tree.front().folder ? Is::kFolder : Is::kFile, {names->back()}, std::nullopt, &all);  // (the item itself is the first)
  result.kind = ConfigCopy::Kind::kMade;
  result.name = path.BaseName().AsUTF8Unsafe();
#else
  (void)config_folder;
  (void)item;
  (void)now;
  (void)in;
#endif
  return result;
}

std::string MoveToConfigBackups(const base::FilePath& config_folder, const std::string& name, const std::string& item, ConfigMoved what, base::Time now, const fs::Folder* in,
                                const fs::Folder* from) {
#if BUILDFLAG(IS_POSIX)
  std::optional<std::vector<std::string>> names = ParseItem(item);
  if (!names || name.empty() || name == "." || name == ".." || name.find('/') != std::string::npos || !UsableConfigFolder(config_folder)) return {};
  fs::Folder opened_here;
  if (!in) {
    fs::OpenResult opened = fs::OpenResult::kFailed;
    opened_here = fs::Folder::Open(config_folder.value(), &opened);
    in = &opened_here;
  }
  if (!in->ok() || !FolderIsAt(*in, config_folder)) return {};
  const fs::Folder& source_folder = from ? *from : *in;
  const base::FilePath source_path = from ? config_folder.AppendASCII(names->front()) : config_folder;
  if (from && (names->size() != 2 || !from->ok() || !FolderIsAt(*from, source_path))) return {};
  if (const fs::PathKind kind = source_folder.Kind(name); kind == fs::PathKind::kAbsent || kind == fs::PathKind::kInaccessible) return {};
  names->insert(names->begin(), what == ConfigMoved::kReplaced ? kReplacedFolder : kSavesFolder);
  const std::vector<fs::Folder> chain = OpenBackups(*in, *names);
  if (chain.empty()) return {};
  base::FilePath backups = config_folder.AppendASCII(sync::kConfigBackupsFolderName);
  for (const std::string& part : *names) backups = backups.AppendASCII(part);
  const base::FilePath path = sync_files::NewBackupPath(backups, now);  // only a name: it is made in the open folder, and never over another
  // The folder is made new, so nothing is in the way of the rename. If that fails the folder is empty, and nothing else is removed.
  const std::string stamp = path.BaseName().value();
  if (path.empty() || chain.back().MakeFolder(stamp, 0700) != 0) return {};
  fs::OpenResult opened = fs::OpenResult::kFailed;
  const fs::Folder made = chain.back().OpenChild(stamp, &opened);
  const bool flushed = made.ok() && std::all_of(chain.rbegin(), chain.rend(), &Flushed);  // down to config-backups/
  // One step from the one open folder into the other. The same way back.
  const base::FilePath source = source_path.AppendASCII(name), target = path.AppendASCII(names->back());
  auto move = [&](bool back) {
    const int error = back ? made.MoveEntryTo(names->back(), source_folder, name) : source_folder.MoveEntryTo(name, made, names->back());
    if (error != ENOTSUP) return error == 0;
    if (!FolderIsAt(source_folder, source_path) || !FolderIsAt(made, path)) return false;
    return fs::Rename((back ? target : source).value(), (back ? source : target).value()) == 0;
  };
  if (!flushed || !move(/*back=*/false)) {
    chain.back().RemoveFolder(stamp);
    return {};
  }
  if (!Flushed(made)) {
    // The caller flushes the config folder next, and the disk would then have the file nowhere for certain. (`name` was free since the rename: Crescent alone gives such names.)
    if (move(/*back=*/true)) chain.back().RemoveFolder(stamp);
    return {};
  }
  if (what == ConfigMoved::kReplaced) sync_files::DropOldBackups(backups, path, kConfigReplacedKept, Is::kFile, {names->back()}, now - base::Days(kConfigReplacedDays), &chain.back());
  std::string below = sync::kConfigBackupsFolderName;
  for (const std::string& part : *names) below += "/" + part;
  return below + "/" + stamp + "/" + names->back();
#else
  (void)config_folder;
  (void)name;
  (void)item;
  (void)what;
  (void)now;
  (void)in;
  (void)from;
  return {};
#endif
}

ConfigSaves::ConfigSaves() = default;
ConfigSaves::~ConfigSaves() = default;
ConfigSaves::Item::Item() = default;
ConfigSaves::Item::Item(const Item&) = default;
ConfigSaves::Item& ConfigSaves::Item::operator=(const Item&) = default;
ConfigSaves::Item::~Item() = default;

std::vector<std::string> ConfigSaves::List(const base::FilePath& config_folder, const std::string& item) {
#if BUILDFLAG(IS_POSIX)
  std::optional<std::vector<std::string>> names = ParseItem(item);
  if (!names || !UsableConfigFolder(config_folder)) return {};
  const std::string last = names->back();
  names->insert(names->begin(), {std::string(sync::kConfigBackupsFolderName), std::string(kSavesFolder)});
  // Opened once for all that is asked below. A link on the way is not followed.
  fs::OpenResult opened = fs::OpenResult::kFailed;
  fs::Folder folder = fs::Folder::Open(config_folder.value(), &opened);
  std::string below;
  for (const std::string& name : *names) {
    if (!folder.ok()) return {};
    folder = folder.OpenChild(name, &opened);
    below += name + "/";
  }
  if (!folder.ok()) return {};
  // Of a folder, a file or whatever has the name. Empty when it cannot be told: that is never the same as anything.
  auto stamp = [](const fs::Folder& above, const std::string& name) {
    fs::EntryStat stat;
    const fs::PathKind kind = above.StatOfEntry(name, &stat);
    if (kind == fs::PathKind::kAbsent || kind == fs::PathKind::kInaccessible) return std::string();
    return base::NumberToString(static_cast<int>(kind)) + "." + base::NumberToString(stat.device) + "." + base::NumberToString(stat.inode) + "." + base::NumberToString(stat.modified_ns) + "." +
           base::NumberToString(stat.changed_ns);
  };
  const std::string now = stamp(folder, ".");
  if (now.empty()) return {};
  Item& known = items_[item];
  const std::string path = config_folder.AppendASCII(below).value();
  if (known.folder == path && now == known.stamp && std::ranges::all_of(known.looked, [&](const auto& one) { return !one.second.empty() && stamp(folder, one.first) == one.second; })) return known.saves;
  ++reads_;
  known.folder.clear();
  known.looked.clear();
  known.saves.clear();
  known.stamp = now;
  int error = 0;
  const std::vector<std::string> there = folder.Names(&error);
  if (error != 0) return {};
  std::vector<sync_files::BackupName> times;
  for (const std::string& name : there) {
    if (std::optional<sync_files::BackupName> time = sync_files::ParseBackupName(name)) times.push_back(std::move(*time));
  }
  std::ranges::sort(times, std::ranges::greater());
  bool sure = true;
  for (const sync_files::BackupName& time : times) {
    if (known.saves.size() == kConfigSavesListed || known.looked.size() == kConfigSavesLookedAt) break;
    const std::string name = time.text();
    known.looked.emplace_back(name, stamp(folder, name));  // also one with nothing to list: it is not looked into again before it changes
    const fs::Folder one = folder.OpenChild(name, &opened);
    if (!one.ok()) {
      sure = sure && (opened == fs::OpenResult::kLink || opened == fs::OpenResult::kNotFolder);
      continue;
    }
    const fs::PathKind kind = one.Kind(last);
    sure = sure && kind != fs::PathKind::kInaccessible;
    // One that the person took the file out of is not listed.
    if (kind != fs::PathKind::kAbsent && kind != fs::PathKind::kInaccessible) known.saves.push_back(below + name + "/" + last);
  }
  if (sure) known.folder = path;
  return known.saves;
#else
  (void)config_folder;
  (void)item;
  return {};
#endif
}

std::vector<std::string> ConfigSaves::ListOfFolder(const base::FilePath& config_folder, const std::string& kind) {
#if BUILDFLAG(IS_POSIX)
  const std::optional<std::vector<std::string>> names = ParseItem(kind);
  if (!names || names->size() != 1 || !UsableConfigFolder(config_folder)) return {};
  fs::OpenResult opened = fs::OpenResult::kFailed;
  fs::Folder folder = fs::Folder::Open(config_folder.value(), &opened);
  for (const std::string& name : {std::string(sync::kConfigBackupsFolderName), std::string(kSavesFolder), kind}) {
    if (!folder.ok()) return {};
    folder = folder.OpenChild(name, &opened);
  }
  if (!folder.ok()) return {};
  int error = 0;
  std::vector<std::string> items = folder.Names(&error);
  if (error != 0) return {};
  std::ranges::sort(items);
  if (items.size() > kConfigSavesLookedAt) items.resize(kConfigSavesLookedAt);
  // By their time, which is the name of the folder that each one is in.
  std::vector<std::pair<sync_files::BackupName, std::string>> all;
  for (const std::string& item : items) {
    for (std::string& save : List(config_folder, kind + "/" + item)) {
      if (std::optional<sync_files::BackupName> time = sync_files::ParseBackupName(base::FilePath(save).DirName().BaseName().value())) all.emplace_back(std::move(*time), std::move(save));
    }
  }
  std::ranges::stable_sort(all, std::ranges::greater(), [](const auto& one) { return one.first; });
  std::vector<std::string> saves;
  for (auto& [time, save] : all) {
    if (saves.size() == kConfigSavesListed) break;
    saves.push_back(std::move(save));
  }
  return saves;
#else
  (void)config_folder;
  (void)kind;
  return {};
#endif
}

}  // namespace crescent
