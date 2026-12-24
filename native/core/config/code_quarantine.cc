// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/code_quarantine.h"

#include <algorithm>
#include <cerrno>
#include <deque>
#include <map>
#include <mutex>
#include <set>

#include "native/core/config/mod_folder_read.h"
#include "native/core/config/mod_stage.h"
#include "native/core/config/jsonc.h"
#include "native/core/fs/fs.h"

namespace crescent::config {
namespace {

constexpr char kManifestSuffix[] = ".manifest.json";
constexpr size_t kMaxManifestRead = kMaxCodeManifestBytes;

std::string Why(const std::string& what, int error) { return what + (error != 0 ? ": " + fs::ErrnoText(error) : std::string()); }

// Reads the item's folder (a mod's, a boost's, or the version folder of a script in quarantine), with every problem of the file system as a reason.
void ReadFolderItem(const fs::Folder& folder, ModFolderFiles* read, std::vector<std::string>* problems) {
  ReadFolderFiles(folder, read);
  for (const std::string& problem : read->fs_problems) problems->push_back(problem);
  if (read->stopped && read->fs_problems.empty()) problems->push_back("the folder holds more than an item may");
}

std::string ParentOf(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  if (slash == std::string::npos) return ".";
  return slash == 0 ? "/" : path.substr(0, slash);
}
std::string LastOf(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

// A script: the one file `name` of `dir`, with its exec bit read from the file's mode.
void ReadScriptFile(const fs::Folder& dir, const std::string& name, bool exec_from_mode, const std::map<std::string, bool>* exec_hints, std::deque<std::string>* storage,
                    std::vector<CodeFileInput>* inputs, std::vector<std::string>* problems) {
  std::string text;
  int error = 0;
  unsigned long links = 0;
  unsigned long long size = 0;
  const fs::ReadOutcome read = dir.ReadEntry(name, static_cast<size_t>(kMaxScriptBytes) + 1, &text, &error, &links, &size);
  if (read != fs::ReadOutcome::kOk) {
    problems->push_back(read == fs::ReadOutcome::kAbsent ? "the script is not there" : read == fs::ReadOutcome::kTooLarge ? "the script is larger than an item may be" :
                        links > 1 ? "the script has more than one name" : Why("the script could not be read as an ordinary file", error));
    return;
  }
  CodeFileInput input;
  input.path = name;
  storage->push_back(std::move(text));
  input.bytes = std::string_view(storage->back());
  if (exec_from_mode) {
    fs::Ownership own;
    int own_error = 0;
    if (dir.OwnershipOfEntry(name, &own, &own_error) != fs::PathKind::kFile) {
      problems->push_back(Why("the script could not be looked at", own_error));
      return;
    }
    input.exec = (own.mode & 0111) != 0;
  } else if (exec_hints) {
    const auto hint = exec_hints->find(name);
    input.exec = hint != exec_hints->end() && hint->second;
  }
  inputs->push_back(std::move(input));
}

// The text of `name` in `dir`, at most `most` bytes, as an ordinary file with one name. Empty `error` on success.
std::string ReadSmall(const fs::Folder& dir, const std::string& name, size_t most, std::string* out) {
  int error = 0;
  unsigned long links = 0;
  unsigned long long size = 0;
  switch (dir.ReadEntry(name, most, out, &error, &links, &size)) {
    case fs::ReadOutcome::kOk: return std::string();
    case fs::ReadOutcome::kAbsent: return name + " is not there";
    case fs::ReadOutcome::kTooLarge: return name + " is too large";
    default: return Why(name + " could not be read as an ordinary file", error);
  }
}

// Opens `root` itself (a link there is not followed: the answer is kLink) and then each of `parts` below it, one from the one above, never through a link. A missing one is made
// (with `mode`) when `create`. `root` is a folder Crescent's own data or config lives in: if it is a link, something put it there, and nothing is written through it.
fs::Folder OpenUnder(const std::string& root, const std::vector<std::string>& parts, bool create, unsigned mode, fs::OpenResult* result, int* error) {
  fs::Folder folder = fs::Folder::Open(root, result, error, false);
  if (!folder.ok()) return folder;
  for (const std::string& part : parts) {
    if (create) {
      const int made = folder.MakeFolder(part, mode);
      if (made != 0 && made != EEXIST) {
        *result = fs::OpenResult::kFailed;
        *error = made;
        return fs::Folder();
      }
      if (made == 0) folder.SetEntryMode(part, mode);  // the mode asked for, not the umask's
    }
    fs::Folder child = folder.OpenChild(part, result, error);
    if (!child.ok()) return child;
    folder = std::move(child);
  }
  *result = fs::OpenResult::kOk;
  return folder;
}

fs::Folder OpenIncoming(const std::string& data_folder, const std::string& item_name, bool create, fs::OpenResult* result, int* error) {
  std::vector<std::string> parts = {kCodeSyncFolderName, kQuarantineFolderName};
  if (!item_name.empty()) parts.push_back(item_name);
  return OpenUnder(data_folder, parts, create, kQuarantineFolderMode, result, error);
}

constexpr size_t kMaxEntriesCounted = 20000;

// The bytes of the files below `folder`, as the file system has them. A folder that cannot be read whole, or has more entries than an item may, counts as everything quarantine may
// hold: nothing here believes a size that a sidecar claims.
uint64_t BytesOnDisk(const fs::Folder& folder, size_t* budget, int depth) {
  int error = 0;
  const std::vector<std::string> names = folder.Names(&error);
  if (error != 0 || depth > 16 || names.size() > *budget) return kMaxQuarantineBytes + 1;
  *budget -= names.size();
  uint64_t sum = 0;
  for (const std::string& name : names) {
    fs::EntryStat stat;
    const fs::PathKind kind = folder.StatOfEntry(name, &stat, &error);
    if (kind == fs::PathKind::kFile) {
      sum += stat.size;
    } else if (kind == fs::PathKind::kFolder) {
      fs::OpenResult result = fs::OpenResult::kFailed;
      const fs::Folder child = folder.OpenChild(name, &result, &error);
      sum += child.ok() ? BytesOnDisk(child, budget, depth + 1) : kMaxQuarantineBytes + 1;
    } else {
      sum += kMaxQuarantineBytes + 1;  // a link or a special file has no place here
    }
    if (sum > kMaxQuarantineBytes) return kMaxQuarantineBytes + 1;
  }
  return sum;
}

std::mutex& WriterLock() {
  static std::mutex lock;  // one writer of quarantine and of the config folder's approved items at a time in this process
  return lock;
}

// What a crash left in the folder of an item: a version that was being written (any hash), and sidecar files that have no version. Nothing else is touched.
bool SweepItem(const fs::Folder& item, std::string* why) {
  int error = 0;
  const std::vector<std::string> entries = item.Names(&error);
  if (error != 0) {
    *why = Why("an item's folder could not be listed", error);
    return false;
  }
  for (const std::string& suffix : {std::string(kQuarantinePartialSuffix), std::string(kQuarantineRetiredSuffix)}) {
    for (const std::string& entry : entries) {
      if (entry.size() > suffix.size() && entry.compare(entry.size() - suffix.size(), suffix.size(), suffix) == 0 && IsQuarantineHash(entry.substr(0, entry.size() - suffix.size()))) {
        if (RemoveTreeOf(item, entry) != 0) {
          *why = "a version that was left half written or half removed could not be removed";
          return false;
        }
      }
    }
  }
  for (const std::string& entry : entries) {
    for (const std::string& suffix : {std::string(kOriginFileSuffix), std::string(kManifestSuffix)}) {
      if (entry.size() <= suffix.size() || entry.compare(entry.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
      const std::string stem = entry.substr(0, entry.size() - suffix.size());
      if (!IsQuarantineHash(stem) || item.Kind(stem) == fs::PathKind::kFolder) continue;
      const int rv = item.Unlink(entry);
      if (rv != 0 && rv != ENOENT) {
        *why = Why("a file that belongs to no version could not be removed", rv);
        return false;
      }
    }
  }
  return true;
}

bool SweepQuarantine(const std::string& data_folder, std::string* why) {
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder incoming = OpenIncoming(data_folder, std::string(), false, &result, &error);
  if (!incoming.ok()) {
    if (result == fs::OpenResult::kMissing) return true;
    *why = Why("quarantine could not be opened", error);
    return false;
  }
  const std::vector<std::string> names = incoming.Names(&error);
  if (error != 0) {
    *why = Why("quarantine could not be listed", error);
    return false;
  }
  for (const std::string& name : names) {
    if (!ParseQuarantineName(name)) continue;
    fs::Folder item = incoming.OpenChild(name, &result, &error);
    if (!item.ok()) {
      *why = Why(name + " could not be opened", error);
      return false;
    }
    if (!SweepItem(item, why)) return false;
  }
  return true;
}

// Creates the file `path` (relative, "/" separated) below `root`, making its folders. `made` holds the folders made already, so that one made twice is a fault.
bool WriteInto(const fs::Folder& root, const std::string& path, const std::string& bytes, unsigned file_mode, unsigned folder_mode, std::set<std::string>* made, std::string* error) {
  std::vector<std::string> parts;
  for (size_t begin = 0;;) {
    const size_t slash = path.find('/', begin);
    parts.push_back(path.substr(begin, slash == std::string::npos ? slash : slash - begin));
    if (slash == std::string::npos) break;
    begin = slash + 1;
  }
  // Walk down, opening each folder from the one above it by name.
  std::vector<fs::Folder> opened;
  const fs::Folder* dir = &root;
  std::string so_far;
  for (size_t i = 0; i + 1 < parts.size(); ++i) {
    so_far += (so_far.empty() ? "" : "/") + parts[i];
    if (made->insert(so_far).second) {
      if (const int rv = dir->MakeFolder(parts[i], folder_mode); rv != 0) {
        *error = Why("could not make the folder " + so_far, rv);
        return false;
      }
      if (const int rv = dir->SetEntryMode(parts[i], folder_mode); rv != 0) {
        *error = Why("could not set the mode of " + so_far, rv);
        return false;
      }
    }
    fs::OpenResult result = fs::OpenResult::kFailed;
    int open_error = 0;
    opened.push_back(dir->OpenChild(parts[i], &result, &open_error));
    if (!opened.back().ok()) {
      *error = Why("could not open the folder " + so_far, open_error);
      return false;
    }
    dir = &opened.back();
  }
  if (const int rv = dir->WriteNewFile(parts.back(), file_mode, bytes); rv != 0) {
    *error = Why("could not write " + path, rv);
    return false;
  }
  if (const int rv = dir->SetEntryMode(parts.back(), file_mode); rv != 0) {
    *error = Why("could not set the mode of " + path, rv);
    return false;
  }
  return true;
}

}  // namespace

// ---- Reading ----

QuarantineRead ReadQuarantined(const std::string& data_folder, CodeKind kind, const std::string& id, const std::string& hash) {
  QuarantineRead out;
  if (QuarantineVersionPath(kind, id, hash).empty()) {
    out.error = "that is not the name of a version in quarantine";
    return out;
  }
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder item_folder = OpenIncoming(data_folder, QuarantineItemName(kind, id), false, &result, &error);
  if (!item_folder.ok()) {
    out.absent = result == fs::OpenResult::kMissing;
    out.error = out.absent ? "there is no such version" : Why("quarantine could not be opened", error);
    return out;
  }
  const fs::PathKind there = item_folder.Kind(hash, &error);
  if (there == fs::PathKind::kAbsent) {
    out.absent = true;
    out.error = "there is no such version";
    return out;
  }
  if (there != fs::PathKind::kFolder) {
    out.error = Why("the version is not a folder", there == fs::PathKind::kInaccessible ? error : 0);
    return out;
  }
  std::string manifest_text, origin_text;
  if (std::string why = ReadSmall(item_folder, hash + kManifestSuffix, kMaxManifestRead, &manifest_text); !why.empty()) {
    out.error = why;
    return out;
  }
  if (std::string why = ReadSmall(item_folder, hash + kOriginFileSuffix, kMaxOriginBytes, &origin_text); !why.empty()) {
    out.error = why;
    return out;
  }
  const std::optional<CodeOrigin> origin = ParseOrigin(origin_text);
  if (!origin) {
    out.error = "its origin.json is not one Crescent reads";
    return out;
  }
  // The manifest says only which files may be run; the rest of what it says is built again from the files.
  const CodeItemResult claimed = ParseCodeItem(manifest_text);
  if (!claimed.item || claimed.item->kind != kind || claimed.item->id != id) {
    out.error = "its manifest is not the manifest of this item";
    return out;
  }
  std::map<std::string, bool> exec_hints;
  for (const CodeFile& file : claimed.item->files) exec_hints[file.path] = file.exec;
  fs::Folder version = item_folder.OpenChild(hash, &result, &error);
  if (!version.ok()) {
    out.error = Why("the version could not be opened", error);
    return out;
  }
  ModFolderFiles read;
  std::vector<std::string> problems;
  ReadFolderItem(version, &read, &problems);
  if (!problems.empty()) {
    out.error = problems.front();
    return out;
  }
  for (CodeFileInput& input : read.files) {
    const auto hint = exec_hints.find(input.path);
    input.exec = hint != exec_hints.end() && hint->second;
  }
  std::vector<ApprovalFileBytes> bytes;
  for (const CodeFileInput& input : read.files) {
    if (input.bytes) bytes.push_back({input.path, std::string(*input.bytes)});
  }
  TrustBuild build = BuildTrustItem(kind, id, std::move(read.files));
  if (!build.Ok()) {
    out.error = build.problems.empty() ? std::string("it is not an item Crescent can take") : build.problems.front();
    return out;
  }
  if (build.hash != hash) {
    out.error = "what is in the folder is not what its name says (its content hash is " + build.hash + ")";
    return out;
  }
  std::sort(bytes.begin(), bytes.end(), [](const ApprovalFileBytes& a, const ApprovalFileBytes& b) { return a.path < b.path; });
  out.value.key = {kind, id};
  out.value.hash = hash;
  out.value.name = build.name;
  out.value.item = std::move(*build.item);
  out.value.origin = *origin;
  out.value.files = std::move(bytes);
  for (const CodeFile& file : out.value.item.files) out.value.bytes += file.bytes;
  out.ok = true;
  return out;
}

QuarantineListing ListQuarantine(const std::string& data_folder) {
  QuarantineListing listing;
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder incoming = OpenIncoming(data_folder, std::string(), false, &result, &error);
  if (!incoming.ok()) {
    if (result != fs::OpenResult::kMissing) {
      listing.whole = false;
      listing.problems.push_back(Why("quarantine could not be opened", error));
    }
    return listing;
  }
  const std::vector<std::string> names = incoming.Names(&error);
  if (error != 0) {
    listing.whole = false;
    listing.problems.push_back(Why("quarantine could not be listed", error));
    return listing;
  }
  for (const std::string& name : names) {
    const std::optional<QuarantineKey> key = ParseQuarantineName(name);
    if (!key) continue;  // not an item of ours: not counted, not touched
    fs::Folder item = incoming.OpenChild(name, &result, &error);
    if (!item.ok()) {
      listing.whole = false;
      listing.problems.push_back(Why(name + " could not be opened", error));
      continue;
    }
    const std::vector<std::string> inside = item.Names(&error);
    if (error != 0) {
      listing.whole = false;
      listing.problems.push_back(Why(name + " could not be listed", error));
      continue;
    }
    for (const std::string& entry : inside) {
      if (!IsQuarantineHash(entry) || item.Kind(entry) != fs::PathKind::kFolder) continue;
      QuarantinedVersion version;
      version.item = name;
      version.hash = entry;
      std::string text;
      if (ReadSmall(item, entry + kOriginFileSuffix, kMaxOriginBytes, &text).empty()) {
        version.origin = ParseOrigin(text);
        if (version.origin) version.at = version.origin->at;
      }
      // The bytes on disk, counted here: the files and the two beside them, whatever any of them says of itself.
      fs::EntryStat stat;
      for (const std::string& side : {entry + kOriginFileSuffix, entry + kManifestSuffix}) {
        if (item.StatOfEntry(side, &stat) == fs::PathKind::kFile) version.bytes += stat.size;
      }
      fs::OpenResult version_result = fs::OpenResult::kFailed;
      const fs::Folder version_folder = item.OpenChild(entry, &version_result, &error);
      size_t budget = kMaxEntriesCounted;
      version.bytes += version_folder.ok() ? BytesOnDisk(version_folder, &budget, 0) : kMaxQuarantineBytes + 1;
      listing.versions.push_back(std::move(version));
    }
  }
  return listing;
}

bool RemoveQuarantined(const std::string& data_folder, CodeKind kind, const std::string& id, const std::string& hash) {
  if (QuarantineVersionPath(kind, id, hash).empty()) return false;
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder item = OpenIncoming(data_folder, QuarantineItemName(kind, id), false, &result, &error);
  if (!item.ok()) return result == fs::OpenResult::kMissing;
  // The version is retired first: its folder is renamed to a name that no listing or read counts (one rename, so it is there whole or not there at all), and only then are its
  // files taken away. A crash or a failure in the middle leaves a retired folder, which the next put sweeps, and never a version that is half there.
  const std::string retired = hash + kQuarantineRetiredSuffix;
  if (item.Kind(retired) != fs::PathKind::kAbsent && RemoveTreeOf(item, retired) != 0) return false;
  if (item.Kind(hash) != fs::PathKind::kAbsent) {
    if (const int rv = item.RenameEntry(hash, retired); rv != 0) return false;
  }
  bool ok = true;
  for (const std::string& name : {hash + kOriginFileSuffix, hash + kManifestSuffix}) {
    const int rv = item.Unlink(name);
    ok = ok && (rv == 0 || rv == ENOENT);
  }
  for (const std::string& name : {retired, hash + kQuarantinePartialSuffix}) {
    if (item.Kind(name) == fs::PathKind::kAbsent) continue;
    ok = ok && RemoveTreeOf(item, name) == 0;
  }
  return ok;
}

// ---- Putting ----

FetchFolder::FetchFolder() = default;

FetchFolder::~FetchFolder() {
  if (path_.empty()) return;
  // The name must still lead to the folder that was made here. Another one that somebody put there is theirs.
  const std::optional<fs::Identity> mine = folder_.Id();
  fs::EntryStat now;
  if (!mine || parent_.StatOfEntry(name_, &now) != fs::PathKind::kFolder || fs::Identity{now.device, now.inode} != *mine) return;
  RemoveTreeOf(parent_, name_);
}

bool FetchFolder::Make(const std::string& data_folder, const std::string& name, std::string* why) {
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  fs::Folder parent = OpenUnder(data_folder, {kCodeSyncFolderName, "fetch"}, true, 0700, &result, &error);
  if (!parent.ok()) {
    *why = result == fs::OpenResult::kLink || result == fs::OpenResult::kNotFolder
               ? std::string("A link or a file is where Crescent keeps what it fetches (") + kCodeSyncFolderName + "/fetch in its data folder), so nothing was fetched."
               : Why("Crescent's folder for fetching could not be opened, so nothing was fetched", error) + ".";
    return false;
  }
  if (const int made = parent.MakeFolder(name, 0700); made != 0) {
    *why = Why("A temporary folder could not be made", made) + ".";
    return false;
  }
  parent.SetEntryMode(name, 0700);
  fs::Folder folder = parent.OpenChild(name, &result, &error);
  if (!folder.ok()) {
    *why = Why("A temporary folder could not be opened", error) + ".";
    return false;
  }
  parent_ = std::move(parent);
  folder_ = std::move(folder);
  name_ = name;
  path_ = fs::Join(fs::Join(fs::Join(data_folder, kCodeSyncFolderName), "fetch"), name);
  return true;
}

bool FetchFolder::MakeChild(const std::string& name) { return folder_.ok() && folder_.MakeFolder(name, 0700) == 0; }

bool FetchFolder::RemoveIn(const std::string& child, const std::string& entry) {
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder folder = folder_.OpenChild(child, &result, &error);
  if (!folder.ok()) return false;
  if (folder.Kind(entry) == fs::PathKind::kAbsent) return true;
  return RemoveTreeOf(folder, entry) == 0;
}

std::string ModIdOfFolder(const std::string& source, std::string* why) {
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder folder = fs::Folder::Open(source, &result, &error, true);
  if (!folder.ok()) {
    *why = Why("the folder could not be opened", error);
    return std::string();
  }
  std::string text;
  if (const std::string problem = ReadSmall(folder, kModManifestFileName, kMaxModManifestBytes + 1, &text); !problem.empty()) {
    *why = problem;
    return std::string();
  }
  // The id is looked for by itself: the rules of a manifest are read against the folder's name, and there is none yet.
  ParseOptions options;
  options.json_strict = true;
  options.max_bytes = kMaxModManifestBytes;
  const ParseResult json = ParseJsonc(text, options);
  const Value* const own = json.ok && json.value.IsTable() ? json.value.Find("crescent") : nullptr;
  const Value* const named = own != nullptr && own->IsTable() ? own->Find("id") : nullptr;
  const std::string id = named != nullptr && named->IsString() ? named->string_value() : std::string();
  if (ParseModManifest(text, id).needs_newer) {
    *why = "this mod needs a newer Crescent";
    return std::string();
  }
  if (const std::string bad = CheckCodeItemId(CodeKind::kMod, id); !bad.empty()) {
    *why = "manifest.json has no usable crescent.id (" + bad + ")";
    return std::string();
  }
  if (IsReservedModId(id)) {
    *why = "ids that start with \"crescent.\" are for the mods that ship with Crescent";
    return std::string();
  }
  return id;
}

QuarantinePut PutFolderInQuarantine(const std::string& data_folder, CodeKind kind, const std::string& id, const std::string& source, CodeOrigin origin, int64_t now,
                                    const std::vector<std::string>& approved_hashes, const QuarantinePutRules& rules) {
  QuarantinePut out;
  const std::lock_guard<std::mutex> lock(WriterLock());
  ModFolderFiles read;
  std::deque<std::string> script_storage;
  std::vector<CodeFileInput> inputs;
  if (kind == CodeKind::kScript) {
    fs::OpenResult result = fs::OpenResult::kFailed;
    int error = 0;
    const fs::Folder dir = fs::Folder::Open(ParentOf(source), &result, &error, true);
    if (!dir.ok()) {
      out.problems.push_back(Why("the script's folder could not be opened", error));
      return out;
    }
    ReadScriptFile(dir, LastOf(source), true, nullptr, &script_storage, &inputs, &out.problems);
  } else {
    fs::OpenResult result = fs::OpenResult::kFailed;
    int error = 0;
    const fs::Folder folder = fs::Folder::Open(source, &result, &error, true);
    if (!folder.ok()) {
      out.problems.push_back(Why("the folder could not be opened", error));
      return out;
    }
    ReadFolderItem(folder, &read, &out.problems);
    inputs = std::move(read.files);
  }
  if (!out.problems.empty()) return out;
  // A script's id is its file's name; the caller's claim for another kind is checked against the folder by the rules.
  const std::string claimed = kind == CodeKind::kScript ? LastOf(source) : id;
  if (kind == CodeKind::kScript && claimed != id) {
    out.problems.push_back("the script's file is not named " + WholeCodeText(id));
    return out;
  }
  TrustBuild build = BuildTrustItem(kind, claimed, inputs);
  out.warnings = build.warnings;
  out.name = build.name;
  if (!build.Ok()) {
    out.problems = build.problems;
    return out;
  }
  out.hash = build.hash;
  if (!rules.expected_hash.empty() && build.hash != rules.expected_hash) {
    out.problems.push_back("the files are not the ones that were looked at, so nothing was put aside");
    return out;
  }
  origin.at = now;
  const std::optional<std::string> origin_text = FormatOrigin(origin);
  if (!origin_text) {
    out.problems.push_back(CheckOrigin(origin));
    return out;
  }
  const std::string manifest_text = CodeItemManifest(*build.item);
  if (manifest_text.empty()) {
    out.problems.push_back("the item's manifest cannot be written");
    return out;
  }
  const std::string item_name = QuarantineItemName(kind, claimed);
  QuarantinedVersion incoming;
  incoming.item = item_name;
  incoming.hash = build.hash;
  incoming.at = now;
  incoming.bytes = origin_text->size() + manifest_text.size();
  for (const CodeFile& file : build.item->files) incoming.bytes += file.bytes;

  // What a crash left, of any version, goes first: the accounting below is of what is really there.
  if (std::string why; !SweepQuarantine(data_folder, &why)) {
    out.problems.push_back("what a crash left in quarantine could not be cleared, so nothing is added to it: " + why);
    return out;
  }
  QuarantineListing listing = ListQuarantine(data_folder);
  if (!listing.whole) {
    out.problems.push_back("what is in quarantine could not be looked at, so nothing is added to it: " + (listing.problems.empty() ? std::string() : listing.problems.front()));
    return out;
  }
  // A version that is there already is read back and built again before it counts as there: one that does not pass (changed on disk, half removed) is retired and put again.
  if (std::any_of(listing.versions.begin(), listing.versions.end(), [&](const QuarantinedVersion& v) { return v.item == item_name && v.hash == build.hash; }) &&
      !ReadQuarantined(data_folder, kind, claimed, build.hash).ok) {
    if (!rules.may_evict) {
      out.problems.push_back("this version waits already and cannot be read whole. It was left as it is: remove it under Code from elsewhere first");
      return out;
    }
    if (!RemoveQuarantined(data_folder, kind, claimed, build.hash)) {
      out.problems.push_back("a version that is there but does not read back could not be removed, so nothing was added");
      return out;
    }
    listing = ListQuarantine(data_folder);
    if (!listing.whole) {
      out.problems.push_back("what is in quarantine could not be looked at, so nothing is added to it");
      return out;
    }
  }
  const QuarantineAddPlan plan = PlanQuarantineAdd(listing.versions, incoming, approved_hashes, rules.may_evict);
  if (plan.outcome == QuarantineAddPlan::Outcome::kRefused) {
    out.problems.push_back(plan.reason);
    return out;
  }
  if (plan.outcome == QuarantineAddPlan::Outcome::kAlreadyThere) {
    out.ok = true;
    out.already_there = true;
    return out;
  }

  // Room is made before the version is published, and a version that cannot be removed stops the put: the limits hold at every moment, not only at the end.
  for (const QuarantinedVersion& old : plan.evict) {
    const std::optional<QuarantineKey> key = ParseQuarantineName(old.item);
    if (!key || !RemoveQuarantined(data_folder, key->kind, key->id, old.hash)) {
      out.problems.push_back("an older version could not be removed to make room, so nothing was added: " + old.item);
      return out;
    }
    ++out.evicted;
  }
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder item = OpenIncoming(data_folder, item_name, true, &opened, &error);
  if (!item.ok()) {
    out.problems.push_back(Why("quarantine could not be opened", error));
    return out;
  }
  const std::string partial = build.hash + kQuarantinePartialSuffix;
  // What a crash left of this version: a part-written folder, and files that have no folder.
  if (item.Kind(partial) != fs::PathKind::kAbsent) RemoveTreeOf(item, partial);
  for (const std::string& name : {build.hash + kOriginFileSuffix, build.hash + kManifestSuffix}) item.Unlink(name);
  const auto fail = [&](const std::string& why) {
    RemoveTreeOf(item, partial);
    item.Unlink(build.hash + kOriginFileSuffix);
    item.Unlink(build.hash + kManifestSuffix);
    out.problems.push_back(why);
    return out;
  };
  if (const int rv = item.WriteNewFile(build.hash + kManifestSuffix, kQuarantineFileMode, manifest_text); rv != 0) return fail(Why("could not write the manifest", rv));
  if (const int rv = item.WriteNewFile(build.hash + kOriginFileSuffix, kQuarantineFileMode, *origin_text); rv != 0) return fail(Why("could not write origin.json", rv));
  if (const int rv = item.MakeFolder(partial, kQuarantineFolderMode); rv != 0) return fail(Why("could not make the folder", rv));
  {
    fs::OpenResult partial_result = fs::OpenResult::kFailed;
    const fs::Folder files = item.OpenChild(partial, &partial_result, &error);
    if (!files.ok()) return fail(Why("could not open the folder", error));
    std::set<std::string> made;
    std::string why;
    // Exactly the hashed files, from the bytes that were read and hashed, never by reading the source again.
    for (const CodeFile& file : build.item->files) {
      const auto source_file = std::find_if(inputs.begin(), inputs.end(), [&](const CodeFileInput& input) { return input.path == file.path; });
      if (source_file == inputs.end() || !source_file->bytes) return fail("the file " + PrintableCodeText(file.path) + " was not read");
      if (!WriteInto(files, file.path, std::string(*source_file->bytes), kQuarantineFileMode, kQuarantineFolderMode, &made, &why)) return fail(why);
    }
  }
  if (const int rv = item.RenameEntry(partial, build.hash); rv != 0) return fail(Why("could not put the version in place", rv));
  // Read it back as it will be read later: what is on disk has to be the item.
  const QuarantineRead back = ReadQuarantined(data_folder, kind, claimed, build.hash);
  if (!back.ok || back.value.hash != build.hash) {
    RemoveQuarantined(data_folder, kind, claimed, build.hash);
    out.problems.push_back("what was written is not what was read: " + back.error);
    return out;
  }
  out.ok = true;
  return out;
}

// ---- Installing ----

namespace {

// Reads the item folder or script file `name` of `parent` in the config folder as an item (exec bits as the files have them, or as `hints` say).
std::optional<TrustBuild> ReadConfigItem(const fs::Folder& parent, CodeKind kind, const std::string& id, const std::string& name, const std::map<std::string, bool>* hints,
                                         std::vector<std::string>* problems) {
  std::vector<CodeFileInput> inputs;
  ModFolderFiles read;
  std::deque<std::string> storage;
  if (kind == CodeKind::kScript) {
    ReadScriptFile(parent, name, true, nullptr, &storage, &inputs, problems);
    if (!problems->empty()) return std::nullopt;
    inputs.front().path = id;  // the file is named for the item when it is hashed
    TrustBuild build = BuildTrustItem(kind, id, std::move(inputs));
    return build;
  }
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder folder = parent.OpenChild(name, &result, &error);
  if (!folder.ok()) {
    problems->push_back(Why("could not open it", error));
    return std::nullopt;
  }
  ReadFolderItem(folder, &read, problems);
  if (!problems->empty()) return std::nullopt;
  for (CodeFileInput& input : read.files) {
    if (!hints) continue;
    const auto hint = hints->find(input.path);
    input.exec = hint != hints->end() && hint->second;
  }
  return BuildTrustItem(kind, id, std::move(read.files));
}

}  // namespace

namespace {

// Looks at `name` below `parent`: absent (only when the system says so), what it is, or an error.
fs::PathKind Look(const fs::Folder& parent, const std::string& name, int* error) { return parent.Kind(name, error); }

// The hash of the item at `name` below `parent`, or none when it does not read as an item.
std::optional<std::string> HashAt(const fs::Folder& parent, CodeKind kind, const std::string& id, const std::string& name) {
  std::vector<std::string> problems;
  const std::optional<TrustBuild> build = ReadConfigItem(parent, kind, id, name, nullptr, &problems);
  if (!build || !build->Ok()) return std::nullopt;
  return build->hash;
}

}  // namespace

TransactionRecovery RecoverTransaction(const std::string& config_folder, const TrustTransaction& transaction) {
  TransactionRecovery out;
  const std::lock_guard<std::mutex> lock(WriterLock());
  const std::string destination = ConfigDestination(transaction.kind, transaction.id);
  if (destination.empty() || !CheckTrustTransaction(transaction).empty()) {
    out.said = "the record of an approval that was under way is not one this version reads";
    return out;
  }
  const std::string parent_name = destination.substr(0, destination.find('/'));
  const std::string where = parent_name + "/";
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder parent = OpenUnder(config_folder, {parent_name}, false, kApprovedFolderMode, &result, &error);
  if (!parent.ok()) {
    // Nothing can have been staged, parked or published where there is no folder to do it in (the install opens it as itself and never makes it): nothing was changed.
    if (result == fs::OpenResult::kMissing || result == fs::OpenResult::kNotFolder) {
      out.outcome = TransactionRecovery::Outcome::kRolledBack;
      return out;
    }
    out.said = result == fs::OpenResult::kLink ? "the config folder or " + parent_name + " is a link, so what an approval left there was not looked at" : Why(parent_name + " could not be opened", error);
    out.paths.push_back(where);
    return out;
  }
  const auto stuck = [&](const std::string& why, std::initializer_list<std::string> names) {
    out.outcome = TransactionRecovery::Outcome::kStuck;
    out.said = why;
    for (const std::string& name : names) out.paths.push_back(where + name);
    return out;
  };
  const bool is_folder = DestinationIsFolder(transaction.kind);
  const fs::PathKind item_kind = is_folder ? fs::PathKind::kFolder : fs::PathKind::kFile;
  const fs::PathKind there = Look(parent, transaction.id, &error);
  const fs::PathKind staged = Look(parent, transaction.staged, &error);
  const fs::PathKind parked = Look(parent, transaction.parked, &error);

  // What was found at the three names, in the words of the rule (DecideRecovery).
  FoundDestination found_there = FoundDestination::kOther;
  if (there == fs::PathKind::kInaccessible) {
    found_there = FoundDestination::kUnlooked;
  } else if (there == fs::PathKind::kAbsent) {
    found_there = FoundDestination::kAbsent;
  } else if (there == item_kind) {
    const std::optional<std::string> hash = HashAt(parent, transaction.kind, transaction.id, transaction.id);
    if (hash && *hash == transaction.new_hash) found_there = FoundDestination::kNew;
    else if (hash && transaction.had_old && *hash == transaction.old_hash) found_there = FoundDestination::kOld;
  }
  FoundParked found_parked = FoundParked::kAbsent;
  if (parked == fs::PathKind::kInaccessible) {
    found_parked = FoundParked::kUnlooked;
  } else if (parked != fs::PathKind::kAbsent) {
    const bool is_old = parked == item_kind && (!transaction.had_old || transaction.old_hash.empty() || HashAt(parent, transaction.kind, transaction.id, transaction.parked) == transaction.old_hash);
    found_parked = is_old ? FoundParked::kRight : FoundParked::kWrong;
  }
  const FoundStaged found_staged = staged == fs::PathKind::kInaccessible ? FoundStaged::kUnlooked : staged == fs::PathKind::kAbsent ? FoundStaged::kAbsent : FoundStaged::kThere;

  // Only the two names in the record are ever removed.
  const auto remove_ours = [&](const std::string& name, fs::PathKind kind) { return kind == fs::PathKind::kAbsent || RemoveTreeOf(parent, name) == 0; };
  switch (DecideRecovery(found_there, found_parked, found_staged)) {
    case RecoveryStep::kStuck:
      if (found_there == FoundDestination::kUnlooked || found_parked == FoundParked::kUnlooked || found_staged == FoundStaged::kUnlooked) {
        return stuck("what an approval left could not be looked at", {transaction.id, transaction.staged, transaction.parked});
      }
      if (found_parked == FoundParked::kWrong) return stuck("what was set aside is not the copy that was there", {transaction.parked});
      return stuck(destination + " holds neither the old copy nor the new one, and the old copy is set aside", {transaction.id, transaction.parked});
    case RecoveryStep::kCommit: {
      const bool cleaned = remove_ours(transaction.parked, parked) && remove_ours(transaction.staged, staged);
      out.outcome = TransactionRecovery::Outcome::kCommitted;
      if (!cleaned) out.said = "the new copy is in place, but what was set aside could not be removed";
      return out;
    }
    case RecoveryStep::kPutBackThenRollBack:
      if (const int rv = parent.RenameEntry(transaction.parked, transaction.id); rv != 0) {
        return stuck(Why("the old copy could not be put back", rv), {transaction.parked});
      }
      break;
    case RecoveryStep::kRollBack:
      break;
  }
  if (!remove_ours(transaction.staged, staged)) return stuck("the half-made copy could not be removed", {transaction.staged});
  out.outcome = TransactionRecovery::Outcome::kRolledBack;
  if (transaction.had_old && found_parked == FoundParked::kAbsent && found_there == FoundDestination::kAbsent) out.said = "the copy that was there is gone; there was nothing to put back";
  return out;
}

InstallResult InstallApprovedItem(const std::string& config_folder, const QuarantinedItem& item, const InstallPlan& plan, const std::function<bool(const std::string& item_name)>& keep_copy) {
  InstallResult out;
  const std::lock_guard<std::mutex> lock(WriterLock());
  const CodeKind kind = item.key.kind;
  const std::string& id = item.key.id;
  const std::string destination = ConfigDestination(kind, id);
  if (destination.empty() || !ApprovalRefusal(item.item).empty() || CodeItemHash(item.item) != item.hash) {
    out.error = "this is not an item that can be approved";
    return out;
  }
  if (!IsStagedName(plan.staged) || !IsParkedName(plan.parked)) {
    out.error = "the names for the copy being made are not the ones an approval makes";
    return out;
  }
  const bool is_folder = DestinationIsFolder(kind);
  const std::string parent_name = destination.substr(0, destination.find('/'));
  const std::string& staged = plan.staged;
  const std::string& aside = plan.parked;
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  // The config folder is opened as itself: a link there is not followed, and neither is one at mods/, superboosts/ or scripts/.
  const fs::Folder parent = OpenUnder(config_folder, {parent_name}, true, kApprovedFolderMode, &result, &error);
  if (!parent.ok()) {
    out.error = result == fs::OpenResult::kLink ? "the config folder or " + parent_name + " is a link, so nothing is put in it" : Why(parent_name + " could not be opened", error);
    return out;
  }
  // The names are new: nothing is replaced by making them.
  for (const std::string& name : {staged, aside}) {
    const fs::PathKind taken = parent.Kind(name, &error);
    if (taken != fs::PathKind::kAbsent) {
      out.error = "a name for the copy being made is taken already";
      return out;
    }
  }
  const fs::PathKind there = parent.Kind(id, &error);
  if (there == fs::PathKind::kInaccessible) {
    out.error = Why(destination + " could not be looked at", error);
    return out;
  }
  if (there != fs::PathKind::kAbsent && there != (is_folder ? fs::PathKind::kFolder : fs::PathKind::kFile)) {
    out.error = destination + (there == fs::PathKind::kLink ? " is a link, which is not replaced" : " is not what an approved item replaces");
    return out;
  }
  const auto abandon = [&](const std::string& why) {
    RemoveTreeOf(parent, staged);
    out.error = why;
    return out;
  };
  // A test stops the install here as a crash would: whatever is on disk stays, and nothing is undone.
  const auto crash_at = [&](InstallStep step) {
    if (plan.crash_after != step) return false;
    out.stopped = true;
    out.error = "stopped for a test";
    return true;
  };
  std::map<std::string, bool> exec;
  for (const CodeFile& file : item.item.files) exec[file.path] = file.exec;
  if (is_folder) {
    if (const int rv = parent.MakeFolder(staged, kApprovedFolderMode); rv != 0) return abandon(Why("could not make a folder to write in", rv));
    if (const int rv = parent.SetEntryMode(staged, kApprovedFolderMode); rv != 0) return abandon(Why("could not set the mode of the folder", rv));
    fs::OpenResult staged_result = fs::OpenResult::kFailed;
    const fs::Folder root = parent.OpenChild(staged, &staged_result, &error);
    if (!root.ok()) return abandon(Why("could not open the folder it writes in", error));
    std::set<std::string> made;
    std::string why;
    for (const ApprovalFileBytes& file : item.files) {
      if (!exec.count(file.path)) continue;  // only the hashed files
      if (!WriteInto(root, file.path, file.bytes, exec[file.path] ? kApprovedExecMode : kApprovedFileMode, kApprovedFolderMode, &made, &why)) return abandon(why);
    }
  } else {
    const ApprovalFileBytes* file = item.files.empty() ? nullptr : &item.files.front();
    if (!file || item.files.size() != 1) return abandon("a script is one file");
    const unsigned mode = exec[id] ? kApprovedExecMode : kApprovedFileMode;
    if (const int rv = parent.WriteNewFile(staged, mode, file->bytes); rv != 0) return abandon(Why("could not write the script", rv));
    if (const int rv = parent.SetEntryMode(staged, mode); rv != 0) return abandon(Why("could not set the mode of the script", rv));
  }
  // What was written has to be the item.
  const std::optional<std::string> staged_hash = HashAt(parent, kind, id, staged);
  if (staged_hash != item.hash) return abandon("what was written is not what was approved");
  if (crash_at(InstallStep::kStaged)) return out;
  // The copy is kept (or there is nothing to keep) before anything is replaced; a refusal of the check, for what is there or for what is not, stops it here.
  if (!keep_copy(destination)) return abandon("a copy of what is there now could not be kept, so it is not replaced");
  if (crash_at(InstallStep::kKept)) return out;
  if (there != fs::PathKind::kAbsent) {
    if (const int rv = parent.RenameEntry(id, aside); rv != 0) return abandon(Why("could not move what is there aside", rv));
  }
  if (crash_at(InstallStep::kParked)) return out;
  if (const int rv = parent.RenameEntry(staged, id); rv != 0) {
    if (there != fs::PathKind::kAbsent) parent.RenameEntry(aside, id);  // put it back
    return abandon(Why("could not put the approved copy in place", rv));
  }
  if (crash_at(InstallStep::kPublished)) return out;
  // The destination is read once more, from where it now is: what has been published is what was approved, or it is taken back.
  if (HashAt(parent, kind, id, id) != item.hash) {
    const int removed = RemoveTreeOf(parent, id);
    const int back_in = there != fs::PathKind::kAbsent && removed == 0 ? parent.RenameEntry(aside, id) : 0;
    out.error = "what was put in place is not what was approved" + std::string(removed == 0 && back_in == 0 ? ", so it was taken back" : ", and it could not be taken back");
    return out;
  }
  if (crash_at(InstallStep::kVerified)) return out;
  if (there != fs::PathKind::kAbsent) {
    RemoveTreeOf(parent, aside);  // already kept in config-backups/; if this fails, the record of the approval names it and recovery removes it
    out.replaced = true;
  }
  out.ok = true;
  return out;
}

std::optional<std::string> ConfigItemHash(const std::string& config_folder, CodeKind kind, const std::string& id) {
  const std::string destination = ConfigDestination(kind, id);
  if (destination.empty()) return std::nullopt;
  fs::OpenResult result = fs::OpenResult::kFailed;
  int error = 0;
  const fs::Folder parent = OpenUnder(config_folder, {destination.substr(0, destination.find('/'))}, false, kApprovedFolderMode, &result, &error);
  if (!parent.ok()) return std::nullopt;
  return HashAt(parent, kind, id, id);
}

}  // namespace crescent::config
