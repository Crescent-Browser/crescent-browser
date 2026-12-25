// Copyright 2026 Crescent Authors. MIT License.
// Whole-window themes (design/crescent-themes.html, v0.3): the per-Profile
// theme choice, its Arc-style customizations, and the resolved colour tokens
// every Crescent surface reads. Skia-free (colours are ARGB uint32 values
// compatible with SkColor) so pref registration, the colour mixer and pure
// smoke tests can all include it.
//
// What a theme says (its name, shades, defaults and token overrides) is data:
// the five themes Crescent ships (defaults/themes/<id>/crescent.toml) and the
// person's own (themes/<id>/ in the config folder), read at startup
// (crescent/theme_files.h) into the catalogs below, and the person's own again
// whenever their folder changes. What stays here is the rules that turn that
// data into tokens, one rule set per Theme (issue #281).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/containers/span.h"
#include "base/functional/callback_forward.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "components/prefs/pref_service.h"
#include "crescent/appearance.h"
#include <native/core/config/theme_files.h>
#include <native/core/config/theme_palette.h>

namespace crescent {

// Profile prefs. The theme id is a string (one of the five, or the folder name
// of a theme of the person's own); customizations live per theme in one
// dictionary so switching back to a theme restores how it was tuned.
inline constexpr char kThemePref[] = "crescent.theme.id";
inline constexpr char kThemeOptionsPref[] = "crescent.theme.options";

// A rule set. The first five also name the themes Crescent ships; kPalette draws a person's theme from its colors.toml alone and has no theme of its own.
enum class Theme { kPrism, kAfterglow, kLumen, kEclipse, kMeridian, kPalette };
inline constexpr std::array<Theme, 5> kAllThemes = {
    Theme::kPrism, Theme::kAfterglow, Theme::kLumen, Theme::kEclipse, Theme::kMeridian};

inline const char* ThemeId(Theme theme) {
  switch (theme) {
    case Theme::kAfterglow: return "afterglow";
    case Theme::kLumen: return "lumen";
    case Theme::kEclipse: return "eclipse";
    case Theme::kMeridian: return "meridian";
    case Theme::kPalette: return config::kPaletteRules;
    case Theme::kPrism: break;
  }
  return "prism";
}
inline std::optional<Theme> ParseTheme(std::string_view id) {
  for (Theme theme : kAllThemes)
    if (id == ThemeId(theme)) return theme;
  return std::nullopt;
}
// A rule set by name: one of the five, or "palette".
inline std::optional<Theme> ParseThemeRules(std::string_view id) {
  if (id == config::kPaletteRules) return Theme::kPalette;
  return ParseTheme(id);
}

// Which theme: one of the five Crescent ships, or one of the person's own by
// its folder name. `rules` is the built-in rule set that draws it (Theme is the
// id of a rule set). A theme of one's own may be named by a choice made on
// another computer, or before its folder was removed: then it is drawn as the
// built-in theme of `rules` (ThemeMissing), and the choice stays as it is.
struct ThemeRef {
  // Out of line (themes.cc), as Chromium's style asks of a class with this many strings.
  ThemeRef();
  ThemeRef(Theme built_in);  // NOLINT: a built-in theme is its rule set
  ThemeRef(std::string own_id, Theme own_rules, std::string own_name);
  ThemeRef(const ThemeRef&);
  ThemeRef(ThemeRef&&);
  ThemeRef& operator=(const ThemeRef&);
  ThemeRef& operator=(ThemeRef&&);
  ~ThemeRef();

  std::string id = "prism";
  Theme rules = Theme::kPrism;
  std::string name;  // the person's theme's name, as its file or the stored choice gives it; empty for a built-in
  // A theme that is not on this computer, whose stored choice names rules that draw nothing without it ("palette", or rules of a later version): it is drawn
  // as Prism and the name of its rules is kept.
  std::string foreign_rules = {};

