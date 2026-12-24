// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/mods_stamp.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <vector>

#include "native/core/fs/fs.h"

namespace crescent::config {

namespace {

struct Walk {
  std::vector<std::string> lines;
  size_t visited = 0;
  bool more = false;
  ModsStampTrouble trouble;
  void Failed(int error, const std::string& path) {
    if (trouble.error == 0) trouble = {error, path};
  }
};

char KindLetter(fs::PathKind kind) {
  switch (kind) {
    case fs::PathKind::kFolder: return 'd';
    case fs::PathKind::kLink: return 'l';
    case fs::PathKind::kFile: return 'f';
    case fs::PathKind::kAbsent: return 'a';
    case fs::PathKind::kOther: return 'o';
    case fs::PathKind::kInaccessible: return 'x';
  }
  return 'x';
}

void WalkFolder(const fs::Folder& folder, const std::string& relative, int depth, Walk* walk) {
  const size_t room = walk->visited >= kModsStampMaxEntries ? 0 : kModsStampMaxEntries - walk->visited;
  bool cut_short = false;
  int error = 0;
  const std::vector<std::string> names = folder.NamesUpTo(room, &cut_short, &error);
  if (error != 0) {
    walk->lines.push_back(relative + "|error|" + std::to_string(error));
    walk->Failed(error, relative);
  }
  walk->visited += names.size();
  if (cut_short) walk->more = true;
  for (const std::string& name : names) {
    const std::string path = relative.empty() ? name : relative + "/" + name;
    fs::EntryStat stat;
    int stat_error = 0;
    const fs::PathKind kind = folder.StatOfEntry(name, &stat, &stat_error);
    walk->lines.push_back(path + "|" + KindLetter(kind) + "|" + std::to_string(stat.size) + "|" + std::to_string(stat.inode) + "|" + std::to_string(stat.modified_ns) + "|" +
                          std::to_string(stat.changed_ns) + "|" + std::to_string(stat_error));
    if (kind == fs::PathKind::kInaccessible) walk->Failed(stat_error, path);
    if (kind != fs::PathKind::kFolder) continue;
    if (depth >= kModsStampMaxDepth) {
      walk->lines.push_back(path + "|deep");
      walk->more = true;
      continue;
    }
    fs::OpenResult opened = fs::OpenResult::kFailed;
    int open_error = 0;
    const fs::Folder child = folder.OpenChild(name, &opened, &open_error);
    if (child.ok()) {
      WalkFolder(child, path, depth + 1, walk);
    } else {
      walk->lines.push_back(path + "|open|" + std::to_string(open_error));
      walk->Failed(open_error != 0 ? open_error : EIO, path);
    }
  }
}

}  // namespace

std::string ModsStamp(const std::string& mods_path) {
  int error = 0;
  const fs::PathKind kind = fs::KindOf(mods_path, &error);
  if (kind == fs::PathKind::kAbsent) return std::string();
  if (kind == fs::PathKind::kLink) return "link";
  if (kind != fs::PathKind::kFolder) return kind == fs::PathKind::kInaccessible ? "error:" + std::to_string(error) : std::string("file");
  fs::OpenResult opened = fs::OpenResult::kFailed;
  const fs::Folder root = fs::Folder::Open(mods_path, &opened, &error);
  if (!root.ok()) return "error:" + std::to_string(error);
  return ModsStampOf(root);
}

std::string ModsStampOf(const fs::Folder& folder, ModsStampTrouble* trouble) {
  Walk walk;
  WalkFolder(folder, std::string(), 0, &walk);
  if (trouble != nullptr) *trouble = walk.trouble;
  const bool partial = walk.more;
  if (partial) walk.lines.push_back("more");
  std::sort(walk.lines.begin(), walk.lines.end());
  // A 64-bit FNV-1a over the lines: the stamp is compared, never read.
  uint64_t hash = 14695981039346656037ull;
  for (const std::string& line : walk.lines) {
    for (const char c : line) {
      hash ^= static_cast<uint8_t>(c);
      hash *= 1099511628211ull;
    }
    hash ^= 0x0a;
    hash *= 1099511628211ull;
  }
  return std::to_string(walk.lines.size()) + ":" + std::to_string(hash) + (partial ? std::string(1, kModsStampPartialMark) : std::string());
}

bool ModsStampIsPartial(const std::string& stamp) { return !stamp.empty() && stamp.back() == kModsStampPartialMark; }

}  // namespace crescent::config
