// Copyright 2026 Crescent Authors. MIT License.
// A person's own themes (issue #281, PR 2a), all with temporary folders:
//   * the browser's startup reads <config folder>/themes after the shipped themes, and the catalog, the resolved tokens, config-status.json and the Settings
//     line say what each folder gave;
//   * [tokens] apply over the rules, never over a Space's texture, grain and glow, and never past a contrast rule;
//   * a Profile or Space naming a theme this computer does not have draws the stored rules' theme and keeps what is stored, through the theme editor's saves
//     and Undo;
//   * the pickers list the five, then the person's own by name.
// The built-in themes' own oracles are theme_files_smoke's.
#include <algorithm>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/run_loop.h"
#include "base/strings/utf_string_conversions.h"
#include "base/synchronization/atomic_flag.h"
#include "base/task/sequenced_task_runner.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/config_service.h"
#include "crescent/crescent_export.h"
#include "crescent/look_history.h"
#include "crescent/onboarding_spaces.h"
#include "crescent/theme_files.h"
#include "crescent/theme_mixer.h"
#include "crescent/theme_test_support.h"
#include "crescent/themes.h"

#if BUILDFLAG(IS_POSIX)
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

using crescent::PrismColor;
using crescent::PrismRGB;
using crescent::Theme;
using crescent::ThemeRef;
using crescent::ThemeSettings;
using crescent::ThemeTokens;
namespace themecolor = crescent::themecolor;

int checks = 0;
int failures = 0;
void Require(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAIL " << what << "\n";
  }
}

std::string Json(const base::DictValue& dict) {
  std::string out;
  base::JSONWriter::Write(dict, &out);
  return out;
}

// A temporary config folder.
struct Folder {
  Folder() { Require(dir.CreateUniqueTempDir(), "temp dir"); }
  base::FilePath Config() const { return dir.GetPath().AppendASCII("config"); }
  base::FilePath Theme(const std::string& id) const { return Config().AppendASCII("themes").AppendASCII(id); }
  void Write(const std::string& id, const std::string& text, const char* file = "crescent.toml") const {
    base::CreateDirectory(Theme(id));
    Require(base::WriteFile(Theme(id).AppendASCII(file), text), "write " + id);
  }
  base::ScopedTempDir dir;
};

// The colours of a palette theme.
constexpr char kColours[] = "background = \"#0f1216\"\nforeground = \"#d8dee9\"\naccent = \"#5B8FD6\"\n";

// The themes of the main test: each of the cases a person can run into.
void WriteThemes(const Folder& folder) {
  // The manual's example: Afterglow with one new shade.
  folder.Write("harbor",
               "name = \"Harbor\"\nbase = \"afterglow\"\n\n[shades.storm]\nname = \"Storm\"\nprimary = \"#5F7894\"\nsecondary = \"#2B3A4C\"\n"
               "accent = \"#5B8FD6\"\n");
  folder.Write("night",
               "name = \"night shift\"\nsummary = \"Meridian after dark\"\nrules = \"meridian\"\nshade_label = \"Lamp\"\n"
               "[shades.lamp]\nname = \"Lamp\"\nprimary = \"#5F7894\"\naccent = \"#FFB547\"\n"
               "[tokens]\ncontent_radius = 6\n[tokens.dark]\naccent = \"#112233\"\nframe = \"#101822\"\n");
  // A chain: harbor-two → harbor → afterglow.
  folder.Write("harbor-two", "name = \"Harbor Two\"\nbase = \"harbor\"\ndefault_shade = \"storm\"\ngrain = 10\n");
  folder.Write("broken", "name = \"Broken\"\nrules = \"lumen\"\n[shades.a\n");
  folder.Write("afterglow", "name = \"Mine\"\nrules = \"lumen\"\n[shades.a]\nprimary = \"#102030\"\n");
  folder.Write("Bad Name", "name = \"x\"\nrules = \"lumen\"\n");
  // Eclipse rules with a shade called pixel: Pixel's surfaces belong to the shipped file alone.
  folder.Write("dots", "name = \"Dots\"\nrules = \"eclipse\"\n[shades.pixel]\nname = \"Pixel\"\nprimary = \"#44F28A\"\n");
  // A mistake that leaves the theme usable.
  folder.Write("smudge",
               "name = \"Smudge\"\nrules = \"lumen\"\n[shades.good]\nprimary = \"#0A72E8\"\n[shades.bad]\nprimary = \"blue\"\n"
               "[tokens]\nsidebar_fill = \"facets\"\nnonsense = 1\n");
  folder.Write("palette-only", "accent = \"#102030\"\n", "colors.toml");
}

const crescent::config::ThemeStatus* StatusOf(const std::vector<crescent::config::ThemeStatus>& statuses, const std::string& id, bool user) {
  for (const auto& status : statuses)
    if (status.id == id && status.user == user) return &status;
  return nullptr;
}

ThemeRef Ref(const std::string& id) {
  const crescent::UserTheme* own = crescent::FindUserTheme(id);
  Require(own != nullptr, id + " is loaded");
  return own ? own->Ref() : ThemeRef(Theme::kPrism);
}

ThemeTokens Resolve(const ThemeRef& theme, bool dark, const std::string& preset = std::string()) {
  ThemeSettings s = crescent::DefaultThemeSettings(theme);
  s.preset = preset;
  s.chosen_scheme = dark ? crescent::ThemeScheme::kDark : crescent::ThemeScheme::kLight;
  return crescent::ResolveTheme(s, dark);
}

std::vector<std::string> ShadeIds(const ThemeRef& theme) {
  std::vector<std::string> ids;
  for (const auto& preset : crescent::ThemePresets(theme)) ids.push_back(preset.id);
  return ids;
}

void Catalog() {
  std::vector<std::string> loaded;
  for (const auto& theme : crescent::UserThemes()) loaded.push_back(theme.id);
  Require(loaded == std::vector<std::string>{"dots", "harbor", "harbor-two", "night", "smudge"}, "the themes that loaded, and no others");

  const ThemeRef harbor = Ref("harbor");
  Require(harbor.rules == Theme::kAfterglow && !harbor.built_in() && harbor.name == "Harbor", "Harbor runs on Afterglow's rules");
  Require(crescent::ThemeName(harbor) == u"Harbor" && crescent::ThemeSummary(harbor).empty(), "its own name; a summary is not inherited");
  Require(crescent::ThemePresetLabel(harbor) == u"Space colour", "the base's picker label");
  Require(ShadeIds(harbor) == std::vector<std::string>{"sage", "dusk", "tide", "rose", "graphite", "aurora", "storm"}, "the base's shades, then its own");
  Require(crescent::DefaultThemePreset(harbor).id == "sage", "the first shade is the default");
  const ThemeTokens storm = Resolve(harbor, true, "storm");
  Require(storm.theme == Theme::kAfterglow && storm.toolbar_style == crescent::ToolbarStyle::kHidden && storm.accent != Resolve(Theme::kAfterglow, true, "sage").accent,
          "Storm is drawn by Afterglow's rules");
  for (const char* shade : {"sage", "dusk", "tide"}) {
    for (bool dark : {false, true}) {
      const ThemeTokens own = Resolve(harbor, dark, shade), built_in = Resolve(Theme::kAfterglow, dark, shade);
      Require(own.sidebar_top == built_in.sidebar_top && own.accent == built_in.accent && own.text == built_in.text && own.panel == built_in.panel,
              std::string("an inherited shade looks as the base's: ") + shade);
    }
  }

  const ThemeRef two = Ref("harbor-two");
  Require(two.rules == Theme::kAfterglow && ShadeIds(two) == ShadeIds(harbor), "a chain of two inherits both");
  Require(crescent::DefaultThemePreset(two).id == "storm" && crescent::DefaultThemeSettings(two).grain() == 10 && crescent::DefaultThemeSettings(two).glow() == 35,
          "its own default shade and grain, the shipped glow");
  Require(Resolve(two, true).accent == Resolve(harbor, true, "storm").accent, "nothing chosen draws the default shade");
  Require(Resolve(two, true, "gone").accent == Resolve(two, true).accent, "so does a shade that is not there");

  const ThemeRef night = Ref("night");
  const ThemeTokens dark = Resolve(night, true), light = Resolve(night, false);
  Require(dark.accent == 0xFF112233u && dark.frame == 0xFF101822u, "[tokens.dark] sets the dark window's colours");
  Require(light.accent != 0xFF112233u, "and leaves the light window alone");
  Require(light.frame != 0xFF101822u, "no dark frame in the light window");
  Require(dark.content_radius == 6 && light.content_radius == 6, "[tokens] applies to both");
  Require(crescent::ThemePresetLabel(night) == u"Lamp" && crescent::ThemeSummary(night) == u"Meridian after dark", "its label and summary");

  const ThemeRef dots = Ref("dots");
  const ThemeTokens own_pixel = Resolve(dots, true, "pixel"), shipped_pixel = Resolve(Theme::kEclipse, true, "pixel");
  Require(shipped_pixel.sidebar_top == 0xFF141621u, "the shipped Pixel shade has its surfaces");
  Require(own_pixel.sidebar_top == 0xFF000000u && own_pixel.frame == 0xFF000000u && own_pixel.accent == shipped_pixel.accent,
          "a theme of one's own with a pixel shade is plain Eclipse in that colour");

  const ThemeRef smudge = Ref("smudge");
  Require(ShadeIds(smudge) == std::vector<std::string>{"good"}, "the bad shade is left out");
  Require(Resolve(smudge, true).sidebar_fill == Resolve(Theme::kLumen, true, "blue").sidebar_fill, "a refused token changes nothing");

  Require(crescent::ThemePresets(Theme::kAfterglow).size() == 6 && crescent::ThemeName(Theme::kAfterglow) == u"Afterglow",
          "a folder with a built-in name changes nothing");
}

