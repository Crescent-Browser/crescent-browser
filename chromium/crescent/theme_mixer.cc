// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/theme_mixer.h"

#include <utility>
#include <vector>

#include "base/no_destructor.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/color/color_id.h"
#include "ui/color/color_mixer.h"
#include "ui/color/color_provider.h"
#include "ui/color/color_provider_key.h"
#include "ui/color/color_recipe.h"

namespace crescent {
namespace {

// Settings that decide colours (grain and glow are painted from prefs).
ThemeSettings ColourIdentity(ThemeSettings settings) {
  settings.chosen_grain = 0;
  settings.chosen_glow = 0;
  // As they are now, set or the theme's own: a theme file that changes one makes other settings.
  settings.chosen_scheme = settings.scheme();
  settings.chosen_texture = settings.texture();
  // The command bar's edge is painted from the tokens too (crescent/command_bar_look.h).
  settings.bar_border.reset();
  settings.bar_line.reset();
  settings.bar_line_colors = BarLineColors();
  settings.bar_line_edge.reset();
  if (settings.theme.rules != Theme::kPrism) settings.prism_mode = AppearanceMode::kSpectrum;
  return settings;
}

// A seed given out: for which settings, and from which seed colour of theirs.
struct Registered {
  uint32_t seed;
  uint32_t base;
  ThemeSettings settings;
};
std::vector<Registered>& Registry() {
  static base::NoDestructor<std::vector<Registered>> registry;
  return *registry;
}

}  // namespace

uint32_t RegisterThemeSeed(const ThemeSettings& settings) {
  const ThemeSettings identity = ColourIdentity(settings);
  auto& registry = Registry();
  // A theme's file can change under the same settings; a new seed colour then needs a new seed, or ThemeService would keep the old tint.
  const uint32_t base = ResolveTheme(identity, /*system_dark=*/false).seed;
  for (const Registered& entry : registry)
    if (entry.base == base && entry.settings == identity) return entry.seed;
  // The seed is the theme's own seed colour with its rule set's index in the low
  // bits of blue; a collision with different settings nudges green. Both are
  // invisible after Chromium's tonal palette generation.
  uint32_t seed = (base & 0xFFFFFFF8u) | static_cast<uint32_t>(identity.theme.rules);
  auto taken = [&](uint32_t candidate) {
    for (const Registered& entry : registry)
      if (entry.seed == candidate) return true;
    return false;
  };
  for (uint32_t bump = 0; taken(seed) && bump < 256; ++bump)
    seed = (seed & 0xFFFF00FFu) | ((((seed >> 8) & 0xFF) ^ (bump + 1)) << 8);
  registry.push_back({seed, base, identity});
  return seed;
}

std::optional<ThemeSettings> ThemeSettingsForSeed(uint32_t seed) {
  for (const Registered& entry : Registry())
    if (entry.seed == seed) return entry.settings;
  return std::nullopt;
}

void AddCrescentColorMixer(ui::ColorProvider* provider, const ui::ColorProviderKey& key) {
  if (!key.user_color || key.custom_theme || key.app_controller) return;
  const auto settings = ThemeSettingsForSeed(*key.user_color);
  if (!settings) return;
  const bool dark = key.color_mode == ui::ColorProviderKey::ColorMode::kDark;
  // Resolve for the key's own mode. Windows already match the Profile's
  // scheme; a surface with a colour-mode override (Afterglow light's dark
  // command bar) gets that mode's tokens, so its text stays readable.
  ThemeSettings resolved = *settings;
  if (ThemeHasScheme(resolved.theme.rules))
    resolved.chosen_scheme = dark ? ThemeScheme::kDark : ThemeScheme::kLight;
  // Chromium's own surfaces follow Increase Contrast too.
  const ThemeTokens t = AdjustThemeForAccessibility(
      ResolveTheme(resolved, dark), /*reduce_transparency=*/false,
      key.contrast_mode == ui::ColorProviderKey::ContrastMode::kHigh);
  ui::ColorMixer& mixer = provider->AddMixer();
  auto set = [&mixer](ui::ColorId id, uint32_t color) { mixer[id] = {SkColor(color)}; };

  set(ui::kColorFrameActive, t.frame);
  set(ui::kColorFrameInactive, t.frame);
  set(kColorToolbar, t.toolbar);
  set(kColorToolbarText, t.text);
  set(kColorToolbarButtonIcon, t.icon);
  set(kColorToolbarButtonIconHovered, t.text);
  set(kColorToolbarContentAreaSeparator, t.content_inset ? t.frame : t.separator);
  set(kColorToolbarSeparator, t.separator);
  set(kColorToolbarSeparatorDefault, t.separator);
  set(kColorToolbarTopSeparatorFrameActive, t.toolbar);
  set(kColorToolbarTopSeparatorFrameInactive, t.toolbar);
  set(kColorLocationBarBackground, t.omnibox);
  set(kColorLocationBarBackgroundHovered, t.omnibox_hover);
  set(kColorOmniboxText, t.text);
  set(kColorOmniboxTextDimmed, t.text_dim);
  for (ui::ColorId id : {kColorTabBackgroundActiveFrameActive, kColorTabBackgroundActiveFrameInactive,
                         kColorTabBackgroundSelectedFrameActive, kColorTabBackgroundSelectedFrameInactive,
                         kColorTabBackgroundSelectedHoverFrameActive,
                         kColorTabBackgroundSelectedHoverFrameInactive})
    set(id, t.tab_selected);
  for (ui::ColorId id : {kColorTabBackgroundInactiveHoverFrameActive,
                         kColorTabBackgroundInactiveHoverFrameInactive})
    set(id, t.tab_hover);
  // Only Favorites tiles paint an inactive background (hover uses its own id).
  for (ui::ColorId id : {kColorTabBackgroundInactiveFrameActive, kColorTabBackgroundInactiveFrameInactive})
    set(id, t.tab_hover);
  set(kColorTabForegroundActiveFrameActive, t.tab_selected_text);
  set(kColorTabForegroundActiveFrameInactive, t.tab_selected_text);
  set(kColorTabForegroundInactiveFrameActive, t.tab_text);
  set(kColorTabForegroundInactiveFrameInactive, t.tab_text);
  set(kColorTabDividerFrameActive, t.separator);
  set(kColorTabDividerFrameInactive, t.separator);
  set(kColorNewTabButtonForegroundFrameActive, t.text_dim);
  set(kColorNewTabButtonForegroundFrameInactive, t.text_dim);
  // The sidebar's "+" (new tab) button.
  for (ui::ColorId id : {kColorNewTabButtonBackgroundFrameActive, kColorNewTabButtonBackgroundFrameInactive,
                         kColorNewTabButtonCRBackgroundFrameActive, kColorNewTabButtonCRBackgroundFrameInactive})
    set(id, t.tab_hover);
  set(kColorNewTabButtonCRForegroundFrameActive, t.text_dim);
  set(kColorNewTabButtonCRForegroundFrameInactive, t.text_dim);
  set(kColorSplitViewBackground, t.frame);
  // With content shown as an inset card, the sidebar's edge outline would
  // show as dark slivers in the margin above and below the card.
  if (t.content_inset) set(kColorVerticalTabStripShadow, 0x00000000u);
}

}  // namespace crescent
