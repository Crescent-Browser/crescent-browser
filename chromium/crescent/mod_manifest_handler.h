// Copyright 2026 Crescent Authors. MIT License.
// Chromium's reading of the `crescent` key of a manifest (v0.2 step 7, PR 15). Without a handler Chromium lists the key as unrecognized and the permission "crescent" as
// unknown in chrome://extensions. With one, a staged mod shows no warning, and the extension has what its manifest said, read by the same portable parser the tool and the
// engine use (ParseStagedModManifest, native/core/config/mod_manifest.h), so the browser's gate and the tool's `crescent mods validate` read a mod's permissions the same way.
//
// The handler never refuses an extension: one that is not a staged mod (loaded by hand, with or without a `crescent` key) loads as ever, and its info says `valid = false`.
// Whether it is a mod, and whether it is on, is the mods engine's to say (mod_api_caller.h); this only reads what the manifest holds.
#ifndef CRESCENT_MOD_MANIFEST_HANDLER_H_
#define CRESCENT_MOD_MANIFEST_HANDLER_H_

#include <string>
#include <vector>

#include "base/containers/span.h"
#include "extensions/common/extension.h"
#include "extensions/common/manifest_handler.h"
#include <native/core/config/mod_manifest.h>

namespace extensions {

// What the `crescent` key says, for one extension.
struct ModManifestInfo : public Extension::ManifestData {
  static constexpr char kManifestDataKey[] = "crescent";

  ModManifestInfo();
  ~ModManifestInfo() override;

  // The info of `extension`: null when its manifest has no `crescent` key.
  static const ModManifestInfo* Get(const Extension* extension);

  // The manifest reads as a staged mod's, in the folder it is in (the folder above the content hash is the mod's id).
  bool valid = false;
  // The mod's id (its folder's name); empty when not valid.
  std::string mod_id;
  // crescent.permissions, in the order written; empty when not valid.
  std::vector<std::string> permissions;
  // crescent.entries.sidebar_widget: the widgets the mod declares (and so may fill); empty when not valid.
  std::vector<crescent::config::ModWidgetEntry> widgets;
  // Widgets whose address Chromium cannot open: said as problems of the mod (mods_service.cc). The mod runs; a click gives a note.
  std::vector<std::string> address_problems;
  // crescent.optional_permissions and crescent.history_hosts, the same way. An optional permission is held only once the person allowed it (mods_engine.h).
  std::vector<std::string> optional_permissions;
  std::vector<std::string> history_hosts;
  // The first problem, when not valid.
  std::string problem;
};

// Parses the "crescent" manifest key. Registered in chrome/common/extensions/chrome_manifest_handlers.cc.
class ModManifestHandler : public ManifestHandler {
 public:
  ModManifestHandler();
  ModManifestHandler(const ModManifestHandler&) = delete;
  ModManifestHandler& operator=(const ModManifestHandler&) = delete;
  ~ModManifestHandler() override;

  bool Parse(Extension* extension, std::u16string* error) override;
  base::span<const char* const> Keys() const override;
};

}  // namespace extensions

#endif  // CRESCENT_MOD_MANIFEST_HANDLER_H_