void Statuses(const std::vector<crescent::config::ThemeStatus>& statuses) {
  auto error = [&](const std::string& id) {
    const auto* status = StatusOf(statuses, id, true);
    Require(status != nullptr, id + " has a status");
    return status ? status->error : std::string();
  };
  for (const char* id : {"harbor", "harbor-two", "night", "dots", "smudge"}) Require(error(id).empty(), std::string(id) + " loaded: " + error(id));
  Require(error("broken").rfind("line 3: ", 0) == 0, "a file that does not parse, with its line: " + error("broken"));
  Require(error("afterglow").find("copy the folder under a new name") != std::string::npos, "a reserved name: " + error("afterglow"));
  Require(!error("Bad Name").empty(), "a name that is no id");
  Require(error("palette-only") == "its colors.toml has no background colour", "colours without a background: " + error("palette-only"));
  const auto* two = StatusOf(statuses, "harbor-two", true);
  Require(two && two->base == std::vector<std::string>{"harbor", "afterglow"}, "the base chain, nearest first");
  const auto* smudge = StatusOf(statuses, "smudge", true);
  Require(smudge && smudge->warnings.size() >= 3, "the shade and both tokens are warned about");
  const auto* harbor = StatusOf(statuses, "harbor", true);
  Require(harbor && harbor->warnings.empty() && harbor->base == std::vector<std::string>{"afterglow"}, "Harbor is clean");
}

void Pickers() {
  std::vector<std::string> ids;
  for (const ThemeRef& theme : crescent::ThemesInPickerOrder()) ids.push_back(theme.id);
  Require(ids == std::vector<std::string>{"prism", "afterglow", "lumen", "eclipse", "meridian", "dots", "harbor", "harbor-two", "night", "smudge"},
          "the five, then the person's own by name, ignoring case");
  std::vector<std::u16string> names;
  size_t built_in = 0, own = 0;
  for (const auto& swatch : crescent::ThemeSwatches()) {
    if (swatch.theme.built_in()) {
      Require(own == 0, "built-in tiles come first");
      ++built_in;
    } else {
      ++own;
      names.push_back(swatch.name);
    }
  }
  Require(built_in == 1 + 6 + 4 + 5 + 4, "one tile for Prism and one for each built-in shade");
  Require(own == 1 + 7 + 7 + 1 + 1, "one for each shade of the person's themes");
  Require(!names.empty() && names.front() == u"Dots · Pixel", "named theme and shade");
}

// A theme of one's own as the Profile's theme and a Space's look: stored, read back, painted, shuffled, exported.
void Chosen() {
  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterStringPref(crescent::kThemePref, "prism");
  prefs.registry()->RegisterDictionaryPref(crescent::kThemeOptionsPref);
  prefs.registry()->RegisterStringPref(crescent::kAppearanceModePref, "spectrum");
  ThemeSettings s = crescent::DefaultThemeSettings(Ref("harbor"));
  s.preset = "storm";
  Require(crescent::WriteThemeSettings(&prefs, s), "written");
  Require(prefs.GetString(crescent::kThemePref) == "harbor", "the pref holds the folder name");
  const auto* stored = prefs.GetDict(crescent::kThemeOptionsPref).FindDict("harbor");
  Require(stored && stored->FindString("rules") && *stored->FindString("rules") == "afterglow" && stored->FindString("name") &&
              *stored->FindString("name") == "Harbor",
          "with its rules and name");
  // What the theme-changed hook is given (theme_apply.cc ThemeShownForHooks).
  Require(crescent::ReadThemeSettings(&prefs).theme.id == "harbor", "the id the hook gets");

  base::DictValue space;
  space.Set("look", crescent::SpaceLookDict(s));
  const auto look = crescent::SpaceLookSettings(space, crescent::AppearanceMode::kSpectrum);
  Require(look && look->theme.id == "harbor" && look->preset == "storm" && look->theme.rules == Theme::kAfterglow, "a Space's look round-trips");

  // Two themes with the same colours still get their own seeds, so switching between them repaints.
  const ThemeSettings harbor = crescent::DefaultThemeSettings(Ref("harbor"));
  const ThemeSettings afterglow = crescent::DefaultThemeSettings(Theme::kAfterglow);
  const uint32_t one = crescent::RegisterThemeSeed(afterglow), two = crescent::RegisterThemeSeed(harbor);
  Require(one != two, "different seeds");
  Require(crescent::ThemeSettingsForSeed(two) && crescent::ThemeSettingsForSeed(two)->theme.id == "harbor", "the seed gives the theme back");

  // Shuffle stays on a theme of one's own unless its rules are Prism's.
  for (uint64_t seed = 1; seed <= 20; ++seed) {
    const ThemeSettings next = crescent::ShuffledLook(harbor, seed);
    if (next.theme.id != "harbor") {
      Require(false, "Shuffle keeps the theme");
      break;
    }
  }

  Require(!crescent::SpaceLookChoices(Ref("harbor")).empty(), "setup offers its shades");

  const base::DictValue exported = crescent::ExportAppearance(&prefs);
  Require(exported.FindString("theme") && *exported.FindString("theme") == "harbor" && exported.FindDict("options")->FindDict("harbor"), "exported");
  TestingPrefServiceSimple other;
  other.registry()->RegisterStringPref(crescent::kThemePref, "prism");
  other.registry()->RegisterDictionaryPref(crescent::kThemeOptionsPref);
  other.registry()->RegisterStringPref(crescent::kAppearanceModePref, "spectrum");
  // On a computer without it.
  const std::vector<crescent::UserTheme> kept(crescent::UserThemes().begin(), crescent::UserThemes().end());
  crescent::SetUserThemes({});
  Require(crescent::ImportAppearance(&other, exported), "imported where the theme is missing");
  Require(other.GetString(crescent::kThemePref) == "harbor" && crescent::ReadTheme(&other).rules == Theme::kAfterglow &&
              crescent::ReadThemeSettings(&other).preset == "storm",
          "and remembered");
  crescent::SetUserThemes(kept);
}

