// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/extension_import_plan.h"

#include <algorithm>

namespace crescent {
namespace {
bool ValidIdentity(const std::string& id) {
  return !id.empty() && id.size() <= 128 &&
         std::ranges::all_of(id, [](unsigned char c) {
           return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-';
         });
}

bool ExtensionId(const std::string& id) {
  return id.size() == 32 &&
         std::ranges::all_of(id, [](char c) { return c >= 'a' && c <= 'p'; });
}

std::string Text(const base::DictValue& dict, const char* key) {
  const auto* value = dict.FindString(key);
  return value ? *value : "";
}
}  // namespace

ExtensionRestorePlan PlanArcExtensions(const std::string& profile_id,
                                       int source_chromium_major,
                                       const base::DictValue& preferences) {
  ExtensionRestorePlan plan;
  if (!ValidIdentity(profile_id) || source_chromium_major != 156) {
    plan.error = "Unsupported source Profile identity or Chromium version";
    return plan;
  }
  const auto* extensions = preferences.FindDict("extensions");
  const auto* settings =
      extensions ? extensions->FindDict("settings") : nullptr;
  if (!settings) {
    plan.error = "No extension settings in the selected snapshot";
    return plan;
  }
  if (settings->size() > 4096) {
    plan.error = "Too many extension records";
    return plan;
  }
  for (const auto [id, value] : *settings) {
    if (!ExtensionId(id) || !value.is_dict()) {
      plan.entries.clear();
      plan.error = "Invalid extension identity or record";
      return plan;
    }
    const auto& source = value.GetDict();
    const int location = source.FindInt("location").value_or(0);
    // Chromium 156 ManifestLocation: browser-internal components, not user
    // extensions. Do not copy another browser's PDF viewer or internal helpers.
    if (location == 5 || location == 10)
      continue;
    ExtensionRestoreEntry entry;
    entry.profile_id = profile_id;
    entry.extension_id = id;
    entry.name = id;
    const auto* manifest = source.FindDict("manifest");
    if (!manifest) {
      entry.reason =
          "Source manifest needs to be read from a selected extension "
          "directory";
      plan.entries.push_back(std::move(entry));
      continue;
    }
    const auto name = Text(*manifest, "name");
    if (!name.empty() && !name.starts_with("__MSG_"))
      entry.name = name;
    entry.version = Text(*manifest, "version");
    const int manifest_version = manifest->FindInt("manifest_version").value_or(0);
    entry.manifest_v2 = manifest_version == 2;
    if ((manifest_version != 2 && manifest_version != 3) ||
        entry.version.empty()) {
      entry.action = ExtensionRestoreAction::kUnavailable;
      entry.reason = "Unsupported or incomplete extension manifest";
    } else if (location != 1 ||
               !source.FindBool("from_webstore").value_or(false)) {
      entry.reason =
          "External, managed or unpacked installation requires review";
    } else {
      // from_webstore is source metadata, not a signature or trust proof. The
      // eventual installer must fetch and verify the current Store package,
      // apply current policy/permission checks and only then restore state.
      entry.action = ExtensionRestoreAction::kStoreReinstall;
      entry.enable_after_install = true;
      if (entry.manifest_v2) {
        entry.reason =
            "Manifest V2: Crescent keeps it running, but the Chrome Web Store "
            "may no longer offer it; if not, it is reported as unavailable";
      }
      if (const auto* reasons_value = source.Find("disable_reasons")) {
        const auto* reasons = reasons_value->GetIfList();
        if (!reasons ||
            std::ranges::any_of(*reasons, [](const base::Value& reason) {
              return !reason.is_int() || reason.GetInt() <= 0;
            })) {
          entry.action = ExtensionRestoreAction::kReview;
          entry.reason = "Unrecognized disable-reason encoding";
          entry.enable_after_install = false;
        } else if (!reasons->empty()) {
          entry.enable_after_install = false;
          entry.reason = "Keep disabled after verified installation";
        }
      }
      for (const char* field :
           {"blacklist_state", "omaha_blocklist_state",
            "extension_telemetry_service_blocklist_state"}) {
        if (const auto* state = source.Find(field)) {
          if (!state->is_int() || state->GetInt() != 0) {
            entry.action = ExtensionRestoreAction::kReview;
            entry.enable_after_install = false;
            entry.reason =
                "Source blocklist state requires current safety checks";
          }
        }
      }
    }
    plan.entries.push_back(std::move(entry));
  }
  return plan;
}

}  // namespace crescent
