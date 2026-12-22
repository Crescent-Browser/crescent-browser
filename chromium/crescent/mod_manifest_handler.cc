// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_manifest_handler.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/files/file_path.h"
#include "base/json/json_writer.h"
#include "extensions/common/manifest.h"
#include "url/gurl.h"
#include <native/core/config/mod_manifest.h>

namespace extensions {

ModManifestInfo::ModManifestInfo() = default;
ModManifestInfo::~ModManifestInfo() = default;

// static
const ModManifestInfo* ModManifestInfo::Get(const Extension* extension) {
  return extension ? extension->GetManifestData<ModManifestInfo>() : nullptr;
}

ModManifestHandler::ModManifestHandler() = default;
ModManifestHandler::~ModManifestHandler() = default;

bool ModManifestHandler::Parse(Extension* extension, std::u16string*) {
  auto info = std::make_unique<ModManifestInfo>();
  // A staged copy is <staging folder>/<mod id>/<content hash>: the id is the folder above the content hash.
  const std::string folder = extension->path().DirName().BaseName().AsUTF8Unsafe();
  const std::optional<std::string> text = base::WriteJson(*extension->manifest()->value());
  if (!text) {
    info->problem = "the manifest could not be written out to be read";
  } else {
    const crescent::config::ModParse parsed = crescent::config::ParseStagedModManifest(*text, folder);
    if (parsed.ok && parsed.manifest) {
      info->valid = true;
      info->mod_id = parsed.manifest->id;
      info->permissions = parsed.manifest->crescent_permissions;
      info->widgets = parsed.manifest->widgets;
      for (const crescent::config::ModWidgetEntry& widget : info->widgets) {
        if (widget.click != crescent::config::ModWidgetClick::kOpen || GURL(widget.open).is_valid()) continue;
        info->address_problems.push_back("the widget \"" + widget.id + "\" opens an address that cannot be read");
      }
      info->optional_permissions = parsed.manifest->crescent_optional_permissions;
      info->history_hosts = parsed.manifest->history_hosts;
    } else {
      info->problem = "the manifest is not a mod's";
      for (const crescent::config::ModProblem& problem : parsed.problems) {
        if (problem.warning) continue;
        info->problem = problem.message;
        break;
      }
    }
  }
  // Never an error: an extension that has the key and is not a staged mod still loads (it is refused every call, mod_api_gate.h).
  extension->SetManifestData(std::move(info));
  return true;
}

base::span<const char* const> ModManifestHandler::Keys() const {
  static constexpr const char* kKeys[] = {ModManifestInfo::kManifestDataKey};
  return kKeys;
}

}  // namespace extensions