// A Profile and a Space naming themes this computer does not have.
void Missing() {
  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterStringPref(crescent::kThemePref, "lighthouse");
  base::DictValue lighthouse;
  lighthouse.Set("rules", "meridian");
  lighthouse.Set("name", "Lighthouse");
  lighthouse.Set("preset", "beam");
  lighthouse.Set("grain", 40);
  lighthouse.Set("later", "kept");
  base::DictValue options;
  options.Set("lighthouse", lighthouse.Clone());
  prefs.registry()->RegisterDictionaryPref(crescent::kThemeOptionsPref, std::move(options));
  prefs.registry()->RegisterStringPref(crescent::kAppearanceModePref, "spectrum");

  const ThemeRef theme = crescent::ReadTheme(&prefs);
  Require(theme.id == "lighthouse" && theme.rules == Theme::kMeridian && crescent::ThemeMissing(theme), "read as itself, on its rules");
  Require(crescent::ThemeName(theme) == u"Lighthouse", "called by its stored name");
  ThemeSettings s = crescent::ReadThemeSettings(&prefs);
  Require(s.preset == "beam" && s.grain() == 40, "its options are read");
  for (bool dark : {false, true}) {
    ThemeSettings shown = s;
    shown.chosen_scheme = dark ? crescent::ThemeScheme::kDark : crescent::ThemeScheme::kLight;
    ThemeSettings built_in = crescent::DefaultThemeSettings(Theme::kMeridian);
    built_in.chosen_scheme = shown.scheme();
    built_in.chosen_grain = 40;
    const ThemeTokens a = crescent::ResolveTheme(shown, dark), b = crescent::ResolveTheme(built_in, dark);
    Require(a.sidebar_top == b.sidebar_top && a.accent == b.accent && a.frame == b.frame, "drawn as Meridian in its default shade");
  }
  Require(crescent::WriteThemeSettings(&prefs, s), "writing it again");
  const auto* now = prefs.GetDict(crescent::kThemeOptionsPref).FindDict("lighthouse");
  Require(now && *now == lighthouse && prefs.GetString(crescent::kThemePref) == "lighthouse", "leaves what was stored as it was: " + (now ? Json(*now) : ""));
  s.chosen_grain = 30;
  Require(crescent::WriteThemeSettings(&prefs, s), "a change");
  base::DictValue changed = lighthouse.Clone();
  changed.Set("grain", 30);
  now = prefs.GetDict(crescent::kThemeOptionsPref).FindDict("lighthouse");
  Require(now && *now == changed, "writes only what changed: " + (now ? Json(*now) : ""));

  base::DictValue look = lighthouse.Clone();
  look.Set("theme", "lighthouse");
  base::DictValue space;
  space.Set("look", look.Clone());
  const auto space_look = crescent::SpaceLookSettings(space, crescent::AppearanceMode::kSpectrum);
  Require(space_look && space_look->theme.id == "lighthouse" && space_look->theme.rules == Theme::kMeridian, "a Space keeps its look");
  if (space_look) {
    const base::DictValue again = crescent::SpaceLookDict(*space_look, &look);
    Require(again == look, "and writes it back unchanged: " + Json(again));
  }
  Require(crescent::SpaceLookChoices(theme).empty(), "setup offers no shades of a missing theme");

  // No rules stored: Prism. A bare unknown name is no look at all.
  base::DictValue nameless;
  nameless.Set("theme", "lighthouse");
  nameless.Set("name", "Lighthouse");
  space.Set("look", std::move(nameless));
  const auto prism = crescent::SpaceLookSettings(space, crescent::AppearanceMode::kSpectrum);
  Require(prism && prism->theme.rules == Theme::kPrism, "without rules it is drawn as Prism");
  base::DictValue bare;
  bare.Set("theme", "lighthouse");
  space.Set("look", std::move(bare));
  Require(!crescent::SpaceLookSettings(space, crescent::AppearanceMode::kSpectrum), "a bare unknown name follows the Profile");
  prefs.SetString(crescent::kThemePref, "elsewhere");
  Require(crescent::ReadTheme(&prefs).rules == Theme::kPrism && crescent::ReadTheme(&prefs).id == "elsewhere", "and a Profile's is drawn as Prism, kept");
  prefs.SetString(crescent::kThemePref, "Not An Id");
  Require(crescent::ReadTheme(&prefs).built_in() && crescent::ReadTheme(&prefs).rules == Theme::kPrism, "a name no folder can have is Prism");
}

// ---- [tokens] ----

// One theme of the person's own with `body` after its name and rules, installed alone.
ThemeRef Install(const std::string& rules, const std::string& body) {
  Folder folder;
  folder.Write("t", "name = \"T\"\nrules = \"" + rules + "\"\n" + body);
  crescent::ShippedThemes shipped = crescent::ReadShippedThemes(crescent::ShippedDefaultsForTesting());
  crescent::UserThemeFiles own = crescent::ReadUserThemes(folder.Config(), shipped.files);
  Require(own.statuses.size() == 1 && own.statuses[0].error.empty(), "loads: " + rules + " " + body);
  crescent::SetUserThemes(std::move(own.themes));
  return Ref("t");
}

// Every token that may be set changes the field of its name, and no other.
void EveryToken() {
  using Specs = std::vector<crescent::config::TokenSpec>;
  const Specs& specs = crescent::config::ThemeTokenSpecs();
  // The field's value as a number, by token name.
  const std::map<std::string, uint32_t (*)(const ThemeTokens&), std::less<>> field = {
#define FIELD(name) {#name, [](const ThemeTokens& t) { return static_cast<uint32_t>(t.name); }}
      FIELD(sidebar_top),     FIELD(sidebar_bottom),      FIELD(sidebar_middle), FIELD(frame),         FIELD(toolbar_style),  FIELD(toolbar),
      FIELD(omnibox),
      FIELD(omnibox_hover),   FIELD(text),                FIELD(text_dim),       FIELD(icon),          FIELD(separator),      FIELD(page_bar),
      FIELD(page_bar_text),   FIELD(page_bar_dim),        FIELD(page_bar_hover), FIELD(page_bar_danger), FIELD(page_bar_line), FIELD(tab_selected),
      FIELD(tab_selected_text), FIELD(tab_hover),         FIELD(tab_text),       FIELD(accent),        FIELD(accent_ink),     FIELD(panel),
      FIELD(panel_line),      FIELD(panel_text),          FIELD(panel_dim),      FIELD(panel_selected), FIELD(panel_selected_text), FIELD(panel_button),
      FIELD(panel_chamfer),   FIELD(panel_radius),        FIELD(panel_hairline), FIELD(content_inset), FIELD(content_radius), FIELD(seed),
      FIELD(seed_variant),    FIELD(bar_outline),         FIELD(bar_outline_width), FIELD(bar_line),     FIELD(bar_line_width), FIELD(bar_line_edge),
      FIELD(bar_radius),      FIELD(bar_selection),
#undef FIELD
      {"bar_line_colors", [](const ThemeTokens& t) { return t.bar_line_colors.count == 0 ? 0u : t.bar_line_colors.color[0]; }},
  };
  // Fields that take another's value until they are written themselves.
  const std::set<std::pair<std::string, std::string>> follows = {
      {"panel_line", "bar_outline"}, {"panel_radius", "bar_radius"}, {"panel_hairline", "bar_line"}, {"panel_hairline", "bar_line_colors"},
      {"accent", "bar_line_colors"}, {"bar_line", "bar_line_colors"}, {"bar_line_colors", "bar_line"}};
  size_t settable = 0;
  const ThemeTokens plain = Resolve(Theme::kEclipse, true, "ice");
  for (const auto& spec : specs) {
    if (spec.space_owned) continue;
    ++settable;
    const std::string name(spec.name);
    const auto it = field.find(name);
    Require(it != field.end(), "a field is known for " + name);
    if (it == field.end()) continue;
    std::string value, beside;
    uint32_t want = 0;
    // Eclipse has only the page bar's rules; a page bar value must itself read.
    switch (spec.kind) {
      case crescent::config::TokenKind::kColor:
        // The bar's outline has to show on Eclipse's black.
        want = name == "bar_outline" ? 0xFFFEFDFCu : name == "page_bar" ? 0xFF050607u : name.starts_with("page_bar_") && name != "page_bar_hover" && name != "page_bar_line" ? 0xFFFEFDFCu : 0xFF123456u;
        value = "\"" + themecolor::ToHex(want) + "\"";
        break;
      case crescent::config::TokenKind::kNumber:
        want = 17;
        value = "17";
        break;
      case crescent::config::TokenKind::kBool:
        want = !it->second(plain);
        value = want ? "true" : "false";
        break;
      case crescent::config::TokenKind::kWord:
        value = name == "toolbar_style"   ? "\"hidden\""
                : name == "bar_line"      ? "\"spectrum\""
                : name == "bar_line_edge" ? "\"all\""
                : name == "bar_selection" ? "\"fill\""
                                          : "\"tonal_spot\"";
        want = name == "toolbar_style"   ? static_cast<uint32_t>(crescent::ToolbarStyle::kHidden)
               : name == "bar_line"      ? static_cast<uint32_t>(crescent::BarLine::kSpectrum)
               : name == "bar_line_edge" ? static_cast<uint32_t>(crescent::BarLineEdge::kAll)
               : name == "bar_selection" ? static_cast<uint32_t>(crescent::BarSelectionStyle::kFill)
                                         : static_cast<uint32_t>(crescent::SeedVariant::kTonalSpot);
        break;
      case crescent::config::TokenKind::kDecimal:
        want = 250;
        value = "2.5";
        break;
      case crescent::config::TokenKind::kColors:
        want = 0xFF123456u;
        value = "[\"#123456\", \"#654321\"]";
        beside = "bar_line = \"colors\"\n";
        break;
    }
    const ThemeRef theme = Install("eclipse", "[shades.ice]\nprimary = \"#7FD4FF\"\n[tokens]\n" + name + " = " + value + "\n" + beside);
    const ThemeTokens got = Resolve(theme, true, "ice");
    Require(it->second(got) == want, name + " is set");
    for (const auto& [other, read] : field) {
      // A page bar colour may take the others of its rule with it.
      if (other == name || (name.starts_with("page_bar") && other.starts_with("page_bar")) || follows.contains({name, other})) continue;
      Require(read(got) == read(plain), name + " leaves " + other + " alone");
    }
  }
  Require(settable == field.size(), "every settable token was tried: " + std::to_string(settable));
}

