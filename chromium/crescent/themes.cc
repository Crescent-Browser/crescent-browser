// Copyright 2026 Crescent Authors. MIT License.
// The process's theme catalogs and token overrides (themes.h). No file is read here: crescent/theme_files.h reads the theme files and hands the result to
// SetThemeCatalog and SetUserThemes.
#include "crescent/themes.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <string_view>
#include <utility>

#include "base/functional/callback.h"
#include "base/i18n/case_conversion.h"
#include "base/memory/raw_ptr.h"
#include "base/no_destructor.h"
#include "crescent/theme_checks.h"

namespace crescent {

namespace {

std::atomic<const ThemeCatalog*> g_catalog{nullptr};
std::atomic<const std::vector<UserTheme>*> g_user_themes{nullptr};
std::atomic<bool> g_user_themes_skipped{false};

std::vector<std::string>& ChangedThemeIds() {
  static base::NoDestructor<std::vector<std::string>> ids;
  return *ids;
}

base::RepeatingClosureList& UserThemeWatchers() {
  static base::NoDestructor<base::RepeatingClosureList> watchers;
  return *watchers;
}

// The colour fields [tokens] may set, by the names theme files use (native/core/config/theme_files.cc lists them; theme_files_smoke sets every one).
struct ColorToken {
  std::string_view name;
  PrismColor ThemeTokens::*field;
};
constexpr auto kColorTokens = std::to_array<ColorToken>({
    {"sidebar_top", &ThemeTokens::sidebar_top},
    {"sidebar_bottom", &ThemeTokens::sidebar_bottom},
    {"sidebar_middle", &ThemeTokens::sidebar_middle},
    {"frame", &ThemeTokens::frame},
    {"toolbar", &ThemeTokens::toolbar},
    {"omnibox", &ThemeTokens::omnibox},
    {"omnibox_hover", &ThemeTokens::omnibox_hover},
    {"text", &ThemeTokens::text},
    {"text_dim", &ThemeTokens::text_dim},
    {"icon", &ThemeTokens::icon},
    {"separator", &ThemeTokens::separator},
    {"page_bar", &ThemeTokens::page_bar},
    {"page_bar_text", &ThemeTokens::page_bar_text},
    {"page_bar_dim", &ThemeTokens::page_bar_dim},
    {"page_bar_hover", &ThemeTokens::page_bar_hover},
    {"page_bar_danger", &ThemeTokens::page_bar_danger},
    {"page_bar_line", &ThemeTokens::page_bar_line},
    {"tab_selected", &ThemeTokens::tab_selected},
    {"tab_selected_text", &ThemeTokens::tab_selected_text},
    {"tab_hover", &ThemeTokens::tab_hover},
    {"tab_text", &ThemeTokens::tab_text},
    {"accent", &ThemeTokens::accent},
    {"accent_ink", &ThemeTokens::accent_ink},
    {"panel", &ThemeTokens::panel},
    {"panel_line", &ThemeTokens::panel_line},
    {"panel_text", &ThemeTokens::panel_text},
    {"panel_dim", &ThemeTokens::panel_dim},
    {"panel_selected", &ThemeTokens::panel_selected},
    {"panel_selected_text", &ThemeTokens::panel_selected_text},
    {"panel_button", &ThemeTokens::panel_button},
    {"bar_outline", &ThemeTokens::bar_outline},
    {"seed", &ThemeTokens::seed},
});

void SetToken(const config::TokenValue& token, ThemeTokens* tokens) {
  switch (token.kind) {
    case config::TokenKind::kColor:
      for (const ColorToken& color : kColorTokens)
        if (color.name == token.name) tokens->*color.field = token.color;
      break;
    case config::TokenKind::kNumber:
      if (token.name == "panel_radius") tokens->panel_radius = token.number;
      if (token.name == "content_inset") tokens->content_inset = token.number;
      if (token.name == "content_radius") tokens->content_radius = token.number;
      if (token.name == "bar_radius") tokens->bar_radius = token.number;
      break;
    case config::TokenKind::kDecimal:
      if (token.name == "bar_outline_width") tokens->bar_outline_width = token.number;
      if (token.name == "bar_line_width") tokens->bar_line_width = token.number;
      break;
    case config::TokenKind::kColors:
      if (token.name == "bar_line_colors") {
        tokens->bar_line_colors = BarLineColors();
        for (const uint32_t color : base::span(token.colors).first(std::min(token.colors.size(), config::kMaxTokenColors)))
          tokens->bar_line_colors.color[tokens->bar_line_colors.count++] = color;
      }
      break;
    case config::TokenKind::kBool:
      if (token.name == "panel_chamfer") tokens->panel_chamfer = token.flag;
      if (token.name == "panel_hairline") tokens->panel_hairline = token.flag;
      break;
    case config::TokenKind::kWord:
      if (token.name == "toolbar_style")
        tokens->toolbar_style = token.word == "hidden" ? ToolbarStyle::kHidden : token.word == "title" ? ToolbarStyle::kTitle : ToolbarStyle::kStandard;
      if (token.name == "bar_line") tokens->bar_line = ParseBarLine(token.word).value_or(BarLine::kNone);
      if (token.name == "bar_line_edge") tokens->bar_line_edge = ParseBarLineEdge(token.word).value_or(BarLineEdge::kTop);
      if (token.name == "bar_selection") tokens->bar_selection = token.word == "edge" ? BarSelectionStyle::kEdge : BarSelectionStyle::kFill;
      if (token.name == "seed_variant") tokens->seed_variant = token.word == "neutral" ? SeedVariant::kNeutral : SeedVariant::kTonalSpot;
      break;
  }
}

// The spectral line's colours at its start, middle and end (PaintPrismHairline, prism_mark.cc, has every stop; command_bar_look_smoke holds the two together).
BarLineColors SpectrumLineColors(AppearanceMode mode) {
  if (mode == AppearanceMode::kMono) return {{0xFFF2F4F7u, 0xFF9AA3AFu, 0xFFE8EEF6u}, 3};
  return {{0xFFFFE2B8u, 0xFFD591E5u, 0xFF46D9FFu}, 3};
}

PrismColor Opaque(PrismColor color) {
  return color | 0xFF000000u;
}
bool Reads(PrismColor text, PrismColor surface, double minimum) {
  return themecolor::Contrast(text, surface) >= minimum;
}

// One surface of a rule: what it is now, and what the rules had worked out.
struct Surface {
  raw_ptr<PrismColor> color;
  PrismColor computed;
};

// Keeps `text` at `minimum` contrast on each surface, as the rules do: a surface moves toward `toward`; where that is not enough the text, and then the
// surface, go back to what the rules worked out. Nothing is touched when no token changed either side. Both sides come out opaque.
void KeepReadable(PrismColor* text, PrismColor computed_text, std::initializer_list<Surface> surfaces, double minimum, PrismColor toward) {
  bool changed = *text != computed_text;
  for (const Surface& surface : surfaces) changed = changed || *surface.color != surface.computed;
  if (!changed) return;
  *text = Opaque(*text);
  for (const Surface& surface : surfaces) {
    if (!Reads(themecolor::EnsureContrast(Opaque(*surface.color), *text, minimum, toward), *text, minimum)) *text = Opaque(computed_text);
  }
  for (const Surface& surface : surfaces) {
    *surface.color = themecolor::EnsureContrast(Opaque(*surface.color), *text, minimum, toward);
    if (!Reads(*surface.color, *text, minimum)) *surface.color = surface.computed;
  }
}

// The end of the scale that reads best under `text`.
PrismColor Away(PrismColor text) {
  constexpr PrismColor kWhite = 0xFFFFFFFFu, kBlack = 0xFF000000u;
  return themecolor::Contrast(kBlack, Opaque(text)) >= themecolor::Contrast(kWhite, Opaque(text)) ? kBlack : kWhite;
}

// The sidebar's tab titles, on the same surfaces at the same minimum as its text, which has been settled before. The surfaces move for them only while that text
// still reads there; else they take its colour.
void KeepTabTextReadable(const ThemeTokens& computed, double minimum, PrismColor toward, ThemeTokens* t) {
  if (t->tab_text == computed.tab_text && t->text == computed.text && t->sidebar_top == computed.sidebar_top && t->sidebar_bottom == computed.sidebar_bottom) return;
  const PrismColor tab = Opaque(t->tab_text);
  const PrismColor top = themecolor::EnsureContrast(Opaque(t->sidebar_top), tab, minimum, toward);
  const PrismColor bottom = themecolor::EnsureContrast(Opaque(t->sidebar_bottom), tab, minimum, toward);
  if (Reads(tab, top, minimum) && Reads(tab, bottom, minimum) && Reads(t->text, top, minimum) && Reads(t->text, bottom, minimum)) {
    t->tab_text = tab;
    t->sidebar_top = top;
    t->sidebar_bottom = bottom;
  } else {
    t->tab_text = t->text;
  }
}

// The contrast rules ResolveTheme keeps, applied again to what [tokens] changed. `computed` is what the rules had worked out.
void KeepContrast(const ThemeTokens& computed, ThemeTokens* t) {
  constexpr PrismColor kWhite = 0xFFFFFFFFu, kBlack = 0xFF000000u;
  const PrismColor ink = t->dark ? kWhite : kBlack;
  const PrismColor far = t->dark ? kBlack : kWhite;
  if (t->theme == Theme::kAfterglow || t->theme == Theme::kMeridian || t->theme == Theme::kPalette) {
    const double minimum = t->theme == Theme::kMeridian ? 8.0 : t->theme == Theme::kAfterglow && t->dark ? 9.0 : config::kPaletteTextContrast;
    KeepReadable(&t->text, computed.text, {{&t->sidebar_top, computed.sidebar_top}, {&t->sidebar_bottom, computed.sidebar_bottom}}, minimum, far);
    KeepTabTextReadable(computed, minimum, far, t);
    // The third stop: the surface moves for the text, and where that is not enough it goes.
    if (themecolor::A(t->sidebar_middle) && (t->sidebar_middle != computed.sidebar_middle || t->text != computed.text || t->tab_text != computed.tab_text)) {
      t->sidebar_middle = themecolor::EnsureContrast(Opaque(t->sidebar_middle), Opaque(t->text), minimum, far);
      if (!Reads(t->sidebar_middle, Opaque(t->text), minimum)) t->sidebar_middle = computed.sidebar_middle;
      if (themecolor::A(t->sidebar_middle) && !Reads(Opaque(t->tab_text), t->sidebar_middle, minimum)) t->tab_text = t->text;
    }
  }
  const PrismColor middle = themecolor::A(t->sidebar_middle) ? t->sidebar_middle : themecolor::Mix(t->sidebar_top, t->sidebar_bottom, 0.5);
  if (t->theme == Theme::kPalette) {
    KeepReadable(&t->panel_text, computed.panel_text, {{&t->panel, computed.panel}}, config::kPaletteTextContrast, far);
    if ((t->tab_selected != computed.tab_selected || t->sidebar_top != computed.sidebar_top || t->sidebar_bottom != computed.sidebar_bottom) &&
        !Reads(Opaque(t->tab_selected), middle, config::kPaletteSelectedStandsOut)) {
      t->tab_selected = themecolor::Mix(middle, ink, 0.14);
    }
  }
  if (t->theme == Theme::kAfterglow) {
    KeepReadable(&t->panel_selected_text, computed.panel_selected_text, {{&t->panel_selected, computed.panel_selected}}, 4.6, Away(t->panel_selected_text));
  }
  if (t->theme == Theme::kLumen || t->theme == Theme::kPalette) {
    KeepReadable(&t->tab_selected_text, computed.tab_selected_text, {{&t->tab_selected, computed.tab_selected}}, 4.6, Away(t->tab_selected_text));
    KeepReadable(&t->panel_selected_text, computed.panel_selected_text, {{&t->panel_selected, computed.panel_selected}}, 4.6, Away(t->panel_selected_text));
  }
  if (t->theme == Theme::kMeridian && t->dark &&
      (t->tab_selected != computed.tab_selected || t->sidebar_top != computed.sidebar_top || t->sidebar_bottom != computed.sidebar_bottom)) {
    if (!Reads(Opaque(t->tab_selected), middle, 1.15)) t->tab_selected = themecolor::Mix(middle, kWhite, 0.14);
  }
  // The page bar, in every theme.
  if (t->page_bar == computed.page_bar && t->page_bar_text == computed.page_bar_text && t->page_bar_dim == computed.page_bar_dim &&
      t->page_bar_danger == computed.page_bar_danger) {
    return;
  }
  t->page_bar = themecolor::EnsureContrast(Opaque(t->page_bar), ink, 7.5, far);
  if (!Reads(t->page_bar, ink, 7.5)) t->page_bar = computed.page_bar;
  auto keep = [&](PrismColor* color, double minimum) {
    *color = themecolor::EnsureContrast(Opaque(*color), t->page_bar, minimum, ink);
    // Small mixing steps round away near white and black.
    if (!Reads(*color, t->page_bar, minimum)) *color = ink;
  };
  keep(&t->page_bar_text, 7.0);
  keep(&t->page_bar_dim, 4.5);
  keep(&t->page_bar_danger, 4.5);
}

// The names Crescent knows without any file.
const char16_t* BuiltInName(Theme theme) {
  switch (theme) {
    case Theme::kAfterglow: return u"Afterglow";
    case Theme::kLumen: return u"Lumen";
    case Theme::kEclipse: return u"Eclipse";
    case Theme::kMeridian: return u"Meridian";
    case Theme::kPalette: return u"Palette";
    case Theme::kPrism: break;
  }
  return u"Prism";
}

}  // namespace

ThemeCatalog UnreadThemeCatalog() {
  ThemeCatalog catalog;
  for (Theme theme : kAllThemes) {
    ThemeDefinition& data = catalog[static_cast<size_t>(theme)];
    data.name = BuiltInName(theme);
    // Prism's colour mode is not a shade, so its picker keeps its name.
    data.shade_label = theme == Theme::kPrism ? u"Colour mode" : u"Colour";
  }
  return catalog;
}

void SetThemeCatalog(ThemeCatalog catalog) {
  // Every catalog is kept, so what an earlier one handed out stays valid. There is one in the browser; tests make a few.
  static base::NoDestructor<std::vector<std::unique_ptr<const ThemeCatalog>>> catalogs;
  catalogs->push_back(std::make_unique<const ThemeCatalog>(std::move(catalog)));
  g_catalog.store(catalogs->back().get(), std::memory_order_release);
}

namespace {
// The lists in memory, the installed one last (themes.h).
std::vector<std::unique_ptr<const std::vector<UserTheme>>>& KeptThemeLists() {
  static base::NoDestructor<std::vector<std::unique_ptr<const std::vector<UserTheme>>>> kept;
  return *kept;
}
}  // namespace

size_t KeptUserThemeListsForTesting() {
  return KeptThemeLists().size();
}

void SetUserThemes(std::vector<UserTheme> themes) {
  auto& kept = KeptThemeLists();
  const base::span<const UserTheme> before = UserThemes();
  if (std::ranges::equal(before, themes)) return;
  std::vector<std::string> changed;
  auto differs_from = [&changed](base::span<const UserTheme> these, base::span<const UserTheme> those) {
    for (const UserTheme& theme : these) {
      if (std::ranges::find(those, theme) == those.end() && std::ranges::find(changed, theme.id) == changed.end()) changed.push_back(theme.id);
    }
  };
  differs_from(before, themes);
  differs_from(themes, before);
  std::unique_ptr<const std::vector<UserTheme>> list;
  for (auto earlier = kept.begin(); earlier != kept.end(); ++earlier) {
    if (**earlier == themes) {
      list = std::move(*earlier);
      kept.erase(earlier);
      break;
    }
  }
  if (!list) list = std::make_unique<const std::vector<UserTheme>>(std::move(themes));
  g_user_themes.store(list.get(), std::memory_order_release);
  kept.push_back(std::move(list));
  while (kept.size() > kKeptUserThemeLists) kept.erase(kept.begin());
  ChangedThemeIds() = std::move(changed);
  UserThemeWatchers().Notify();
}

void SetUserThemesSkipped(bool skipped) { g_user_themes_skipped.store(skipped, std::memory_order_release); }

bool UserThemesSkipped() { return g_user_themes_skipped.load(std::memory_order_acquire); }

base::span<const std::string> ChangedUserThemes() {
  return ChangedThemeIds();
}

base::CallbackListSubscription SubscribeUserThemes(base::RepeatingClosure changed) {
  return UserThemeWatchers().Add(std::move(changed));
}

base::span<const UserTheme> UserThemes() {
  const std::vector<UserTheme>* themes = g_user_themes.load(std::memory_order_acquire);
  return themes ? base::span<const UserTheme>(*themes) : base::span<const UserTheme>();
}

const UserTheme* FindUserTheme(std::string_view id) {
  for (const UserTheme& theme : UserThemes())
    if (theme.id == id) return &theme;
  return nullptr;
}

std::vector<ThemeRef> ThemesInPickerOrder() {
  std::vector<std::pair<std::u16string, ThemeRef>> own;
  std::vector<ThemeRef> themes(kAllThemes.begin(), kAllThemes.end());
  for (const UserTheme& theme : UserThemes()) {
    if (theme.id == config::kOmarchyThemeId) themes.push_back(theme.Ref());
    else own.emplace_back(base::i18n::FoldCase(theme.data.name), theme.Ref());
  }
  std::sort(own.begin(), own.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first < b.first : a.second.id < b.second.id; });
  for (auto& [name, theme] : own) themes.push_back(std::move(theme));
  return themes;
}

