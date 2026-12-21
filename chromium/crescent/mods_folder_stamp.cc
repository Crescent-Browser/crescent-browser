// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mods_folder_stamp.h"

#include <string>

#include "base/files/file_path.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_POSIX)
#include <native/core/config/mods_stamp.h>
#endif

namespace crescent {

#if BUILDFLAG(IS_POSIX)
std::string ModsFolderStamp(const base::FilePath& mods_folder) {
  if (mods_folder.empty()) return std::string();
  return config::ModsStamp(mods_folder.value());
}
bool ModsFolderStampIsPartial(const std::string& stamp) { return config::ModsStampIsPartial(stamp); }
#else
std::string ModsFolderStamp(const base::FilePath& mods_folder) {
  (void)mods_folder;
  return std::string();
}
bool ModsFolderStampIsPartial(const std::string& stamp) {
  (void)stamp;
  return false;
}
#endif

}  // namespace crescent