// A bar_outline that does not show on the theme's own sidebar is left out, and the theme's line in config-status.json and Settings says so.
void BarOutline() {
  Folder folder;
  const std::string meridian = "name = \"T\"\nbase = \"meridian\"\n";
  folder.Write("bright", meridian + "[tokens.dark]\nbar_outline = \"#ffffff\"\n[tokens.light]\nbar_outline = \"#000000\"\n");
  folder.Write("faint", meridian + "[tokens]\nbar_outline = \"#808080\"\n");
  folder.Write("plain", meridian);
  const crescent::ShippedThemes shipped = crescent::ReadShippedThemes(crescent::ShippedDefaultsForTesting());
  crescent::UserThemeFiles own = crescent::ReadUserThemes(folder.Config(), shipped.files);
  Require(own.statuses.size() == 3 && own.statuses[0].warnings.empty() && own.statuses[2].warnings.empty(), "an outline that shows, and none, say nothing");
  Require(own.statuses.size() == 3 && own.statuses[1].error.empty() && own.statuses[1].warnings.size() == 1 &&
              own.statuses[1].warnings[0].starts_with("bar_outline stands out from the sidebar by only 2.") &&
              own.statuses[1].warnings[0].ends_with(": the theme's default outline is drawn there"),
          "one line for one that does not: " + (own.statuses.size() == 3 && !own.statuses[1].warnings.empty() ? own.statuses[1].warnings[0] : std::string()));
  const crescent::OneTheme one = crescent::ReadOneTheme(folder.Config(), base::FilePath(), shipped.files, "faint", [](const base::FilePath&) { return true; });
  Require(own.statuses.size() == 3 && one.status.warnings == own.statuses[1].warnings, "crescent theme look says the same");
  // Prism is looked at in Spectrum and in Mono, and every theme with Reduce Transparency too.
  const auto warning_of = [&](const std::string& text) {
    Folder alone;
    alone.Write("one", text);
    const auto statuses = crescent::ReadUserThemes(alone.Config(), shipped.files).statuses;
    return statuses.size() != 1 || statuses[0].warnings.size() > 1 ? std::string("?") : statuses[0].warnings.empty() ? std::string() : statuses[0].warnings[0];
  };
  const std::string prism = "name = \"One\"\nbase = \"prism\"\n[tokens]\n";
  std::string only_one, both;
  for (int grey = 0x40; grey <= 0x90; ++grey) {
    const PrismColor colour = crescent::PrismRGB(grey, grey, grey);
    crescent::ThemeSettings look = crescent::DefaultThemeSettings(Theme::kPrism);
    const bool spectrum = crescent::BarOutlineContrast(colour, crescent::ResolveTheme(look, true)) >= 3;
    look.prism_mode = crescent::AppearanceMode::kMono;
    const bool mono = crescent::BarOutlineContrast(colour, crescent::ResolveTheme(look, true)) >= 3;
    const std::string warning = warning_of(prism + "bar_outline = \"" + crescent::themecolor::ToHex(colour) + "\"\n");
    if (spectrum && mono) Require(warning.empty(), "an outline that shows in both: " + warning);
    if (spectrum != mono) {
      only_one = warning;
      Require(warning.ends_with(std::string(spectrum ? " in Mono" : " in Spectrum") + ": the theme's default outline is drawn there"), "the one it does not show in: " + warning);
    }
    if (!spectrum && !mono) both = warning;
  }
  Require(!only_one.empty() && both.ends_with(" in Spectrum, and too little in 1 other look: the theme's default outline is drawn there"), "one of the two, and both: " + both);
  const std::string reduced = warning_of("name = \"One\"\nbase = \"eclipse\"\n[tokens]\nsidebar_top = \"#ffffff\"\nsidebar_bottom = \"#000000\"\npanel = \"#00000000\"\n"
                                         "bar_outline = \"#000000a6\"\n");
  Require(reduced.starts_with("bar_outline stands out from the sidebar by only 1.7 to 1") && reduced.find(" with Reduce transparency") != std::string::npos,
          "one that shows only while the panel is see-through: " + reduced);
  crescent::SetUserThemes(std::move(own.themes));
  const ThemeTokens drawn = Resolve(Ref("faint"), true);
  Require(drawn.bar_outline == drawn.panel_line && Resolve(Ref("bright"), true).bar_outline == 0xFFFFFFFFu, "and the theme's default is drawn");
}

// A token never takes the Space's texture, grain or glow, and never breaks a contrast rule.
void TokenLimits() {
  const ThemeRef owned = Install("afterglow",
                                 "[shades.a]\nprimary = \"#D6E5C6\"\nsecondary = \"#D9C8EC\"\naccent = \"#6F8F4E\"\n"
                                 "[tokens]\nsidebar_fill = \"facets\"\ntexture = \"dots\"\nglow = 0\ngrain_alpha = 200\n");
  ThemeSettings s = crescent::DefaultThemeSettings(owned);
  s.chosen_texture = crescent::SidebarTexture::kRipples;
  s.chosen_grain = 40;
  s.space_look = true;
  ThemeSettings built_in = s;
  built_in.theme = Theme::kAfterglow;
  built_in.preset = "sage";
  const ThemeTokens a = crescent::ResolveTheme(s, false), b = crescent::ResolveTheme(built_in, false);
  Require(a.texture == b.texture && a.sidebar_fill == b.sidebar_fill && a.glow == b.glow && a.grain_alpha == b.grain_alpha,
          "the Space's controls win over [tokens]");

  // Unreadable on purpose: everything the rules protect, in one grey.
  const char* kShade = "[shades.a]\nname = \"A\"\nprimary = \"#808080\"\nsecondary = \"#808080\"\naccent = \"#808080\"\n";
  const char* kGrey =
      "[tokens]\ntext = \"#777777\"\nsidebar_top = \"#808080\"\nsidebar_bottom = \"#7a7a7a\"\ntab_selected = \"#797979\"\ntab_selected_text = \"#7c7c7c\"\n"
      "panel_selected = \"#797979\"\npanel_selected_text = \"#7c7c7c\"\npage_bar = \"#808080\"\npage_bar_text = \"#818181\"\npage_bar_dim = \"#818181\"\n"
      "page_bar_danger = \"#818181\"\n";
  for (const char* rules : {"prism", "afterglow", "lumen", "eclipse", "meridian"}) {
    const ThemeRef theme = Install(rules, std::string(std::string_view(rules) == "prism" ? "" : kShade) + kGrey);
    for (bool dark : {false, true}) {
      const ThemeTokens t = Resolve(theme, dark);
      const std::string label = std::string(rules) + (t.dark ? " dark: " : " light: ");
      const PrismColor ink = t.dark ? 0xFFFFFFFFu : 0xFF000000u;
      Require(themecolor::Contrast(ink, t.page_bar) >= 7.5, label + "page bar");
      Require(themecolor::Contrast(t.page_bar_text, t.page_bar) >= 7.0, label + "page bar text");
      Require(themecolor::Contrast(t.page_bar_dim, t.page_bar) >= 4.5 && themecolor::Contrast(t.page_bar_danger, t.page_bar) >= 4.5, label + "page bar dim and danger");
      if (theme.rules == Theme::kAfterglow || theme.rules == Theme::kMeridian) {
        const double minimum = theme.rules == Theme::kMeridian ? 8.0 : t.dark ? 9.0 : 7.0;
        Require(themecolor::Contrast(t.text, t.sidebar_top) >= minimum && themecolor::Contrast(t.text, t.sidebar_bottom) >= minimum, label + "sidebar text");
        Require(themecolor::Contrast(t.tab_text, t.sidebar_top) >= minimum && themecolor::Contrast(t.tab_text, t.sidebar_bottom) >= minimum, label + "tab titles");
      }
      if (theme.rules == Theme::kAfterglow || theme.rules == Theme::kLumen)
        Require(themecolor::Contrast(t.panel_selected_text, t.panel_selected) >= 4.6, label + "selected panel row");
      if (theme.rules == Theme::kLumen) Require(themecolor::Contrast(t.tab_selected_text, t.tab_selected) >= 4.6, label + "selected tab");
      if (theme.rules == Theme::kMeridian && t.dark)
        Require(themecolor::Contrast(t.tab_selected, themecolor::Mix(t.sidebar_top, t.sidebar_bottom, 0.5)) >= 1.15, label + "selected tab stands out");
      // Accessibility is applied after the tokens.
      const ThemeTokens contrast = crescent::AdjustThemeForAccessibility(t, /*reduce_transparency=*/false, /*increase_contrast=*/true);
      Require(contrast.increase_contrast && contrast.text_dim == contrast.text && contrast.tab_text == contrast.text && contrast.page_bar_dim == contrast.page_bar_text &&
                  contrast.tab_selected_text == themecolor::InkOn(contrast.tab_selected | 0xFF000000u),
              label + "Increase contrast applies after the tokens");
    }
  }
  // tab_text alone is held to the sidebar-text pair; and a window turned the other way round by its tokens takes the tab titles with it.
  for (const char* rules : {"afterglow", "meridian"}) {
    for (bool dark : {false, true}) {
      const double minimum = std::string_view(rules) == "meridian" ? 8.0 : dark ? 9.0 : 7.0;
      auto reads = [&](const ThemeTokens& t, PrismColor text) {
        return themecolor::Contrast(text, t.sidebar_top) >= minimum && themecolor::Contrast(text, t.sidebar_bottom) >= minimum;
      };
      const ThemeTokens grey = Resolve(Install(rules, std::string(kShade) + "[tokens]\ntab_text = \"#808080\"\n"), dark);
      Require(reads(grey, grey.tab_text) && reads(grey, grey.text), std::string(rules) + " an unreadable tab_text alone");
      const char* flipped = dark ? "[tokens]\nsidebar_top = \"#ffffff\"\nsidebar_bottom = \"#ffffff\"\ntext = \"#000000\"\n"
                                 : "[tokens]\nsidebar_top = \"#000000\"\nsidebar_bottom = \"#000000\"\ntext = \"#ffffff\"\n";
      const ThemeTokens turned = Resolve(Install(rules, std::string(kShade) + flipped), dark);
      Require(turned.sidebar_top == (dark ? 0xFFFFFFFFu : 0xFF000000u) && turned.tab_text == turned.text && reads(turned, turned.tab_text),
              std::string(rules) + " the tab titles follow the text onto a turned sidebar");
    }
  }
  // A readable choice is kept as written.
  const ThemeRef kept = Install("lumen", std::string(kShade) + "[tokens]\ntab_selected = \"#102030\"\ntab_selected_text = \"#F0F0F0\"\n");
  const ThemeTokens t = Resolve(kept, false);
  Require(t.tab_selected == 0xFF102030u && t.tab_selected_text == 0xFFF0F0F0u, "a readable pair is not touched");
}

