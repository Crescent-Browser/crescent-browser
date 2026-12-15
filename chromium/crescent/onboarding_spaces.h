// Copyright 2026 Crescent Authors. MIT License.
// The onboarding Spaces step (port plan later backlog; the Crest study's
// onboarding row): the suggested Spaces, and adding the ones the person chose
// in one write to the Profile's workspace registry. Pure; tested in
// settings_actions_smoke (ONBOARDING_SPACES_PASS). The step is in
// onboarding/welcome.*, its handler in onboarding_ui.cc.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "crescent/space_icon_policy.h"
#include "crescent/space_operations.h"
#include "crescent/themes.h"
#include "crescent/workspace_registry.h"

namespace crescent {

struct SuggestedSpace {
  std::u16string_view name;
  std::u16string_view icon;
};
// Offered as one-click additions, minus any name the Profile already has.
inline constexpr SuggestedSpace kSuggestedSpaces[] = {
    {u"Personal", u"🏠"}, {u"Work", u"💼"},     {u"Projects", u"🧪"},
    {u"Learning", u"📚"}, {u"Travel", u"✈️"}, {u"Side project", u"🚀"},
};
// The icons the step offers for a Space the person names.
inline constexpr std::u16string_view kOnboardingSpaceIcons[] = {
    u"🏠", u"💼", u"🧪", u"📚", u"✈️", u"🚀", u"🎨", u"🎮", u"🌱", u"💰"};
// At most this many Spaces are added from the step at once.
inline constexpr size_t kMaxOnboardingSpaces = 8;

struct NewSpace {
  std::u16string name;
  std::u16string icon;  // empty: no icon
  std::string look;     // a colour of the Profile's theme (SpaceLookChoices); empty: the theme's own
};

// The colours the step offers for a Space's look: the presets of the Profile's
// theme (Afterglow's two-colour gradients, the accent of Lumen and Eclipse,
// Meridian's tints). Prism has none: its colour mode is the Profile's, so a
// Space keeps the theme's look.
struct SpaceLookChoice {
  std::string id;
  std::u16string name;
  PrismColor primary = 0;
  PrismColor secondary = 0;  // 0 when the theme has one colour
};
inline std::vector<SpaceLookChoice> SpaceLookChoices(const ThemeRef& theme) {
  std::vector<SpaceLookChoice> choices;
  if (ThemeMissing(theme)) return choices;  // its colours are not known here
  for (const ThemePreset& preset : ThemePresets(theme))
    choices.push_back({preset.id, preset.name, preset.primary, preset.secondary});
  return choices;
}
// The preset of `theme` that `record`'s own look names, or empty (no look of
// its own, another theme's, a custom colour).
inline std::string SpaceLookPreset(const base::DictValue& record, const ThemeRef& theme) {
  const auto* look = record.FindDict("look");
  const auto* id = look ? look->FindString("theme") : nullptr;
  const auto* preset = look ? look->FindString("preset") : nullptr;
  if (!id || !preset || *id != theme.id || !FindPreset(theme, *preset)) return std::string();
  if (look->FindString("custom1") || look->FindString("custom2") || look->FindString("custom3")) return std::string();
  return *preset;
}

// A Space the sidebar's Create Space panel is still drafting ("draft": true)
// isn't one of the Profile's Spaces yet: Cancel removes it.
inline bool IsDraftSpace(const base::DictValue& record) {
  return record.FindBool("draft").value_or(false);
}

// Whether `name` (already normalized) matches a Space in `registry` (drafts
// aside), or one earlier in `added`, ignoring the case of ASCII letters.
inline bool OnboardingSpaceNameTaken(const base::DictValue& registry,
                                     const std::vector<std::u16string>& added,
                                     std::u16string_view name) {
  const std::u16string folded = base::ToLowerASCII(name);
  if (const auto* spaces = registry.FindList("spaces")) {
    for (const auto& value : *spaces) {
      const auto* record = value.GetIfDict();
      const auto* existing = record ? record->FindString("name") : nullptr;
      if (existing && !IsDraftSpace(*record) &&
          base::ToLowerASCII(base::UTF8ToUTF16(*existing)) == folded)
        return true;
    }
  }
  for (const auto& other : added)
    if (base::ToLowerASCII(other) == folded) return true;
  return false;
}

enum class AddSpacesError { kNone, kInvalid, kTooMany, kFull };
struct AddSpacesResult {
  std::vector<std::string> ids;         // the new Spaces, in order
  std::vector<std::u16string> skipped;  // names the Profile already had, or repeats
  AddSpacesError error = AddSpacesError::kNone;
};

// Adds `spaces` to `registry` (giving an empty registry its first Space
// first, as the sidebar does), in order, each with its icon. A name the
// Profile already has, or one given twice, is skipped and reported. All or
// nothing: on an error (a name or icon that isn't valid, more than
// kMaxOnboardingSpaces at once, or a registry that can't take them, kFull),
// `registry` is unchanged.
// `profile_look` is the Profile's own theme settings: a Space given a colour
// keeps everything else of them (light or dark, grain, glow, texture), only
// its colour changes, as in the Space's own editor.
inline AddSpacesResult AddOnboardingSpaces(base::DictValue& registry,
                                           const std::vector<NewSpace>& spaces,
                                           const ThemeSettings& profile_look = ThemeSettings()) {
  const ThemeRef theme = profile_look.theme;
  AddSpacesResult result;
  if (spaces.size() > kMaxOnboardingSpaces) return {.error = AddSpacesError::kTooMany};
  if (!IsValidWorkspaceRegistry(registry)) return {.error = AddSpacesError::kInvalid};
  auto draft = registry.Clone();
  if (!InitializeWorkspaceRegistry(draft)) return {.error = AddSpacesError::kInvalid};
  std::vector<std::u16string> added;
  for (const auto& space : spaces) {
    const auto name = NormalizeSpaceName(space.name);
    if (!name || (!space.icon.empty() && !IsSpaceIcon(space.icon))) return {.error = AddSpacesError::kInvalid};
    if (!space.look.empty() && !FindPreset(theme, space.look)) return {.error = AddSpacesError::kInvalid};
    if (OnboardingSpaceNameTaken(draft, added, *name)) {
      result.skipped.push_back(*name);
      continue;
    }
    if (draft.FindList("spaces")->size() >= kMaxSpaces) return {.error = AddSpacesError::kFull};
    const auto id = CreateSpace(draft, *name);
    if (!id) return {.error = AddSpacesError::kFull};
    if (!space.icon.empty() && !SetSpaceIcon(draft, *id, space.icon)) return {.error = AddSpacesError::kInvalid};
    if (!space.look.empty()) {
      ThemeSettings look = profile_look;
      look.preset = space.look;
      look.custom1.reset();
      look.custom2.reset();
      look.custom3.reset();
      look.space_look = true;
      // Only Afterglow and a palette show grain: a Space's look from another theme must not add it.
      if (theme.rules != Theme::kAfterglow && theme.rules != Theme::kPalette) look.SetGrain(0);
      if (!SetSpaceLook(draft, *id, SpaceLookDict(look))) return {.error = AddSpacesError::kInvalid};
    }
    result.ids.push_back(*id);
    added.push_back(*name);
  }
  if (!IsValidWorkspaceRegistry(draft)) return {.error = AddSpacesError::kInvalid};
  registry = std::move(draft);
  return result;
}

}  // namespace crescent
