// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/mod_stage.h"

#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

#include "native/core/config/migrations.h"
#include "native/core/config/mods_page.h"

namespace crescent::config {

namespace {

constexpr int kMaxTreeDepth = 48;  // a staged copy is never deeper than a mod's folder can be (32), and a copy that is deeper is not removed

bool IsHash(std::string_view text) {
  if (text.size() != 64) return false;
  return std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

// The names of what is staged: a mod's id in the staging root, and in the folder of an id a content hash, or a content hash being written. Nothing else is ours.
bool IsStagedIdName(const std::string& name) { return IsModId(name) && !IsReservedModId(name); }
bool IsStagedCopyName(const std::string& name) {
  const std::string suffix = kStagedPartialSuffix;
  if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) return IsHash(name.substr(0, name.size() - suffix.size()));
  return IsHash(name);
}

std::string FirstProblem(const ModDiskRead& read) {
  if (!read.not_read.empty()) return read.not_read;
  if (!read.fs_problems.empty()) return read.fs_problems.front();
  for (const ModProblem& problem : read.reading.problems) {
    if (!problem.warning) return problem.key.empty() ? problem.message : problem.key + ": " + problem.message;
  }
  return std::string("its folder could not be read");
}

// Removes `name` of `parent` and everything below it. A link is removed, not followed.
int RemoveTree(const fs::Folder& parent, const std::string& name, int depth) {
  int error = 0;
  const fs::PathKind kind = parent.Kind(name, &error);
  if (kind == fs::PathKind::kAbsent) return 0;
  if (kind == fs::PathKind::kInaccessible) return error != 0 ? error : EIO;
  if (kind != fs::PathKind::kFolder) return parent.Unlink(name);
  if (depth >= kMaxTreeDepth) return ELOOP;
  fs::OpenResult opened = fs::OpenResult::kFailed;
  const fs::Folder child = parent.OpenChild(name, &opened, &error);
  if (!child.ok()) {
    if (opened == fs::OpenResult::kMissing) return 0;
    // Something else took the folder's place since it was looked at: remove that, which is a link or a file, and never what it leads to.
    if (opened == fs::OpenResult::kLink || opened == fs::OpenResult::kNotFolder) return parent.Unlink(name);
    return error != 0 ? error : EIO;
  }
  // A finished copy is read-only, and an entry cannot be removed from a folder that is: it is ours, so it is made writable (the folder that is open, not a path).
  if (const int moded = child.SetOwnMode(0700); moded != 0) return moded;
  int list_error = 0;
  const std::vector<std::string> names = child.Names(&list_error);
  if (list_error != 0) return list_error;
  int first = 0;
  for (const std::string& entry : names) {
    const int removed = RemoveTree(child, entry, depth + 1);
    if (removed != 0 && first == 0) first = removed;
  }
  if (first != 0) return first;
  return parent.RemoveFolder(name);
}

// Opens `name` of `parent` as a folder, made (mode 0700) when it is not there. Never a link.
fs::Folder OpenOrMake(const fs::Folder& parent, const std::string& name, std::string* error) {
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int open_error = 0;
  fs::Folder child = parent.OpenChild(name, &opened, &open_error);
  if (!child.ok() && opened == fs::OpenResult::kMissing) {
    const int made = parent.MakeFolder(name, 0700);
    if (made != 0 && made != EEXIST) {
      *error = name + " could not be made (" + fs::ErrnoText(made) + ")";
      return fs::Folder();
    }
    child = parent.OpenChild(name, &opened, &open_error);
  }
  if (!child.ok()) {
    *error = name + (opened == fs::OpenResult::kLink ? " is a link" : opened == fs::OpenResult::kNotFolder ? " is not a folder" : " could not be opened (" + fs::ErrnoText(open_error) + ")");
  }
  return child;
}

// Writes one file of a staged copy at `relative` below `root`, making the folders on the way (0700) and the file with exclusive creation (0600).
std::string WriteStagedFile(const fs::Folder& root, const std::string& relative, const std::string& bytes) {
  std::vector<std::string> parts;
  size_t start = 0;
  while (true) {
    const size_t slash = relative.find('/', start);
    if (slash == std::string::npos) {
      parts.push_back(relative.substr(start));
      break;
    }
    parts.push_back(relative.substr(start, slash - start));
    start = slash + 1;
  }
  std::vector<fs::Folder> chain;  // each folder keeps the descriptor it was opened with; the last is the file's own
  const fs::Folder* current = &root;
  for (size_t i = 0; i + 1 < parts.size(); ++i) {
    std::string error;
    fs::Folder next = OpenOrMake(*current, parts[i], &error);
    if (!next.ok()) return relative + ": " + error;
    chain.push_back(std::move(next));
    current = &chain.back();
  }
  bool made = false;
  const int written = current->WriteNewFile(parts.back(), 0600, bytes, &made);
  if (written != 0) return relative + " could not be written (" + fs::ErrnoText(written) + ")";
  // Read-only from now on, whatever the umask said.
  if (const int moded = current->SetEntryMode(parts.back(), kStagedFileMode); moded != 0) return relative + " could not be made read-only (" + fs::ErrnoText(moded) + ")";
  return std::string();
}

// Makes every folder of a finished copy read-only, the deepest first and `folder` itself last. A link or anything that is not a folder is left (the verification refuses it).
std::string SealFolder(const fs::Folder& folder, int depth) {
  if (depth >= kMaxTreeDepth) return "the staged copy is deeper than a mod can be";
  int list_error = 0;
  const std::vector<std::string> names = folder.Names(&list_error);
  if (list_error != 0) return "the staged copy could not be listed (" + fs::ErrnoText(list_error) + ")";
  for (const std::string& name : names) {
    if (folder.Kind(name) != fs::PathKind::kFolder) continue;
    fs::OpenResult opened = fs::OpenResult::kFailed;
    int open_error = 0;
    const fs::Folder child = folder.OpenChild(name, &opened, &open_error);
    if (!child.ok()) return name + " could not be opened (" + fs::ErrnoText(open_error) + ")";
    if (const std::string why = SealFolder(child, depth + 1); !why.empty()) return why;
  }
  if (const int moded = folder.SetOwnMode(kStagedFolderMode); moded != 0) return "the staged copy could not be made read-only (" + fs::ErrnoText(moded) + ")";
  return std::string();
}

// Looks at the permission bits and the owner of everything below `dir`, which is `relative` (empty for the copy itself): the folders of the copy are read-only and ours, the
// files are read-only and ours, and nothing else is there.
std::string CheckModes(const fs::Folder& dir, const std::string& relative, const std::set<std::string>& files, const std::set<std::string>& folders, int depth) {
  const std::string shown = relative.empty() ? std::string("the staged copy") : PrintableCodeText(relative);
  fs::Ownership own;
  int error = 0;
  if (!dir.Own(&own, &error)) return shown + " could not be looked at (" + fs::ErrnoText(error) + ")";
  if (own.mode != kStagedFolderMode) return shown + " is not read-only";
  if (own.owner != static_cast<unsigned long>(geteuid())) return shown + " is not ours";
  if (depth >= kMaxTreeDepth) return shown + " is deeper than a mod can be";
  int list_error = 0;
  const std::vector<std::string> names = dir.Names(&list_error);
  if (list_error != 0) return shown + " could not be listed (" + fs::ErrnoText(list_error) + ")";
  for (const std::string& name : names) {
    const std::string path = relative.empty() ? name : relative + "/" + name;
    if (files.contains(path)) {
      fs::Ownership file_own;
      const fs::PathKind kind = dir.OwnershipOfEntry(name, &file_own, &error);
      if (kind != fs::PathKind::kFile) return PrintableCodeText(path) + " is not a file";
      if (file_own.mode != kStagedFileMode) return PrintableCodeText(path) + " is not read-only";
      if (file_own.owner != static_cast<unsigned long>(geteuid())) return PrintableCodeText(path) + " is not ours";
    } else if (folders.contains(path)) {
      fs::OpenResult opened = fs::OpenResult::kFailed;
      const fs::Folder child = dir.OpenChild(name, &opened, &error);
      if (!child.ok()) return PrintableCodeText(path) + " is a link or cannot be opened";
      if (const std::string why = CheckModes(child, path, files, folders, depth + 1); !why.empty()) return why;
    } else {
      return "the staged copy has an entry that is not part of it: " + PrintableCodeText(path);
    }
  }
  return std::string();
}

}  // namespace

StagedCopySpec MakeStagedCopySpec(const CodeItem& item, std::string_view staged_manifest) {
  StagedCopySpec spec;
  spec.files = item.files;
  for (CodeFile& file : spec.files) {
    file.exec = false;
    if (file.path == kModManifestFileName) {
      file.sha256 = Sha256Hex(staged_manifest);
      file.bytes = staged_manifest.size();
    }
  }
  return spec;
}

std::string VerifyStagedFolder(const fs::Folder& folder, const StagedCopySpec& spec) {
  // The copy is read back with the length that it is to have, not with the limits of a mod's source: its manifest is longer than the mod's, and a mod near its limit is
  // still read back whole.
  ModFolderFiles read;
  read.byte_limit = 0;
  for (const CodeFile& file : spec.files) {
    read.byte_limit += file.bytes;
    if (file.path == kModManifestFileName) read.manifest_limit = std::min<uint64_t>(file.bytes, kMaxModManifestBytes);
  }
  ReadFolderFiles(folder, &read);
  if (!read.fs_problems.empty()) return "the staged copy could not be read back: " + read.fs_problems.front();
  std::vector<std::string> seen;
  for (const CodeFileInput& input : read.files) {
    const auto wanted = std::find_if(spec.files.begin(), spec.files.end(), [&](const CodeFile& file) { return file.path == input.path; });
    if (wanted == spec.files.end()) return "the staged copy has a file that was not read: " + PrintableCodeText(input.path);
    if (input.type != CodeFileType::kRegular) return "the staged copy has a link or something that is not a file: " + PrintableCodeText(input.path);
    if (input.hard_linked) return "a file of the staged copy has another name: " + PrintableCodeText(input.path);
    if (!input.bytes.has_value()) return "a file of the staged copy was not read: " + PrintableCodeText(input.path);
    if (input.bytes->size() != wanted->bytes || Sha256Hex(*input.bytes) != wanted->sha256) return "a file of the staged copy differs from what was read: " + PrintableCodeText(input.path);
    seen.push_back(input.path);
  }
  for (const CodeFile& file : spec.files) {
    if (std::find(seen.begin(), seen.end(), file.path) == seen.end()) return "the staged copy has no " + PrintableCodeText(file.path);
  }
  std::set<std::string> files;
  std::set<std::string> folders;
  for (const CodeFile& file : spec.files) {
    files.insert(file.path);
    for (size_t slash = file.path.find('/'); slash != std::string::npos; slash = file.path.find('/', slash + 1)) folders.insert(file.path.substr(0, slash));
  }
  return CheckModes(folder, std::string(), files, folders, 0);
}

std::string VerifyStagedMod(const std::string& staging_root, const std::string& id, const std::string& hash, const StagedCopySpec& spec) {
  if (!IsModId(id) || !IsHash(hash)) return "that is not a staged copy's name";
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  std::string root_error;
  const fs::Folder root = OpenStagingRoot(staging_root, /*create=*/false, &root_error);
  if (!root.ok()) return "the staging folder could not be opened";
  const fs::Folder id_folder = root.OpenChild(id, &opened, &error);
  if (!id_folder.ok()) return "the staged copy is not there";
  const fs::Folder copy = id_folder.OpenChild(hash, &opened, &error);
  if (!copy.ok()) return opened == fs::OpenResult::kMissing ? "the staged copy is not there" : "the staged copy is a link or not a folder";
  return VerifyStagedFolder(copy, spec);
}

fs::Folder OpenStagingRoot(const std::string& path, bool create, std::string* error) {
  const size_t slash = path.find_last_of('/');
  if (slash == std::string::npos || slash == 0 || slash + 1 >= path.size()) {
    *error = path + " is not a folder inside a Profile's folder";
    return fs::Folder();
  }
  // The Profile's folder is opened once, as it is given (a link at its end is followed: it is the person's folder); the staging root below it is opened from that descriptor and
  // never through a link.
  fs::OpenResult result = fs::OpenResult::kFailed;
  size_t failed_at = 0;
  int open_error = 0;
  fs::Folder root = fs::Folder::OpenBelow(path.substr(0, slash), {path.substr(slash + 1)}, create, &result, &failed_at, 0700, &open_error);
  if (!root.ok()) {
    *error = path + (result == fs::OpenResult::kLink       ? " is a link"
                     : result == fs::OpenResult::kNotFolder ? " is not a folder"
                     : result == fs::OpenResult::kMissing   ? " is not there"
                                                            : " could not be opened (" + fs::ErrnoText(open_error) + ")");
  }
  return root;
}

int RemoveTreeOf(const fs::Folder& parent, const std::string& name) { return RemoveTree(parent, name, 0); }

StageResult StageMod(const fs::Folder& staging_root, const std::string& staging_root_path, const ModDiskRead& read) {
  StageResult result;
  if (!read.Ok() || !read.reading.manifest.has_value() || !read.reading.item.has_value() || !IsHash(read.reading.hash)) {
    result.error = "the mod is not valid, so it is not staged";
    return result;
  }
  const ModManifest& manifest = *read.reading.manifest;
  const CodeItem& item = *read.reading.item;
  const std::string& hash = read.reading.hash;
  if (manifest.id != read.folder || !IsModId(manifest.id)) {
    result.error = "the mod's id is not its folder's name";
    return result;
  }
  // The manifest the copy gets is made from the bytes that were read.
  const auto manifest_input = std::find_if(read.files.files.begin(), read.files.files.end(), [](const CodeFileInput& input) { return input.path == kModManifestFileName; });
  if (manifest_input == read.files.files.end() || !manifest_input->bytes.has_value()) {
    result.error = "the mod's manifest was not read";
    return result;
  }
  const std::optional<std::string> staged_manifest = StagedManifestText(*manifest_input->bytes, manifest);
  if (!staged_manifest.has_value()) {
    result.error = "the mod's manifest cannot be written for the copy";
    return result;
  }
  if (staged_manifest->size() > kMaxModManifestBytes) {
    result.error = "the mod's manifest, with what the copy adds to it, is larger than " + std::to_string(kMaxModManifestBytes / 1024) + " KiB";
    return result;
  }
  result.spec = MakeStagedCopySpec(item, *staged_manifest);

  std::string error;
  const fs::Folder id_folder = OpenOrMake(staging_root, manifest.id, &error);
  if (!id_folder.ok()) {
    result.error = "the staging folder of the mod: " + error;
    return result;
  }
  const std::string final_path = fs::Join(fs::Join(staging_root_path, manifest.id), hash);

  // A copy of this hash that is there is read back, and used when it is right. A copy that is not right is removed and made again from the bytes that were read.
  const fs::PathKind there = id_folder.Kind(hash);
  if (there != fs::PathKind::kAbsent) {
    if (there == fs::PathKind::kFolder) {
      fs::OpenResult opened = fs::OpenResult::kFailed;
      int open_error = 0;
      const fs::Folder existing = id_folder.OpenChild(hash, &opened, &open_error);
      if (existing.ok() && VerifyStagedFolder(existing, result.spec).empty()) {
        result.ok = true;
        result.already_there = true;
        result.path = final_path;
        return result;
      }
    }
    if (const int removed = RemoveTree(id_folder, hash, 0); removed != 0) {
      result.error = "a staged copy that is not right could not be removed (" + fs::ErrnoText(removed) + ")";
      return result;
    }
  }

  const std::string partial = hash + kStagedPartialSuffix;
  if (const int removed = RemoveTree(id_folder, partial, 0); removed != 0) {
    result.error = "an unfinished staged copy could not be removed (" + fs::ErrnoText(removed) + ")";
    return result;
  }
  if (const int made = id_folder.MakeFolder(partial, 0700); made != 0) {
    result.error = "the staged copy could not be made (" + fs::ErrnoText(made) + ")";
    return result;
  }
  const auto fail = [&](const std::string& why) {
    RemoveTree(id_folder, partial, 0);
    result.ok = false;
    result.error = why;
    return result;
  };
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int open_error = 0;
  const fs::Folder copy = id_folder.OpenChild(partial, &opened, &open_error);
  if (!copy.ok()) return fail("the staged copy could not be opened (" + fs::ErrnoText(open_error) + ")");
  for (const CodeFile& file : item.files) {
    std::string bytes;
    if (file.path == kModManifestFileName) {
      bytes = *staged_manifest;
    } else {
      const auto input = std::find_if(read.files.files.begin(), read.files.files.end(), [&](const CodeFileInput& candidate) { return candidate.path == file.path; });
      if (input == read.files.files.end() || !input->bytes.has_value()) return fail(PrintableCodeText(file.path) + " was not read, so it is not copied");
      bytes.assign(input->bytes->data(), input->bytes->size());
    }
    if (const std::string why = WriteStagedFile(copy, file.path, bytes); !why.empty()) return fail(why);
  }
  // Finished: every folder is made read-only, the copy is read back (bytes and bits), and it is put in place by a rename inside the folder of the id that is open.
  if (const std::string why = SealFolder(copy, 0); !why.empty()) return fail(why);
  if (const std::string why = VerifyStagedFolder(copy, result.spec); !why.empty()) return fail(why);
  if (const int renamed = id_folder.RenameEntry(partial, hash); renamed != 0) return fail("the staged copy could not be put in place (" + fs::ErrnoText(renamed) + ")");
  result.ok = true;
  result.path = final_path;
  return result;
}

namespace {

void NoteRemoval(const std::string& shown, int gone, size_t* removed, std::vector<std::string>* problems) {
  if (gone == 0) {
    ++*removed;
  } else if (problems != nullptr) {
    problems->push_back(shown + " could not be removed (" + fs::ErrnoText(gone) + ")");
  }
}

}  // namespace

size_t SweepStagedMods(const fs::Folder& root, const std::map<std::string, std::set<std::string>>& keep, std::vector<std::string>* problems) {
  size_t removed = 0;
  int error = 0;
  const std::vector<std::string> ids = root.Names(&error);
  if (error != 0) {
    if (problems != nullptr) problems->push_back("the staging folder could not be listed (" + fs::ErrnoText(error) + ")");
    return 0;
  }
  for (const std::string& id : ids) {
    // What is not named like something staged here is not ours, and is left where it is.
    if (!IsStagedIdName(id)) continue;
    const auto wanted = keep.find(id);
    // A link or a file that has an id's name goes (the link, never what it leads to).
    if (root.Kind(id) != fs::PathKind::kFolder) {
      NoteRemoval(id, RemoveTree(root, id, 0), &removed, problems);
      continue;
    }
    fs::OpenResult id_opened = fs::OpenResult::kFailed;
    int id_error = 0;
    const fs::Folder id_folder = root.OpenChild(id, &id_opened, &id_error);
    if (!id_folder.ok()) {
      if (problems != nullptr) problems->push_back(id + " could not be opened (" + fs::ErrnoText(id_error) + ")");
      continue;
    }
    int list_error = 0;
    const std::vector<std::string> names = id_folder.Names(&list_error);
    if (list_error != 0) {
      if (problems != nullptr) problems->push_back(id + " could not be listed (" + fs::ErrnoText(list_error) + ")");
      continue;
    }
    // In the folder of an id, kept or not, only what is named like a staged copy (a content hash, or one being written) is touched, and only when it is not wanted.
    for (const std::string& name : names) {
      if (!IsStagedCopyName(name)) continue;
      if (wanted != keep.end() && wanted->second.contains(name)) continue;
      NoteRemoval(fs::Join(id, name), RemoveTree(id_folder, name, 0), &removed, problems);
    }
    // The folder of an id that is not kept goes when nothing is left in it. Something that is not ours keeps it.
    if (wanted == keep.end()) {
      const int gone = root.RemoveFolder(id);
      if (gone != ENOTEMPTY && gone != EEXIST) NoteRemoval(id, gone, &removed, problems);
    }
  }
  return removed;
}

size_t SweepStagedMods(const std::string& staging_root_path, const std::map<std::string, std::set<std::string>>& keep, std::vector<std::string>* problems) {
  std::string error;
  const fs::Folder root = OpenStagingRoot(staging_root_path, /*create=*/false, &error);
  if (!root.ok()) {
    // A staging folder that is not there has nothing to sweep.
    if (problems != nullptr && error.find(" is not there") == std::string::npos) problems->push_back(error);
    return 0;
  }
  return SweepStagedMods(root, keep, problems);
}

ModsScan ScanMods(const std::string& config_folder, const std::string& staging_root_path, const std::vector<std::string>& also_read) {
  ModsScan scan;
  fs::OpenResult opened = fs::OpenResult::kFailed;
  int error = 0;
  // The config folder is opened once and a link at its end is followed (a dotfile manager's): it is the person's chosen folder. mods/ and everything below it are never
  // reached through a link.
  const fs::Folder config_root = fs::Folder::Open(config_folder, &opened, &error, /*follow_link=*/true);
  if (!config_root.ok()) {
    scan.mods_problem = "the config folder " + config_folder + (opened == fs::OpenResult::kMissing ? " is not there" : " could not be opened (" + fs::ErrnoText(error) + ")");
    return scan;
  }
  const std::string mods_path = fs::Join(config_folder, kModsFolderName);
  fs::OpenResult mods_opened = fs::OpenResult::kFailed;
  int mods_error = 0;
  const fs::Folder mods_folder = config_root.OpenChild(kModsFolderName, &mods_opened, &mods_error);
  if (!mods_folder.ok()) {
    if (mods_opened == fs::OpenResult::kMissing) {
      scan.mods_folder = ModsScan::Folder::kMissing;
    } else if (mods_opened == fs::OpenResult::kLink) {
      scan.mods_problem = mods_path + " is a link, and mods are only read from a real folder; nothing in it was looked at";
    } else if (mods_opened == fs::OpenResult::kNotFolder) {
      scan.mods_problem = mods_path + " is not a folder";
    } else {
      scan.mods_problem = mods_path + " cannot be opened (" + fs::ErrnoText(mods_error) + ")";
    }
    return scan;
  }
  bool cut_short = false;
  int list_error = 0;
  std::vector<std::string> names = mods_folder.NamesUpTo(kMaxModFolderEntries, &cut_short, &list_error);
  if (list_error != 0) {
    scan.mods_problem = mods_path + " could not be listed: " + fs::ErrnoText(list_error);
    return scan;
  }
  scan.mods_folder = ModsScan::Folder::kRead;
  ModFolders chosen = SelectModFolders(std::move(names), cut_short);
  scan.skipped = std::move(chosen.skipped);
  // A line about several folders (more were skipped than are named, or there are more mods than are read) has no name: some folders were not looked at.
  scan.incomplete = cut_short || std::any_of(scan.skipped.begin(), scan.skipped.end(), [](const ModFolderSkip& skip) { return skip.name.empty(); });

  std::string staging_error;
  const fs::Folder staging_root = OpenStagingRoot(staging_root_path, /*create=*/true, &staging_error);
  // The folders SelectModFolders chose, then the ones the caller asked for by name that it did not choose (a listing cut short may not have had them).
  std::vector<std::string> to_read = chosen.read;
  size_t by_name = 0;
  for (const std::string& id : also_read) {
    if (by_name >= kMaxModsReadByName) break;
    if (!IsModId(id) || IsReservedModId(id) || std::find(to_read.begin(), to_read.end(), id) != to_read.end()) continue;
    ++by_name;
    int kind_error = 0;
    if (mods_folder.Kind(id, &kind_error) == fs::PathKind::kAbsent) {
      scan.absent.insert(id);
    } else {
      to_read.push_back(id);
    }
  }
  for (const std::string& id : to_read) {
    const ModDiskRead read = ReadModFromDisk(mods_folder, id, mods_path);
    ScannedMod mod;
    mod.folder = id;
    if (read.reading.manifest.has_value()) {
      mod.name = read.reading.manifest->name;
      mod.version = read.reading.manifest->version;
      mod.kinds = read.reading.manifest->kinds;
    }
    mod.error_count = read.reading.error_count + read.fs_problems.size();
    mod.warning_count = read.reading.warning_count;
    for (const ModProblem& problem : read.reading.problems) {
      if (problem.warning && mod.warnings.size() < 5) mod.warnings.push_back(problem.key.empty() ? problem.message : problem.key + ": " + problem.message);
    }
    if (!read.fs_problems.empty()) {
      mod.kind = ScanKind::kUnreadable;
      mod.reason = FirstProblem(read);
    } else if (!read.not_read.empty()) {
      mod.kind = ScanKind::kInvalid;  // a link or a file in a mod's place: the folder is not a mod, and what was running is not what it was
      mod.reason = read.not_read;
    } else if (read.reading.needs_newer) {
      mod.kind = ScanKind::kNeedsNewer;
      mod.reason = "it needs a newer Crescent";
    } else if (!read.reading.ok) {
      mod.kind = ScanKind::kInvalid;
      mod.reason = FirstProblem(read);
    } else {
      mod.kind = ScanKind::kValid;
      mod.hash = read.reading.hash;
      mod.permissions_hash = CodePermissionsHash(*read.reading.item);
      mod.asks = ModAskKeys(*read.reading.item);
      mod.file_count = read.reading.item->files.size();
      if (!staging_root.ok()) {
        mod.stage_error = staging_error;
      } else {
        const StageResult staged = StageMod(staging_root, staging_root_path, read);
        mod.spec = staged.spec;
        if (staged.ok) {
          mod.staged_path = staged.path;
        } else {
          mod.stage_error = staged.error;
        }
      }
    }
    scan.mods.push_back(std::move(mod));
  }
  std::sort(scan.mods.begin(), scan.mods.end(), [](const ScannedMod& a, const ScannedMod& b) { return a.folder < b.folder; });
  return scan;
}

}  // namespace crescent::config