void ApplyColorTokens(const std::vector<config::TokenValue>& colours, ThemeTokens* tokens) {
  for (const config::TokenValue& colour : colours) SetToken(colour, tokens);
}

void ApplyThemeTokens(const ThemeDefinition& data, bool colours_picked, ThemeTokens* tokens) {
  const auto& by_scheme = tokens->dark ? data.dark_tokens : data.light_tokens;
  if (data.tokens.empty() && by_scheme.empty()) return;
  const ThemeTokens computed = *tokens;
  for (const auto* list : {&data.tokens, &by_scheme}) {
    for (const config::TokenValue& token : *list) {
      if (!colours_picked || !config::IsColourToken(token.kind)) SetToken(token, tokens);
    }
  }
  KeepContrast(computed, tokens);
}

double BarOutlineContrast(PrismColor outline, const ThemeTokens& t) {
  // Half way along the gradient, where no glow reaches.
  const SidebarWash wash = SidebarWashIn(kThemeLookSidebar, kThemeLookHeight);
  const PrismColor behind = SidebarColorAt(t, wash, OpaqueOver(config::kWindowBackdrop, t.frame), wash.end_x / 2, wash.end_y / 2);
  return themecolor::Contrast(OpaqueOver(OpaqueOver(behind, t.panel), outline), behind);
}

