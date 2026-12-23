// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/blocking_pack.h"

#include <utility>

#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/common/chrome_paths.h"
#include "components/crx_file/id_util.h"
#include "native/core/update/updater.h"

#if BUILDFLAG(IS_MAC)
#include "base/apple/foundation_util.h"
#endif

namespace crescent {
namespace {

constexpr size_t kMaxStateSize = 4096;

// Only the Mac app has a test identity; everywhere else the switch is not read.
bool IsTestCopy() {
#if BUILDFLAG(IS_MAC)
  return !update::IsReleaseBundleId(base::apple::BaseBundleID());
#else
  return false;
#endif
}

std::string ResolveId() {
  std::string id = BlockingPackTestValue(kBlockingPackTestIdSwitch);
  return crx_file::id_util::IdIsValid(id) ? id : std::string(kBlockingPackId);
}

base::RepeatingClosureList& Changes() {
  static base::NoDestructor<base::RepeatingClosureList> list;
  return *list;
}

}  // namespace

std::string BlockingPackTestValue(const char* name) {
  return IsTestCopy() ? base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(name) : std::string();
}

const std::string& BlockingPackId() {
  static const base::NoDestructor<std::string> id(ResolveId());
  return *id;
}

bool IsBlockingPack(std::string_view extension_id) {
  return !extension_id.empty() && extension_id == BlockingPackId();
}

base::FilePath BlockingPackDirectory() {
  base::FilePath user_data;
  if (!base::PathService::Get(chrome::DIR_USER_DATA, &user_data)) return base::FilePath();
  return user_data.AppendASCII("Crescent Blocking Pack");
}

std::optional<InstalledBlockingPack> ParseBlockingPackState(const base::FilePath& directory, std::string_view json) {
  std::optional<base::DictValue> state = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  if (!state) return std::nullopt;
  const std::string* version = state->FindString("version");
  const std::string* file = state->FindString("file");
  if (!version || !file || !base::EndsWith(*file, ".crx")) return std::nullopt;
  for (const char c : *file) {
    if (!base::IsAsciiAlphaNumeric(c) && c != '.' && c != '-' && c != '_') return std::nullopt;  // a name, never a path
  }
  InstalledBlockingPack pack{directory.AppendASCII(*file), base::Version(*version)};
  if (file->front() == '.' || !pack.version.IsValid()) return std::nullopt;
  return pack;
}

std::optional<InstalledBlockingPack> ReadBlockingPackState(const base::FilePath& directory) {
  std::string json;
  if (directory.empty() || !base::ReadFileToStringWithMaxSize(directory.AppendASCII(kBlockingPackStateFile), &json, kMaxStateSize)) return std::nullopt;
  std::optional<InstalledBlockingPack> pack = ParseBlockingPackState(directory, json);
  if (!pack || !base::PathExists(pack->crx)) return std::nullopt;
  return pack;
}

base::CallbackListSubscription SubscribeToBlockingPackChanges(base::RepeatingClosure on_change) { return Changes().Add(std::move(on_change)); }
void NotifyBlockingPackChanged() { Changes().Notify(); }

}  // namespace crescent
