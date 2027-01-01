// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/blocking_pack.h"

#include <set>
#include <utility>

#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/no_destructor.h"
#include "base/numerics/byte_conversions.h"
#include "base/path_service.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/common/chrome_paths.h"
#include "components/crx_file/crx_verifier.h"
#include "components/crx_file/id_util.h"
#include "extensions/common/extension.h"
#include "native/core/update/updater.h"
#include "third_party/zlib/google/zip_reader.h"

#if BUILDFLAG(IS_MAC)
#include "base/apple/foundation_util.h"
#endif

namespace crescent {
namespace {

constexpr size_t kMaxStateSize = 4096;
constexpr size_t kMaxExtensionManifestSize = 1024 * 1024;

// A development or QA build (com.crescentbrowser.macos.dev, .qa, .qa.<run>). An identity that is not known is not one. On Windows, where a program has no such identity, a build that is not an official
// one; a release always is.
bool IsTestCopy() {
#if BUILDFLAG(IS_MAC)
  return base::StartsWith(base::apple::BaseBundleID(), base::StrCat({update::kReleaseBundleId, "."}));
#elif BUILDFLAG(IS_WIN) && !defined(OFFICIAL_BUILD)
  return true;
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

std::set<base::FilePath>& Held() {
  static base::NoDestructor<std::set<base::FilePath>> held;
  return *held;
}

}  // namespace

void HoldBlockingPackFor(const base::FilePath& profile) { Held().insert(profile); }
void ReleaseBlockingPackFor(const base::FilePath& profile) {
  if (Held().erase(profile)) NotifyBlockingPackChanged();
}
bool BlockingPackHeldFor(const base::FilePath& profile) { return Held().contains(profile); }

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

bool IsManagedBlockingPack(const extensions::Extension* extension) {
  return extension && IsBlockingPack(extension->id()) && extension->location() == extensions::mojom::ManifestLocation::kExternalComponent;
}

base::FilePath BlockingPackDirectory() {
  base::FilePath user_data;
  if (!base::PathService::Get(chrome::DIR_USER_DATA, &user_data)) return base::FilePath();
  return user_data.AppendASCII("Crescent Blocking Pack");
}

BlockingPackState ReadBlockingPackState(const base::FilePath& directory) {
  using Read = BlockingPackState::Read;
  if (directory.empty()) return {};
  base::File file(directory.AppendASCII(kBlockingPackStateFile), base::File::FLAG_OPEN | base::File::FLAG_READ);
  if (!file.IsValid()) return {.read = file.error_details() == base::File::FILE_ERROR_NOT_FOUND ? Read::kGood : Read::kNotNow};
  std::string json(kMaxStateSize, '\0');
  const std::optional<size_t> size = file.ReadAtCurrentPos(base::as_writable_byte_span(json));
  if (!size) return {};
  json.resize(*size);
  const std::optional<blocking_pack::Record> record = blocking_pack::ReadRecord(json);
  return record ? BlockingPackState{Read::kGood, *record} : BlockingPackState{.read = Read::kDamaged};
}

bool IsUsableBlockingPack(const base::FilePath& crx, const std::string& version) {
  std::string id;
  if (crx_file::Verify(crx, crx_file::VerifierFormat::CRX3, {}, {}, nullptr, &id, nullptr) != crx_file::VerifierResult::OK_FULL || !IsBlockingPack(id)) return false;
  // "Cr24", the format's number and the header's length, the header, and then an ordinary ZIP file.
  std::string bytes;
  if (!base::ReadFileToStringWithMaxSize(crx, &bytes, blocking_pack::kMaxPackBytes)) return false;
  const auto data = base::as_byte_span(bytes);
  if (data.size() < 12) return false;
  const size_t header = base::U32FromLittleEndian(data.subspan<8, 4>());
  if (header > data.size() - 12) return false;
  bytes.erase(0, 12 + header);
  zip::ZipReader archive;
  if (!archive.OpenFromString(bytes)) return false;
  while (const zip::ZipReader::Entry* entry = archive.Next()) {
    if (entry->path != base::FilePath(FILE_PATH_LITERAL("manifest.json"))) continue;
    std::string text;
    if (!archive.ExtractCurrentEntryToString(kMaxExtensionManifestSize, &text)) return false;
    const std::optional<base::DictValue> manifest = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
    const std::string* found = manifest ? manifest->FindString("version") : nullptr;
    return found && *found == version && base::Version(version).IsValid();  // to the letter: the manifest's rules for a version are stricter than Chromium's
  }
  return false;
}

base::CallbackListSubscription SubscribeToBlockingPackChanges(base::RepeatingClosure on_change) { return Changes().Add(std::move(on_change)); }
void NotifyBlockingPackChanged() { Changes().Notify(); }

}  // namespace crescent
