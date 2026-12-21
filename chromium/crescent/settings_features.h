// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <algorithm>
#include <utility>
#include "crescent/appearance.h"
#include "crescent/command_bar_scope.h"
#include "crescent/settings_actions.h"
#include "crescent/folder_registry.h"
#include "crescent/page_frame.h"
#include "crescent/peek_policy.h"
#include "crescent/quick_window_policy.h"
#include "crescent/settings_policy.h"
#include "crescent/start_page.h"
#include "crescent/tab_appearance.h"
#include "url/gurl.h"
namespace crescent {
inline constexpr char kNewDocumentProvider[] = "crescent.new_document_provider";
inline constexpr char kConfluenceCreateURL[] = "crescent.confluence_create_url";
inline constexpr char kAutomaticPiP[] = "crescent.automatic_picture_in_picture";
inline constexpr char kFolderPreviews[] = "crescent.folder_previews";
// The "Drag to add Favorites" card was closed (per Profile).
inline constexpr char kFavoritesHintDismissedPref[] = "crescent.favorites_hint_dismissed";
inline constexpr char kSharedQuotes[] = "crescent.shared_quotes";
inline constexpr char kSoundEffects[] = "crescent.sound_effects";
inline constexpr char kReorderHaptics[] = "crescent.reorder_haptics";
// With the sidebar hidden, the page's leading edge shows it floating.
inline constexpr char kSidebarEdgeReveal[] = "crescent.sidebar_edge_reveal";
// Chromium's own "Include search engine suggestions" preference, per Profile (chrome/common/pref_names.h kSearchSuggestEnabled; settings_view.cc checks that the
// two are the same string). settings.toml covers it, so its name is here.
inline constexpr char kSearchSuggestPref[] = "search.suggest_enabled";
// Peek (crescent/peek.h): a Shift-clicked link, and a pin's link to another
// site, open in a card over the page. Both on by default, as in Arc.
inline constexpr char kPeekShiftClickPref[] = "crescent.peek.shift_click";
inline constexpr char kPeekSizePref[] = "crescent.peek.size";  // PeekSize (crescent/peek_policy.h)
inline constexpr char kPeekDimPref[] = "crescent.peek.dim";    // PeekDim
inline constexpr char kPeekLeavingPinsPref[] = "crescent.peek.leaving_pins";
// A link or button that opens a new tab (target=_blank, window.open from a click) opens in Peek, from any tab, as Arc does. On by default.
inline constexpr char kPeekNewTabsPref[] = "crescent.peek.new_tabs";
// ⌃Tab shows recent tabs while ⌃ is held (crescent/tab_switcher.h); off:
// Chromium's own ⌃Tab. On by default, as in Arc.
inline constexpr char kTabSwitcherPref[] = "crescent.tab_switcher";
// A web link from another app opens in a Quick Window (crescent/quick_window.h);
// off: as a tab. On by default, as Little Arc is.
inline constexpr char kQuickWindowPref[] = "crescent.quick_window";
// Link routing rules (crescent/link_routing.h): a list, empty by default.
inline constexpr char kLinkRoutesPref[] = "crescent.link_routes";
inline bool LocalFeatureEnabled(PrefService* prefs, const char* key) {
  const auto* pref = prefs ? prefs->FindPreference(key) : nullptr;
  if (!pref) return false;
  const auto* value = pref->GetValue();
  if (pref->HasUserSetting() && (value == prefs->GetDefaultPrefValue(key) ||
                               value == pref->GetRecommendedValue())) return false;
  return value->is_bool() && value->GetBool();
}
inline bool SharedQuotesEnabled(PrefService* prefs) { return LocalFeatureEnabled(prefs, kSharedQuotes); }
inline std::pair<bool, bool> InteractionFeedbackOptions(PrefService* prefs, bool reorder) {
  return {!reorder && LocalFeatureEnabled(prefs, kSoundEffects),
          reorder && LocalFeatureEnabled(prefs, kReorderHaptics)};
}
inline bool AutomaticPiPEnabled(PrefService* prefs) {
  const auto* pref = prefs ? prefs->FindPreference(kAutomaticPiP) : nullptr;
  if (!pref) return true;  // Upstream tests and platforms without Crescent prefs.
  const auto* value = pref->GetValue();
  if (pref->HasUserSetting() && (value == prefs->GetDefaultPrefValue(kAutomaticPiP) ||
                               value == pref->GetRecommendedValue())) return false;
  return value->is_bool() && value->GetBool();
}
inline bool IsDocumentProvider(int provider) { return provider >= 0 && provider <= 4; }
inline bool IsDocumentCreationURL(const GURL& url) {
  return url.is_valid() && url.SchemeIs("https") && !url.host().empty() && !url.has_username() && !url.has_password();
}
inline GURL DocumentCreationURL(PrefService* prefs) {
  if (!prefs) return GURL();
  switch (prefs->GetInteger(kNewDocumentProvider)) {
    case 1: {
      GURL url(prefs->GetString(kConfluenceCreateURL));
      return IsDocumentCreationURL(url) ? url : GURL();
    }
    case 2: return GURL("https://docs.google.com/create");
    case 3: return GURL("https://www.notion.so/new");
    case 4: return GURL("https://word.new/");
    default: return GURL();
  }
}
// Reset site suppression only; preserve language choices. Check policy first.
inline bool ResetTranslatedSitePrompts(PrefService* prefs, const char* timed_sites, const char* legacy_sites) {
  if (!WritableSetting(prefs, timed_sites, base::Value::Type::DICT) ||
      !WritableSetting(prefs, legacy_sites, base::Value::Type::LIST)) return false;
  prefs->ClearPref(timed_sites); prefs->ClearPref(legacy_sites); return true;
}
// The sidebar's metrics from a Profile's settings (the value in effect, so settings.toml's when it sets the key); the shared ones are not touched.
inline SidebarMetrics ReadSidebarMetrics(const PrefService* prefs) {
  const auto read = [prefs](const char* key, int fallback) {
    const auto* pref = prefs ? prefs->FindPreference(key) : nullptr;
    return pref && pref->GetValue()->is_int() ? pref->GetValue()->GetInt() : fallback;
  };
  return SidebarMetricsFor(read(kTabScalePref, kDefaultTabScale), read(kTabSpacingPref, kDefaultTabSpacing), read(kSidebarSidePref, kDefaultSidebarSide));
}
// The settings an export carries and an import of it restores (Settings ›
// Advanced). Explicit allowlist: PrefService also contains authentication and
// site data. Link routes name Space ids, which an import gives new ones, so
// they aren't restored.
inline constexpr const char* kPortableSettingKeys[] = {
    kAutoArchiveHours, kNewDocumentProvider, kAutomaticPiP, kSharedQuotes, kFolderPreviews,
    kSoundEffects, kReorderHaptics, kSidebarEdgeReveal, kPeekShiftClickPref,
    kPeekLeavingPinsPref, kPeekNewTabsPref, kTabSwitcherPref, kQuickWindowPref, kAppearanceModePref, kHideAiOverviewsPref, kHideAiOtherEnginesPref,
    kPeekSizePref, kPeekDimPref, kSafeSearchPref, kPrivateEnginePref, kQuickWindowIdlePref, kQuickWindowHotkeyPref, kQuickWindowRememberSitePref,
    kPageFramePref, kFavoriteColumnsPref, kDimUnloadedPref, kTabScalePref, kTabSpacingPref, kSidebarSidePref};
// The Profile settings settings.toml can set for every Profile (native/core/config/settings_map.h; the file_settings_smoke checks this list against the map; the
// browser-wide ones, in Local State, are not Profile settings and are in no export). While the
// file sets one, the value in effect is the file's, not the Profile's: an export carries the Profile's own stored value, and an import sets it, both
// through the user store (PrefService::Set* and GetUserPrefValue ignore a layer above it).
inline constexpr const char* kFileCoveredSettingKeys[] = {
    kAppearanceModePref, kPageFramePref, kFavoriteColumnsPref, kDimUnloadedPref,
    kTabScalePref, kTabSpacingPref, kSidebarSidePref, kSidebarEdgeReveal,
    kPeekShiftClickPref, kPeekLeavingPinsPref, kPeekNewTabsPref, kPeekSizePref, kPeekDimPref,
    kQuickWindowPref, kQuickWindowIdlePref, kQuickWindowHotkeyPref, kQuickWindowRememberSitePref,
    kSearchSuggestPref, kHideAiOverviewsPref, kHideAiOtherEnginesPref, kSafeSearchPref, kPrivateEnginePref};
inline bool IsFileCoveredSetting(std::string_view key) {
  return std::ranges::any_of(kFileCoveredSettingKeys, [key](const char* covered) { return key == covered; });
}
// Whether an import may set the Profile's own value of `key`. A covered setting that the file sets is not user-modifiable, but the Profile's own value is
// still the Profile's to set; a setting that policy, a custodian or an extension controls is not.
inline bool OwnValueImportable(const PrefService::Preference* pref, std::string_view key) {
  if (!pref) return false;
  if (!IsFileCoveredSetting(key)) return pref->IsUserModifiable();
  return !pref->IsManaged() && !pref->IsManagedByCustodian() && !pref->IsExtensionControlled();
}
inline base::DictValue ExportOrganizationSettings(PrefService* prefs) {
  base::DictValue result;
  for (const auto* key : {kWorkspaceRegistryPref, kSidebarFoldersPref, kLinkRoutesPref}) {
    if (const auto* pref = prefs->FindPreference(key)) result.Set(key, pref->GetValue()->Clone());
  }
  // Each folder's open or shut as this computer shows it, written out: a folder with no saved state shows shut here
  // (IsSidebarFolderCollapsed), and an import elsewhere would read the missing key as open.
  if (base::DictValue* folders = result.FindDict(kSidebarFoldersPref)) {
    if (base::ListValue* list = folders->FindList("folders")) {
      for (base::Value& value : *list)
        if (base::DictValue* folder = value.GetIfDict()) folder->Set("collapsed", IsSidebarFolderCollapsed(*folder));
    }
  }
  for (const auto* key : kPortableSettingKeys) {
    const auto* pref = prefs->FindPreference(key);
    if (!pref) continue;
    if (IsFileCoveredSetting(key)) {
      // The Profile's own value, or nothing when it has none: the file's value is not the Profile's to carry to another computer.
      if (const base::Value* own = prefs->GetUserPrefValue(key)) result.Set(key, own->Clone());
      continue;
    }
    result.Set(key, pref->GetValue()->Clone());
  }
  return result;
}
// Restores the settings an export carried: each known setting whose value has
// the setting's type and isn't managed. Returns how many were set.
inline size_t ImportOrganizationSettings(PrefService* prefs, const base::DictValue& settings) {
  size_t count = 0;
  for (const auto* key : kPortableSettingKeys) {
    const auto* value = settings.Find(key);
    const auto* pref = prefs ? prefs->FindPreference(key) : nullptr;
    if (!value || !OwnValueImportable(pref, key) || value->type() != pref->GetType()) continue;
    if (key == std::string_view(kAutoArchiveHours) && !IsAutoArchiveInterval(value->GetInt())) continue;
    if (key == std::string_view(kNewDocumentProvider) && (value->GetInt() < 0 || value->GetInt() > 4)) continue;
    if (key == std::string_view(kPeekSizePref) && (value->GetInt() < 0 || value->GetInt() > 2)) continue;
    if (key == std::string_view(kPeekDimPref) && (value->GetInt() < 0 || value->GetInt() > 3)) continue;
    // Settings › Appearance: each is one of its few choices.
    if ((key == std::string_view(kPageFramePref) || key == std::string_view(kTabScalePref) ||
         key == std::string_view(kTabSpacingPref)) &&
        (value->GetInt() < 0 || value->GetInt() > 2)) continue;
    if (key == std::string_view(kSidebarSidePref) && (value->GetInt() < 0 || value->GetInt() > 1)) continue;
    if (key == std::string_view(kFavoriteColumnsPref) &&
        std::ranges::find(kFavoriteColumnChoices, value->GetInt()) == kFavoriteColumnChoices.end()) continue;
    if (key == std::string_view(kQuickWindowIdlePref) && !IsQuickWindowIdleChoice(value->GetInt())) continue;
    if (key == std::string_view(kQuickWindowHotkeyPref) && (value->GetInt() < 0 || value->GetInt() > 2)) continue;
    // An engine's keyword: short and plain (it names an engine of the Profile it is applied to, or none).
    if (key == std::string_view(kPrivateEnginePref) &&
        (value->GetString().size() > 64 ||
         std::ranges::any_of(value->GetString(), [](char c) { return static_cast<unsigned char>(c) < 0x21 || c == 0x7f; })))
      continue;
    if (key == std::string_view(kAppearanceModePref) && value->GetString() != kAppearanceSpectrum &&
        value->GetString() != kAppearanceMono) continue;
    prefs->Set(key, value->Clone());  // the user store, also while settings.toml sets the key
    ++count;
  }
  return count;
}
}  // namespace crescent
