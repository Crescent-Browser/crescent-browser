// Copyright 2026 Crescent Authors. MIT License.
// The Theme section of a Profile's page in Settings (issue #281): its cards, its shade dots, what pressing one does, and the colours of a look being edited
// (shared with the Space theme editor). Pure: it reads and writes the Profile's theme prefs and nothing else. Tested in settings_actions_smoke. The colours
// being edited, with their Undo, are crescent/profile_look.h's.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "crescent/look_history.h"
#include "crescent/theme_save.h"
#include "crescent/themes.h"
#include "ui/gfx/color_utils.h"

namespace crescent {

// --- the colours of a look ------------------------------------------------------

// Which rules draw with colours the person picks: all but Prism. Afterglow takes up to three, the others one.
inline bool RulesTakePickedColours(Theme rules) {
  return rules != Theme::kPrism;
}
// Which rules paint grain and glow outside a Space's own look.
inline bool RulesUseGrainAndGlow(Theme rules) {
  return rules == Theme::kAfterglow || rules == Theme::kPalette;
}

inline PrismColor PrimaryColor(const ThemeSettings& s) {
  if (s.custom1) return *s.custom1;
  return ThemePresets(s.theme).empty() ? ResolveTheme(s, true).accent : ThemePresetInEffect(s.theme, s.preset).primary;
}
// Afterglow blends two colours; the others use one.
inline std::optional<PrismColor> SecondaryColor(const ThemeSettings& s) {
  if (s.theme.rules != Theme::kAfterglow) return std::nullopt;
  if (s.custom2) return s.custom2;
  if (s.custom1) return std::nullopt;
  return ThemePresetInEffect(s.theme, s.preset).secondary;
}
// A third colour, in the middle of the sidebar: only beside a second.
inline std::optional<PrismColor> TertiaryColor(const ThemeSettings& s) {
  if (!SecondaryColor(s)) return std::nullopt;
  if (s.custom2 && s.custom3) return s.custom3;
  if (s.custom1) return std::nullopt;
  const PrismColor shade = ThemePresetInEffect(s.theme, s.preset).tertiary;
  return shade ? std::optional<PrismColor>(shade) : std::nullopt;
}
inline int ColourCount(const ThemeSettings& s) {
  return TertiaryColor(s) ? 3 : SecondaryColor(s) ? 2 : 1;
}

// How far round the wheel from the first colour a colour that is added starts: the second one way, the third the other.
inline constexpr double kColourStep = 0.12;
// A colour `turn` of the way round the wheel from `first`.
inline PrismColor Turned(PrismColor first, double turn) {
  color_utils::HSL hsl;
  color_utils::SkColorToHSL(first, &hsl);
  hsl.h = std::fmod(hsl.h + turn + 1.0, 1.0);
  return color_utils::HSLToSkColor(hsl, 0xFF);
}

// `look` with picked colours. Rules that take none (Prism) become Afterglow.
inline ThemeSettings WithColours(ThemeSettings look, PrismColor first, std::optional<PrismColor> second, std::optional<PrismColor> third) {
  if (!RulesTakePickedColours(look.theme.rules)) look.ChangeThemeKeepingLook(Theme::kAfterglow);
  look.custom1 = first;
  look.custom2 = second;
  look.custom3 = third;
  return look;
}

// `look` with `count` (1, 2 or 3) colours: those it has are kept and a missing one is a little round the wheel. Only Afterglow rules blend, so more than one colour
// on other rules makes the look Afterglow; its scheme, grain, glow and texture stay as they show. Both editors ask this.
inline ThemeSettings ColoursForCount(ThemeSettings look, int count) {
  if (count < 1 || count > 3 || count == ColourCount(look)) return look;
  const PrismColor first = PrimaryColor(look);
  std::optional<PrismColor> second, third;
  if (count >= 2) second = SecondaryColor(look).value_or(Turned(first, kColourStep));
  if (count == 3) third = TertiaryColor(look).value_or(Turned(first, -kColourStep));
  if (count > 1 && look.theme.rules != Theme::kAfterglow) {
    look.ChangeThemeKeepingLook(Theme::kAfterglow);
    look.preset.clear();  // another theme's shade means nothing here
  }
  return WithColours(std::move(look), first, second, third);
}

// --- the Profile's theme ----------------------------------------------------------

// What picked colours are put on: the Profile's theme where its rules take them, else Afterglow as the Profile has it.
inline ThemeSettings ProfileColourBase(const PrefService* prefs) {
  const ThemeSettings current = ReadThemeSettings(prefs);
  return RulesTakePickedColours(current.theme.rules) ? current : ReadThemeSettings(prefs, Theme::kAfterglow);
}

// `count` colours for the Profile's look `from`: always that many, from the look on screen (ColoursForCount). Where that moves the Profile to Afterglow, colours
// picked on Afterglow before are replaced; the popover's Undo, and the remembered Custom dot, give them back.
inline ThemeSettings ProfileColoursForCount(const PrefService* prefs, const ThemeSettings& from, int count) {
  return ColoursForCount(from, count);
}

// Shuffle on a Profile's page: new colours, and new grain and glow where the rules paint them. The texture stays: it has a row of its own.
inline ThemeSettings ShuffledProfileLook(const ThemeSettings& look, uint64_t seed) {
  ThemeSettings next = ShuffledLook(look, seed);
  if (next.theme.id == look.theme.id) {
    next.chosen_texture = look.chosen_texture;
  } else {
    next.SetTexture(look.texture());
  }
  // Rules that paint neither are the ones that kept their theme.
  if (!RulesUseGrainAndGlow(next.theme.rules)) {
    next.chosen_grain = look.chosen_grain;
    next.chosen_glow = look.chosen_glow;
  }
  return next;
}

// The shade `id` of the look's theme, in place of picked colours.
inline ThemeSettings WithShade(ThemeSettings look, const std::string& id) {
  look.preset = StoredShade(look.theme, id);
  look.custom1.reset();
  look.custom2.reset();
  look.custom3.reset();
  return look;
}

// Pressing a card: the theme as the Profile last tuned it. Nothing where it is the Profile's already.
inline bool ChooseProfileTheme(PrefService* prefs, const ThemeRef& theme) {
  return ThemePrefsWritable(prefs) && ReadTheme(prefs).id != theme.id && WriteThemeSettings(prefs, ReadThemeSettings(prefs, theme));
}
// Pressing a dot that is not the selected one.
inline bool ChooseProfileShade(PrefService* prefs, const std::string& id) {
  return ThemePrefsWritable(prefs) && WriteThemeSettings(prefs, WithShade(ReadThemeSettings(prefs), id));
}

// --- colours picked before ------------------------------------------------------

struct PickedColours {
  PrismColor first = 0;
  std::optional<PrismColor> second, third;
  bool operator==(const PickedColours&) const = default;
};

// The colours a Profile last picked on each theme, so that choosing a shade does not lose them. One belongs to a Settings window and lasts as long as it: kept in
// memory, never written.
class PickedColourMemory {
 public:
  PickedColourMemory();
  ~PickedColourMemory();
  // Takes note of a look of the Profile's, where it has picked colours.
  void Note(const ThemeSettings& look) {
    if (look.custom1) by_theme_[look.theme.id] = PickedColours{*look.custom1, look.custom2, look.custom3};
  }
  std::optional<PickedColours> Find(const std::string& theme) const {
    const auto found = by_theme_.find(theme);
    return found == by_theme_.end() ? std::nullopt : std::optional<PickedColours>(found->second);
  }

