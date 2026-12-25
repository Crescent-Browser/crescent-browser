// Copyright 2026 Crescent Authors. MIT License.
// Three colours, palette themes and Save as theme (issue #281, PR 2b), all with temporary folders:
//   * a third colour is a third stop in Afterglow's sidebar, is stored and read back, and changes nothing in the other rules;
//   * a folder with only a colors.toml is a theme, drawn by the palette rules and readable in light and dark; --omarchy-themes=<folder> loads a copy of every
//     theme folder there as well;
//   * a stored choice whose rules this computer cannot draw is kept as it is;
//   * Save as theme writes a new folder that draws the look it was made from, never over anything, and is refused where Crescent may not write.
// The built-in themes' own oracles are theme_files_smoke's.
#include <algorithm>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/environment.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_writer.h"
#include "base/run_loop.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/values.h"
#include "build/build_config.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/config_service.h"
#include "crescent/look_history.h"
#include "crescent/onboarding_spaces.h"
#include "crescent/smoke_files.h"
#include "crescent/theme_files.h"
#include "crescent/theme_save.h"
#include "crescent/theme_test_support.h"
#include "crescent/themes.h"

#if BUILDFLAG(IS_POSIX)
#include <signal.h>
#include <sys/resource.h>
#endif

namespace {

using crescent::PrismColor;
using crescent::PrismRGB;
using crescent::Theme;
using crescent::ThemeRef;
using crescent::ThemeScheme;
using crescent::ThemeSettings;
using crescent::ThemeTokens;
namespace themecolor = crescent::themecolor;
namespace config = crescent::config;

constexpr char kOmarchySwitch[] = "omarchy-themes";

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

std::string Hex(PrismColor c) { return themecolor::ToHex(c); }

// A temporary config folder.
struct Folder {
  Folder() { Require(dir.CreateUniqueTempDir(), "temp dir"); }
  base::FilePath Config() const { return dir.GetPath().AppendASCII("config"); }
  base::FilePath Themes() const { return Config().AppendASCII("themes"); }
  base::FilePath Theme(const std::string& id) const { return Themes().AppendASCII(id); }
  void Write(const std::string& id, const std::string& text, const char* file = "crescent.toml") const {
    base::CreateDirectory(Theme(id));
    Require(base::WriteFile(Theme(id).AppendASCII(file), text), "write " + id);
  }
  base::ScopedTempDir dir;
};

std::vector<config::ThemeStatus> Install(const Folder& folder) {
  const crescent::ShippedThemes shipped = crescent::ReadShippedThemes(crescent::ShippedDefaultsForTesting());
  crescent::UserThemeFiles own = crescent::ReadUserThemes(folder.Config(), shipped.files);
  crescent::SetUserThemes(std::move(own.themes));
  return std::move(own.statuses);
}

const config::ThemeStatus* StatusOf(const std::vector<config::ThemeStatus>& statuses, const std::string& id) {
  for (const auto& status : statuses)
    if (status.user && status.id == id) return &status;
  return nullptr;
}

ThemeRef Ref(const std::string& id) {
  const crescent::UserTheme* own = crescent::FindUserTheme(id);
  Require(own != nullptr, id + " is loaded");
  return own ? own->Ref() : ThemeRef(Theme::kPrism);
}

ThemeSettings Look(const ThemeRef& theme, ThemeScheme scheme, const std::string& preset = std::string()) {
  ThemeSettings s = crescent::DefaultThemeSettings(theme);
  s.preset = preset;
  s.chosen_scheme = scheme;
  return s;
}

ThemeTokens Resolve(const ThemeSettings& s, bool system_dark = true) { return crescent::ResolveTheme(s, system_dark); }

// What a Space keeps of a look, read back.
std::optional<ThemeSettings> ThroughSpace(const ThemeSettings& s, base::DictValue* stored = nullptr) {
  base::DictValue space;
  space.Set("look", crescent::SpaceLookDict(s));
  if (stored) *stored = space.FindDict("look")->Clone();
  return crescent::SpaceLookSettings(space, s.prism_mode);
}

void ThreeColours() {
  for (bool dark : {false, true}) {
    const std::string label = dark ? "dark: " : "light: ";
    ThemeSettings two = Look(Theme::kAfterglow, dark ? ThemeScheme::kDark : ThemeScheme::kLight);
    two.custom1 = PrismRGB(0xC2, 0x3A, 0x6B);
    two.custom2 = PrismRGB(0x2B, 0x6C, 0xB0);
    two.space_look = true;
    ThemeSettings three = two;
    three.custom3 = PrismRGB(0xE8, 0xB2, 0x3A);
    const ThemeTokens a = Resolve(two), b = Resolve(three);
    Require(a.sidebar_middle == 0, label + "two colours have no middle stop");
    Require(themecolor::A(b.sidebar_middle) == 0xFF, label + "three colours have one");
    Require(a.sidebar_top == b.sidebar_top && a.sidebar_bottom == b.sidebar_bottom && a.accent == b.accent && a.frame == b.frame,
            label + "the ends of the sidebar and the accent stay");
    Require(themecolor::Contrast(b.text, b.sidebar_middle) >= (dark ? 9.0 : 7.0), label + "the text reads on the middle");
    base::DictValue stored;
    const auto back = ThroughSpace(three, &stored);
    Require(stored.FindString("custom3") && *stored.FindString("custom3") == "#e8b23a", label + "stored: " + Json(stored));
    Require(back && back->custom3 == three.custom3 && Resolve(*back) == b, label + "and read back");
    // One colour: only the first stays.
    ThemeSettings one = two;
    one.custom2.reset();
    Require(Resolve(one).sidebar_middle == 0, label + "one picked colour has no middle");
    // A third with no second, as a stored choice may say, is one colour, and stays stored.
    ThemeSettings gap = one;
    gap.custom3 = three.custom3;
    Require(Resolve(gap) == Resolve(one), label + "a third colour with no second is not drawn");
    base::DictValue kept;
    const auto read = ThroughSpace(gap, &kept);
    Require(read && read->custom3 == gap.custom3 && kept.FindString("custom3") && !kept.FindString("custom2"), label + "and stays as stored: " + Json(kept));
  }
  // The other rule sets draw the same with a third colour stored.
  for (Theme rules : {Theme::kPrism, Theme::kLumen, Theme::kEclipse, Theme::kMeridian}) {
    for (bool dark : {false, true}) {
      ThemeSettings s = Look(rules, dark ? ThemeScheme::kDark : ThemeScheme::kLight);
      s.custom1 = PrismRGB(0xC2, 0x3A, 0x6B);
      ThemeSettings with = s;
      with.custom3 = PrismRGB(0xE8, 0xB2, 0x3A);
      Require(Resolve(s) == Resolve(with), std::string("a third colour changes nothing in ") + crescent::ThemeId(rules));
    }
  }
  // A shade of three colours; a picked first colour replaces all of them.
  Folder folder;
  folder.Write("tricolour",
               "name = \"Tricolour\"\nbase = \"afterglow\"\ndefault_shade = \"flag\"\n[shades.flag]\nname = \"Flag\"\nprimary = \"#D6E5C6\"\n"
               "secondary = \"#D9C8EC\"\ntertiary = \"#F2C9A0\"\naccent = \"#6F8F4E\"\n");
  Install(folder);
  const ThemeRef theme = Ref("tricolour");
  ThemeSettings s = Look(theme, ThemeScheme::kLight);
  Require(themecolor::A(Resolve(s).sidebar_middle) == 0xFF, "a shade's tertiary is the middle stop");
  s.custom1 = PrismRGB(0xC2, 0x3A, 0x6B);
  Require(Resolve(s).sidebar_middle == 0, "a picked colour replaces the shade's three");
  s.custom1.reset();
  Require(Resolve(Look(theme, ThemeScheme::kLight, "sage")).sidebar_middle == 0, "a two-colour shade has no middle");
}

// ---- Palette themes ----

// Values of our own, chosen so that no readability rule has to move anything.
constexpr char kDusk[] =
    "accent = \"#80a8f0\"\nbackground = \"#16181f\"\ndark_background = \"#111319\"\nlighter_background = \"#22252f\"\nforeground = \"#e6e8ee\"\n"
    "dark_foreground = \"#a9aebc\"\nbright_foreground = \"#ffffff\"\nselection = \"#262c40\"\nmuted = \"#3a3f4e\"\n"
    "color1 = \"#f08090\"\ncolor2 = \"#90c870\"\ncolor3 = \"#d8b070\"\ncolor4 = \"#7ca0ea\"\ncolor5 = \"#b098e8\"\ncolor6 = \"#80c8f0\"\n";

// Every pair the palette rules promise to keep readable.
void Readable(const ThemeTokens& t, const std::string& label) {
  for (PrismColor surface : {t.sidebar_top, t.sidebar_bottom}) {
    Require(themecolor::Contrast(t.text, surface) >= config::kPaletteTextContrast, label + "sidebar text");
    Require(themecolor::Contrast(t.tab_text, surface) >= config::kPaletteTextContrast, label + "tab titles");
    Require(themecolor::Contrast(t.text_dim, surface) >= config::kPaletteDimContrast, label + "dim text");
  }
  Require(themecolor::Contrast(t.panel_text, t.panel) >= config::kPaletteTextContrast, label + "panel text");
  Require(themecolor::Contrast(t.panel_dim, t.panel) >= config::kPaletteDimContrast, label + "panel dim text");
  Require(themecolor::Contrast(t.tab_selected_text, t.tab_selected) >= config::kPaletteSelectedContrast, label + "selected tab");
  Require(themecolor::Contrast(t.panel_selected_text, t.panel_selected) >= config::kPaletteSelectedContrast, label + "selected panel row");
  Require(themecolor::Contrast(t.tab_selected, themecolor::Mix(t.sidebar_top, t.sidebar_bottom, 0.5)) >= config::kPaletteSelectedStandsOut,
          label + "the selected tab stands out");
  Require(themecolor::Contrast(t.page_bar_text, t.page_bar) >= 7.0 && themecolor::Contrast(t.page_bar_dim, t.page_bar) >= 4.5, label + "page bar");
}

void PaletteTheme() {
  Folder folder;
  folder.Write("slow-dusk", kDusk, "colors.toml");
  folder.Write("slow-dusk", "an icon theme", "icons.theme");  // Omarchy's other files are nothing to us
  folder.Write("named", kDusk, "colors.toml");
  folder.Write("named",
               "name = \"Evening\"\nsummary = \"Mine\"\nscheme = \"light\"\ntexture = \"dots\"\ngrain = 0\nglow = 0\n[shades.x]\nprimary = \"#102030\"\n"
               "[tokens]\ncontent_radius = 6\n[tokens.dark]\nframe = \"#000000\"\n");
  const auto statuses = Install(folder);
  const auto* plain = StatusOf(statuses, "slow-dusk");
  Require(plain && plain->error.empty() && plain->warnings.empty(), "a colors.toml alone loads without a word");
  const auto* named = StatusOf(statuses, "named");
  Require(named && named->error.empty() && named->warnings.size() == 1 && named->warnings[0].starts_with("shades are ignored"),
          "its [shades] are warned about" + (named && !named->warnings.empty() ? ": " + named->warnings[0] : std::string()));

  const ThemeRef theme = Ref("slow-dusk");
  Require(theme.rules == Theme::kPalette && !theme.built_in(), "drawn by the palette rules");
  Require(crescent::ThemeName(theme) == u"Slow Dusk" && crescent::ThemeSummary(theme) == u"Colours from colors.toml" &&
              crescent::ThemePresetLabel(theme) == u"Accent",
          "its name from the folder, the summary and the picker's label");
  std::vector<std::string> shades;
  for (const auto& preset : crescent::ThemePresets(theme)) shades.push_back(preset.id);
  Require(shades.size() >= 7 && shades[0] == "accent" && shades[1] == "red" && std::find(shades.begin(), shades.end(), "x") == shades.end(),
          "the accent, which is no hue, then its hues, red first");
  const auto& chosen = crescent::DefaultThemePreset(theme);
  Require(chosen.id == "accent" && chosen.primary == 0xFF80A8F0u && chosen.name == u"Accent", "the default is the accent itself: " + chosen.id);

  const ThemeTokens dark = Resolve(Look(theme, ThemeScheme::kAuto), /*system_dark=*/false);
  Require(dark.dark, "auto is the palette's own mode, whatever the computer's is");
  Require(dark.sidebar_top == 0xFF16181Fu && dark.sidebar_bottom == 0xFF111319u && dark.frame == 0xFF111319u && dark.toolbar == 0xFF111319u &&
              dark.omnibox == 0xFF16181Fu && dark.panel == 0xFF22252Fu && dark.text == 0xFFE6E8EEu && dark.text_dim == 0xFFA9AEBCu &&
              dark.separator == 0xFF3A3F4Eu && dark.panel_line == 0xFF3A3F4Eu && dark.accent == 0xFF80A8F0u && dark.seed == 0xFF80A8F0u &&
              dark.tab_selected == themecolor::Mix(0xFF262C40u, 0xFF80A8F0u, 0.2),
          "the mapping table");
  Require(dark.sidebar_middle == 0 && dark.toolbar_style == crescent::ToolbarStyle::kStandard, "no third stop, the standard toolbar");
  const ThemeTokens light = Resolve(Look(theme, ThemeScheme::kLight));
  Require(!light.dark && themecolor::Luminance(light.sidebar_top) > themecolor::Luminance(light.text), "Light turns it round");
  for (const auto& preset : crescent::ThemePresets(theme)) {
    for (ThemeScheme scheme : {ThemeScheme::kDark, ThemeScheme::kLight}) {
      const ThemeTokens t = Resolve(Look(theme, scheme, preset.id));
      Readable(t, "dusk " + preset.id + (t.dark ? " dark: " : " light: "));
    }
  }
  Require(Resolve(Look(theme, ThemeScheme::kDark, "red")).accent == 0xFFF08090u, "a shade sets the accent");
  ThemeSettings picked = Look(theme, ThemeScheme::kDark);
  picked.custom1 = PrismRGB(0x20, 0xC0, 0x90);
  Require(Resolve(picked).accent == 0xFF20C090u, "so does a picked colour");

  const ThemeRef evening = Ref("named");
  Require(evening.rules == Theme::kPalette && crescent::ThemeName(evening) == u"Evening" && crescent::ThemeSummary(evening) == u"Mine", "crescent.toml names it");
  const ThemeSettings s = crescent::DefaultThemeSettings(evening);
  Require(s.scheme() == ThemeScheme::kLight && s.texture() == crescent::SidebarTexture::kDots && s.grain() == 0 && s.glow() == 0, "its defaults");
  Require(Resolve(Look(evening, ThemeScheme::kDark)).frame == 0xFF000000u && Resolve(Look(evening, ThemeScheme::kDark)).content_radius == 6 &&
              Resolve(s).frame != 0xFF000000u,
          "its [tokens] apply on top");

  // Stored, and then gone from this computer.
  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterStringPref(crescent::kThemePref, "prism");
  prefs.registry()->RegisterDictionaryPref(crescent::kThemeOptionsPref);
  prefs.registry()->RegisterStringPref(crescent::kAppearanceModePref, "spectrum");
  ThemeSettings red = Look(theme, ThemeScheme::kAuto, "red");
  red.space_look = true;
  Require(crescent::WriteThemeSettings(&prefs, red), "written");
  base::DictValue stored;
  ThroughSpace(red, &stored);
  Require(stored.FindString("rules") && *stored.FindString("rules") == "palette", "a look says its rules are palette: " + Json(stored));
  const base::DictValue options = prefs.GetDict(crescent::kThemeOptionsPref).Clone();
  crescent::SetUserThemes({});
  for (const char* rules : {"palette", "nebula"}) {
    base::DictValue look = stored.Clone();
    look.Set("rules", rules);
    base::DictValue space;
    space.Set("look", look.Clone());
    const auto gone = crescent::SpaceLookSettings(space, crescent::AppearanceMode::kSpectrum);
    Require(gone && gone->theme.id == "slow-dusk" && gone->theme.rules == Theme::kPrism, std::string("without it, Prism: ") + rules);
    if (!gone) continue;
    Require(Resolve(*gone).sidebar_fill == Resolve(Look(Theme::kPrism, ThemeScheme::kAuto)).sidebar_fill, "painted as Prism");
    const base::DictValue again = crescent::SpaceLookDict(*gone, &look);
    Require(again == look, std::string("and kept as it was, rules ") + rules + ": " + Json(again));
    ThemeSettings changed = *gone;
    changed.chosen_grain = 12;
    base::DictValue expected = look.Clone();
    expected.Set("grain", 12);
    Require(crescent::SpaceLookDict(changed, &look) == expected, std::string("only what changed is written: ") + rules);
  }
  const ThemeSettings profile = crescent::ReadThemeSettings(&prefs);
  Require(crescent::WriteThemeSettings(&prefs, profile) && prefs.GetDict(crescent::kThemeOptionsPref) == options, "the Profile's choice too");

  // A theme whose colours are gone while its rules still say palette draws as Prism.
  ThemeSettings orphan = Look(Theme::kPrism, ThemeScheme::kDark);
  orphan.theme = ThemeRef("slow-dusk", Theme::kPalette, "Slow Dusk");
  Require(Resolve(orphan).sidebar_top == crescent::prism::kWashTop && Resolve(orphan).theme == Theme::kPrism, "palette rules without a palette are Prism");
}

// Every theme folder of an Omarchy checkout, copied into a temporary config folder.
void OmarchyThemes() {
  const base::FilePath from = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath(kOmarchySwitch);
  if (from.empty() || !base::DirectoryExists(from)) {
    std::cout << "OMARCHY skipped: no --" << kOmarchySwitch << "=<folder>\n";
    return;
  }
  Folder folder;
  base::CreateDirectory(folder.Themes());
  std::vector<std::string> ids;
  base::FileEnumerator all(from, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = all.Next(); !path.empty(); path = all.Next()) {
    const std::string id = path.BaseName().AsUTF8Unsafe();
    ids.push_back(id);
    Require(base::CopyDirectory(path, folder.Theme(id), /*recursive=*/true), "copy " + id);
  }
  std::sort(ids.begin(), ids.end());
  Require(!ids.empty(), "there are theme folders there");
  const auto statuses = Install(folder);
  size_t loaded = 0;
  for (const std::string& id : ids) {
    const auto* status = StatusOf(statuses, id);
    const crescent::UserTheme* own = crescent::FindUserTheme(id);
    Require(status && status->error.empty() && own, id + " loads: " + (status ? status->error : "no status"));
    if (!status || !own) continue;
    ++loaded;
    const ThemeRef theme = own->Ref();
    Require(theme.rules == Theme::kPalette && own->data.palette && !crescent::ThemePresets(theme).empty(), id + " is a palette theme with shades");
    if (!own->data.palette) continue;
    for (const auto& [hue, color] : own->data.palette->hues) {
      std::string tile = hue;
      std::replace(tile.begin(), tile.end(), '_', '-');
      if (const auto* preset = crescent::FindPreset(theme, tile)) Require(preset->primary == color, id + ": " + tile + " stays as written");
    }
    Require(crescent::DefaultThemePreset(theme).primary == own->data.palette->accent, id + ": the default is the accent");
    for (const auto& preset : crescent::ThemePresets(theme)) {
      for (ThemeScheme scheme : {ThemeScheme::kDark, ThemeScheme::kLight}) {
        const ThemeTokens t = Resolve(Look(theme, scheme, preset.id));
        Readable(t, id + " " + preset.id + (t.dark ? " dark: " : " light: "));
      }
    }
    const ThemeTokens t = Resolve(Look(theme, ThemeScheme::kAuto));
    Require(t.dark == !own->data.palette->light, id + ": auto is its own mode");
    std::cout << "OMARCHY " << id << " | " << base::UTF16ToUTF8(crescent::ThemeName(theme)) << " | " << (t.dark ? "dark" : "light") << " | shades "
              << crescent::ThemePresets(theme).size() << " (default " << crescent::DefaultThemePreset(theme).id << ") | warnings " << status->warnings.size();
    for (const std::string& warning : status->warnings) std::cout << " [" << warning << "]";
    std::cout << " | sidebar " << Hex(t.sidebar_top) << " text " << Hex(t.text) << " accent " << Hex(t.accent) << " selected " << Hex(t.tab_selected) << "\n";
  }
  std::cout << "OMARCHY loaded " << loaded << " of " << ids.size() << "\n";
}

// ---- Save as theme ----

struct Saver {
  explicit Saver(base::FilePath config_folder, bool may_save = true) {
    crescent::ConfigServiceOptions options;
    options.config_folder = std::move(config_folder);
    options.defaults_folder = crescent::ShippedDefaultsForTesting();
    options.may_save_themes = may_save;
    CHECK(status_dir.CreateUniqueTempDir());
    options.status_file = status_dir.GetPath().AppendASCII("config-status.json");
    service = std::make_unique<crescent::ConfigService>(std::move(options));
    base::RunLoop loop;
    auto subscription = service->Subscribe(loop.QuitClosure());
    service->Start();
    if (!service->loaded()) loop.Run();
  }
  ~Saver() {
    service.reset();
    base::RunLoop().RunUntilIdle();
  }
  crescent::ConfigThemeResult Save(const ThemeSettings& look, const std::string& name) {
    return Send(crescent::MakeSavedTheme(look, service->themes(), name));
  }
  crescent::ConfigThemeResult Send(config::SavedTheme theme) {
    crescent::ConfigThemeResult result;
    base::RunLoop loop;
    service->SaveTheme(std::move(theme), base::BindOnce(
                                                                                    [](crescent::ConfigThemeResult* out, base::OnceClosure done,
                                                                                       crescent::ConfigThemeResult answer) {
                                                                                      *out = std::move(answer);
                                                                                      std::move(done).Run();
                                                                                    },
                                                                                    &result, loop.QuitClosure()));
    loop.Run();
    return result;
  }
  base::ScopedTempDir status_dir;
  std::unique_ptr<crescent::ConfigService> service;
};

std::string ReadText(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}

size_t Times(const std::string& text, const std::string& what) {
  size_t times = 0;
  for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) ++times;
  return times;
}

