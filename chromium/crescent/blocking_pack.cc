// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/blocking_pack.h"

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

// A development or QA build (com.crescentbrowser.macos.dev, .qa, .qa.<run>). An identity that is not known is not one, and only the Mac app has them.
bool IsTestCopy() {
#if BUILDFLAG(IS_MAC)
  return base::StartsWith(base::apple::BaseBundleID(), base::StrCat({update::kReleaseBundleId, "."}));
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

bool IsManagedBlockingPack(const extensions::Extension* extension) {
  return extension && IsBlockingPack(extension->id()) && extension->location() == extensions::mojom::ManifestLocation::kExternalComponent;
}

base::FilePath BlockingPackDirectory() {
  base::FilePath user_data;
  if (!base::PathService::Get(chrome::DIR_USER_DATA, &user_data)) return base::FilePath();
  return user_data.AppendASCII("Crescent Blocking Pack");
}

std::optional<blocking_pack::Record> ReadBlockingPackRecord(const base::FilePath& directory) {
  if (directory.empty()) return std::nullopt;
  base::File file(directory.AppendASCII(kBlockingPackStateFile), base::File::FLAG_OPEN | base::File::FLAG_READ);
  if (!file.IsValid()) return file.error_details() == base::File::FILE_ERROR_NOT_FOUND ? std::make_optional<blocking_pack::Record>() : std::nullopt;
  std::string json(kMaxStateSize, '\0');
  const std::optional<size_t> size = file.ReadAtCurrentPos(base::as_writable_byte_span(json));
  if (!size) return std::nullopt;
  json.resize(*size);
  return blocking_pack::ReadRecord(json).value_or(blocking_pack::Record());
}

BlockingPackSelection ReadBlockingPackSelection(const base::FilePath& directory) {
  const std::optional<blocking_pack::Record> record = ReadBlockingPackRecord(directory);
  if (!record) return {};
  if (!record->has_pack()) return {.read = true};
  // The file may be gone (somebody cleaned up). A Profile that has the version needs no file, and one that has not waits for the next check, which fetches it again.
  BlockingPackFile file{directory.AppendASCII(record->file), base::Version(record->version)};
  if (!file.version.IsValid()) return {.read = true};
  return {.read = true, .file = std::move(file)};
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
    const base::Version inside(found ? *found : std::string()), said(version);
    return inside.IsValid() && said.IsValid() && inside == said;
  }
  return false;
}

base::CallbackListSubscription SubscribeToBlockingPackChanges(base::RepeatingClosure on_change) { return Changes().Add(std::move(on_change)); }
void NotifyBlockingPackChanged() { Changes().Notify(); }

}  // namespace crescent
