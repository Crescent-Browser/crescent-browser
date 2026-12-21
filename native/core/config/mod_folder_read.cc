// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/mod_folder_read.h"

#include <cerrno>
#include <string_view>
#include <utility>

namespace crescent::config {

std::string SizeText(uint64_t bytes) {
  if (bytes < 1024) return std::to_string(bytes) + " bytes";
  if (bytes < 1024 * 1024) return std::to_string((bytes + 512) / 1024) + " KB";
  return std::to_string((bytes + 512 * 1024) / (1024 * 1024)) + " MB";
}

namespace {

constexpr int kMaxFolderDepth = 32;

CodeFileInput EmptyInput(const std::string& path, CodeFileType type) {
  CodeFileInput input;
  input.path = path;
  input.type = type;
  input.sha256 = std::string(64, '0');
  return input;
}

void OutOfEntries(ModFolderFiles* out) {
  if (!out->stopped) {
    out->fs_problems.push_back("the folder has more than " + std::to_string(kMaxModEntriesVisited) + " entries (files, folders and hidden ones count); looking stopped");
  }
  out->stopped = true;
}

void Walk(const fs::Folder& dir, const std::string& relative, int depth, ModFolderFiles* out);

// One entry of `dir`. Everything is asked of the open folder by the entry's name, never by a path, so what was looked at is what is opened.
void Visit(const fs::Folder& dir, const std::string& relative, const std::string& name, int depth, ModFolderFiles* out) {
  const std::string path = relative.empty() ? name : relative + "/" + name;
  // A hidden entry is added as it is, without being read, so ReadModFolder can count it.
  if (name.starts_with('.')) {
    out->files.push_back(EmptyInput(path, CodeFileType::kRegular));
    return;
  }
  int error = 0;
  const fs::PathKind kind = dir.Kind(name, &error);
  const std::string shown = relative.empty() ? name : path;
  // Listed, and then gone: the folder is not what was listed, so what was read of it is not the mod.
  if (kind == fs::PathKind::kAbsent) {
    out->fs_problems.push_back(shown + " was in the folder's list and is gone: the folder changed while it was read");
    return;
  }
  if (kind == fs::PathKind::kInaccessible) {
    out->fs_problems.push_back(shown + " could not be looked at: " + fs::ErrnoText(error));
    return;
  }
  if (kind == fs::PathKind::kFolder) {
    if (depth >= kMaxFolderDepth) {
      out->files.push_back(EmptyInput(path, CodeFileType::kOther));
      ++out->counted;
      return;
    }
    fs::OpenResult opened = fs::OpenResult::kFailed;
    fs::Folder child = dir.OpenChild(name, &opened, &error);
    if (child.ok()) {
      Walk(child, path, depth + 1, out);
    } else if (opened == fs::OpenResult::kLink || opened == fs::OpenResult::kNotFolder) {
      // Something else took the folder's place since it was looked at: it is no folder of the mod's.
      out->files.push_back(EmptyInput(path, opened == fs::OpenResult::kLink ? CodeFileType::kSymbolicLink : CodeFileType::kOther));
      ++out->counted;
    } else if (opened == fs::OpenResult::kMissing) {
      out->fs_problems.push_back(shown + " was in the folder's list and is gone: the folder changed while it was read");
    } else {
      out->fs_problems.push_back(shown + " could not be opened: " + fs::ErrnoText(error));
    }
    return;
  }
  if (++out->counted > kMaxModFiles) {
    out->stopped = true;
    out->files.push_back(EmptyInput(path, CodeFileType::kRegular));
    return;
  }
  if (kind == fs::PathKind::kLink || kind == fs::PathKind::kOther) {
    out->files.push_back(EmptyInput(path, kind == fs::PathKind::kLink ? CodeFileType::kSymbolicLink : CodeFileType::kOther));
    return;
  }
  // An ordinary file. The manifest is read up to a little past its limit, so that a file that is larger is told apart; the rest up to what is left of the mod's bytes.
  const bool is_manifest = path == kModManifestFileName;
  const uint64_t left = out->bytes >= out->byte_limit ? 0 : out->byte_limit - out->bytes;
  const size_t most = is_manifest ? static_cast<size_t>(out->manifest_limit) + 1 : static_cast<size_t>(left) + 1;
  std::string text;
  int read_error = 0;
  unsigned long links = 0;
  unsigned long long size = 0;
  const fs::ReadOutcome read = dir.ReadEntry(name, most, &text, &read_error, &links, &size);
  if (read == fs::ReadOutcome::kAbsent) {
    out->fs_problems.push_back(shown + " was in the folder's list and is gone: the folder changed while it was read");
    return;
  }
  // Whatever happens below, the file is in the list (with none of its bytes unless they were all read), so that nothing says it is missing; and whenever there is a
  // problem of the file system, the reading is incomplete and gives no hash.
  CodeFileInput input = EmptyInput(path, CodeFileType::kRegular);
  input.hard_linked = links > 1;
  if (read == fs::ReadOutcome::kOk) {
    out->bytes += text.size();
    if (!is_manifest && out->bytes > out->byte_limit) out->stopped = true;
    out->storage.push_back(std::move(text));
    input.bytes = std::string_view(out->storage.back());
  } else if (read == fs::ReadOutcome::kNotRegular && links > 1) {
    // A file with another name was refused before any of it was read: the item says it is a hard link.
  } else if (read == fs::ReadOutcome::kTooLarge) {
    // Too large by its size, or grown past the limit while it was read (its size is then what it was): either way it was not read whole, and nothing is made of it.
    if (size > most) {
      out->fs_problems.push_back(shown + (is_manifest ? " is larger than " + SizeText(out->manifest_limit) : " is too large: the files of a mod add up to at most " + SizeText(out->byte_limit)));
    } else {
      out->fs_problems.push_back(shown + " changed while it was read: it grew past the limit, so it was not read");
    }
    out->stopped = true;
  } else {
    out->fs_problems.push_back(shown + " could not be read" + (read_error != 0 ? ": " + fs::ErrnoText(read_error) : std::string(": it is not an ordinary file any more")));
  }
  out->files.push_back(std::move(input));
}

// Reads `dir` (and, below it, every folder that is not hidden) into `out`. The walk stops once there are more files than a mod may have, more bytes, or more entries
// of any kind than kMaxModEntriesVisited: the item or the problem says so, and nothing more is read, listed or kept.
void Walk(const fs::Folder& dir, const std::string& relative, int depth, ModFolderFiles* out) {
  // The manifest is looked at first, so that a folder with too many entries still says what its manifest says. It is charged to the budget by the listing below.
  const bool top = relative.empty();
  if (top && dir.Kind(kModManifestFileName) != fs::PathKind::kAbsent) Visit(dir, relative, kModManifestFileName, depth, out);
  if (out->stopped) return;
  // The names of every folder are charged to the one budget as they are listed, and no folder is asked for more than what is left of it (and one more, to learn that
  // there are more): the names held at any time stay near the limit however the folders nest, and a folder that is empty is no entry too many.
  const size_t room = out->visited >= kMaxModEntriesVisited ? 0 : kMaxModEntriesVisited - out->visited;
  bool cut_short = false;
  int error = 0;
  const std::vector<std::string> names = dir.NamesUpTo(room, &cut_short, &error);
  if (error != 0) {
    out->fs_problems.push_back((relative.empty() ? std::string("the folder") : relative) + " could not be listed: " + fs::ErrnoText(error));
    return;
  }
  out->visited += names.size();
  for (const std::string& name : names) {
    if (out->stopped) return;
    if (top && name == kModManifestFileName) continue;
    Visit(dir, relative, name, depth, out);
  }
  if (cut_short) OutOfEntries(out);
}

}  // namespace

void ReadFolderFiles(const fs::Folder& root, ModFolderFiles* out) { Walk(root, std::string(), 0, out); }

void DropIfIncomplete(const ModFolderFiles& read, ModReading* reading) {
  if (read.fs_problems.empty()) return;
  reading->ok = false;
  reading->hash.clear();
  reading->item.reset();
}

ModDiskRead ReadModFromDisk(const fs::Folder& mods_folder, const std::string& id, const std::string& mods_path) {
  ModDiskRead mod;
  mod.folder = id;
  const std::string shown_path = fs::Join(mods_path, id);
  int kind_error = 0;
  const fs::PathKind kind = mods_folder.Kind(id, &kind_error);
  if (kind == fs::PathKind::kInaccessible) {
    // The file system would not say what it is: an error of the listing, not a folder that is "not a mod".
    mod.fs_problems.push_back(shown_path + " could not be looked at: " + fs::ErrnoText(kind_error));
    return mod;
  }
  if (kind == fs::PathKind::kAbsent) {
    mod.fs_problems.push_back(shown_path + " was in the list of mods and is gone: the folder changed while it was read");
    return mod;
  }
  if (kind == fs::PathKind::kLink) {
    mod.not_read = "it is a link, which is not loaded";
    return mod;
  }
  if (kind != fs::PathKind::kFolder) {
    mod.not_read = "it is not a folder";
    return mod;
  }
  fs::OpenResult child_result = fs::OpenResult::kFailed;
  int child_error = 0;
  const fs::Folder child = mods_folder.OpenChild(id, &child_result, &child_error);
  if (!child.ok()) {
    if (child_result == fs::OpenResult::kLink) {
      mod.not_read = "it is a link, which is not loaded";
    } else if (child_result == fs::OpenResult::kNotFolder) {
      mod.not_read = "it is not a folder";
    } else if (child_result == fs::OpenResult::kMissing) {
      mod.fs_problems.push_back(shown_path + " was in the list of mods and is gone: the folder changed while it was read");
    } else {
      mod.fs_problems.push_back(shown_path + " could not be opened: " + fs::ErrnoText(child_error));
    }
    return mod;
  }
  ReadFolderFiles(child, &mod.files);
  ModFolderInput input;
  input.folder_name = id;
  input.files = mod.files.files;
  mod.reading = ReadModFolder(input);
  DropIfIncomplete(mod.files, &mod.reading);
  mod.fs_problems = mod.files.fs_problems;
  return mod;
}

}  // namespace crescent::config