std::optional<PrismColor> WrittenBarOutline(const ThemeDefinition& data, bool dark) {
  std::optional<PrismColor> outline;
  for (const auto* list : {&data.tokens, dark ? &data.dark_tokens : &data.light_tokens}) {
    for (const config::TokenValue& token : *list) {
      if (token.name == "bar_outline") outline = token.color;
    }
  }
  return outline;
}

void SettleBarOutline(ThemeTokens* t) {
  constexpr PrismColor kPrismOutline = 0x29FFFFFFu;  // white at 16 %
  const std::optional<PrismColor>& chosen = t->bar_outline_chosen;
  const bool shows = chosen && BarOutlineContrast(*chosen, *t) >= kBarOutlineContrast;
  t->bar_outline_from = !chosen ? BarOutlineFrom::kRules : shows ? BarOutlineFrom::kChosen : BarOutlineFrom::kRefused;
  t->bar_outline = shows ? *chosen : t->theme == Theme::kPrism ? kPrismOutline : t->panel_line;
}

void ResolveBarLook(const ThemeDefinition& data, const ThemeSettings& s, ThemeTokens* t) {
  const auto& by_scheme = t->dark ? data.dark_tokens : data.light_tokens;
  const auto written = [&](std::string_view name) {
    for (const auto* list : {&data.tokens, &by_scheme}) {
      for (const config::TokenValue& token : *list) {
        if (token.name == name && (!s.custom1 || !config::IsColourToken(token.kind))) return true;
      }
    }
    return false;
  };
  if (!written("bar_radius")) t->bar_radius = t->panel_radius;
  if (!written("bar_selection")) t->bar_selection = t->theme == Theme::kEclipse ? BarSelectionStyle::kEdge : BarSelectionStyle::kFill;

  // The line.
  if (!written("bar_line")) {
    t->bar_line = !t->panel_hairline              ? BarLine::kNone
                  : t->theme == Theme::kPrism     ? BarLine::kSpectrum
                  : t->theme == Theme::kEclipse   ? BarLine::kAccent
                                                  : BarLine::kNone;
  }
  if (s.bar_line) {
    t->bar_line = *s.bar_line;
    if (t->bar_line == BarLine::kColors) t->bar_line_colors = s.bar_line_colors;
  }
  if (s.bar_line_edge) t->bar_line_edge = *s.bar_line_edge;
  // "colors" with no colour to draw (none written, or the look has colours of its own): the accent.
  if (t->bar_line == BarLine::kColors && t->bar_line_colors.count == 0) t->bar_line = BarLine::kAccent;
  if (t->bar_line == BarLine::kAccent) t->bar_line_colors = {{t->accent}, 1};
  if (t->bar_line == BarLine::kSpectrum) t->bar_line_colors = SpectrumLineColors(t->theme == Theme::kPrism ? s.prism_mode : AppearanceMode::kSpectrum);

  // The outline.
  if (s.bar_border) {
    t->bar_outline_chosen = *s.bar_border == kBarBorderAccent ? t->accent : *s.bar_border;
    // A Space that picks a border has one, also where its theme draws none.
    if (t->bar_outline_width == 0) t->bar_outline_width = ThemeTokens().bar_outline_width;
  } else if (!s.custom1) {
    t->bar_outline_chosen = WrittenBarOutline(data, t->dark);
  }
  SettleBarOutline(t);
}