 private:
  std::map<std::string, PickedColours> by_theme_;
};
inline PickedColourMemory::PickedColourMemory() = default;
inline PickedColourMemory::~PickedColourMemory() = default;

// Pressing the dot of colours picked before.
inline bool ChooseProfileColours(PrefService* prefs, const PickedColours& colours) {
  return ThemePrefsWritable(prefs) &&
         WriteThemeSettings(prefs, WithColours(ReadThemeSettings(prefs), colours.first, colours.second, colours.third));
}

// --- the options under the cards ------------------------------------------------

// The Appearance pop-up: the theme's own (or the system's), light, dark.
inline bool ChooseProfileScheme(PrefService* prefs, size_t index) {
  if (!ThemePrefsWritable(prefs)) return false;
  ThemeSettings settings = ReadThemeSettings(prefs);
  settings.SetScheme(index == 1 ? ThemeScheme::kLight : index == 2 ? ThemeScheme::kDark : ThemeScheme::kAuto);
  return WriteThemeSettings(prefs, settings);
}

// --- the texture of a look (both editors) ---------------------------------------

// A texture as it is offered: none is "Theme's own", which stores nothing, so the look follows the theme's file. SidebarTexture::kTheme is "None", the surface of
// the theme's rules with nothing over it: apart from "Theme's own" only where the file names a texture, or where it is set and the file is not known here.
using TextureChoice = std::optional<SidebarTexture>;
inline std::vector<TextureChoice> TextureChoices(const ThemeSettings& look) {
  const bool none = ThemeData(look.theme).texture != SidebarTexture::kTheme ||
                    (!look.KnowsThemeOwn() && look.chosen_texture == SidebarTexture::kTheme);
  std::vector<TextureChoice> choices = {std::nullopt};
  for (SidebarTexture texture : kAllSidebarTextures)
    if (texture != SidebarTexture::kTheme || none) choices.emplace_back(texture);
  return choices;
}
// The selected one: what is set, "Theme's own" where nothing is (or where what is set draws the same and is not offered apart).
inline size_t TextureChoiceIndex(const ThemeSettings& look) {
  const std::vector<TextureChoice> choices = TextureChoices(look);
  const auto found = std::ranges::find(choices, look.chosen_texture);
  return found == choices.end() ? 0 : static_cast<size_t>(found - choices.begin());
}
inline ThemeSettings WithTexture(ThemeSettings look, TextureChoice choice) {
  if (choice) {
    look.SetTexture(*choice);
  } else {
    look.chosen_texture.reset();
  }
  return look;
}
// The word for a choice, under its tile in the Space theme editor.
inline std::u16string TextureTileName(TextureChoice choice) {
  if (!choice) return u"Theme";
  return *choice == SidebarTexture::kTheme ? u"None" : SidebarTextureName(*choice);
}
// "Theme's own", with the texture the file names, where it names one.
inline std::u16string ThemeOwnTextureName(const ThemeSettings& look) {
  const SidebarTexture own = ThemeData(look.theme).texture;
  std::u16string name = u"Theme's own";
  if (look.KnowsThemeOwn() && own != SidebarTexture::kTheme) name += u" (" + std::u16string(SidebarTextureName(own)) + u")";
  return name;
}

// The Texture pop-up, in the order of TextureChoices.
inline std::vector<std::u16string> ProfileTextureNames(const ThemeSettings& look) {
  std::vector<std::u16string> names;
  for (const TextureChoice& choice : TextureChoices(look)) names.push_back(choice ? TextureTileName(choice) : ThemeOwnTextureName(look));
  return names;
}
inline bool ChooseProfileTexture(PrefService* prefs, size_t index) {
  if (!ThemePrefsWritable(prefs)) return false;
  const ThemeSettings current = ReadThemeSettings(prefs);
  const std::vector<TextureChoice> choices = TextureChoices(current);
  return index < choices.size() && WriteThemeSettings(prefs, WithTexture(current, choices[index]));
}

// What the section is built from. While this stays as it is, a change of the Profile's theme (grain, glow, a colour being dragged) only repaints the section,
// so the control in use keeps keyboard focus and a screen reader's place. The catalog of themes is apart: reading it again always rebuilds.
struct ThemeSectionShape {
  std::string theme;
  std::u16string name;
  Theme rules = Theme::kPrism;
  std::string preset;
  bool picked = false;
  bool remembered = false;  // a dot for colours picked before
  int colours = 1;
  ThemeScheme scheme = ThemeScheme::kAuto;
  AppearanceMode mode = AppearanceMode::kSpectrum;
  TextureChoice texture;  // what is set
  SidebarTexture theme_texture = SidebarTexture::kTheme;  // what the theme's file says
  bool missing = false;
  std::u16string problem;  // the line for a theme whose last good version is in use (config::KeptThemeLine); the view sets it
  std::set<std::string> synced;  // the themes theme sync keeps the same on the person's computers, which the cards tag; the view sets it
  bool writable = false;
  bool dark = false;  // the cards' pictures
  bool operator==(const ThemeSectionShape&) const = default;
};
inline ThemeSectionShape ShapeOfThemeSection(const ThemeSettings& current, bool writable, bool dark, bool remembered) {
  ThemeSectionShape shape;
  shape.theme = current.theme.id;
  shape.name = ThemeName(current.theme);
  shape.rules = current.theme.rules;
  shape.preset = current.preset;
  shape.picked = current.custom1.has_value();
  shape.remembered = !shape.picked && remembered;
  shape.colours = ColourCount(current);
  shape.scheme = current.scheme();
  shape.mode = current.prism_mode;
  shape.texture = current.chosen_texture;
  shape.theme_texture = ThemeData(current.theme).texture;
  shape.missing = ThemeMissing(current.theme);
  shape.writable = writable;
  shape.dark = dark;
  return shape;
}

// The Profile takes a theme that was just saved from its look (Save as Theme…).
inline bool UseSavedThemeForProfile(PrefService* prefs, const ThemeRef& saved) {
  return ThemePrefsWritable(prefs) && WriteThemeSettings(prefs, SavedThemeLook(saved, ReadThemeSettings(prefs)));
}

// --- the cards --------------------------------------------------------------------

inline constexpr char16_t kCustomThemeCardName[] = u"Custom theme…";

// The small tag in a card's corner: whose theme it is. `synced`: the person's own that are kept the same on their computers (theme_sync_browser.h).
inline std::u16string ThemeCardTag(const ThemeRef& theme, const std::set<std::string>& synced = {}) {
  if (theme.built_in() || theme.id == config::kOmarchyThemeId) return std::u16string();
  return synced.count(theme.id) ? std::u16string(u"synced") : std::u16string(u"yours");
}

struct ThemeCardChoice {
  ThemeRef theme;
  std::u16string name;             // under the picture
  std::u16string accessible_name;  // "Use <name>", or "Custom theme…"
  std::u16string tag;
  bool selected = false;
  bool custom = false;  // the last card: colours of one's own, not a theme
};

// The five built-in themes, Follow Omarchy where there is one, the person's own by name, then Custom…. A theme that never loaded has no card, and none is
// selected while the Profile's theme is not on this computer.
inline std::vector<ThemeCardChoice> ProfileThemeCards(const ThemeSettings& current, const std::set<std::string>& synced = {}) {
  std::vector<ThemeCardChoice> cards;
  for (const ThemeRef& theme : ThemesInPickerOrder()) {
    ThemeCardChoice card;
    card.theme = theme;
    card.name = ThemeName(theme);
    card.accessible_name = u"Use " + card.name;
    card.tag = ThemeCardTag(theme, synced);
    card.selected = theme.id == current.theme.id;
    cards.push_back(std::move(card));
  }
  ThemeCardChoice custom;
  custom.name = u"Custom…";
  custom.accessible_name = kCustomThemeCardName;
  custom.custom = true;
  cards.push_back(std::move(custom));
  return cards;
}

// What a card's picture shows: the theme as its file gives it, in its default shade.
inline ThemeSettings ThemeCardLook(const ThemeRef& theme, AppearanceMode prism_mode) {
  ThemeSettings look = DefaultThemeSettings(theme);
  look.prism_mode = prism_mode;
  return look;
}

// The cards' pictures as drawn so far, so that building the section again draws none twice. A theme file that changes drops that theme's only; a theme based
// on it changes with it and is named by ChangedUserThemes too.
template <typename Picture>
class ThemeCardPictures {
 public:
  template <typename Draw>
  const Picture& Get(const ThemeRef& theme, AppearanceMode mode, bool dark, Draw draw) {
    const std::pair<std::string, std::string> key(theme.id, std::string(dark ? "dark/" : "light/") + AppearanceModeName(mode));
    auto found = pictures_.find(key);
    if (found == pictures_.end()) found = pictures_.emplace(key, draw()).first;
    return found->second;
  }
  void Drop(base::span<const std::string> themes) {
    std::erase_if(pictures_, [&](const auto& each) { return std::find(themes.begin(), themes.end(), each.first.first) != themes.end(); });
  }