std::string Taken(const std::string& name) { return "There is already a theme named \u201c" + name + "\u201d. Choose another name."; }

// Saves `look` and checks the new theme, chosen as the editor chooses it, draws the same window. Returns its id.
std::string SaveAndCompare(Saver& saver, ThemeSettings look, const std::string& name) {
  look.space_look = true;  // the editor saves from a Space's own look
  const auto result = saver.Save(look, name);
  Require(result.ok, name + " saves: " + result.message);
  if (!result.ok) return std::string();
  const crescent::UserTheme* own = crescent::FindUserTheme(result.id);
  Require(own != nullptr, name + " is in the new list at once");
  if (!own) return result.id;
  const ThemeSettings saved = crescent::SavedThemeLook(own->Ref(), look);
  const auto through = ThroughSpace(saved);
  Require(through.has_value(), name + " is a Space's look");
  for (bool system_dark : {false, true}) {
    const ThemeTokens before = Resolve(look, system_dark), after = Resolve(through ? *through : saved, system_dark);
    if (before == after) {
      Require(true, name);
      continue;
    }
    std::string differ;
#define FIELD(field)                                                                                                                 \
  if (before.field != after.field)                                                                                                   \
    differ += std::string(" " #field " ") + std::to_string(static_cast<uint32_t>(before.field)) + "→" + std::to_string(static_cast<uint32_t>(after.field));
    FIELD(theme) FIELD(dark) FIELD(sidebar_fill) FIELD(texture) FIELD(sidebar_top) FIELD(sidebar_middle) FIELD(sidebar_bottom) FIELD(glow) FIELD(grain_alpha)
    FIELD(frame) FIELD(toolbar_style) FIELD(toolbar) FIELD(omnibox) FIELD(omnibox_hover) FIELD(text) FIELD(text_dim) FIELD(icon) FIELD(separator)
    FIELD(page_bar) FIELD(page_bar_text) FIELD(page_bar_dim) FIELD(page_bar_hover) FIELD(page_bar_danger) FIELD(page_bar_line) FIELD(tab_selected)
    FIELD(tab_selected_text) FIELD(tab_hover) FIELD(tab_text) FIELD(accent) FIELD(accent_ink) FIELD(panel) FIELD(panel_line) FIELD(panel_text)
    FIELD(panel_dim) FIELD(panel_selected) FIELD(panel_selected_text) FIELD(panel_button) FIELD(panel_chamfer) FIELD(panel_radius) FIELD(panel_hairline)
    FIELD(content_inset) FIELD(content_radius) FIELD(seed) FIELD(seed_variant) FIELD(bar_outline) FIELD(bar_outline_width) FIELD(bar_line) FIELD(bar_line_width)
    FIELD(bar_line_edge) FIELD(bar_radius) FIELD(bar_selection) FIELD(bar_outline_from)
#undef FIELD
    if (before.bar_outline_chosen != after.bar_outline_chosen) differ += " bar_outline_chosen";
    if (before.bar_line_colors != after.bar_line_colors) differ += " bar_line_colors";
    Require(false, name + " looks as it did (" + (system_dark ? "dark" : "light") + "):" + differ);
  }
  return result.id;
}

// What a Space chose for its command bar is written as the theme's own tokens, over what the theme it had says.
void SaveBarLooks() {
  Folder folder;
  folder.Write("lined",
               "name = \"Lined\"\nbase = \"meridian\"\n[tokens]\nbar_line = \"colors\"\nbar_line_colors = [\"#ff8800\", \"#0088ff\"]\nbar_line_edge = \"all\"\n"
               "bar_outline_width = 0\nbar_radius = 20\n[tokens.dark]\nbar_outline = \"#ffffff\"\nbar_line = \"accent\"\n[tokens.light]\nbar_outline = \"#000000\"\n");
  Install(folder);
  Saver saver(folder.Config());
  int number = 0;
  const auto save = [&](const ThemeSettings& look) { return SaveAndCompare(saver, look, "Bar " + std::to_string(++number)); };
  for (const crescent::ThemeRef& theme : {crescent::ThemeRef(Theme::kPrism), crescent::ThemeRef(Theme::kMeridian), Ref("lined")}) {
    ThemeSettings s = Look(theme, ThemeScheme::kAuto);
    save(s);
    s.bar_border = crescent::kBarBorderAccent;
    save(s);  // one accent for light and one for dark, where there are two
    s.bar_border = PrismRGB(0xFF, 0xFF, 0xFF);
    s.bar_line = crescent::BarLine::kNone;
    save(s);
    s.bar_border = PrismRGB(0x80, 0x80, 0x80);  // too close to some sidebars: refused before and after alike
    s.bar_line = crescent::BarLine::kColors;
    s.bar_line_colors = {{0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu}, 3};
    s.bar_line_edge = crescent::BarLineEdge::kAll;
    const std::string id = save(s);
    const std::string text = ReadText(folder.Theme(id).AppendASCII("crescent.toml"));
    Require(text.find("bar_line_colors = [\"#ff0000\", \"#00ff00\", \"#0000ff\"]") != std::string::npos && text.find("bar_line_edge = \"all\"") != std::string::npos,
            "the line is in the file: " + text);
    s.bar_line_colors = {};  // as a stored look whose colours cannot be read: the accent is drawn, and written
    save(s);
    s.bar_line = crescent::BarLine::kSpectrum;
    s.bar_line_edge = crescent::BarLineEdge::kTop;
    save(s);
    // With colours the Space picked: the theme's own do not come back, the bar's do.
    s.custom1 = PrismRGB(0x7A, 0x3F, 0xD1);
    if (theme.rules != Theme::kPrism) save(s);
  }
}

void SaveLooks() {
  Folder folder;
  folder.Write("tinted",
               "name = \"Tinted\"\nbase = \"afterglow\"\n[tokens]\nsidebar_top = \"#f4ece0\"\ncontent_radius = 6\n[tokens.dark]\nsidebar_top = \"#1a1410\"\n");
  folder.Write("deep-1", "name = \"Deep 1\"\nbase = \"meridian\"\n");
  folder.Write("deep-2", "name = \"Deep 2\"\nbase = \"deep-1\"\n");
  folder.Write("deep-3", "name = \"Deep 3\"\nbase = \"deep-2\"\n");
  folder.Write("deep-4", "name = \"Deep 4\"\nbase = \"deep-3\"\n");
  folder.Write("slow-dusk", kDusk, "colors.toml");
  folder.Write("slow-dusk", "[tokens]\ncontent_radius = 4\n");
  // Eclipse four bases down, with a surface of its own that the Pixel surfaces also paint.
  folder.Write("night-1", "name = \"Night 1\"\nbase = \"eclipse\"\n");
  folder.Write("night-2", "name = \"Night 2\"\nbase = \"night-1\"\n");
  folder.Write("night-3", "name = \"Night 3\"\nbase = \"night-2\"\n");
  folder.Write("night-4", "name = \"Night 4\"\nbase = \"night-3\"\n[tokens]\nseparator = \"#ff2060\"\n");
  const std::string forty = "A theme with a name of forty bytes, yes.";
  folder.Write("long", "name = \"" + forty + "\"\nbase = \"prism\"\n");
  folder.Write("ghost", "name = \"Ghost\"\nbase = \"prism\"\n");
  Install(folder);
  Saver saver(folder.Config());

  // A name a theme has is refused, whether the list says so or only the disk does.
  base::DeletePathRecursively(folder.Theme("ghost"));
  auto refused = saver.Save(Look(Theme::kPrism, ThemeScheme::kAuto), "GHOST");
  Require(!refused.ok && refused.message == Taken("GHOST"), "a listed theme's name: " + refused.message);
  folder.Write("by-hand", "name = \"Made By Hand\"\nbase = \"prism\"\n");
  refused = saver.Save(Look(Theme::kPrism, ThemeScheme::kAuto), " made by hand ");
  Require(!refused.ok && refused.message == Taken("made by hand"), "a name that is only on disk: " + refused.message);
  for (const std::string& name : {std::string("Prism"), std::string("prism "), std::string("AFTERGLOW")}) {
    refused = saver.Save(Look(Theme::kPrism, ThemeScheme::kAuto), name);
    Require(!refused.ok && refused.message.starts_with("There is already a theme named"), "a built-in name: " + name + " " + refused.message);
  }
  Require(!base::PathExists(folder.Theme("ghost")) && !base::PathExists(folder.Theme("prism-2")) && !base::PathExists(folder.Theme("made-by-hand")),
          "and nothing is made");
  // The name offered is cut so that its number fits.
  const std::string offered = crescent::SuggestedThemeName(Look(Ref("long"), ThemeScheme::kAuto));
  Require(offered.size() <= config::kMaxThemeNameBytes && offered.ends_with(" 2"), "a long name offered: " + offered);

  // The one printed for the report: Afterglow in three picked colours.
  ThemeSettings s = Look(Theme::kAfterglow, ThemeScheme::kDark);
  s.custom1 = PrismRGB(0xC2, 0x3A, 0x6B);
  s.custom2 = PrismRGB(0x2B, 0x6C, 0xB0);
  s.custom3 = PrismRGB(0xE8, 0xB2, 0x3A);
  s.chosen_texture = crescent::SidebarTexture::kRipples;
  s.chosen_grain = 30;
  s.chosen_glow = 20;
  s.space_look = true;
  Require(crescent::SuggestedThemeName(s) == "Afterglow Custom", "the suggested name for picked colours");
  Require(crescent::SuggestedThemeName(Look(Theme::kAfterglow, ThemeScheme::kAuto, "dusk")) == "Afterglow Dusk", "and for a shade");
  Require(crescent::SuggestedThemeName(Look(Theme::kPrism, ThemeScheme::kAuto)) == "Prism Custom", "and for a theme with no shades");

  const base::FilePath first = folder.Theme("my-evening").AppendASCII("crescent.toml");
  const auto& before_list = crescent::UserThemes();
  const crescent::UserTheme* held = crescent::FindUserTheme("tinted");
  const size_t count = before_list.size();
  int themes_changed = 0, service_changed = 0;
  auto themes_subscription = crescent::SubscribeUserThemes(base::BindRepeating([](int* n) { ++*n; }, &themes_changed));
  auto service_subscription = saver.service->Subscribe(base::BindRepeating([](int* n) { ++*n; }, &service_changed));
  Require(SaveAndCompare(saver, s, "My Evening") == "my-evening", "the folder is named from the theme's name");
  Require(themes_changed == 1 && service_changed >= 1, "listeners are told");
  Require(crescent::UserThemes().size() == count + 1 && before_list.size() == count, "a new list; the old one is as it was");
  Require(held && held->id == "tinted" && !held->data.presets.empty(), "and what it handed out can still be read");
  const std::string text = ReadText(first);
  std::cout << "---- themes/my-evening/crescent.toml ----\n" << text << "----\n";
  Require(text.starts_with("# Your own theme for Crescent Browser") && text.find("name = \"My Evening\"\nbase = \"afterglow\"\n") != std::string::npos &&
              text.find("[shades.my-evening]") != std::string::npos && text.find("tertiary = \"#e8b23a\"") != std::string::npos,
          "its text");
  Require(!base::PathExists(folder.Theme("my-evening").AppendASCII("colors.toml")), "no colors.toml");
  Require(ReadText(saver.status_dir.GetPath().AppendASCII("config-status.json")).find("\"id\": \"my-evening\"") != std::string::npos, "config-status.json");
  const auto* status = StatusOf(saver.service->themes(), "my-evening");
  Require(status && status->error.empty() && status->warnings.empty() && status->base == std::vector<std::string>{"afterglow"}, "loaded cleanly");
#if BUILDFLAG(IS_POSIX)
  int mode = 0;
  Require(base::GetPosixFilePermissions(first, &mode) && mode == 0600, "0600");
  Require(base::GetPosixFilePermissions(folder.Theme("my-evening"), &mode) && mode == 0700, "in a folder of 0700");
#endif

  Require(text.find("[shades.my-evening]\nname = \"Custom\"\n") != std::string::npos, "picked colours make a shade called Custom");
  for (const auto& swatch : crescent::ThemeSwatches()) Require(swatch.name != u"My Evening \u00b7 My Evening", "no theme says its name twice");

  // The same name again is refused; a name that only gives the same id is numbered. Folders that are there are never written into.
  const auto again = saver.Save(s, "My Evening");
  Require(!again.ok && again.message == Taken("My Evening"), "the same name: " + again.message);
  Require(!base::PathExists(folder.Theme("my-evening-2")), "makes nothing");
  Require(SaveAndCompare(saver, s, "My Evening!") == "my-evening-2", "numbered");
  Require(ReadText(first) == text, "the first is as it was");
  // The name offered skips the taken ones.
  ThemeSettings picked_lumen = Look(Theme::kLumen, ThemeScheme::kAuto);
  picked_lumen.custom1 = PrismRGB(0x44, 0x55, 0x66);
  Require(crescent::SuggestedThemeName(picked_lumen) == "Lumen Custom", "the first offer");
  SaveAndCompare(saver, picked_lumen, "lumen custom");
  Require(crescent::SuggestedThemeName(picked_lumen) == "Lumen Custom 2", "then a number");
  SaveAndCompare(saver, picked_lumen, "Lumen Custom 2");
  Require(crescent::SuggestedThemeName(picked_lumen) == "Lumen Custom 3", "and the next");
  base::CreateDirectory(folder.Theme("taken"));
  Require(SaveAndCompare(saver, s, "Taken") == "taken-2" && base::IsDirectoryEmpty(folder.Theme("taken")), "an empty folder is taken too");
  Require(SaveAndCompare(saver, s, "Prism!") == "prism-2", "a built-in id is never a folder");

  // Every kind of look, each drawn as it was.
  ThemeSettings prism = Look(Theme::kPrism, ThemeScheme::kAuto);
  prism.prism_mode = crescent::AppearanceMode::kMono;
  prism.chosen_texture = crescent::SidebarTexture::kDots;
  SaveAndCompare(saver, prism, "Mono Dots");
  auto shade_name = [&](const std::string& id) {
    const crescent::UserTheme* own = crescent::FindUserTheme(id);
    return own ? base::UTF16ToUTF8(crescent::DefaultThemePreset(own->Ref()).name) : std::string("(not listed)");
  };
  const std::string as_it_is = SaveAndCompare(saver, Look(Theme::kAfterglow, ThemeScheme::kAuto, "dusk"), "Dusk As It Is");
  Require(shade_name(as_it_is) == "Dusk", "a shade that was not changed keeps its name: " + shade_name(as_it_is));
  if (!as_it_is.empty()) {
    const std::string as_it_is_text = ReadText(folder.Theme(as_it_is).AppendASCII("crescent.toml"));
    Require(as_it_is_text.find("[shades.") == std::string::npos && as_it_is_text.find("default_shade = \"dusk\"") != std::string::npos,
            "an unchanged shade is pointed to, not copied:\n" + as_it_is_text);
    int dusks = 0;
    if (const crescent::UserTheme* own = crescent::FindUserTheme(as_it_is)) {
      for (const crescent::ThemePreset& shade : crescent::ThemePresets(own->Ref())) dusks += shade.name == u"Dusk";
    }
    Require(dusks == 1, "one Dusk tile, not two: " + base::NumberToString(dusks));
  }
  const crescent::ThemePreset* amber = crescent::FindPreset(Theme::kLumen, "amber");
  CHECK(amber);
  ThemeSettings same_colour = Look(Theme::kLumen, ThemeScheme::kAuto);
  same_colour.custom1 = amber->primary;
  const std::string typed = SaveAndCompare(saver, same_colour, "Typed Amber");
  Require(shade_name(typed) == "Amber", "a shade's own colour typed in is that shade: " + shade_name(typed));
  SaveAndCompare(saver, Look(Theme::kLumen, ThemeScheme::kAuto, "red"), "Lumen Red");
  ThemeSettings lumen = Look(Theme::kLumen, ThemeScheme::kAuto);
  lumen.custom1 = PrismRGB(0x10, 0x90, 0x70);
  lumen.space_look = true;
  lumen.chosen_grain = 40;
  SaveAndCompare(saver, lumen, "Lumen Picked");
  SaveAndCompare(saver, Look(Theme::kEclipse, ThemeScheme::kAuto, "ice"), "Eclipse Ice");
  SaveAndCompare(saver, Look(Theme::kEclipse, ThemeScheme::kAuto, "pixel"), "Pixel Kept");
  ThemeSettings pixel = Look(Theme::kEclipse, ThemeScheme::kAuto, "pixel");
  pixel.custom1 = PrismRGB(0xFF, 0x80, 0x20);
  SaveAndCompare(saver, pixel, "Pixel Orange");
  const std::string deep_pixel = SaveAndCompare(saver, Look(Ref("night-4"), ThemeScheme::kAuto, "pixel"), "Deep Pixel");
  const std::string deep_text = deep_pixel.empty() ? std::string() : ReadText(folder.Theme(deep_pixel).AppendASCII("crescent.toml"));
  Require(Times(deep_text, "\nseparator = ") == 1 && Times(deep_text, "separator = \"#ff2060\"") == 1 && Times(deep_text, "\nframe = \"#10121b\"") == 1,
          "the theme's own token stays, once, beside the other Pixel surfaces:\n" + deep_text);
  ThemeSettings meridian = Look(Theme::kMeridian, ThemeScheme::kLight);
  meridian.custom1 = PrismRGB(0x80, 0x40, 0xA0);
  SaveAndCompare(saver, meridian, "Meridian Plum");
  const ThemeRef tinted = Ref("tinted");
  SaveAndCompare(saver, Look(tinted, ThemeScheme::kLight, "dusk"), "Tinted Dusk");
  ThemeSettings over = Look(tinted, ThemeScheme::kDark);
  over.custom1 = PrismRGB(0x30, 0x80, 0xC0);
  const std::string flat = SaveAndCompare(saver, over, "Tinted Blue");
  Require(!flat.empty() && ReadText(folder.Theme(flat).AppendASCII("crescent.toml")).find("sidebar_top") == std::string::npos,
          "the colour tokens that would come back are not copied");
  SaveAndCompare(saver, Look(Ref("deep-4"), ThemeScheme::kDark), "Too Deep");
  const ThemeRef dusk = Ref("slow-dusk");
  const std::string palette = SaveAndCompare(saver, Look(dusk, ThemeScheme::kAuto, "red"), "Dusk Red");
  Require(!palette.empty() && base::PathExists(folder.Theme(palette).AppendASCII("colors.toml")), "a palette theme takes its colors.toml along");
  if (!palette.empty()) {
    Require(Ref(palette).rules == Theme::kPalette && crescent::ThemeName(Ref(palette)) == u"Dusk Red", "and stays a palette theme");
  }
  ThemeSettings teal = Look(dusk, ThemeScheme::kLight);
  teal.custom1 = PrismRGB(0x20, 0xC0, 0x90);
  SaveAndCompare(saver, teal, "Dusk Teal");
  // A theme saved from a saved theme.
  SaveAndCompare(saver, Look(Ref("my-evening"), ThemeScheme::kDark), "Evening Again");

  // An editor's theme after a save read changes made by hand: it follows them, and keeps what it knew once the folder is gone.
  folder.Write("moving", "name = \"Moving\"\nbase = \"afterglow\"\n");
  SaveAndCompare(saver, s, "Reads Moving");
  ThemeSettings held_look = Look(Ref("moving"), ThemeScheme::kDark);
  folder.Write("moving", "name = \"Moved\"\nbase = \"meridian\"\n");
  SaveAndCompare(saver, s, "Reads Moved");
  held_look.theme = crescent::ThemeRefNow(held_look);
  Require(held_look.theme.rules == Theme::kMeridian && held_look.theme.name == "Moved" && !crescent::ThemeMissing(held_look.theme), "its new rules and name");
  base::DeletePathRecursively(folder.Theme("moving"));
  ThemeSettings held_palette = Look(Ref("slow-dusk"), ThemeScheme::kDark);
  base::DictValue before_removal;
  ThroughSpace(held_palette, &before_removal);
  SaveAndCompare(saver, s, "Reads Gone");
  held_look.theme = crescent::ThemeRefNow(held_look);
  Require(crescent::ThemeMissing(held_look.theme) && held_look.theme.rules == Theme::kMeridian && held_look.theme.name == "Moved", "then the rules and name it had");
  base::DeletePathRecursively(folder.Theme("slow-dusk"));
  SaveAndCompare(saver, s, "Reads No Dusk");
  held_palette.theme = crescent::ThemeRefNow(held_palette);
  Require(held_palette.theme.rules == Theme::kPrism && held_palette.theme.foreign_rules == "palette" && held_palette.theme.name == "Slow Dusk",
          "a palette theme that is gone is Prism with its rules kept");
  Require(crescent::SpaceLookDict(held_palette, &before_removal) == before_removal, "and its stored look is as it was");

  // What the editor does with the Space: the new look is saved to it, and Undo puts the old one back.
  base::DictValue registry;
  const auto added = crescent::AddOnboardingSpaces(registry, {{u"Calm", u"", ""}}, ThemeSettings());
  Require(added.error == crescent::AddSpacesError::kNone && !added.ids.empty(), "a Space");
  if (added.ids.empty()) return;
  const std::string space = added.ids.back();
  Require(crescent::SetSpaceLook(registry, space, crescent::SpaceLookDict(s)), "its look");
  const base::DictValue step = crescent::SpaceLookStep(registry, space, s);
  const ThemeSettings next = crescent::SavedThemeLook(Ref("my-evening"), s);
  Require(crescent::SetSpaceLook(registry, space, crescent::SpaceLookToSave(registry, space, next)), "switched");
  const auto* record = crescent::FindSpaceRecord(registry, space);
  Require(record && *record->FindDict("look")->FindString("theme") == "my-evening" && !record->FindDict("look")->FindString("custom1"),
          "the Space is on the saved theme, with no colours of its own");
  Require(crescent::SetSpaceLook(registry, space, crescent::SpaceLookToSave(registry, space, s, &step)) &&
              *crescent::FindSpaceRecord(registry, space)->FindDict("look") == step,
          "Undo goes back");
}

std::vector<std::string> Entries(const base::FilePath& folder) {
  std::vector<std::string> names;
  base::FileEnumerator all(folder, /*recursive=*/true, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = all.Next(); !path.empty(); path = all.Next()) names.push_back(path.AsUTF8Unsafe().substr(folder.AsUTF8Unsafe().size()));
  std::sort(names.begin(), names.end());
  return names;
}

void Refusals() {
  const ThemeSettings s = Look(Theme::kAfterglow, ThemeScheme::kDark, "dusk");
  {
    Folder folder;
    Saver saver(folder.Config(), /*may_save=*/false);
    const auto result = saver.Save(s, "No");
    Require(!result.ok && result.message.find("runs with its own data folder") != std::string::npos, "the data folder gate: " + result.message);
    Require(!base::PathExists(folder.Config()), "nothing is made");
  }
  {
    Folder folder;
    Saver saver(folder.Config());
    for (const std::string& name : {std::string(), std::string("   "), std::string(41, 'a'), std::string("two\nlines")}) {
      crescent::ConfigThemeResult result;
      base::RunLoop loop;
      config::SavedTheme theme = crescent::MakeSavedTheme(s, saver.service->themes(), "x");
      theme.name = name;
      saver.service->SaveTheme(theme, base::BindOnce(
                                          [](crescent::ConfigThemeResult* out, base::OnceClosure done, crescent::ConfigThemeResult answer) {
                                            *out = std::move(answer);
                                            std::move(done).Run();
                                          },
                                          &result, loop.QuitClosure()));
      loop.Run();
      Require(!result.ok && !result.message.empty(), "a name that cannot be used: " + name);
    }
    Require(!base::PathExists(folder.Themes()), "nothing is made for a bad name");
    // The folder and its parents are made when they are missing.
    Require(saver.Save(s, "First").ok && base::PathExists(folder.Theme("first").AppendASCII("crescent.toml")), "a config folder that was not there");
  }
  {
    // 63 folders that take a place, loaded or not, and some that take none: one more is saved, and then no more.
    Folder folder;
    for (int i = 0; i < 63; ++i) base::CreateDirectory(folder.Theme("t" + std::to_string(100 + i)));
    base::CreateDirectory(folder.Theme("Not A Theme"));
    base::CreateDirectory(folder.Theme(".hidden"));
    Saver saver(folder.Config());
    const auto last = saver.Save(s, "The Last");
    Require(last.ok, "the 64th: " + last.message);
    const std::vector<std::string> before = Entries(folder.Themes());
    // A name that sorts first would push an older one out.
    const auto more = saver.Save(s, "Aaa");
    Require(!more.ok && more.message == "The themes folder already has 64 themes, the most Crescent reads. Remove one first.", "no 65th: " + more.message);
    Require(Entries(folder.Themes()) == before, "and nothing is changed");
  }
  {
    // A palette theme that does not load once written leaves nothing.
    Folder folder;
    folder.Write("slow-dusk", kDusk, "colors.toml");
    Install(folder);
    const config::SavedTheme palette = crescent::MakeSavedTheme(Look(Ref("slow-dusk"), ThemeScheme::kDark), {}, "Broken");
    Require(palette.palette.has_value(), "a palette theme to save");
    Saver saver(folder.Config());
    config::SavedTheme broken = palette;
    broken.base = "no-such-theme";
    const auto result = saver.Send(broken);
    Require(!result.ok && result.message.starts_with("The theme would not load: "), "refused: " + result.message);
    Require(!base::PathExists(folder.Theme("broken")), "no folder is left");
#if BUILDFLAG(IS_POSIX)
    // And one whose crescent.toml cannot be written after its colors.toml was: a limit on file sizes stands for a full disk.
    config::SavedTheme large = palette;
    config::TokenValue token;
    token.name = "separator";
    large.tokens.assign(300, token);
    constexpr rlim_t kLimit = 2048;
    Require(config::BuildSavedPaletteFile(*large.palette).size() < kLimit && config::BuildSavedThemeFile(large).size() > kLimit, "only the second is too large");
    rlimit old_limit;
    CHECK_EQ(getrlimit(RLIMIT_FSIZE, &old_limit), 0);
    std::cout.flush();
    auto* old_handler = signal(SIGXFSZ, SIG_IGN);
    const rlimit limit{kLimit, old_limit.rlim_max};
    CHECK_EQ(setrlimit(RLIMIT_FSIZE, &limit), 0);
    const auto full = saver.Send(large);
    CHECK_EQ(setrlimit(RLIMIT_FSIZE, &old_limit), 0);
    signal(SIGXFSZ, old_handler);
    Require(!full.ok && full.message.starts_with("The theme could not be written"), "a full disk: " + full.message);
    Require(!base::PathExists(folder.Theme("broken")), "and its folder is gone, colors.toml and all");
#else
    std::cout << "SKIPPED (POSIX file size limit): a full disk leaves no theme folder\n";
#endif
  }
  for (bool themes_only : {false, true}) {
    Folder folder;
    const base::FilePath elsewhere = folder.dir.GetPath().AppendASCII("dotfiles");
    base::CreateDirectory(elsewhere);
    if (themes_only) {
      base::CreateDirectory(folder.Config());
      Require(crescent::MakeFolderLinkForTesting(elsewhere, folder.Themes()), "link the themes folder");
    } else {
      Require(crescent::MakeFolderLinkForTesting(elsewhere, folder.Config()), "link the config folder");
    }
    Saver saver(folder.Config());
    const auto result = saver.Save(s, "No");
    Require(!result.ok && result.message.find("is a link (managed elsewhere)") != std::string::npos, "a linked folder: " + result.message);
    Require(Entries(elsewhere).empty(), "nothing is written through the link");
  }
  {
    Folder folder;
    base::CreateDirectory(folder.Themes());
    Require(crescent::SetModeForTesting(folder.Themes(), 0500), "read-only");
    Saver saver(folder.Config());
    const auto result = saver.Save(s, "No");
    Require(!result.ok && result.message.find("read-only") != std::string::npos, "a read-only folder: " + result.message);
    crescent::SetModeForTesting(folder.Themes(), 0700);
    Require(Entries(folder.Themes()).empty(), "nothing is left behind");
  }
}

// The browser's own service: a run with a data directory of its own and the default config folder may not save.
void BrowserGate() {
  base::ScopedTempDir home;
  Require(home.CreateUniqueTempDir(), "temp home");
  auto environment = base::Environment::Create();
  const auto old_home = environment->GetVar("HOME");
  environment->SetVar("HOME", home.GetPath().AsUTF8Unsafe());
#if BUILDFLAG(IS_WIN)
  // Windows takes the config folder from %APPDATA%, under the profile folder.
  const auto old_appdata = environment->GetVar("APPDATA"), old_profile = environment->GetVar("USERPROFILE");
  environment->SetVar("APPDATA", home.GetPath().AsUTF8Unsafe());
  environment->SetVar("USERPROFILE", home.GetPath().AsUTF8Unsafe());
#endif
  environment->UnSetVar("XDG_CONFIG_HOME");
  environment->UnSetVar(crescent::kConfigDirEnvironment);
  const auto folder = crescent::ConfigService::ResolveFolderFromProcess();
  CHECK(folder.ok && home.GetPath().IsParent(base::FilePath::FromUTF8Unsafe(folder.path))) << "the test would use a real config folder";
  base::CommandLine::ForCurrentProcess()->AppendSwitchPath("user-data-dir", home.GetPath().AppendASCII("data"));
  crescent::ConfigService::SetDefaultsFolderForTesting(crescent::ShippedDefaultsForTesting());
  crescent::ConfigService::StartBrowserService(home.GetPath().AppendASCII("data"));
  auto* service = crescent::ConfigService::Get();
  base::RunLoop loop;
  crescent::ConfigThemeResult result;
  service->SaveTheme(crescent::MakeSavedTheme(Look(Theme::kAfterglow, ThemeScheme::kDark), service->themes(), "No"),
                     base::BindOnce(
                         [](crescent::ConfigThemeResult* out, base::OnceClosure done, crescent::ConfigThemeResult answer) {
                           *out = std::move(answer);
                           std::move(done).Run();
                         },
                         &result, loop.QuitClosure()));
  loop.Run();
  Require(!result.ok && result.message.find("runs with its own data folder") != std::string::npos, "refused at the browser's startup: " + result.message);
  Require(!base::PathExists(base::FilePath::FromUTF8Unsafe(folder.path).AppendASCII("themes")), "no themes folder is made");
  crescent::ConfigService::StopBrowserService();
  base::RunLoop().RunUntilIdle();
  crescent::ConfigService::SetDefaultsFolderForTesting(base::FilePath());
  base::CommandLine::ForCurrentProcess()->RemoveSwitch("user-data-dir");
  if (old_home) environment->SetVar("HOME", *old_home);
#if BUILDFLAG(IS_WIN)
  if (old_appdata) environment->SetVar("APPDATA", *old_appdata);
  if (old_profile) environment->SetVar("USERPROFILE", *old_profile);
#endif
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  // Never the person's own Omarchy folder (config_service.h).
  base::CommandLine::ForCurrentProcess()->AppendSwitchASCII(crescent::kOmarchyStateDirSwitch, "/nonexistent/omarchy");
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  crescent::LoadShippedThemesForTesting();

  ThreeColours();
  PaletteTheme();
  OmarchyThemes();
  SaveLooks();
  SaveBarLooks();
  Refusals();
  BrowserGate();

  if (failures) {
    std::cerr << failures << " of " << checks << " checks failed\n";
    return 1;
  }
  std::cout << "THEME_SAVE_PASS " << checks << " checks\n";
  return 0;
}