ThemeRef::ThemeRef() = default;
ThemeRef::ThemeRef(Theme built_in) : id(ThemeId(built_in)), rules(built_in) {}
ThemeRef::ThemeRef(std::string own_id, Theme own_rules, std::string own_name)
    : id(std::move(own_id)), rules(own_rules), name(std::move(own_name)) {}
ThemeRef::ThemeRef(const ThemeRef&) = default;
ThemeRef::ThemeRef(ThemeRef&&) = default;
ThemeRef& ThemeRef::operator=(const ThemeRef&) = default;
ThemeRef& ThemeRef::operator=(ThemeRef&&) = default;
ThemeRef::~ThemeRef() = default;

const ThemeDefinition& ThemeData(Theme theme) {
  // The palette rules have no theme of their own: nothing but a name.
  if (theme == Theme::kPalette) {
    static const base::NoDestructor<ThemeDefinition> none([] {
      ThemeDefinition data;
      data.name = BuiltInName(Theme::kPalette);
      data.shade_label = base::UTF8ToUTF16(std::string(config::kPaletteShadeLabel));
      return data;
    }());
    return *none;
  }
  const ThemeCatalog* catalog = g_catalog.load(std::memory_order_acquire);
  if (!catalog) {
    static const base::NoDestructor<ThemeCatalog> unread(UnreadThemeCatalog());
    catalog = unread.get();
  }
  return (*catalog)[static_cast<size_t>(theme)];
}

