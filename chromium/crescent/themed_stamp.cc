// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/themed_stamp.h"

#include <algorithm>
#include <string_view>
#include <vector>

#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/hash/hash.h"
#include "base/strings/string_number_conversions.h"
#include <native/core/config/themed.h>
#include <native/core/config/theme_template.h>

namespace crescent {

namespace {

constexpr size_t kMaxEntries = 1024;

std::string Line(const std::string& name, const base::FilePath& path) {
  base::File::Info info;
  if (!base::GetFileInfo(path, &info)) return name + " none";
  return name + " " + base::NumberToString(info.size) + " " + base::NumberToString(info.last_modified.ToDeltaSinceWindowsEpoch().InMicroseconds()) + " " +
         base::NumberToString(info.creation_time.ToDeltaSinceWindowsEpoch().InMicroseconds());
}

}  // namespace

std::string ThemedStamp(const base::FilePath& config_folder) {
  if (config_folder.empty()) return std::string();
  std::vector<std::string> lines;
  const base::FilePath themed = config_folder.AppendASCII(config::kThemeTemplatesFolderName);
  bool cut_short = false;
  if (base::DirectoryExists(themed)) {
    base::FileEnumerator enumerator(themed, /*recursive=*/false, base::FileEnumerator::FILES);
    for (base::FilePath path = enumerator.Next(); !path.empty(); path = enumerator.Next()) {
      if (lines.size() >= kMaxEntries) {
        cut_short = true;
        break;
      }
      lines.push_back(Line(path.BaseName().AsUTF8Unsafe(), path));
    }
  }
  std::ranges::sort(lines);
  std::string stamp;
  for (const std::string& line : lines) stamp += line + "\n";
  if (cut_short) stamp += "more\n";
  stamp += Line(config::kThemedFileName, config_folder.AppendASCII("local").AppendASCII("themed.toml")) + "\n";
  // Short enough to compare and keep: the lines themselves are not kept.
  return base::NumberToString(lines.size()) + ":" + base::NumberToString(base::PersistentHash(std::string_view(stamp)));
}

}  // namespace crescent