// A colour the person picked for a Space wins over the theme's colour tokens; the theme's other tokens still apply.
void PickedColours() {
  const ThemeRef theme = Install("afterglow",
                                 "[shades.a]\nprimary = \"#D6E5C6\"\nsecondary = \"#D9C8EC\"\naccent = \"#6F8F4E\"\n"
                                 "[tokens]\ncontent_radius = 6\npanel_hairline = true\ntoolbar_style = \"title\"\n[tokens.dark]\nsidebar_top = \"#101822\"\n");
  auto painted = [](const ThemeSettings& s) {
    base::DictValue space;
    space.Set("look", crescent::SpaceLookDict(s));
    const auto look = crescent::SpaceLookSettings(space, crescent::AppearanceMode::kSpectrum);
    Require(look.has_value(), "the Space's look");
    return look ? crescent::ResolveTheme(*look, /*system_dark=*/true) : ThemeTokens();
  };
  ThemeSettings s = crescent::DefaultThemeSettings(theme);
  s.chosen_scheme = crescent::ThemeScheme::kDark;
  const ThemeTokens plain = painted(s);
  Require(plain.sidebar_top == 0xFF101822u, "without picked colours the token applies");
  s.custom1 = PrismRGB(0xC2, 0x3A, 0x6B);
  ThemeSettings built_in = s;
  built_in.theme = Theme::kAfterglow;
  built_in.preset = "sage";
  const ThemeTokens picked = painted(s), without = painted(built_in);
  Require(picked.sidebar_top == without.sidebar_top && picked.sidebar_bottom == without.sidebar_bottom && picked.accent == without.accent &&
              picked.sidebar_top != 0xFF101822u,
          "a picked colour is kept");
  Require(picked.content_radius == 6 && picked.panel_hairline && picked.toolbar_style == crescent::ToolbarStyle::kTitle, "number, bool and word tokens still apply");
}

// Eclipse's Pixel surfaces come with the shipped Pixel shade, also where a theme inherits it as it is, and never with one a person wrote.
void InheritedPixel() {
  Folder folder;
  folder.Write("heir", "name = \"Heir\"\nbase = \"eclipse\"\n");
  folder.Write("heir-two", "name = \"Heir Two\"\nbase = \"heir\"\n");
  const std::string own_pixel = "[shades.pixel]\nname = \"Pixel\"\nprimary = \"#44F28A\"\n";
  folder.Write("over", "name = \"Over\"\nbase = \"eclipse\"\n" + own_pixel);
  folder.Write("over-heir", "name = \"Over Heir\"\nbase = \"over\"\n");
  const crescent::ShippedThemes shipped = crescent::ReadShippedThemes(crescent::ShippedDefaultsForTesting());
  crescent::UserThemeFiles own = crescent::ReadUserThemes(folder.Config(), shipped.files);
  crescent::SetUserThemes(std::move(own.themes));
  const ThemeTokens built_in = Resolve(Theme::kEclipse, true, "pixel");
  Require(built_in.sidebar_top == 0xFF141621u, "the shipped shade");
  for (const char* id : {"heir", "heir-two"}) {
    const ThemeTokens t = Resolve(Ref(id), true, "pixel");
    Require(t == built_in, std::string(id) + " inherits the surfaces, exactly as the built-in has them");
    Require(Resolve(Ref(id), true, "ice").sidebar_top == 0xFF000000u, std::string(id) + " has them for that shade alone");
  }
  for (const char* id : {"over", "over-heir"}) {
    const ThemeTokens t = Resolve(Ref(id), true, "pixel");
    Require(t.sidebar_top == 0xFF000000u && t.frame == 0xFF000000u && t.accent == built_in.accent, std::string(id) + " wrote its own pixel shade: plain Eclipse");
  }
}

// What the theme editor saves (SaveLook, through SpaceLookToSave) and what its Undo puts back, for a look whose theme is not on this computer.
void EditorSaves() {
  base::DictValue registry;
  const auto added = crescent::AddOnboardingSpaces(registry, {{u"Calm", u"", ""}}, ThemeSettings());
  Require(added.error == crescent::AddSpacesError::kNone && !added.ids.empty(), "a Space");
  if (added.ids.empty()) return;
  const std::string id = added.ids.back();
  base::DictValue stored;
  stored.Set("theme", "lighthouse");
  stored.Set("rules", "meridian");
  stored.Set("name", "Lighthouse");
  stored.Set("preset", "beam");
  stored.Set("later", "kept");
  Require(crescent::SetSpaceLook(registry, id, stored), "stored");
  auto now = [&] { return crescent::FindSpaceRecord(registry, id)->FindDict("look")->Clone(); };
  auto save = [&](const ThemeSettings& s, const base::DictValue* restoring = nullptr) {
    Require(crescent::SetSpaceLook(registry, id, crescent::SpaceLookToSave(registry, id, s, restoring)), "saved");
  };
  const ThemeSettings missing = *crescent::SpaceLookSettings(*crescent::FindSpaceRecord(registry, id), crescent::AppearanceMode::kSpectrum);
  const base::DictValue before = crescent::SpaceLookStep(registry, id, missing);
  Require(before == stored, "an Undo step keeps the stored look as it is: " + Json(before));

  ThemeSettings changed = missing;
  changed.chosen_grain = 30;
  base::DictValue expected = stored.Clone();
  expected.Set("grain", 30);
  Require(crescent::SpaceLookStep(registry, id, changed) == expected, "a step taken while that change waits to be saved");
  save(changed);
  Require(now() == expected, "a save writes over what the record has: " + Json(now()));
  Require(crescent::SpaceLookStep(registry, id, changed) == expected, "and the step after it");

  save(missing, &stored);
  Require(now() == stored, "back");
  const base::DictValue step = crescent::SpaceLookStep(registry, id, missing);
  save(crescent::DefaultThemeSettings(Ref("harbor")));
  Require(*now().FindString("theme") == "harbor" && !now().FindString("later"), "left for another theme");
  // The step as the editor holds it, in JSON.
  crescent::LookStep recorded{missing, true, {}};
  recorded.stored = Json(step);
  crescent::LookHistory history;
  history.Record(recorded, crescent::LookSource::kOther, base::TimeTicks::Now());
  const auto undone = history.Undo();
  Require(undone.has_value(), "undone");
  if (!undone) return;
  const auto restoring = base::JSONReader::ReadDict(undone->stored, base::JSON_PARSE_RFC);
  Require(restoring.has_value(), "its look reads back");
  if (!restoring) return;
  save(undone->look, &*restoring);
  Require(now() == stored, "Undo puts the stored look back exactly: " + Json(now()));
  Require(crescent::SpaceLookToSave(registry, id, std::nullopt).empty(), "following the Profile stores none");
}