const ThemePreset& FallbackThemePreset(Theme theme) {
  // Neutral greys, each readable on its rule set's surfaces.
  static const base::NoDestructor<ThemePreset> afterglow(
      ThemePreset{std::string(), std::u16string(), PrismRGB(0xDA, 0xDB, 0xDF), PrismRGB(0xC9, 0xCB, 0xD2), PrismRGB(0x55, 0x59, 0x6A)});
  static const base::NoDestructor<ThemePreset> light(ThemePreset{std::string(), std::u16string(), PrismRGB(0x55, 0x59, 0x6A), 0, 0});
  static const base::NoDestructor<ThemePreset> black(ThemePreset{std::string(), std::u16string(), PrismRGB(0xF2, 0xF2, 0xF2), 0, 0});
  static const base::NoDestructor<ThemePreset> tint(
      ThemePreset{std::string(), std::u16string(), PrismRGB(0x8C, 0x8F, 0x96), 0, PrismRGB(0x6B, 0x73, 0x80)});
  switch (theme) {
    case Theme::kPalette:
    case Theme::kLumen: return *light;
    case Theme::kEclipse: return *black;
    case Theme::kMeridian: return *tint;
    case Theme::kPrism:
    case Theme::kAfterglow: break;
  }
  return *afterglow;
}

}  // namespace crescent
