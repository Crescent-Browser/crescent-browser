// Copyright 2026 Crescent Authors. MIT License.
// Bridges Crescent's per-Profile theme to Chromium's colour pipeline.
//
// Each Profile gives ThemeService a seed colour (its user colour) that is
// unique to its Crescent theme settings. Chromium tints every stock surface
// (menus, bubbles, the New Tab page) from that seed, and AddCrescentColorMixer
// — registered last — looks the seed up and sets the exact theme colours for
// the frame, toolbar, omnibox and sidebar tabs. A seed that is not registered
// (for example a colour chosen in Chrome's own side panel) leaves Chromium's
// colours untouched.
#pragma once

#include <cstdint>
#include <optional>

#include "crescent/themes.h"

namespace ui {
class ColorProvider;
struct ColorProviderKey;
}  // namespace ui

namespace crescent {

// Returns the seed colour for these settings, registering them on first use.
// Settings that differ only in grain or glow share a seed (those are painted
// by the sidebar directly from prefs).
uint32_t RegisterThemeSeed(const ThemeSettings& settings);
// The registered settings for a seed colour, if any.
std::optional<ThemeSettings> ThemeSettingsForSeed(uint32_t seed);
// Appended after Chromium's mixers (chrome_color_mixers.cc).
void AddCrescentColorMixer(ui::ColorProvider* provider, const ui::ColorProviderKey& key);

}  // namespace crescent