  bool built_in() const { return rules != Theme::kPalette && id == ThemeId(rules); }
  bool operator==(const ThemeRef&) const = default;
  // Compare `.rules` (how it is drawn) or `.id` (which theme it is): never a theme with a rule set.
  bool operator==(Theme) const = delete;
};

// Light/dark choice for the themes that have both (Afterglow, Meridian, and a palette, whose "auto" is the mode it is written in).
enum class ThemeScheme { kAuto, kLight, kDark };
inline const char* ThemeSchemeId(ThemeScheme scheme) {
  return scheme == ThemeScheme::kLight ? "light" : scheme == ThemeScheme::kDark ? "dark" : "auto";
}
inline ThemeScheme ParseThemeScheme(std::string_view id) {
  return id == "light" ? ThemeScheme::kLight : id == "dark" ? ThemeScheme::kDark : ThemeScheme::kAuto;
}
// A Space's sidebar texture (Space theme editor). kTheme keeps the theme's
// own surface (Prism's colour wash, the others' gradient or plain fill).
enum class SidebarTexture { kTheme, kSmooth, kFacets, kDots, kRipples };
inline constexpr std::array<SidebarTexture, 5> kAllSidebarTextures = {
    SidebarTexture::kTheme, SidebarTexture::kSmooth, SidebarTexture::kFacets,
    SidebarTexture::kDots, SidebarTexture::kRipples};
inline const char* SidebarTextureId(SidebarTexture texture) {
  switch (texture) {
    case SidebarTexture::kSmooth: return "smooth";
    case SidebarTexture::kFacets: return "facets";
    case SidebarTexture::kDots: return "dots";
    case SidebarTexture::kRipples: return "ripples";
    case SidebarTexture::kTheme: break;
  }
  return "theme";
}
inline const char16_t* SidebarTextureName(SidebarTexture texture) {
  switch (texture) {
    case SidebarTexture::kSmooth: return u"Smooth";
    case SidebarTexture::kFacets: return u"Facets";
    case SidebarTexture::kDots: return u"Dots";
    case SidebarTexture::kRipples: return u"Ripples";
    case SidebarTexture::kTheme: break;
  }
  return u"Theme";
}
inline SidebarTexture ParseSidebarTexture(std::string_view id) {
  for (SidebarTexture texture : kAllSidebarTextures)
    if (id == SidebarTextureId(texture)) return texture;
  return SidebarTexture::kTheme;
}
// The command bar's edge (docs/manual/themes.md, "The command bar"): the words of the bar_line, bar_line_edge and bar_selection tokens. A Space's look stores the
// first two under the same names.
enum class BarLine { kNone, kSpectrum, kAccent, kColors };
inline const char* BarLineId(BarLine line) {
  switch (line) {
    case BarLine::kSpectrum: return "spectrum";
    case BarLine::kAccent: return "accent";
    case BarLine::kColors: return "colors";
    case BarLine::kNone: break;
  }
  return "none";
}
inline std::optional<BarLine> ParseBarLine(std::string_view id) {
  for (BarLine line : {BarLine::kNone, BarLine::kSpectrum, BarLine::kAccent, BarLine::kColors})
    if (id == BarLineId(line)) return line;
  return std::nullopt;
}
enum class BarLineEdge { kTop, kAll };  // kAll: all round, in place of the outline
inline const char* BarLineEdgeId(BarLineEdge edge) { return edge == BarLineEdge::kAll ? "all" : "top"; }
inline std::optional<BarLineEdge> ParseBarLineEdge(std::string_view id) {
  return id == "all" ? std::optional(BarLineEdge::kAll) : id == "top" ? std::optional(BarLineEdge::kTop) : std::nullopt;
}
enum class BarSelectionStyle { kFill, kEdge };  // kEdge: the selected row has an accent bar at its start as well
// The colours of the line, from left to right: `count` of them, the others 0.
struct BarLineColors {
  std::array<PrismColor, config::kMaxTokenColors> color = {};
  size_t count = 0;
  bool operator==(const BarLineColors&) const = default;
};
// A Space's border that is the look's accent, whatever that is (ThemeSettings::bar_border; a colour of its own is opaque, so it is never this).
inline constexpr PrismColor kBarBorderAccent = 0;

inline bool ThemeHasScheme(Theme theme) {
  return theme == Theme::kAfterglow || theme == Theme::kMeridian || theme == Theme::kPalette;
}

// --- colour helpers ---------------------------------------------------------
namespace themecolor {
constexpr uint32_t A(PrismColor c) { return c >> 24; }
constexpr uint32_t R(PrismColor c) { return (c >> 16) & 0xFF; }
constexpr uint32_t G(PrismColor c) { return (c >> 8) & 0xFF; }
constexpr uint32_t B(PrismColor c) { return c & 0xFF; }
// Linear mix: t = 0 gives a, t = 1 gives b (opaque result).
inline PrismColor Mix(PrismColor a, PrismColor b, double t) {
  t = std::clamp(t, 0.0, 1.0);
  auto ch = [t](uint32_t x, uint32_t y) {
    return static_cast<uint32_t>(x * (1 - t) + y * t + 0.5);
  };
  return PrismRGB(ch(R(a), R(b)), ch(G(a), G(b)), ch(B(a), B(b)));
}
inline PrismColor WithAlpha(PrismColor c, uint32_t alpha) {
  return (alpha << 24) | (c & 0x00FFFFFFu);
}
inline double Luminance(PrismColor c) {
  auto lin = [](uint32_t v) {
    const double s = v / 255.0;
    return s <= 0.03928 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * lin(R(c)) + 0.7152 * lin(G(c)) + 0.0722 * lin(B(c));
}
inline double Contrast(PrismColor a, PrismColor b) {
  const double la = Luminance(a), lb = Luminance(b);
  return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}
// White or near-black, whichever reads better on `background`.
inline PrismColor InkOn(PrismColor background) {
  constexpr PrismColor kInkLight = 0xFFFFFFFFu, kInkDark = 0xFF1D1D1Fu;
  return Contrast(kInkLight, background) >= Contrast(kInkDark, background) ? kInkLight : kInkDark;
}
// Moves `background` toward `toward` until `text` reaches `minimum` contrast
// (custom colours can be anything; text must stay readable).
inline PrismColor EnsureContrast(PrismColor background, PrismColor text, double minimum,
                                 PrismColor toward) {
  for (int step = 0; step <= 20 && Contrast(background, text) < minimum; ++step)
    background = Mix(background, toward, 0.05);
  return background;
}
// A contrast ratio for a sentence, rounded down to a tenth, so that one that falls short never reads as the one it needs: "2.9".
inline std::string RatioText(double ratio) { return config::DecimalTokenText(static_cast<int>(ratio * 10) * 10); }
inline std::string ToHex(PrismColor c) {
  constexpr std::string_view kDigits = "0123456789abcdef";
  std::string out = "#";
  for (uint32_t v : {R(c), G(c), B(c)}) {
    out += kDigits[v >> 4];
    out += kDigits[v & 0xF];
  }
  return out;
}
inline std::optional<PrismColor> FromHex(std::string_view hex) {
  if (hex.size() != 7 || hex[0] != '#') return std::nullopt;
  uint32_t value = 0;
  for (char c : hex.substr(1)) {
    value <<= 4;
    if (c >= '0' && c <= '9') value |= c - '0';
    else if (c >= 'a' && c <= 'f') value |= c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') value |= c - 'A' + 10;
    else return std::nullopt;
  }
  return 0xFF000000u | value;
}
}  // namespace themecolor

// --- the catalog ----------------------------------------------------------------
// One colour choice of a theme (a [shades.<id>] table; "preset" in the prefs). A colour the file leaves out is 0.
struct ThemePreset {
  std::string id;
  std::u16string name;
  PrismColor primary = 0;    // Afterglow colour 1, Lumen/Eclipse accent, Meridian tint
  PrismColor secondary = 0;  // Afterglow colour 2
  PrismColor accent = 0;     // Afterglow/Meridian accent
  // The shipped Eclipse file's Pixel shade, as it is written there (also where a theme of one's own inherits it): it paints surfaces of its own.
  bool pixel_surfaces = false;
  PrismColor tertiary = 0;  // Afterglow colour 3, the middle of the sidebar; 0: none
  bool operator==(const ThemePreset&) const = default;
};

// The film grain and horizon glow of a theme nobody has tuned, 0..100: what the five shipped files say, and what is used where there is none.
inline constexpr int kDefaultThemeGrain = 20;
inline constexpr int kDefaultThemeGlow = 35;
// The changes to how a stored look's numbers are meant, which a Profile's stored looks and an export are brought up to (MigrateStoredLook):
inline constexpr int kCalmerDefaultsVersion = 1;  // grain 55 to 20, glow 60 to 35
inline constexpr int kThemeDefaultsVersion = 2;   // grain, glow, scheme and texture are stored only where they differ from the theme's own
// In an export's "appearance": the version its stored numbers are at (crescent_export.h). None: older than them all.
inline constexpr char kExportDefaultsVersionKey[] = "defaults_version";

// What one theme's file says (for a theme of the person's own, with its base applied).
struct ThemeDefinition {
  std::u16string name;
  std::u16string summary;      // empty when the file could not be read
  std::u16string shade_label;  // what the preset picker is called
  ThemeScheme scheme = ThemeScheme::kAuto;
  SidebarTexture texture = SidebarTexture::kTheme;
  int grain = kDefaultThemeGrain;  // 0..100
  int glow = kDefaultThemeGlow;    // 0..100
  std::vector<ThemePreset> presets;  // in the file's order
  std::string default_preset;        // the default shade's id; empty: the first
  // [tokens], [tokens.dark] and [tokens.light], applied over what the rules work out (ApplyThemeTokens).
  std::vector<config::TokenValue> tokens, dark_tokens, light_tokens;
  std::optional<config::PaletteTheme> palette;  // Theme::kPalette: the colours it draws with
  bool loaded = false;               // false: the theme shows under its rules alone, with its own name, no shades and the rules' fallback colours
  bool operator==(const ThemeDefinition&) const = default;
};
// Indexed by Theme.
using ThemeCatalog = std::array<ThemeDefinition, kAllThemes.size()>;

// The catalog with nothing read: each theme's name and rules, no shades.
ThemeCatalog UnreadThemeCatalog();
// Replaces the process's catalog. The browser does this once at startup, on the UI thread, before any window or Profile. Everything handed out by the catalog
// before stays valid (no catalog is ever freed), so a view may keep a reference or a span.
void SetThemeCatalog(ThemeCatalog catalog);
// The theme's data: the catalog's, or the unread one before SetThemeCatalog.
const ThemeDefinition& ThemeData(Theme theme);
// The colours a rule set draws with when its theme has none to give (its file is missing or broken). Not a choice anyone is offered.
const ThemePreset& FallbackThemePreset(Theme theme);

// A theme of the person's own, or Follow Omarchy (config::kOmarchyThemeId), which Crescent makes from Omarchy's colours.
struct UserTheme {
  std::string id;
  Theme rules = Theme::kPrism;
  ThemeDefinition data;
  ThemeRef Ref() const { return ThemeRef(id, rules, base::UTF16ToUTF8(data.name)); }
  bool operator==(const UserTheme&) const = default;
};
// Replaces the person's themes: at startup in the browser, and again whenever they change on disk, on the UI thread. A list that says what the installed one
// says changes nothing and tells nobody.
//
// UserThemes() and everything it leads to (FindUserTheme, ThemeData, ThemePresets, FindPreset and the other references into a list) are for the UI thread and
// for the call at hand: copy what is to be kept. Only the installed list and the few before it (kKeptUserThemeLists) stay in memory; the earlier ones are a
// margin for a caller that installs a list while it still reads one. A list that comes back (Omarchy switched to a theme it had before, a folder removed and put
// back) is the one kept, where it still is.
inline constexpr size_t kKeptUserThemeLists = 4;
void SetUserThemes(std::vector<UserTheme> themes);
size_t KeptUserThemeListsForTesting();
// Runs `changed` after each SetUserThemes that changed something, for what has listed the themes.
base::CallbackListSubscription SubscribeUserThemes(base::RepeatingClosure changed);
// The ids that the last such change added, removed or altered.
base::span<const std::string> ChangedUserThemes();
base::span<const UserTheme> UserThemes();
const UserTheme* FindUserTheme(std::string_view id);
// True for a start that did not read the person's own themes on purpose (safe mode, crescent/safe_mode.h). A look stored for one of them then cannot be told from a
// look of a theme that is gone, so a migration that needs the theme's own file waits for a start that read it (MigrateThemeDefaults): nothing is recorded as done.
void SetUserThemesSkipped(bool skipped);
bool UserThemesSkipped();

// A theme of one's own that is not on this computer (or could not be loaded).
inline bool ThemeMissing(const ThemeRef& theme) {
  return !theme.built_in() && !FindUserTheme(theme.id);
}
// What draws a theme: its own data, or, for a missing one, the built-in theme of its rules.
inline const ThemeDefinition& ThemeData(const ThemeRef& theme) {
  if (!theme.built_in()) {
    if (const UserTheme* own = FindUserTheme(theme.id)) return own->data;
  }
  return ThemeData(theme.rules);
}

// Every theme, in the order the pickers list them: the five, Follow Omarchy where there is one, then the person's own by name (ignoring case), then id.
std::vector<ThemeRef> ThemesInPickerOrder();

inline const std::u16string& ThemeName(Theme theme) {
  return ThemeData(theme).name;
}
inline const std::u16string& ThemeSummary(Theme theme) {
  return ThemeData(theme).summary;
}
inline base::span<const ThemePreset> ThemePresets(Theme theme) {
  return ThemeData(theme).presets;
}
inline const std::u16string& ThemePresetLabel(Theme theme) {
  return ThemeData(theme).shade_label;
}
// A missing theme is called what the stored choice says, else by its id.
inline std::u16string ThemeName(const ThemeRef& theme) {
  if (!ThemeMissing(theme)) return ThemeData(theme).name;
  return base::UTF8ToUTF16(theme.name.empty() ? theme.id : theme.name);
}
inline std::u16string ThemeSummary(const ThemeRef& theme) {
  return ThemeMissing(theme) ? std::u16string() : ThemeData(theme).summary;
}
inline base::span<const ThemePreset> ThemePresets(const ThemeRef& theme) {
  return ThemeData(theme).presets;
}
// What the preset picker is called for each theme.
inline const std::u16string& ThemePresetLabel(const ThemeRef& theme) {
  return ThemeData(theme).shade_label;
}
// The theme's own shade `id`. None for a missing theme: its shades are not known here.
inline const ThemePreset* FindPreset(const ThemeRef& theme, std::string_view id) {
  if (ThemeMissing(theme)) return nullptr;
  for (const auto& preset : ThemePresets(theme))
    if (id == preset.id) return &preset;
  return nullptr;
}
// The shade a theme has chosen when nothing else is: its default, else its first, else the rules' fallback.
inline const ThemePreset& DefaultPresetOf(const ThemeDefinition& data, Theme rules) {
  for (const auto& preset : data.presets)
    if (preset.id == data.default_preset) return preset;
  return data.presets.empty() ? FallbackThemePreset(rules) : data.presets.front();
}
inline const ThemePreset& DefaultThemePreset(const ThemeRef& theme) { return DefaultPresetOf(ThemeData(theme), theme.rules); }
// The shade the theme draws with for `id`: that one, else its default.
inline const ThemePreset& ThemePresetInEffect(const ThemeRef& theme, std::string_view id) {
  if (const ThemePreset* preset = FindPreset(theme, id)) return *preset;
  return DefaultThemePreset(theme);
}

// The shade a choice of `id` stores. Following Omarchy, the dot of its accent means "Omarchy's accent", whatever hue that is today, so none is stored; another
// dot is that hue.
inline std::string StoredShade(const ThemeRef& theme, const std::string& id) {
  return theme.id == config::kOmarchyThemeId && !ThemeMissing(theme) && id == DefaultThemePreset(theme).id ? std::string() : id;
}

// --- settings -----------------------------------------------------------------
struct ThemeSettings {
  ThemeRef theme;
  AppearanceMode prism_mode = AppearanceMode::kSpectrum;
  std::string preset;                 // empty: the theme's default shade
  std::optional<PrismColor> custom1;  // custom colour (replaces the preset)
  std::optional<PrismColor> custom2;  // Afterglow's second colour
  std::optional<PrismColor> custom3;  // Afterglow's third colour, the middle of the sidebar
  // What the person set of the four that a theme's file also says: Afterglow's film grain and horizon glow (0..100), light or dark, and the sidebar's texture.
  // Unset, the look takes the theme's own, as its file says now (grain(), glow(), scheme(), texture()), so an edit of the file shows. A stored look holds only
  // what is set.
  std::optional<int> chosen_grain = std::nullopt;
  std::optional<int> chosen_glow = std::nullopt;
  std::optional<ThemeScheme> chosen_scheme = std::nullopt;
  std::optional<SidebarTexture> chosen_texture = std::nullopt;
  // The command bar's edge, where the look has its own (the Space theme editor's "Command bar"); unset, the theme's.
  std::optional<PrismColor> bar_border = std::nullopt;  // kBarBorderAccent: the accent
  std::optional<BarLine> bar_line = std::nullopt;
  BarLineColors bar_line_colors = {};  // with BarLine::kColors
  std::optional<BarLineEdge> bar_line_edge = std::nullopt;
  // A Space's own look: its grain applies in every theme, not only Afterglow.
  bool space_look = false;
  bool operator==(const ThemeSettings&) const = default;