// Many folders, and many entries: the statuses are capped, and the themes folder is not read for ever.
void CrowdedFolders() {
  const crescent::ShippedThemes shipped = crescent::ReadShippedThemes(crescent::ShippedDefaultsForTesting());
  Folder folder;
  for (int i = 0; i < 20; ++i) base::CreateDirectory(folder.Theme("Bad " + std::to_string(100 + i)));
  crescent::UserThemeFiles own = crescent::ReadUserThemes(folder.Config(), shipped.files);
  Require(own.statuses.size() == 17 && own.statuses.back().more_folders == 3, "sixteen skipped folders and one status for the rest");
  for (int i = 0; i < 1100; ++i) Require(base::WriteFile(folder.Config().AppendASCII("themes").AppendASCII("f" + std::to_string(i)), ""), "a file");
  own = crescent::ReadUserThemes(folder.Config(), shipped.files);
  Require(!own.statuses.empty() && own.statuses.front().id.empty() && own.statuses.front().warnings.size() == 1, "and a note that not all entries were looked at");
}

// The folders that are not plain ones.
void OddFolders() {
  Folder folder;
  const crescent::ShippedThemes shipped = crescent::ReadShippedThemes(crescent::ShippedDefaultsForTesting());
  Require(crescent::ReadUserThemes(folder.Config(), shipped.files).statuses.empty(), "no themes folder");
  Require(crescent::ReadUserThemes(base::FilePath(), shipped.files).statuses.empty(), "no config folder");
  const std::string good = "name = \"Linked\"\nbase = \"lumen\"\n";
  const base::FilePath elsewhere = folder.dir.GetPath().AppendASCII("elsewhere");
  base::CreateDirectory(elsewhere);
  Require(base::WriteFile(elsewhere.AppendASCII("crescent.toml"), good), "write");
  base::CreateDirectory(folder.Config().AppendASCII("themes"));
  folder.Write("big", "name = \"Big\"\nrules = \"lumen\"\n#" + std::string(70 * 1024, 'x') + "\n");
  folder.Write("hollow", "x", "notes.txt");
#if BUILDFLAG(IS_POSIX)
  Require(base::CreateSymbolicLink(elsewhere, folder.Theme("linked-folder")), "link a folder");
  base::CreateDirectory(folder.Theme("linked-file"));
  Require(base::CreateSymbolicLink(elsewhere.AppendASCII("crescent.toml"), folder.Theme("linked-file").AppendASCII("crescent.toml")), "link a file");
  base::CreateDirectory(folder.Theme("pipe"));
  Require(mkfifo(folder.Theme("pipe").AppendASCII("crescent.toml").value().c_str(), 0600) == 0, "a pipe");
#endif
  const crescent::UserThemeFiles own = crescent::ReadUserThemes(folder.Config(), shipped.files);
  auto error = [&](const char* id) {
    const auto* status = StatusOf(own.statuses, id, true);
    Require(status != nullptr, std::string(id) + " has a status");
    return status ? status->error : std::string();
  };
  Require(error("big") == "its file is larger than 64 KiB", "too large: " + error("big"));
  Require(error("hollow") == "its file is missing", "no theme file: " + error("hollow"));
#if BUILDFLAG(IS_POSIX)
  Require(error("linked-folder").empty() && error("linked-file").empty() && own.themes.size() == 2, "links are read");
  Require(error("pipe") == "its file cannot be read", "a pipe is never waited on: " + error("pipe"));
#endif
}

// One theme read for `crescent theme look`: as its files are now, with nothing installed.
void OneThemeAtATime() {
  const auto shipped = crescent::ReadShippedThemes(crescent::ShippedDefaultsForTesting()).files;
  Folder folder;
  WriteThemes(folder);
  int told = 0;
  const base::CallbackListSubscription heard = crescent::SubscribeUserThemes(base::BindRepeating([](int* count) { ++*count; }, &told));
  const std::vector<crescent::UserTheme> before(crescent::UserThemes().begin(), crescent::UserThemes().end());
  // Each file and folder it opens, below themes/. `most`: it is told to stop after so many.
  std::vector<std::string> opened;
  size_t most = 1000;
  const auto go_on = [&](const base::FilePath& path) {
    const std::string whole = path.AsUTF8Unsafe();
    std::string below = whole.substr(std::min(whole.size(), folder.Config().AppendASCII("themes").AsUTF8Unsafe().size()));
    std::ranges::replace(below, '\\', '/');
    opened.push_back(std::move(below));
    return opened.size() <= most;
  };
  auto read = [&](const std::string& id) {
    opened.clear();
    return crescent::ReadOneTheme(folder.Config(), base::FilePath(), shipped, id, go_on);
  };

  crescent::OneTheme one = read("harbor-two");
  Require(one.theme && one.theme->id == "harbor-two" && one.theme->data.grain == 10 && one.theme->data.default_preset == "storm" && one.status.error.empty(),
          "a theme with what it is based on");
  one = read("smudge");
  Require(one.theme && !one.status.warnings.empty(), "with what the loader left out");
  one = read("palette-only");
  Require(!one.theme && one.status.id == "palette-only" && !one.status.error.empty(), "one that does not load says why");
  one = read("broken");
  Require(!one.theme && one.status.id == "broken" && one.status.error.rfind("line 3", 0) == 0, "with the line: " + one.status.error);
  one = read("afterglow");
  Require(!one.theme && one.status.error.find("comes with Crescent") != std::string::npos, "a folder with a shipped theme's name is not read");
  one = read(crescent::config::kOmarchyThemeId);
  Require(!one.theme && one.status.id.empty(), "no Omarchy here");
  for (const char* none : {"none", "", "..", "../themes/harbor", "Bad Name", "harbor/", "HARBOR"}) {
    one = read(none);
    Require(!one.theme && one.status.id.empty() && one.status.error.empty(), std::string("no such theme: ") + none);
  }
  Require(!crescent::ReadOneTheme(base::FilePath(), base::FilePath(), shipped, "harbor", go_on).theme, "no config folder, as in safe mode");
  // Only the theme and what it is based on are opened: another one, which may be on a volume that does not answer, is never touched.
  const std::vector<std::string> chain = {"", "/harbor-two", "/harbor-two/crescent.toml", "/harbor-two/colors.toml", "/harbor", "/harbor/crescent.toml", "/harbor/colors.toml"};
  one = read("harbor-two");
  Require(one.theme.has_value() && opened == chain, "of the other themes nothing is opened");
#if BUILDFLAG(IS_POSIX)
  // Also when it is a link that leads nowhere, or a folder that may not be looked into.
  Require(symlink("/nonexistent/volume/theme", folder.Theme("aa-gone").value().c_str()) == 0, "a link that leads nowhere");
  folder.Write("aa-closed", "name = \"x\"\nrules = \"lumen\"\n");
  Require(chmod(folder.Theme("aa-closed").value().c_str(), 0) == 0, "a folder that may not be read");
  one = read("harbor-two");
  Require(one.theme.has_value() && opened == chain, "whatever the others are");
  chmod(folder.Theme("aa-closed").value().c_str(), 0700);
#endif
  // Told to stop, it opens nothing more, wherever it is, and there is no theme.
  for (most = 0; most < chain.size(); ++most) {
    one = read("harbor-two");
    Require(!one.theme && one.status.id.empty() && opened.size() == most + 1, "stopped after " + std::to_string(most) + ", with " + std::to_string(opened.size()) + " asked for");
  }
  most = 1000;
  // One of colours alone has the marker of a light theme beside them, which is looked for only when it may be.
  folder.Write("lamp", kColours, "colors.toml");
  folder.Write("lamp", "", "light.mode");
  const std::vector<std::string> lamp = {"", "/lamp", "/lamp/crescent.toml", "/lamp/colors.toml", "/lamp/light.mode"};
  one = read("lamp");
  Require(one.theme.has_value() && opened == lamp, "the marker is asked for too: " + one.status.error);
  for (most = 0; most < lamp.size(); ++most) {
    one = read("lamp");
    Require(!one.theme && one.status.id.empty() && opened.size() == most + 1, "colours, stopped after " + std::to_string(most));
  }
  most = 1000;
  // Bases that go round, and one that is missing, end as they do at startup.
  folder.Write("round", "name = \"R\"\nbase = \"trip\"\n");
  folder.Write("trip", "name = \"T\"\nbase = \"round\"\n");
  folder.Write("lost", "name = \"L\"\nbase = \"nowhere\"\n");
  Require(read("round").status.error == "its base goes round in a circle (round, trip, round)" && opened.size() == 7, "a circle is refused, and each is read once");
  Require(read("lost").status.error == "there is no theme \"nowhere\" to base it on", "a base that is not there");
  // As among all of them.
  const crescent::UserThemeFiles all = crescent::ReadUserThemes(folder.Config(), shipped);
  for (const crescent::config::ThemeStatus& status : all.statuses) {
    if (status.skipped) continue;
    const crescent::OneTheme alone = read(status.id);
    const auto among = std::ranges::find(all.themes, status.id, &crescent::UserTheme::id);
    Require(alone.status == status && alone.theme.has_value() == (among != all.themes.end()) && (!alone.theme || *alone.theme == *among), status.id + " is what it is among the others");
  }
  // Past the folders that are read.
  for (int i = 0; i < 70; ++i) folder.Write("a" + std::to_string(100 + i), "name = \"x\"\nrules = \"lumen\"\n");
  one = read("harbor");
  Require(!one.theme && one.status.id == "harbor" && one.status.error.find("64") != std::string::npos, "a folder past the limit is told apart from none: " + one.status.error);
  Require(told == 0 && std::ranges::equal(before, crescent::UserThemes()), "nothing was installed, and nobody was told");
  // Past the entries that are looked at at all. Which ones these are is up to the disk: of one more folder than that, one is left out at least.
  for (size_t i = 0; i <= crescent::config::kMaxThemeFolderEntries; ++i) {
    Require(base::CreateDirectory(folder.Theme("m" + std::to_string(i))), "a folder among very many");
  }
  size_t silent = 0, not_looked_at = 0;
  for (size_t i = 0; i <= crescent::config::kMaxThemeFolderEntries; ++i) {
    one = read("m" + std::to_string(i));
    if (one.theme || one.status.error.empty()) ++silent;
    if (one.status.error.starts_with("it is past the first 1024 entries of the themes folder")) ++not_looked_at;
  }
  Require(silent == 0 && not_looked_at > 0, "a folder that was not looked at is told of, not said to be missing");
  Require(read("not-there").status.id.empty(), "one that is missing is still missing among very many");
}