 private:
  std::map<std::pair<std::string, std::string>, Picture> pictures_;  // by theme id, then mode
};

// --- the shade dots -----------------------------------------------------------------

inline constexpr char16_t kEditColoursAction[] = u"Edit colours…";

enum class ShadeDotKind {
  kShade,   // one of the theme's shades
  kPicked,  // the colours the Profile picked
  kAdd,     // "+"
};

struct ShadeDot {
  ShadeDotKind kind = ShadeDotKind::kShade;
  std::string preset;  // kShade
  std::u16string name;
  std::u16string accessible_name;
  std::vector<PrismColor> colours;  // as the sidebar runs: top, middle, bottom
  bool selected = false;
};

enum class ShadeDotPress { kChoose, kEdit };
// Pressing the selected dot (or "+") edits colours; pressing another chooses it.
inline ShadeDotPress PressOf(const ShadeDot& dot) {
  return dot.selected || dot.kind == ShadeDotKind::kAdd ? ShadeDotPress::kEdit : ShadeDotPress::kChoose;
}

// The theme's shades in order, the picked colours (if any) and "+". Where a shade is chosen, the colours picked before (`remembered`) keep their dot, unselected.
// None for Prism rules, which have a colour mode instead. A theme that is not on this computer has no shades to offer.
inline std::vector<ShadeDot> ProfileShadeDots(const ThemeSettings& current,
                                              const std::optional<PickedColours>& remembered = std::nullopt) {
  std::vector<ShadeDot> dots;
  if (!RulesTakePickedColours(current.theme.rules)) return dots;
  const std::u16string label = ThemePresetLabel(current.theme).empty() ? std::u16string(u"Colour") : ThemePresetLabel(current.theme);
  auto add = [&](ShadeDot dot) {
    dot.accessible_name = label + u": " + dot.name;
    dots.push_back(std::move(dot));
  };
  if (!ThemeMissing(current.theme)) {
    const std::string chosen = ThemePresetInEffect(current.theme, current.preset).id;
    for (const ThemePreset& preset : ThemePresets(current.theme)) {
      ShadeDot dot;
      dot.preset = preset.id;
      dot.name = preset.name;
      // Choosing it follows Omarchy's accent, whatever hue that is then (StoredShade).
      if (current.theme.id == config::kOmarchyThemeId && preset.id == DefaultThemePreset(current.theme).id) dot.name += u" (accent)";
      dot.colours = {preset.primary};
      if (current.theme.rules == Theme::kAfterglow) {
        if (preset.tertiary) dot.colours.push_back(preset.tertiary);
        if (preset.secondary) dot.colours.push_back(preset.secondary);
      }
      dot.selected = !current.custom1 && preset.id == chosen;
      add(std::move(dot));
    }
  }
  if (current.custom1 || remembered) {
    ThemeSettings picked = current;
    if (!current.custom1) picked = WithColours(current, remembered->first, remembered->second, remembered->third);
    ShadeDot dot;
    dot.kind = ShadeDotKind::kPicked;
    dot.name = u"Custom";
    dot.colours = {*picked.custom1};
    if (const auto third = TertiaryColor(picked)) dot.colours.push_back(*third);
    if (const auto second = SecondaryColor(picked)) dot.colours.push_back(*second);
    dot.selected = current.custom1.has_value();
    add(std::move(dot));
  }
  ShadeDot plus;
  plus.kind = ShadeDotKind::kAdd;
  plus.name = u"Pick colours";
  add(std::move(plus));
  return dots;
}

// --- the keyboard ---------------------------------------------------------------

// Where an arrow key goes from the item `at` of `count`, `per_line` to a line: `across` is -1 or 1 for Left and Right, `down` for Up and Down. `end_aligned`: a
// last line that is not full sits at the end of the row (the dots), so its columns are the later ones.
inline int GridStep(int at, int count, int per_line, int across, int down, bool end_aligned) {
  if (across) return at + across >= 0 && at + across < count ? at + across : at;
  const int line = at / per_line;
  const int to = line + down;
  if (to < 0 || to >= (count + per_line - 1) / per_line) return at;
  auto held = [&](int of) { return std::min(per_line, count - of * per_line); };
  auto before = [&](int of) { return end_aligned ? per_line - held(of) : 0; };  // empty columns ahead of a line
  const int column = at - line * per_line + before(line);
  return to * per_line + std::clamp(column - before(to), 0, held(to) - 1);
}

enum class ThemeFocusTarget { kSelectedDot, kPlusDot, kCustomCard, kSelectedCard };
// Where keyboard focus goes once the colours close: the first of these there is. The control that opened them; else the selected dot, the selected card, and "+"
// (a theme that is not on this computer has neither of the two).
inline std::vector<ThemeFocusTarget> FocusAfterColours(ThemeFocusTarget opener) {
  return {opener, ThemeFocusTarget::kSelectedDot, ThemeFocusTarget::kSelectedCard, ThemeFocusTarget::kPlusDot};
}

}  // namespace crescent
