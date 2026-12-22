// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_caller.h"

#include "build/build_config.h"
#include "chrome/browser/profiles/profile.h"
#include "crescent/mod_api_permissions.h"
#include "crescent/mod_manifest_handler.h"
#if !BUILDFLAG(IS_WIN)
#include "crescent/mods_engine.h"
#include "crescent/staged_mod_policy.h"
#endif
#include "extensions/common/extension.h"
#include "extensions/common/mojom/manifest.mojom.h"

namespace crescent {

config::ModApiCaller ClassifyExtension(Profile* profile, const extensions::Extension* extension, [[maybe_unused]] const ModsEngine* engine) {
  ModCallerFacts facts;
  facts.regular_profile = profile != nullptr && profile->IsRegularProfile();
  if (extension) {
    facts.has_extension = true;
    facts.is_super_boost = extension->location() == extensions::mojom::ManifestLocation::kComponent && IsSuperBoostExtensionId(extension->id());
    const extensions::ModManifestInfo* info = extensions::ModManifestInfo::Get(extension);
    if (info && info->valid) {
      facts.manifest_valid = true;
      facts.permissions = info->permissions;
      facts.history_hosts = info->history_hosts;
    }
#if !BUILDFLAG(IS_WIN)
    facts.installed_by_engine = engine != nullptr && engine->IsInstalledByEngine(extension->id());
    facts.live_record = facts.installed_by_engine && profile != nullptr &&
                        JudgeStagedExtension(profile->GetOriginalProfile()->GetPath(), extension->path(), extension->id()) == StagedModVerdict::kAuthorized;
    // What the person allowed, for exactly the content that runs: a staged copy's folder is named by it.
    if (facts.live_record && info && info->valid) facts.granted = engine->GrantedHistoryOf(info->mod_id, extension->path().BaseName().AsUTF8Unsafe());
#endif
  }
  return ClassifyCaller(facts);
}

}  // namespace crescent