  int grain() const { return chosen_grain.value_or(ThemeData(theme).grain); }
  int glow() const { return chosen_glow.value_or(ThemeData(theme).glow); }
  ThemeScheme scheme() const { return chosen_scheme.value_or(ThemeData(theme).scheme); }
  SidebarTexture texture() const { return chosen_texture.value_or(ThemeData(theme).texture); }

  // Whether the theme's own values are known here: not for one that is not on this computer, nor for one whose file was not read.
  bool KnowsThemeOwn() const { return !ThemeMissing(theme) && ThemeData(theme).loaded; }
  // The person sets one of the four. The theme's own value is not kept, so the look goes on following the file; where it is not known, what is set is kept.
  void SetGrain(int value) { Choose(chosen_grain, value, ThemeData(theme).grain); }
  void SetGlow(int value) { Choose(chosen_glow, value, ThemeData(theme).glow); }
  void SetScheme(ThemeScheme value) { Choose(chosen_scheme, value, ThemeData(theme).scheme); }
  void SetTexture(SidebarTexture value) { Choose(chosen_texture, value, ThemeData(theme).texture); }
  // After `theme` changed under what was set: lets go of what the theme says anyway.
  void DropThemeOwn() {
    if (chosen_grain) SetGrain(*chosen_grain);
    if (chosen_glow) SetGlow(*chosen_glow);
    if (chosen_scheme) SetScheme(*chosen_scheme);
    if (chosen_texture) SetTexture(*chosen_texture);
  }
  // Another theme under the look on screen (picked colours that move it to Afterglow): the four stay as shown, kept where the new theme says otherwise.
  void ChangeThemeKeepingLook(const ThemeRef& to) {
    const int shown_grain = grain();
    const int shown_glow = glow();
    const ThemeScheme shown_scheme = scheme();
    const SidebarTexture shown_texture = texture();
    theme = to;
    SetGrain(shown_grain);
    SetGlow(shown_glow);
    SetScheme(shown_scheme);
    SetTexture(shown_texture);
  }