// Follow Omarchy, read for a look: it asks before each file and folder of Omarchy's, and stops at any of them.
void OmarchyForALook() {
  const auto shipped = crescent::ReadShippedThemes(crescent::ShippedDefaultsForTesting()).files;
  Folder folder;
  const base::FilePath omarchy = folder.dir.GetPath().AppendASCII("omarchy"), current = omarchy.AppendASCII("current"), theme = current.AppendASCII("theme");
  Require(base::CreateDirectory(theme) && base::WriteFile(theme.AppendASCII("colors.toml"), kColours) && base::WriteFile(current.AppendASCII("theme.generation"), "1\n"),
          "Omarchy's folder");
  const std::vector<base::FilePath> all = {omarchy, current.AppendASCII("theme.generation"), theme, theme.AppendASCII("colors.toml"), theme.AppendASCII("light.mode"),
                                           current.AppendASCII("theme.generation"), theme};
  std::vector<base::FilePath> asked;
  size_t most = 1000;
  const auto go_on = [&](const base::FilePath& path) {
    asked.push_back(path);
    return asked.size() <= most;
  };
  crescent::OneTheme one = crescent::ReadOneTheme(folder.Config(), omarchy, shipped, crescent::config::kOmarchyThemeId, go_on);
  Require(one.theme.has_value() && one.status.error.empty() && asked == all, "Omarchy's theme, with each file asked for: " + one.status.error);
  for (most = 0; most < all.size(); ++most) {
    asked.clear();
    one = crescent::ReadOneTheme(folder.Config(), omarchy, shipped, crescent::config::kOmarchyThemeId, go_on);
    Require(!one.theme && one.status.id.empty() && one.status.error.empty() && asked.size() == most + 1, "Omarchy, stopped after " + std::to_string(most));
  }
  // A swap while it is read is still told.
  most = 1000;
  asked.clear();
  one = crescent::ReadOneTheme(folder.Config(), omarchy, shipped, crescent::config::kOmarchyThemeId, [&](const base::FilePath& path) {
    if (path == theme.AppendASCII("light.mode")) Require(base::WriteFile(current.AppendASCII("theme.generation"), "2\n"), "the swap");
    return true;
  });
  Require(!one.theme && one.status.error.find("changing its theme") != std::string::npos, "a swap meanwhile: " + one.status.error);
}

#if BUILDFLAG(IS_POSIX)
// What counts for the limit of theme folders, also on a disk whose listing does not say what an entry is.
void FoldersThemselves() {
  Folder folder;
  const base::FilePath root = folder.dir.GetPath();
  Require(base::CreateDirectory(root.AppendASCII("real")) && base::WriteFile(root.AppendASCII("file"), "x") &&
              symlink(root.AppendASCII("real").value().c_str(), root.AppendASCII("link").value().c_str()) == 0,
          "a folder, a file and a link");
  const int held = open(root.value().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  Require(held >= 0, "the folder is open");
  Require(crescent::IsFolderItself(held, "real", DT_UNKNOWN), "a folder of a type not said counts");
  Require(!crescent::IsFolderItself(held, "link", DT_UNKNOWN), "a link to one does not");
  Require(!crescent::IsFolderItself(held, "file", DT_UNKNOWN) && !crescent::IsFolderItself(held, "none", DT_UNKNOWN), "nor a file, nor what is gone");
  // What the listing says is not looked at again.
  Require(crescent::IsFolderItself(held, "none", DT_DIR) && !crescent::IsFolderItself(held, "real", DT_LNK) && !crescent::IsFolderItself(held, "real", DT_REG),
          "a type that is said is taken");
  close(held);
}
#endif

crescent::OneTheme ReadNow(crescent::ConfigService* service, const std::string& id) {
  crescent::OneTheme one;
  base::RunLoop loop;
  service->ReadThemeNow(id, base::MakeRefCounted<base::RefCountedData<base::AtomicFlag>>(), base::BindOnce(
                                [](crescent::OneTheme* out, base::OnceClosure done, crescent::OneTheme answer) {
                                  *out = std::move(answer);
                                  std::move(done).Run();
                                },
                                &one, loop.QuitClosure()));
  loop.Run();
  return one;
}

// A theme is read for a look though the service's own file sequence is stuck, as it is when a theme in use is on a volume that does not answer.
void ReadWhileFilesAreStuck() {
  struct Stuck {
    base::AtomicFlag reached, release;
  };
  const auto stuck = base::MakeRefCounted<base::RefCountedData<Stuck>>();
  Folder folder;
  folder.Write("fresh", "name = \"Fresh\"\nrules = \"lumen\"\n");
  crescent::ConfigServiceOptions options;
  options.config_folder = folder.Config();
  options.defaults_folder = crescent::ShippedDefaultsForTesting();
  options.before_replace_for_testing = base::BindRepeating(
      [](scoped_refptr<base::RefCountedData<Stuck>> held, int) {
        held->data.reached.Set();
        while (!held->data.release.IsSet()) base::PlatformThread::Sleep(base::Milliseconds(5));
      },
      stuck);
  auto service = std::make_unique<crescent::ConfigService>(std::move(options));
  {
    base::RunLoop loop;
    const auto subscription = service->Subscribe(loop.QuitClosure());
    service->Start();
    if (!service->loaded()) loop.Run();
  }
  // A theme without a name is refused, and the file sequence then waits in the hook.
  service->SaveTheme(crescent::config::SavedTheme(), base::DoNothing());
  const base::TimeTicks begun = base::TimeTicks::Now();
  while (!stuck->data.reached.IsSet() && base::TimeTicks::Now() - begun < base::Seconds(20)) {
    base::RunLoop turn;
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, turn.QuitClosure(), base::Milliseconds(5));
    turn.Run();
  }
  Require(stuck->data.reached.IsSet(), "the file sequence is stuck");
  // So that a read that does wait for it ends too, and the test says so.
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, base::BindOnce([](scoped_refptr<base::RefCountedData<Stuck>> held) { held->data.release.Set(); }, stuck), base::Seconds(5));
  const bool read = ReadNow(service.get(), "fresh").theme.has_value();
  Require(read && !stuck->data.release.IsSet(), "a theme is read meanwhile");
  // One that is told to stop before it begins reads nothing.
  const auto stop = base::MakeRefCounted<base::RefCountedData<base::AtomicFlag>>();
  stop->data.Set();
  bool found = true;
  base::RunLoop stopped;
  service->ReadThemeNow("fresh", stop, base::BindOnce(
                                           [](bool* out, base::OnceClosure done, crescent::OneTheme answer) {
                                             *out = answer.theme.has_value();
                                             std::move(done).Run();
                                           },
                                           &found, stopped.QuitClosure()));
  stopped.Run();
  Require(!found, "a look that is stopped reads no theme");
  if (!stuck->data.release.IsSet()) stuck->data.release.Set();
  service.reset();
  base::RunLoop().RunUntilIdle();
  crescent::SetUserThemes({});
}

