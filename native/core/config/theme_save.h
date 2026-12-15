// Copyright 2026 Crescent Authors. MIT License.
// Save as theme (issue #281): the portable half. The folder name a theme's name gives, and the text of the files that are written; the browser decides what
// goes in them (chromium/crescent/theme_save.h) and writes them (chromium/crescent/config_service.h). See README.md ("Theme folders").
//
// C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/theme_files.h"

namespace crescent::config {

// A name as a folder and a shade id: lower case, a-z, 0-9 and "-" for every run of anything else, at most kMaxThemeIdBytes; "theme" when nothing is left.
std::string ThemeIdFromName(std::string_view name);
// The id to try the `n`th time: itself for 1, then "-2", "-3" and so on, still at most kMaxThemeIdBytes.
std::string NumberedThemeId(std::string_view id, int n);

// A name without the spaces around it.
std::string TrimThemeName(std::string_view name);
// A name cut to `bytes` at a whole character, without spaces around it.
std::string CutThemeName(std::string name, size_t bytes = kMaxThemeNameBytes);
// Why a theme file could not carry `name`, as a sentence for the person who typed it; empty when it can.
std::string ThemeNameProblem(std::string_view name);

struct SavedTheme {
  std::string name;
  std::string base;   // empty: none
  std::string rules;  // empty: the base's
  std::string shade_label;
  std::string scheme, texture;  // empty: not written
  std::optional<int> grain, glow;
  std::vector<ThemeShade> shades;
  std::string default_shade;
  std::vector<TokenValue> tokens, dark_tokens, light_tokens;
  std::optional<PaletteTheme> palette;  // written as a colors.toml beside the crescent.toml
  bool operator==(const SavedTheme&) const = default;
};

// The text of the crescent.toml, headed by the comment a theme of one's own starts with.
std::string BuildSavedThemeFile(const SavedTheme& theme);
// The text of the colors.toml that reads back as `palette`.
std::string BuildSavedPaletteFile(const PaletteTheme& palette);

}  // namespace crescent::config