 private:
  template <typename Value>
  void Choose(std::optional<Value>& chosen, Value value, Value own) const {
    if (value == own && KnowsThemeOwn()) {
      chosen.reset();
    } else {
      chosen = value;
    }
  }
};

// The theme as nobody has customized it: nothing set, so its file's own values show.
inline ThemeSettings DefaultThemeSettings(const ThemeRef& theme) {
  ThemeSettings s;
  s.theme = theme;
  return s;
}

// The keys of a stored look that a person changes in an editor, each on its own (ThemeSettingsToStore, ThemeSettingsMergedInto).
inline constexpr auto kLookBarColorKeys = std::to_array<const char*>({"bar_line_color1", "bar_line_color2", "bar_line_color3"});
inline constexpr auto kLookKeys = std::to_array<const char*>({"preset", "custom1", "custom2", "custom3", "grain", "glow", "scheme", "texture", "bar_border", "bar_line",
                                                              "bar_line_color1", "bar_line_color2", "bar_line_color3", "bar_line_edge"});

inline ThemeSettings ThemeSettingsFromDict(const ThemeRef& theme, const base::DictValue* dict) {
  ThemeSettings s = DefaultThemeSettings(theme);
  if (!dict) return s;
  // While a shipped theme's file cannot be read its shades are unknown, and a theme of the person's own may lose a shade for a while (a mistake in its file,
  // or it is not on this computer): the stored one is kept, so a change made meanwhile does not drop it.
  if (const auto* preset = dict->FindString("preset"); preset && (!theme.built_in() || FindPreset(theme, *preset) || !ThemeData(theme).loaded))
    s.preset = *preset;
  if (const auto* c1 = dict->FindString("custom1")) s.custom1 = themecolor::FromHex(*c1);
  if (const auto* c2 = dict->FindString("custom2")) s.custom2 = themecolor::FromHex(*c2);
  if (const auto* c3 = dict->FindString("custom3")) s.custom3 = themecolor::FromHex(*c3);
  if (auto grain = dict->FindInt("grain")) s.chosen_grain = std::clamp(*grain, 0, 100);
  if (auto glow = dict->FindInt("glow")) s.chosen_glow = std::clamp(*glow, 0, 100);
  // A word this version does not know draws as "auto" or "theme". It counts as set only where the theme says something else, so that a write leaves the word.
  if (const auto* word = dict->FindString("scheme")) {
    const ThemeScheme read = ParseThemeScheme(*word);
    if (*word == ThemeSchemeId(read) || read != ThemeData(theme).scheme) s.chosen_scheme = read;
  }
  if (const auto* word = dict->FindString("texture")) {
    const SidebarTexture read = ParseSidebarTexture(*word);
    if (*word == SidebarTextureId(read) || read != ThemeData(theme).texture) s.chosen_texture = read;
  }
  // The command bar's edge. A word or a colour this version does not know counts as not set.
  if (const auto* border = dict->FindString("bar_border")) s.bar_border = *border == "accent" ? std::optional(kBarBorderAccent) : themecolor::FromHex(*border);
  if (const auto* line = dict->FindString("bar_line")) s.bar_line = ParseBarLine(*line);
  if (s.bar_line == BarLine::kColors) {
    for (const char* key : kLookBarColorKeys) {
      const auto* hex = dict->FindString(key);
      const auto color = hex ? themecolor::FromHex(*hex) : std::nullopt;
      if (color) s.bar_line_colors.color[s.bar_line_colors.count++] = *color;
    }
  }
  if (const auto* edge = dict->FindString("bar_line_edge")) s.bar_line_edge = ParseBarLineEdge(*edge);
  return s;
}
// What is stored for `s`: its shade or colours, and of grain, glow, scheme and texture only what is set (a texture of "theme" included).
inline base::DictValue ThemeSettingsToDict(const ThemeSettings& s) {
  base::DictValue dict;
  if (!s.preset.empty()) dict.Set("preset", s.preset);
  if (s.custom1) dict.Set("custom1", themecolor::ToHex(*s.custom1));
  if (s.custom2) dict.Set("custom2", themecolor::ToHex(*s.custom2));
  if (s.custom3) dict.Set("custom3", themecolor::ToHex(*s.custom3));
  if (s.chosen_grain) dict.Set("grain", *s.chosen_grain);
  if (s.chosen_glow) dict.Set("glow", *s.chosen_glow);
  if (s.chosen_scheme) dict.Set("scheme", ThemeSchemeId(*s.chosen_scheme));
  if (s.chosen_texture) dict.Set("texture", SidebarTextureId(*s.chosen_texture));
  if (s.bar_border) dict.Set("bar_border", *s.bar_border == kBarBorderAccent ? std::string("accent") : themecolor::ToHex(*s.bar_border));
  if (s.bar_line) dict.Set("bar_line", BarLineId(*s.bar_line));
  if (s.bar_line == BarLine::kColors) {
    for (size_t i = 0; i < s.bar_line_colors.count; ++i) dict.Set(kLookBarColorKeys[i], themecolor::ToHex(s.bar_line_colors.color[i]));
  }
  if (s.bar_line_edge) dict.Set("bar_line_edge", BarLineEdgeId(*s.bar_line_edge));
  // A theme of one's own: what a computer, or a Profile, that does not have it is told.
  if (!s.theme.built_in()) {
    dict.Set("rules", s.theme.foreign_rules.empty() ? std::string(ThemeId(s.theme.rules)) : s.theme.foreign_rules);
    if (!s.theme.name.empty()) dict.Set("name", s.theme.name);
  }
  return dict;
}

// Which theme a stored choice of `id` means, `stored` being the options or look stored with it. A name that is no theme's and cannot be a folder's is Prism.
inline ThemeRef ThemeRefFromStored(std::string_view id, const base::DictValue* stored) {
  if (const auto built_in = ParseTheme(id)) return *built_in;
  if (const UserTheme* own = FindUserTheme(id)) return own->Ref();
  if (!config::IsThemeId(id)) return Theme::kPrism;
  ThemeRef missing{std::string(id), Theme::kPrism, std::string()};
  if (stored) {
    if (const auto* rules = stored->FindString("rules")) {
      const auto known = ParseTheme(*rules);
      missing.rules = known.value_or(Theme::kPrism);
      if (!known && config::IsThemeId(*rules)) missing.foreign_rules = *rules;
    }
    if (const auto* name = stored->FindString("name"); name && name->size() <= config::kMaxThemeNameBytes) missing.name = *name;
  }
  return missing;
}

// The theme of `s` as the person's themes have it now, after they were read again: its own rules and name where it is listed, else what its stored choice
// would say (the rules and name it had).
inline ThemeRef ThemeRefNow(const ThemeSettings& s) {
  if (s.theme.built_in()) return s.theme;
  const base::DictValue stored = ThemeSettingsToDict(s);
  return ThemeRefFromStored(s.theme.id, &stored);
}

// Whether a stored choice of `id` names a theme: one of the five, one of the person's own, or one that is not on this computer and says what it was (`stored`
// holds its "rules" or "name"). A bare unknown name is no theme.
inline bool ThemeChoiceKnown(std::string_view id, const base::DictValue* stored) {
  return ParseTheme(id) || FindUserTheme(id) || (config::IsThemeId(id) && stored && (stored->FindString("rules") || stored->FindString("name")));
}

// The dict to store for `s` where `stored` was stored for the same theme before. For a theme that is not on this computer, what was stored stays exactly as it
// is, and only what the person changed is written over it.
inline base::DictValue ThemeSettingsToStore(const ThemeSettings& s, const base::DictValue* stored) {
  base::DictValue now = ThemeSettingsToDict(s);
  if (!stored || !ThemeMissing(s.theme)) return now;
  const base::DictValue before = ThemeSettingsToDict(ThemeSettingsFromDict(ThemeRefFromStored(s.theme.id, stored), stored));
  base::DictValue kept = stored->Clone();
  for (const char* key : kLookKeys) {
    const base::Value* was = before.Find(key);
    const base::Value* is = now.Find(key);
    if (was && is ? *was == *is : was == is) continue;
    if (is) kept.Set(key, is->Clone());
    else kept.Remove(key);
  }
  return kept;
}

// The dict a Profile stores for `s` where `stored` was stored for the same theme before: written into what is there, so that a key this version does not know, and a
// value it cannot read (a shade the theme no longer has, a texture of a later version), stay until the person changes that very thing.
inline base::DictValue ThemeSettingsMergedInto(const ThemeSettings& s, const base::DictValue* stored) {
  if (!stored || ThemeMissing(s.theme)) return ThemeSettingsToStore(s, stored);
  const base::DictValue now = ThemeSettingsToDict(s);
  const base::DictValue before = ThemeSettingsToDict(ThemeSettingsFromDict(s.theme, stored));
  base::DictValue kept = stored->Clone();
  for (const char* key : kLookKeys) {
    const base::Value* was = before.Find(key);
    const base::Value* is = now.Find(key);
    const bool same = was && is ? *was == *is : was == is;
    if (same && (kept.Find(key) || !is)) continue;
    if (is) kept.Set(key, is->Clone());
    else kept.Remove(key);
  }
  // What a theme of one's own was, for a computer or a Profile that does not have it: always as it is now.
  for (const char* key : {"rules", "name"}) {
    if (const base::Value* is = now.Find(key)) kept.Set(key, is->Clone());
  }
  return kept;
}

// A Space's own look, stored on its workspace registry record as "look":
// the theme settings dict plus "theme" (its id). A look naming a theme this
// computer does not have counts when it says what that theme was ("rules" or
// "name"); a bare unknown name is no look, and the Space follows the Profile.
inline std::optional<ThemeSettings> SpaceLookSettings(const base::DictValue& space, AppearanceMode prism_mode) {
  const auto* look = space.FindDict("look");
  const auto* id = look ? look->FindString("theme") : nullptr;
  if (!id || !ThemeChoiceKnown(*id, look)) return std::nullopt;
  ThemeSettings s = ThemeSettingsFromDict(ThemeRefFromStored(*id, look), look);
  s.prism_mode = prism_mode;
  s.space_look = true;
  return s;
}
// `stored` is the look the Space had, kept as it is where its theme is missing (ThemeSettingsToStore).
inline base::DictValue SpaceLookDict(const ThemeSettings& s, const base::DictValue* stored = nullptr) {
  const auto* stored_id = stored ? stored->FindString("theme") : nullptr;
  base::DictValue look = ThemeSettingsToStore(s, stored_id && *stored_id == s.theme.id ? stored : nullptr);
  look.Set("theme", s.theme.id);
  return look;
}
// Grain used to default to 55 and glow to 60, and every stored look had both written out, picked or not. A stored value equal to that old default becomes the new
// one, where the theme it is stored for now gives the new one: a theme of one's own that writes a number of its own keeps what is stored, and one that is not on
// this computer keeps its stored dict as it is. Nothing else in `stored`, the options or look of the theme `theme_id`, is touched. True where something changed.
inline bool MigrateStoredGrainAndGlow(std::string_view theme_id, base::DictValue& stored) {
  const ThemeRef theme = ThemeRefFromStored(theme_id, &stored);
  if (ThemeMissing(theme)) return false;
  const ThemeDefinition& data = ThemeData(theme);
  bool changed = false;
  auto move = [&](std::string_view key, int old_default, int new_default, int theme_default) {
    if (theme_default != new_default || stored.FindInt(key) != old_default) return;
    stored.Set(key, new_default);
    changed = true;
  };
  move("grain", 55, kDefaultThemeGrain, data.grain);
  move("glow", 60, kDefaultThemeGlow, data.glow);
  return changed;
}
// Every stored look used to hold grain, glow, scheme and texture, picked or not: each one equal to its theme's own goes, so that the look follows the theme's
// file. Nothing on screen changes. A theme that is not on this computer (or whose file was not read) keeps its stored dict as it is. True where something went.
inline bool DropStoredThemeOwn(std::string_view theme_id, base::DictValue& stored) {
  const ThemeRef theme = ThemeRefFromStored(theme_id, &stored);
  if (theme.id != theme_id || ThemeMissing(theme) || !ThemeData(theme).loaded) return false;
  const ThemeDefinition& data = ThemeData(theme);
  bool changed = false;
  if (stored.FindInt("grain") == data.grain) changed |= stored.Remove("grain");
  if (stored.FindInt("glow") == data.glow) changed |= stored.Remove("glow");
  if (const auto* word = stored.FindString("scheme"); word && *word == ThemeSchemeId(data.scheme)) changed |= stored.Remove("scheme");
  if (const auto* word = stored.FindString("texture"); word && *word == SidebarTextureId(data.texture)) changed |= stored.Remove("texture");
  return changed;
}
// Brings the options or look stored for the theme `theme_id` from `version` to kThemeDefaultsVersion, one step after another. True where something changed.
inline bool MigrateStoredLook(int version, std::string_view theme_id, base::DictValue& stored) {
  bool changed = false;
  if (version < kCalmerDefaultsVersion) changed |= MigrateStoredGrainAndGlow(theme_id, stored);
  if (version < kThemeDefaultsVersion) changed |= DropStoredThemeOwn(theme_id, stored);
  return changed;
}
// Whether a Space of `registry` (the workspace registry) has a look of its own that names one of `themes`.
inline bool SpaceLooksUse(const base::DictValue& registry, base::span<const std::string> themes) {
  const auto* spaces = registry.FindList("spaces");
  if (!spaces) return false;
  for (const auto& space : *spaces) {
    const auto* record = space.GetIfDict();
    const auto* look = record ? record->FindDict("look") : nullptr;
    const auto* id = look ? look->FindString("theme") : nullptr;
    if (id && std::ranges::find(themes, *id) != themes.end()) return true;
  }
  return false;
}

inline bool ThemePrefsRegistered(const PrefService* prefs) {
  return prefs && prefs->FindPreference(kThemePref) && prefs->FindPreference(kThemeOptionsPref);
}
// What the Profile has stored for the theme `id`; null when nothing.
inline const base::DictValue* StoredThemeOptions(const PrefService* prefs, std::string_view id) {
  if (!ThemePrefsRegistered(prefs)) return nullptr;
  const auto* options = prefs->FindPreference(kThemeOptionsPref)->GetValue();
  return options->is_dict() ? options->GetDict().FindDict(id) : nullptr;
}
inline ThemeRef ReadTheme(const PrefService* prefs) {
  if (!ThemePrefsRegistered(prefs)) return Theme::kPrism;
  const auto* value = prefs->FindPreference(kThemePref)->GetValue();
  if (!value->is_string()) return Theme::kPrism;
  return ThemeRefFromStored(value->GetString(), StoredThemeOptions(prefs, value->GetString()));
}
inline ThemeSettings ReadThemeSettings(const PrefService* prefs, std::optional<ThemeRef> which = std::nullopt) {
  const ThemeRef theme = which ? *which : ReadTheme(prefs);
  ThemeSettings s = ThemeSettingsFromDict(theme, StoredThemeOptions(prefs, theme.id));
  s.prism_mode = ReadAppearanceMode(prefs);
  return s;
}
inline bool ThemePrefsWritable(const PrefService* prefs) {
  return ThemePrefsRegistered(prefs) &&
         prefs->FindPreference(kThemePref)->IsUserModifiable() &&
         prefs->FindPreference(kThemeOptionsPref)->IsUserModifiable();
}
// Writes the theme choice and its customizations. Returns false without
// writing when either pref is managed or unregistered.
inline bool WriteThemeSettings(PrefService* prefs, const ThemeSettings& s) {
  if (!ThemePrefsWritable(prefs)) return false;
  base::DictValue options;
  if (const auto* current = prefs->FindPreference(kThemeOptionsPref)->GetValue(); current->is_dict())
    options = current->GetDict().Clone();
  options.Set(s.theme.id, ThemeSettingsMergedInto(s, options.FindDict(s.theme.id)));
  prefs->SetDict(kThemeOptionsPref, std::move(options));
  prefs->SetString(kThemePref, s.theme.id);
  if (s.theme.rules == Theme::kPrism) WriteAppearanceMode(prefs, s.prism_mode);
  return true;
}

// --- tokens ---------------------------------------------------------------------
enum class ToolbarStyle {
  kStandard,  // Chromium toolbar with the omnibox (Prism, Lumen, Eclipse)
  kTitle,     // slim, transparent bar whose omnibox reads as a page title (Meridian)
  kHidden,    // no toolbar: navigation and the URL live in the sidebar (Afterglow)
};
enum class SeedVariant { kTonalSpot, kNeutral };
enum class SidebarFill { kFacets, kGradient };
// Where the command bar's outline is from: the rules' own, a colour of the theme's file or the Space's, or the rules' own because that colour does not show
// (kBarOutlineContrast).
enum class BarOutlineFrom { kRules, kChosen, kRefused };
// The least contrast a chosen outline has with the sidebar behind the bar.
inline constexpr double kBarOutlineContrast = 3.0;

struct ThemeTokens {
  Theme theme = Theme::kPrism;
  bool dark = true;
  bool increase_contrast = false;
  // Sidebar (painted by the sidebar backdrop) and the window behind content.
  SidebarFill sidebar_fill = SidebarFill::kGradient;
  SidebarTexture texture = SidebarTexture::kTheme;  // Dots/Ripples overlay the fill
  PrismColor sidebar_top = 0, sidebar_bottom = 0;
  PrismColor sidebar_middle = 0;  // a third stop half way down (alpha 0 = none)
  PrismColor glow = 0;       // ARGB: the Afterglow horizon glow (alpha 0 = none)
  int grain_alpha = 0;       // 0..255 film grain over the sidebar
  PrismColor frame = 0;      // frame and the margin around inset content
  // Toolbar and omnibox.
  ToolbarStyle toolbar_style = ToolbarStyle::kStandard;
  PrismColor toolbar = 0, omnibox = 0, omnibox_hover = 0;
  PrismColor text = 0, text_dim = 0, icon = 0, separator = 0;
  // The bar above each page (crescent/page_bar_policy.h): its surface, its
  // address and icons, its quieter text, a hovered button, the "Dangerous"
  // warning and, with Increase Contrast, the line under it.
  PrismColor page_bar = 0, page_bar_text = 0, page_bar_dim = 0, page_bar_hover = 0;
  PrismColor page_bar_danger = 0, page_bar_line = 0;
  // Sidebar tabs.
  PrismColor tab_selected = 0, tab_selected_text = 0, tab_hover = 0, tab_text = 0;
  PrismColor accent = 0, accent_ink = 0;
  // Floating panels: command bar and toasts.
  PrismColor panel = 0, panel_line = 0, panel_text = 0, panel_dim = 0;
  PrismColor panel_selected = 0, panel_selected_text = 0, panel_button = 0;
  bool panel_chamfer = false;  // cut corners instead of rounded ones (no theme uses them since Prism went rounded, 2026-11-25)
  int panel_radius = 12;
  bool panel_hairline = false;  // Prism spectral / Eclipse accent hairline
  // The command bar's edge and selected row (ResolveBarLook). Its colours besides are the panel's.
  PrismColor bar_outline = 0;
  int bar_outline_width = 100;  // hundredths of a point, as the file's decimal is read; 0: no outline
  BarLine bar_line = BarLine::kNone;
  BarLineColors bar_line_colors;  // from left to right; the accent for kAccent, the spectrum at its start, middle and end for kSpectrum
  int bar_line_width = 150;  // hundredths of a point
  BarLineEdge bar_line_edge = BarLineEdge::kTop;
  int bar_radius = 12;
  BarSelectionStyle bar_selection = BarSelectionStyle::kFill;
  BarOutlineFrom bar_outline_from = BarOutlineFrom::kRules;
  std::optional<PrismColor> bar_outline_chosen;  // the one the theme or the Space asks for, drawn or refused
  // Web contents framing: every theme shows the page as a rounded card so it
  // never sits as a square corner inside the rounded window, unless the
  // Profile's page frame says otherwise (crescent/page_frame.h).
  int content_inset = 6;
  int content_radius = 10;
  // ThemeService seed for Chromium's own surfaces (menus, bubbles, NTP).
  PrismColor seed = 0;
  SeedVariant seed_variant = SeedVariant::kTonalSpot;
  bool operator==(const ThemeTokens&) const = default;
};

// Lays the theme's [tokens], then [tokens.dark] or [tokens.light], over what the rules worked out. Where a token would break one of the contrast rules those
// rules keep, the rule wins. `colours_picked`: the look has colours the person chose, which win over the theme's colour tokens (its other tokens still apply).
void ApplyThemeTokens(const ThemeDefinition& data, bool colours_picked, ThemeTokens* tokens);
// Settles the command bar's edge, after ApplyThemeTokens: what the look chose, else what the theme wrote, else what the rules draw (Prism's faint white outline and
// spectrum, Eclipse's accent line and accent bar, the panel's own line and radius for the others). A look's own colours win over the theme's colour tokens here too.
void ResolveBarLook(const ThemeDefinition& data, const ThemeSettings& s, ThemeTokens* tokens);
// Draws the outline that was chosen where it shows on the sidebar, else the rules' own (`tokens` as they are painted: again after an accessibility setting).
void SettleBarOutline(ThemeTokens* tokens);
// The outline a theme writes for the mode, if any: [tokens.dark] or [tokens.light] over [tokens].
std::optional<PrismColor> WrittenBarOutline(const ThemeDefinition& data, bool dark);
// The contrast of `outline`, drawn on the bar of `tokens`, with the middle of the sidebar as it is painted (SidebarColorAt, theme_checks.h), which
// stands for the colour behind the bar.
double BarOutlineContrast(PrismColor outline, const ThemeTokens& tokens);
// Sets each colour in `colours` on the field it names (what the palette rules work out, config::PaletteTokens).
void ApplyColorTokens(const std::vector<config::TokenValue>& colours, ThemeTokens* tokens);

inline bool ThemeIsDark(const ThemeDefinition& data, const ThemeSettings& s, bool system_dark) {
  const ThemeScheme scheme = s.chosen_scheme.value_or(data.scheme);
  switch (s.theme.rules) {
    case Theme::kPrism:
    case Theme::kEclipse: return true;
    case Theme::kLumen: return false;
    case Theme::kPalette: {
      // "auto" is the palette's own mode; without its colours it is drawn as Prism is.
      if (!data.palette) return true;
      return scheme == ThemeScheme::kAuto ? !data.palette->light : scheme == ThemeScheme::kDark;
    }
    case Theme::kAfterglow:
    case Theme::kMeridian: break;
  }
  return scheme == ThemeScheme::kAuto ? system_dark : scheme == ThemeScheme::kDark;
}
inline bool ThemeIsDark(const ThemeSettings& s, bool system_dark) { return ThemeIsDark(ThemeData(s.theme), s, system_dark); }

// The colours a look draws with: those picked, else its shade's, as its rules take them. One the rules do not use is 0.
struct ThemeColours {
  PrismColor primary = 0, secondary = 0, tertiary = 0, accent = 0;
  bool operator==(const ThemeColours&) const = default;
};
inline ThemeColours LookColours(const ThemeSettings& s, const ThemePreset& preset) {
  using themecolor::Mix;
  ThemeColours c;
  switch (s.theme.rules) {
    case Theme::kPrism: break;
    case Theme::kAfterglow:
      c.primary = s.custom1.value_or(preset.primary);
      c.secondary = s.custom2.value_or(s.custom1 ? Mix(*s.custom1, PrismRGB(0xFF, 0xFF, 0xFF), 0.25) : preset.secondary);
      // A picked third colour only beside a picked second: {custom1, custom3} is one colour, as the editor shows it.
      c.tertiary = s.custom2 && s.custom3 ? *s.custom3 : s.custom1 ? 0 : preset.tertiary;
      c.accent = s.custom1 ? Mix(c.primary, PrismRGB(0, 0, 0), 0.45) : preset.accent;
      break;
    case Theme::kLumen:
    case Theme::kEclipse:
    case Theme::kPalette: c.primary = s.custom1.value_or(preset.primary); break;
    case Theme::kMeridian:
      c.primary = s.custom1.value_or(preset.primary);
      c.accent = s.custom1 ? Mix(c.primary, PrismRGB(0x3B, 0x82, 0xF6), 0.35) : preset.accent;
      break;
  }
  return c;
}
inline ThemeColours LookColours(const ThemeSettings& s) { return LookColours(s, ThemePresetInEffect(s.theme, s.preset)); }

// Prism's own surface, the colour wash (not its Facets, nor a plain fill).
inline bool ThemeIsColourWash(const ThemeTokens& t) {
  return t.theme == Theme::kPrism && t.sidebar_fill == SidebarFill::kGradient && t.sidebar_top != t.sidebar_bottom;
}

inline ThemeTokens ResolveTheme(const ThemeSettings& s, bool system_dark);
// The tokens of a look whose theme says `data` and whose shade is `preset`. The catalogs are not asked, so the theme need not be in one: `crescent theme look`
// draws a theme from its files this way, with nothing installed. Everything else asks ResolveTheme.
inline ThemeTokens ResolveThemeWith(const ThemeDefinition& data, const ThemePreset& preset, const ThemeSettings& s, bool system_dark) {
  using themecolor::Mix;
  using themecolor::WithAlpha;
  constexpr PrismColor kWhite = PrismRGB(0xFF, 0xFF, 0xFF);
  constexpr PrismColor kBlack = PrismRGB(0, 0, 0);
  // A palette theme whose colours are gone (its folder was removed while it was in use) is drawn as Prism.
  if (s.theme.rules == Theme::kPalette && !data.palette) {
    ThemeSettings prism_settings = s;
    prism_settings.theme = Theme::kPrism;
    return ResolveTheme(prism_settings, system_dark);
  }
  ThemeTokens t;
  t.theme = s.theme.rules;
  t.dark = ThemeIsDark(data, s, system_dark);
  const ThemeColours colours = LookColours(s, preset);
  // The person's, else the theme's own (ThemeSettings::grain and the rest, without the catalogs).
  const int grain = s.chosen_grain.value_or(data.grain);
  const int glow = s.chosen_glow.value_or(data.glow);
  const SidebarTexture texture = s.chosen_texture.value_or(data.texture);

  switch (s.theme.rules) {
    case Theme::kPrism: {
      const bool mono = s.prism_mode == AppearanceMode::kMono;
      t.sidebar_fill = SidebarFill::kFacets;
      t.sidebar_top = t.sidebar_bottom = t.frame = prism::kVoid1;
      t.toolbar = prism::kVoid1;
      t.omnibox = prism::kVoid3;
      t.omnibox_hover = prism::kVoid4;
      t.text = prism::kInk0;
      t.text_dim = prism::kInk2;
      t.icon = prism::kInk1;
      t.separator = Mix(prism::kVoid1, kWhite, 0.08);
      t.accent = AppearanceAccent(s.prism_mode);
      t.accent_ink = AppearanceAccentInk(s.prism_mode);
      t.tab_selected = Mix(prism::kVoid1, mono ? kWhite : t.accent, mono ? 0.14 : 0.22);
      t.tab_selected_text = prism::kInk0;
      t.tab_hover = Mix(prism::kVoid1, kWhite, 0.07);
      t.tab_text = prism::kInk1;
      t.panel = prism::kPanel;
      t.panel_line = Mix(prism::kPanel, kWhite, 0.1);
      t.panel_text = prism::kInk0;
      t.panel_dim = prism::kInk2;
      t.panel_selected = Mix(prism::kPanel, t.accent, mono ? 0.32 : 0.45);
      t.panel_selected_text = prism::kInk0;
      t.panel_button = prism::kVoid4;
      // Rounded and smooth, as the rest of the browser: Prism keeps its colours and the spectral hairline, not cut corners.
      t.panel_radius = 14;
      t.panel_hairline = true;
      t.content_inset = 8;
      t.content_radius = 12;
      t.seed = t.accent;
      t.seed_variant = mono ? SeedVariant::kNeutral : SeedVariant::kTonalSpot;
      // Prism's own surface is the colour wash, one for every Space. The facets are drawn over the flat void above, only where the Facets texture is picked.
      if (texture != SidebarTexture::kFacets) {
        t.sidebar_fill = SidebarFill::kGradient;
        t.sidebar_top = mono ? prism::kMonoWashTop : prism::kWashTop;
        t.sidebar_bottom = mono ? prism::kMonoWashBottom : prism::kWashBottom;
        // The wash is lighter than the void: the hairline and the two row fills are lifted from it, so they still show, the selected row above the hovered one.
        // The same tokens draw tabs on top, over the void, where that order holds too.
        const PrismColor mid = Mix(t.sidebar_top, t.sidebar_bottom, 0.5);
        t.separator = Mix(mid, kWhite, 0.07);
        t.tab_selected = Mix(mid, mono ? kWhite : t.accent, mono ? 0.15 : 0.22);
        t.tab_hover = Mix(mid, kWhite, 0.05);
      }
      break;
    }
    case Theme::kAfterglow: {
      const PrismColor c1 = colours.primary;
      const PrismColor c2 = colours.secondary;
      const PrismColor c3 = colours.tertiary;  // 0: two colours
      const PrismColor accent_light = colours.accent;
      t.toolbar_style = ToolbarStyle::kHidden;
      t.grain_alpha = grain * 255 * 26 / (100 * 100);  // up to ~.26 opacity
      t.content_inset = 8;
      t.content_radius = 12;
      t.panel_radius = 14;
      if (!t.dark) {
        t.text = PrismRGB(0x1B, 0x1D, 0x22);
        t.sidebar_top = themecolor::EnsureContrast(c1, t.text, 7.0, kWhite);
        t.sidebar_bottom = themecolor::EnsureContrast(c2, t.text, 7.0, kWhite);
        if (c3) t.sidebar_middle = themecolor::EnsureContrast(c3, t.text, 7.0, kWhite);
        t.frame = t.sidebar_bottom;
        t.glow = WithAlpha(PrismRGB(0xFF, 0xC4, 0x96), static_cast<uint32_t>(150 * glow / 100));
        const PrismColor mid = c3 ? t.sidebar_middle : Mix(t.sidebar_top, t.sidebar_bottom, 0.5);
        t.text_dim = Mix(mid, t.text, 0.62);
        t.icon = Mix(mid, t.text, 0.75);
        t.separator = Mix(mid, kBlack, 0.08);
        t.accent = accent_light;
        t.tab_selected = Mix(mid, kWhite, 0.82);
        t.tab_hover = Mix(mid, kWhite, 0.35);
        t.tab_selected_text = t.text;
        t.tab_text = t.text;
        t.panel = PrismRGB(0x1E, 0x1F, 0x24);
        t.panel_selected = Mix(accent_light, kBlack, 0.12);
      } else {
        // Dark keeps the Space hue quiet (owner feedback 2026-11-13): muted
        // accent, a faint glow from colour 1, neutral outlines.
        t.text = PrismRGB(0xF2, 0xF2, 0xF4);
        t.sidebar_top = themecolor::EnsureContrast(Mix(c1, PrismRGB(0x14, 0x14, 0x18), 0.74), t.text, 9.0, kBlack);
        t.sidebar_bottom = themecolor::EnsureContrast(Mix(c2, PrismRGB(0x10, 0x10, 0x13), 0.78), t.text, 9.0, kBlack);
        if (c3) t.sidebar_middle = themecolor::EnsureContrast(Mix(c3, PrismRGB(0x12, 0x12, 0x16), 0.76), t.text, 9.0, kBlack);
        const PrismColor mid = c3 ? t.sidebar_middle : Mix(t.sidebar_top, t.sidebar_bottom, 0.5);
        t.frame = t.sidebar_bottom;
        t.glow = WithAlpha(c1, static_cast<uint32_t>(36 * glow / 100));
        t.text_dim = Mix(t.sidebar_top, t.text, 0.5);
        t.icon = Mix(t.sidebar_top, t.text, 0.72);
        t.separator = Mix(t.sidebar_top, kWhite, 0.08);
        t.accent = Mix(accent_light, PrismRGB(0xA7, 0xAD, 0xBB), 0.42);
        t.tab_selected = Mix(mid, kWhite, 0.13);
        t.tab_hover = Mix(mid, kWhite, 0.07);
        t.tab_selected_text = t.text;
        t.tab_text = t.text;
        t.panel = PrismRGB(0x24, 0x25, 0x2A);
        t.panel_selected = Mix(accent_light, PrismRGB(0x3A, 0x3D, 0x46), 0.58);
      }
      t.panel_selected = themecolor::EnsureContrast(t.panel_selected, kWhite, 4.6, kBlack);
      t.toolbar = t.frame;
      t.omnibox = t.dark ? Mix(t.frame, kWhite, 0.08) : Mix(t.frame, kWhite, 0.45);
      t.omnibox_hover = t.dark ? Mix(t.frame, kWhite, 0.12) : Mix(t.frame, kWhite, 0.6);
      t.accent_ink = kWhite;
      t.panel_line = Mix(t.panel, kWhite, 0.08);
      t.panel_text = PrismRGB(0xF5, 0xF5, 0xF7);
      t.panel_dim = Mix(t.panel, t.panel_text, 0.55);
      t.panel_selected_text = kWhite;
      t.panel_button = Mix(t.panel, kWhite, 0.12);
      t.seed = accent_light;
      break;
    }
    case Theme::kLumen: {
      const PrismColor accent = colours.primary;
      t.sidebar_top = PrismRGB(0xEC, 0xEC, 0xEE);
      t.sidebar_bottom = PrismRGB(0xE6, 0xE6, 0xE9);
      t.frame = PrismRGB(0xE9, 0xE9, 0xEC);
      t.toolbar = PrismRGB(0xF6, 0xF6, 0xF7);
      t.omnibox = kWhite;
      t.omnibox_hover = PrismRGB(0xFB, 0xFB, 0xFC);
      t.text = PrismRGB(0x1D, 0x1D, 0x1F);
      t.text_dim = PrismRGB(0x6E, 0x6F, 0x75);
      t.icon = PrismRGB(0x4A, 0x4B, 0x50);
      t.separator = PrismRGB(0xD9, 0xD9, 0xDD);
      t.accent = accent;
      t.accent_ink = kWhite;
      t.accent_ink = themecolor::InkOn(accent);
      // Saturated colours such as pure red read poorly with either ink: nudge
      // the fill away from the ink until the label is readable.
      const PrismColor fill = themecolor::EnsureContrast(
          accent, t.accent_ink, 4.6, t.accent_ink == kWhite ? kBlack : kWhite);
      t.tab_selected = fill;
      t.tab_selected_text = t.accent_ink;
      t.tab_hover = PrismRGB(0xDC, 0xDC, 0xE0);
      t.tab_text = t.text;
      t.panel = PrismRGB(0xFA, 0xFA, 0xFC);
      t.panel_line = PrismRGB(0xDE, 0xDE, 0xE2);
      t.panel_text = t.text;
      t.panel_dim = PrismRGB(0x86, 0x86, 0x8B);
      t.panel_selected = fill;
      t.panel_selected_text = t.accent_ink;
      t.panel_button = PrismRGB(0xE9, 0xEA, 0xEE);
      t.panel_radius = 12;
      t.seed = accent;
      t.seed_variant = SeedVariant::kNeutral;
      break;
    }
    case Theme::kEclipse: {
      const PrismColor accent = colours.primary;
      t.sidebar_top = t.sidebar_bottom = t.frame = kBlack;
      t.toolbar = kBlack;
      t.omnibox = PrismRGB(0x0D, 0x0D, 0x0D);
      t.omnibox_hover = PrismRGB(0x16, 0x16, 0x16);
      t.text = PrismRGB(0xE8, 0xE8, 0xE8);
      t.text_dim = PrismRGB(0x7A, 0x7A, 0x7A);
      t.icon = PrismRGB(0xA7, 0xA7, 0xA7);
      t.separator = PrismRGB(0x1A, 0x1A, 0x1A);
      t.accent = accent;
      t.accent_ink = kBlack;
      t.tab_selected = Mix(PrismRGB(0x11, 0x11, 0x11), accent, 0.12);
      t.tab_selected_text = PrismRGB(0xF4, 0xF4, 0xF4);
      t.tab_hover = PrismRGB(0x0E, 0x0E, 0x0E);
      t.tab_text = PrismRGB(0xBD, 0xBD, 0xBD);
      t.panel = PrismRGB(0x05, 0x05, 0x05);
      t.panel_line = PrismRGB(0x1F, 0x1F, 0x1F);
      t.panel_text = PrismRGB(0xED, 0xED, 0xED);
      t.panel_dim = PrismRGB(0x6A, 0x6A, 0x6A);
      t.panel_selected = Mix(PrismRGB(0x12, 0x12, 0x12), accent, 0.14);
      t.panel_selected_text = PrismRGB(0xF4, 0xF4, 0xF4);
      t.panel_button = PrismRGB(0x16, 0x16, 0x16);
      t.panel_radius = 10;
      t.panel_hairline = true;
      t.seed = accent;
      t.seed_variant = SeedVariant::kNeutral;
      // Only the shade the shipped Eclipse file itself gives: a stored "pixel" while the file cannot be read draws the plain fallback, and a theme of the person's
      // own that writes a shade "pixel" sets what it wants in its [tokens].
      if (preset.pixel_surfaces) {
        // The iOS Pixel icon's dark screen, magenta phosphor and green cursor.
        t.sidebar_top = t.sidebar_bottom = 0xFF141621u;
        t.frame = t.toolbar = 0xFF10121Bu;
        t.tab_selected = Mix(0xFF30223Cu, accent, 0.10);
        t.tab_hover = 0xFF282535u;
        t.separator = 0xFF3E3448u;
      }
      break;
    }
    case Theme::kMeridian: {
      const PrismColor tint = colours.primary;
      const PrismColor accent = colours.accent;
      t.toolbar_style = ToolbarStyle::kTitle;
      t.content_inset = 8;
      t.content_radius = 12;
      t.panel_radius = 16;
      t.accent = accent;
      t.accent_ink = kWhite;
      if (t.dark) {
        t.text = PrismRGB(0xEE, 0xF0, 0xF3);
        t.sidebar_top = themecolor::EnsureContrast(Mix(PrismRGB(0x1A, 0x1D, 0x22), tint, 0.46), t.text, 8.0, kBlack);
        t.sidebar_bottom = themecolor::EnsureContrast(Mix(PrismRGB(0x12, 0x14, 0x18), tint, 0.34), t.text, 8.0, kBlack);
        t.text_dim = Mix(t.sidebar_top, t.text, 0.55);
        t.icon = Mix(t.sidebar_top, t.text, 0.75);
        t.separator = Mix(t.sidebar_top, kWhite, 0.08);
        const PrismColor mid = Mix(t.sidebar_top, t.sidebar_bottom, 0.5);
        t.tab_selected = Mix(mid, PrismRGB(0x08, 0x0A, 0x0E), 0.55);
        // Near-black tints: lift the selection instead of darkening it.
        if (themecolor::Contrast(t.tab_selected, mid) < 1.15) t.tab_selected = Mix(mid, kWhite, 0.14);
        t.tab_hover = Mix(Mix(t.sidebar_top, t.sidebar_bottom, 0.5), kWhite, 0.07);
        t.panel = PrismRGB(0x1C, 0x1E, 0x23);
        t.panel_text = PrismRGB(0xF2, 0xF3, 0xF5);
        t.panel_selected = Mix(t.panel, kWhite, 0.1);
        t.panel_selected_text = t.panel_text;
        t.omnibox_hover = Mix(t.sidebar_top, kWhite, 0.08);
      } else {
        t.text = PrismRGB(0x17, 0x18, 0x1B);
        t.sidebar_top = themecolor::EnsureContrast(Mix(PrismRGB(0xF3, 0xF4, 0xF6), tint, 0.16), t.text, 8.0, kWhite);
        t.sidebar_bottom = themecolor::EnsureContrast(Mix(PrismRGB(0xE9, 0xEB, 0xEF), tint, 0.20), t.text, 8.0, kWhite);
        t.text_dim = Mix(t.sidebar_top, t.text, 0.55);
        t.icon = Mix(t.sidebar_top, t.text, 0.72);
        t.separator = Mix(t.sidebar_top, kBlack, 0.07);
        t.tab_selected = kWhite;
        t.tab_hover = Mix(Mix(t.sidebar_top, t.sidebar_bottom, 0.5), kWhite, 0.45);
        t.panel = PrismRGB(0xFC, 0xFC, 0xFD);
        t.panel_text = t.text;
        t.panel_selected = Mix(kWhite, accent, 0.14);
        t.panel_selected_text = t.text;
        t.omnibox_hover = Mix(t.sidebar_top, kWhite, 0.5);
      }
      t.frame = t.sidebar_top;
      t.toolbar = t.sidebar_top;
      t.omnibox = t.sidebar_top;  // transparent-looking: the URL reads as a title
      t.tab_selected_text = t.text;
      t.tab_text = t.text;
      t.panel_line = t.dark ? Mix(t.panel, kWhite, 0.09) : Mix(t.panel, kBlack, 0.1);
      t.panel_dim = Mix(t.panel, t.panel_text, 0.55);
      t.panel_button = t.dark ? Mix(t.panel, kWhite, 0.12) : PrismRGB(0xEC, 0xEE, 0xF2);
      t.seed = tint;
      t.seed_variant = SeedVariant::kNeutral;
      break;
    }
    case Theme::kPalette: {
      // Which token comes from which colour, and what is nudged to stay readable: config::kPaletteMapping and config::PaletteTokens.
      const config::PaletteTheme palette = config::PaletteInMode(*data.palette, !t.dark);
      const PrismColor accent = colours.primary ? colours.primary : palette.accent;
      ApplyColorTokens(config::PaletteTokens(palette, accent), &t);
      t.content_inset = 8;
      t.content_radius = 12;
      t.panel_radius = 12;
      t.seed_variant = SeedVariant::kNeutral;
      t.glow = glow > 0 ? WithAlpha(accent, static_cast<uint32_t>(36 * glow / 100)) : 0;
      t.grain_alpha = grain * 255 * 26 / (100 * 100);
      break;
    }
  }
  // The page bar: a surface of its own against the frame, readable in every
  // look (a Space's colours tint it through the frame).
  switch (s.theme.rules) {
    case Theme::kPrism: t.page_bar = prism::kVoid3; break;
    case Theme::kLumen: t.page_bar = PrismRGB(0xF8, 0xF8, 0xF9); break;
    case Theme::kEclipse: t.page_bar = PrismRGB(0x16, 0x16, 0x16); break;
    case Theme::kAfterglow:
    case Theme::kMeridian: t.page_bar = t.dark ? Mix(t.frame, kWhite, 0.11) : Mix(t.frame, kWhite, 0.72); break;
    case Theme::kPalette: break;  // the palette's own raised surface
  }
  const PrismColor ink = t.dark ? kWhite : kBlack;
  // A Space's colours may leave the surface too middling for any ink: it moves
  // away from the ink until the address reads.
  t.page_bar = themecolor::EnsureContrast(t.page_bar, ink, 7.5, t.dark ? kBlack : kWhite);
  t.page_bar_text = themecolor::EnsureContrast(t.text, t.page_bar, 7.0, ink);
  // Small mixing steps round away near white and black.
  if (themecolor::Contrast(t.page_bar_text, t.page_bar) < 7.0) t.page_bar_text = ink;
  t.page_bar_dim = themecolor::EnsureContrast(Mix(t.page_bar, t.page_bar_text, 0.68), t.page_bar, 4.5, ink);
  t.page_bar_hover = Mix(t.page_bar, t.page_bar_text, 0.1);
  t.page_bar_danger = themecolor::EnsureContrast(
      t.dark ? PrismRGB(0xFF, 0x8F, 0x85) : PrismRGB(0xB3, 0x1B, 0x1B), t.page_bar, 4.5, ink);

  // A Space look: its texture, and its grain in every theme.
  t.texture = texture;
  if (t.texture == SidebarTexture::kSmooth) t.sidebar_fill = SidebarFill::kGradient;
  if (t.texture == SidebarTexture::kFacets) t.sidebar_fill = SidebarFill::kFacets;
  if (s.space_look) t.grain_alpha = grain * 255 * 26 / (100 * 100);
  ApplyThemeTokens(data, s.custom1.has_value(), &t);
  ResolveBarLook(data, s, &t);
  return t;
}
inline ThemeTokens ResolveTheme(const ThemeSettings& s, bool system_dark) {
  return ResolveThemeWith(ThemeData(s.theme), ThemePresetInEffect(s.theme, s.preset), s, system_dark);
}

// One tile of the Space theme editor: a theme with one of its shades.
struct ThemeSwatch {
  ThemeRef theme;
  std::string preset;  // empty: the theme has no shades
  std::u16string name;
  PrismColor color = 0;
};
inline std::vector<ThemeSwatch> ThemeSwatches() {
  std::vector<ThemeSwatch> swatches;
  for (const ThemeRef& theme : ThemesInPickerOrder()) {
    const auto presets = ThemePresets(theme);
    if (presets.empty()) {
      swatches.push_back({theme, std::string(), ThemeName(theme), ResolveTheme(DefaultThemeSettings(theme), true).accent});
      continue;
    }
    for (const auto& preset : presets)
      swatches.push_back({theme, preset.id, ThemeName(theme) + u" \u00b7 " + preset.name, preset.primary});
  }
  return swatches;
}

// The theme the onboarding preselects for the browsers a person imports from:
// Arc gets Afterglow, Dia gets Meridian (Arc wins when both are chosen).
inline std::optional<Theme> ThemeForImportSources(bool arc, bool dia) {
  if (arc) return Theme::kAfterglow;
  if (dia) return Theme::kMeridian;
  return std::nullopt;
}

// macOS Reduce Transparency and Increase Contrast (System Settings ›
// Accessibility › Display). Reduce Transparency drops the grain, glow,
// facets and texture overlays and makes every translucent surface opaque
// over the sidebar. Increase Contrast brings dimmed text up to full text colour,
// strengthens separators, picks the most readable ink on selections and draws the
// command bar's outline twice as wide.
inline PrismColor OpaqueOver(PrismColor background, PrismColor color) {
  return themecolor::A(color) == 0xFF ? color
      : themecolor::Mix(background, color, themecolor::A(color) / 255.0);
}
inline ThemeTokens AdjustThemeForAccessibility(ThemeTokens tokens, bool reduce_transparency,
                                               bool increase_contrast) {
  if (reduce_transparency) {
    tokens.grain_alpha = 0;
    tokens.glow = 0;
    tokens.texture = SidebarTexture::kSmooth;
    tokens.sidebar_fill = SidebarFill::kGradient;  // Facets are drawn from the fill, not the texture.
    const PrismColor base = tokens.sidebar_top | 0xFF000000u;
    if (themecolor::A(tokens.sidebar_middle)) tokens.sidebar_middle = OpaqueOver(base, tokens.sidebar_middle);
    for (PrismColor* color : {&tokens.tab_selected, &tokens.tab_hover, &tokens.panel, &tokens.panel_selected,
                              &tokens.panel_button, &tokens.toolbar, &tokens.omnibox, &tokens.omnibox_hover})
      *color = OpaqueOver(base, *color);
  }
  const bool contrast_before = tokens.increase_contrast;
  tokens.increase_contrast = increase_contrast;
  if (increase_contrast) {
    tokens.text_dim = tokens.text;
    tokens.panel_dim = tokens.panel_text;
    tokens.tab_text = tokens.text;
    tokens.page_bar_dim = tokens.page_bar_text;
    tokens.page_bar_line = themecolor::WithAlpha(tokens.page_bar_text, 0xA0);
    tokens.separator = themecolor::WithAlpha(tokens.text, 0xA0);
    tokens.panel_line = themecolor::WithAlpha(tokens.panel_text, 0xA0);
    tokens.tab_selected_text = themecolor::InkOn(OpaqueOver(tokens.sidebar_top | 0xFF000000u, tokens.tab_selected));
    tokens.panel_selected_text = themecolor::InkOn(OpaqueOver(tokens.panel | 0xFF000000u, tokens.panel_selected));
    if (!contrast_before) tokens.bar_outline_width *= 2;
  }
  // The panel and its line are others now, and with them what the outline is seen on, and what the rules draw.
  if (reduce_transparency || increase_contrast) SettleBarOutline(&tokens);
  if (reduce_transparency) {
    // Last: Increase Contrast's line is see-through.
    tokens.bar_outline = OpaqueOver(tokens.panel, tokens.bar_outline);
    for (size_t i = 0; i < tokens.bar_line_colors.count; ++i) tokens.bar_line_colors.color[i] = OpaqueOver(tokens.panel, tokens.bar_line_colors.color[i]);
  }
  return tokens;
}

}  // namespace crescent