// The browser's startup, as it is.
void Startup() {
  Folder folder;
  WriteThemes(folder);
  const base::FilePath user_data = folder.dir.GetPath().AppendASCII("user-data");
  base::CommandLine::ForCurrentProcess()->AppendSwitchPath(crescent::kConfigDirSwitch, folder.Config());
  crescent::ConfigService::SetDefaultsFolderForTesting(crescent::ShippedDefaultsForTesting());
  crescent::SetThemeCatalog(crescent::UnreadThemeCatalog());
  crescent::SetUserThemes({});
  crescent::ConfigService::StartBrowserService(user_data);
  Require(crescent::UserThemes().size() == 5, "the person's themes are read when StartBrowserService returns");
  auto* service = crescent::ConfigService::Get();
  base::RunLoop loop;
  auto subscription = service->Subscribe(loop.QuitClosure());
  if (!service->loaded()) loop.Run();
  std::string status;
  Require(base::ReadFileToString(user_data.AppendASCII(crescent::kConfigStatusFileName), &status), "config-status.json is written");
  Require(status.find("{\"id\": \"afterglow\", \"source\": \"shipped\", \"ok\": true, \"warnings\": []}") != std::string::npos, "the shipped entry");
  Require(status.find("{\"id\": \"afterglow\", \"source\": \"user\", \"ok\": false, \"error\": ") != std::string::npos, "and the skipped folder of its name");
  Require(status.find("{\"id\": \"harbor\", \"source\": \"user\", \"ok\": true, \"warnings\": [], \"base\": [\"afterglow\"]}") != std::string::npos, "a good one");
  Require(status.find("{\"id\": \"harbor-two\", \"source\": \"user\", \"ok\": true, \"warnings\": [], \"base\": [\"harbor\", \"afterglow\"]}") != std::string::npos,
          "its chain");
  Require(status.find("{\"id\": \"broken\", \"source\": \"user\", \"ok\": false, \"error\": \"line 3: ") != std::string::npos, "a broken one");
  const auto line = service->status_line();
  Require(line.kind == crescent::config::StatusLine::Kind::kProblem && line.text.rfind("Your theme folder themes/Bad Name is skipped: ", 0) == 0 &&
              line.text.find(" more)") != std::string::npos,
          "the Settings line names a folder that did not load, and how many more: " + line.text);
  std::cout << "Settings line: " << line.text << "\n";

  Catalog();
  std::vector<crescent::config::ThemeStatus> statuses =
      crescent::ReadUserThemes(folder.Config(), crescent::ReadShippedThemes(crescent::ShippedDefaultsForTesting()).files).statuses;
  Statuses(statuses);
  Pickers();
  Chosen();
  Missing();
  EditorSaves();
  subscription = {};
  crescent::ConfigService::StopBrowserService();
  base::RunLoop().RunUntilIdle();

  // Only a warning: the line says so.
  Folder warned;
  warned.Write("smudge", "name = \"Smudge\"\nrules = \"lumen\"\n[shades.good]\nprimary = \"#0A72E8\"\n[tokens]\nnonsense = 1\n");
  base::CommandLine::ForCurrentProcess()->RemoveSwitch(crescent::kConfigDirSwitch);
  base::CommandLine::ForCurrentProcess()->AppendSwitchPath(crescent::kConfigDirSwitch, warned.Config());
  // The app's own files, in a copy that is changed below.
  const base::FilePath app = warned.dir.GetPath().AppendASCII("app");
  Require(base::CopyDirectory(crescent::ShippedDefaultsForTesting(), app, /*recursive=*/true), "a copy of the shipped defaults");
  crescent::ConfigService::SetDefaultsFolderForTesting(app);
  crescent::ConfigService::StartBrowserService(user_data);
  service = crescent::ConfigService::Get();
  base::RunLoop second;
  auto next = service->Subscribe(second.QuitClosure());
  if (!service->loaded()) second.Run();
  Require(service->status_line().text.rfind("The Smudge theme: ", 0) == 0, "a warning: " + service->status_line().text);
  Require(!base::PathExists(warned.Config().AppendASCII("themes").AppendASCII("smudge").AppendASCII("colors.toml")), "nothing is written in themes/");
  // ReadThemeNow: the disk as it is, whether or not the watcher has seen it, and never the version that is in use.
  {
    int told = 0;
    const base::CallbackListSubscription heard = service->Subscribe(base::BindRepeating([](int* count) { ++*count; }, &told));
    const std::string line_before = service->status_line().text;
    Require(ReadNow(service, "smudge").theme.has_value() && !ReadNow(service, "none").theme, "the service reads one theme");
    Require(told == 0 && service->status_line().text == line_before && crescent::UserThemes().size() == 1, "and nothing it holds changed");
  }
  warned.Write("fresh", "name = \"Fresh\"\nrules = \"lumen\"\n");
  Require(ReadNow(service, "fresh").theme.has_value(), "a folder made a moment ago");
  warned.Write("smudge", "name = \"Smudge\"\nrules = \"lumen\"\n[shades.a\n");
  const crescent::OneTheme spoiled = ReadNow(service, "smudge");
  Require(!spoiled.theme && !spoiled.status.error.empty(), "a mistake is told, though the last good version is in use");
  // The themes that come with Crescent are those that startup read. The app's own files are not opened for a look: here one says something else by now, and the
  // others are gone.
  warned.Write("based", "name = \"Based\"\nbase = \"afterglow\"\n");
  const base::FilePath app_themes = app.AppendASCII("themes");
  Require(base::DeletePathRecursively(app_themes) && base::CreateDirectory(app_themes.AppendASCII("afterglow")) &&
              base::WriteFile(app_themes.AppendASCII("afterglow").AppendASCII("crescent.toml"),
                              "name = \"Afterglow\"\nrules = \"afterglow\"\n[shades.other]\nname = \"Other\"\nprimary = \"#010203\"\n"),
          "the app's files change");
  const crescent::OneTheme based = ReadNow(service, "based");
  const auto as_shipped = crescent::ReadUserThemes(warned.Config(), crescent::ReadShippedThemes(crescent::ShippedDefaultsForTesting()).files).themes;
  const auto wanted = std::ranges::find(as_shipped, "based", &crescent::UserTheme::id);
  Require(based.theme && wanted != as_shipped.end() && *based.theme == *wanted, "a look is based on the shipped themes in use: " + based.status.error);
  next = {};
  crescent::ConfigService::StopBrowserService();
  base::RunLoop().RunUntilIdle();
  crescent::ConfigService::SetDefaultsFolderForTesting(base::FilePath());
  base::CommandLine::ForCurrentProcess()->RemoveSwitch(crescent::kConfigDirSwitch);
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  // Never the person's own Omarchy folder (config_service.h).
  base::CommandLine::ForCurrentProcess()->AppendSwitchASCII(crescent::kOmarchyStateDirSwitch, "/nonexistent/omarchy");
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;

  Startup();
  ReadWhileFilesAreStuck();
  crescent::LoadShippedThemesForTesting();
  EveryToken();
  BarOutline();
  TokenLimits();
  PickedColours();
  InheritedPixel();
  OddFolders();
  CrowdedFolders();
  OneThemeAtATime();
  OmarchyForALook();
#if BUILDFLAG(IS_POSIX)
  FoldersThemselves();
#endif

  if (failures) {
    std::cerr << failures << " of " << checks << " checks failed\n";
    return 1;
  }
  std::cout << "USER_THEMES_PASS " << checks << " checks\n";
  return 0;
}
