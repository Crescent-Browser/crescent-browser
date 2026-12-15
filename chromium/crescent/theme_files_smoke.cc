// Copyright 2026 Crescent Authors. MIT License.
// The built-in themes as files (issue #281, PR 1). Three things, all with temporary folders:
//   * the shipped files give exactly what the constexpr tables on main gave: every token of every combination (theme_oracle.h, theme_oracle_values.h), and
//     every name, summary, picker label, shade and default;
//   * stored theme options and Space looks are read and written back byte for byte as on main (kStoredOracle);
//   * a damaged install (a theme file missing, broken, too large, with a mistake in it, a folder or a pipe in its place, or another rule set) still draws every
//     theme, keeps the others as they are and keeps a stored shade;
//   * the browser's startup reads the files before it returns, and config-status.json and the Settings line say how that went.
#include <array>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/run_loop.h"
#include "base/strings/utf_string_conversions.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/values.h"
#include "build/build_config.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/config_service.h"
#include "crescent/theme_files.h"
#include "crescent/theme_oracle.h"
#include "crescent/theme_oracle_values.h"
#include "crescent/theme_test_support.h"
#include "crescent/themes.h"

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#endif

namespace {

using crescent::PrismColor;
using crescent::Theme;
using crescent::ThemeSettings;

int checks = 0;
int failures = 0;
void Require(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAIL " << what << "\n";
  }
}

// ---- The tables themes.h held on main, as the oracle for the lists ----

struct OldPreset {
  const char* id;
  const char16_t* name;
  PrismColor primary, secondary, accent;
};
struct OldTheme {
  Theme theme;
  const char16_t* name;
  const char16_t* summary;
  const char16_t* label;
  std::vector<OldPreset> presets;
};

std::vector<OldTheme> OldThemes() {
  using crescent::PrismRGB;
  return {
      {Theme::kPrism, u"Prism", u"Quiet colour wash, dark (Spectrum or Mono)", u"Colour mode", {}},
      {Theme::kAfterglow,
       u"Afterglow",
       u"Space gradients, no toolbar, content in a card",
       u"Space colour",
       {{"sage", u"Sage", PrismRGB(0xD6, 0xE5, 0xC6), PrismRGB(0xD9, 0xC8, 0xEC), PrismRGB(0x6F, 0x8F, 0x4E)},
        {"dusk", u"Dusk", PrismRGB(0xF6, 0xD6, 0xC4), PrismRGB(0xE9, 0xC3, 0xD8), PrismRGB(0xC4, 0x60, 0x2F)},
        {"tide", u"Tide", PrismRGB(0xC9, 0xE1, 0xF2), PrismRGB(0xD1, 0xD6, 0xF4), PrismRGB(0x3B, 0x78, 0xC4)},
        {"rose", u"Rose", PrismRGB(0xF3, 0xCF, 0xD9), PrismRGB(0xE4, 0xCD, 0xF0), PrismRGB(0xB8, 0x46, 0x7A)},
        {"graphite", u"Graphite", PrismRGB(0xDA, 0xDB, 0xDF), PrismRGB(0xC9, 0xCB, 0xD2), PrismRGB(0x55, 0x59, 0x6A)},
        {"aurora", u"Aurora", 0xFF42CFAEu, 0xFF7264CBu, 0xFF326C70u}}},
      {Theme::kLumen,
       u"Lumen",
       u"Light and calm, like your computer's own apps",
       u"Accent",
       {{"blue", u"Blue", PrismRGB(0x0A, 0x72, 0xE8), 0, 0},
        {"green", u"Green", PrismRGB(0x2F, 0x9A, 0x52), 0, 0},
        {"purple", u"Purple", PrismRGB(0x8A, 0x4F, 0xD6), 0, 0},
        {"amber", u"Amber", PrismRGB(0xD5, 0x8A, 0x00), 0, 0}}},
      {Theme::kEclipse,
       u"Eclipse",
       u"True black, quiet, one accent",
       u"Accent",
       {{"ice", u"Ice", PrismRGB(0x7F, 0xD4, 0xFF), 0, 0},
        {"amber", u"Amber", PrismRGB(0xFF, 0xB5, 0x47), 0, 0},
        {"lime", u"Lime", PrismRGB(0xB6, 0xF3, 0x6A), 0, 0},
        {"white", u"White", PrismRGB(0xF2, 0xF2, 0xF2), 0, 0},
        {"pixel", u"Pixel", 0xFF44F28Au, 0, 0}}},
      {Theme::kMeridian,
       u"Meridian",
       u"Tinted glass sidebar, slim title bar, content in a card",
       u"Tint",
       {{"slate", u"Slate", PrismRGB(0x5F, 0x78, 0x94), 0, PrismRGB(0x5B, 0x8F, 0xD6)},
        {"fog", u"Fog", PrismRGB(0x8C, 0x8F, 0x96), 0, PrismRGB(0x6B, 0x73, 0x80)},
        {"moss", u"Moss", PrismRGB(0x6F, 0x8A, 0x6A), 0, PrismRGB(0x5D, 0x9A, 0x5A)},
        {"plum", u"Plum", PrismRGB(0x85, 0x69, 0x8F), 0, PrismRGB(0x9A, 0x6B, 0xC0)}}},
  };
}

std::string Shipped(const char* id) {
  std::string text;
  Require(base::ReadFileToString(crescent::ShippedDefaultsForTesting().AppendASCII("themes").AppendASCII(id).AppendASCII("crescent.toml"), &text),
          std::string("the shipped file is staged: ") + id);
  return text;
}

void CheckLists(const OldTheme& old) {
  const std::string id = crescent::ThemeId(old.theme);
  Require(crescent::ThemeData(old.theme).loaded, id + " is read");
  Require(crescent::ThemeName(old.theme) == old.name, id + " name");
  Require(crescent::ThemeSummary(old.theme) == old.summary, id + " summary");
  Require(crescent::ThemePresetLabel(old.theme) == old.label, id + " picker label");
  const auto presets = crescent::ThemePresets(old.theme);
  Require(presets.size() == old.presets.size(), id + " shade count");
  for (size_t i = 0; i < presets.size() && i < old.presets.size(); ++i) {
    const auto& now = presets[i];
    const OldPreset& was = old.presets[i];
    Require(now.id == was.id && now.name == was.name, id + " shade " + std::to_string(i) + " id and name, in order: " + was.id);
    Require(now.primary == was.primary && now.secondary == was.secondary && now.accent == was.accent, id + " shade colours: " + was.id);
  }
  // The defaults every theme had.
  ThemeSettings was;
  was.theme = old.theme;
  Require(crescent::DefaultThemeSettings(old.theme) == was, id + " default grain, glow, scheme and texture");
  Require(crescent::ThemeSettingsFromDict(old.theme, nullptr) == was, id + " settings with nothing stored");
  Require(was.grain() == 20 && was.glow() == 35 && was.scheme() == crescent::ThemeScheme::kAuto && was.texture() == crescent::SidebarTexture::kTheme,
          id + " grain 20, glow 35, the scheme and texture of the theme");
  Require(crescent::ThemeSettingsToDict(was).empty(), id + " stored form of the defaults is empty");
  // The file itself says them, not only the fallback in the code.
  const std::string file = Shipped(id.c_str());
  Require(file.find("\ngrain = 20 ") != std::string::npos && file.find("\nglow = 35 ") != std::string::npos, id + "'s file says grain 20 and glow 35");
}

// Compares every combination of one theme (or of all) with the recording.
void CheckTokens(std::optional<Theme> only, const std::string& when) {
  using namespace crescent::oracle;
  size_t count = 0, expected = 0;
  for (size_t v = 0; v < kOracleVariants.size(); ++v) {
    const Variant& variant = kOracleVariants[v];
    if (only && variant.theme != *only) continue;
    const std::string label = when + ": " + crescent::ThemeId(variant.theme) + "/" + (std::string(variant.preset).empty() ? "none" : variant.preset) + "/" +
                              crescent::AppearanceModeName(variant.mode);
    for (int custom = 0; custom < kOracleCustoms; ++custom) {
      expected += kOracleGroupSize;
      Require(GroupDigest(variant, custom, &count) == kOracleDigests[v * kOracleCustoms + custom], label + " custom " + std::to_string(custom) + " tokens");
    }
    for (bool dark : {false, true}) {
      const std::vector<uint32_t> row = PlainRow(variant, dark);
      const auto& was = kOracleRows[v * 2 + dark];
      for (size_t field = 0; field < was.size(); ++field) {
        Require(row.size() == was.size() && row[field] == was[field],
                label + (dark ? " system dark" : " system light") + " field " + std::to_string(field) + " of ThemeTokens");
      }
    }
  }
  Require(count == expected && (only || count == kOracleGroups * kOracleGroupSize), when + ": every combination was resolved");
  if (!only) std::cout << when << ": " << count << " combinations compared\n";
}

// Stored theme options and Space looks come back as main's code wrote them.
void CheckStored() {
  const std::vector<std::string> rows = crescent::oracle::StoredRows();
  Require(rows.size() == crescent::oracle::kStoredRows && rows.size() == kStoredOracle.size(),
          "stored rows: " + std::to_string(rows.size()) + " of " + std::to_string(kStoredOracle.size()));
  for (size_t i = 0; i < rows.size() && i < kStoredOracle.size(); ++i) Require(rows[i] == kStoredOracle[i], "stored data: " + rows[i] + " was " + kStoredOracle[i]);
  std::cout << "stored data: " << rows.size() << " rows compared\n";
}

// The shipped file with `from` (which it holds) replaced by `to`.
std::string ShippedWith(const char* id, const std::string& from, const std::string& to) {
  std::string text = Shipped(id);
  const size_t at = text.find(from);
  Require(at != std::string::npos, std::string(id) + " holds: " + from);
  if (at != std::string::npos) text.replace(at, from.size(), to);
  return text;
}

// A copy of the shipped themes in a temporary defaults folder.
struct Install {
  Install() {
    Require(dir.CreateUniqueTempDir(), "temp dir");
    for (Theme theme : crescent::kAllThemes) Write(crescent::ThemeId(theme), Shipped(crescent::ThemeId(theme)));
  }
  base::FilePath Defaults() const { return dir.GetPath().AppendASCII("defaults"); }
  base::FilePath File(const char* id) const { return Defaults().AppendASCII("themes").AppendASCII(id).AppendASCII("crescent.toml"); }
  void Write(const char* id, const std::string& text) const {
    base::CreateDirectory(File(id).DirName());
    Require(base::WriteFile(File(id), text), std::string("write ") + id);
  }
  base::ScopedTempDir dir;
};

const crescent::config::ThemeStatus* StatusOf(const crescent::ShippedThemes& themes, const char* id) {
  for (const auto& status : themes.statuses)
    if (status.id == id) return &status;
  return nullptr;
}

// Every theme still draws, whatever its file says: opaque surfaces and readable text.
void CheckDraws(const std::string& when) {
  for (Theme theme : crescent::kAllThemes) {
    for (const char* preset : {"", "sage", "pixel", "nope"}) {
      for (bool dark : {false, true}) {
        ThemeSettings s = crescent::DefaultThemeSettings(theme);
        s.preset = preset;
        s.chosen_scheme = dark ? crescent::ThemeScheme::kDark : crescent::ThemeScheme::kLight;
        const auto t = crescent::ResolveTheme(s, dark);
        const std::string label = when + ": " + crescent::ThemeId(theme) + "/" + preset + (dark ? " dark" : " light");
        Require(crescent::themecolor::A(t.sidebar_top) == 255 && crescent::themecolor::A(t.accent) == 255 && crescent::themecolor::A(t.seed) == 255,
                label + " has opaque colours");
        Require(crescent::themecolor::Contrast(t.page_bar_text, t.page_bar) >= 4.5, label + " page bar reads");
        Require(crescent::themecolor::Contrast(t.panel_text, t.panel) >= 4.5, label + " panel reads");
      }
    }
  }
}

void DamagedInstall() {
  Install install;
  base::DeleteFile(install.File("lumen"));
  install.Write("eclipse", "name = \"Eclipse\"\nrules = \"eclipse\"\n[shades.ice\n");
  install.Write("meridian", ShippedWith("meridian", "rules = \"meridian\"", "rules = \"afterglow\""));
  crescent::ShippedThemes themes = crescent::ReadShippedThemes(install.Defaults());
  Require(themes.statuses.size() == 5, "a status for each theme");
  Require(StatusOf(themes, "prism")->error.empty() && StatusOf(themes, "afterglow")->error.empty(), "the whole files load");
  Require(StatusOf(themes, "lumen")->error == "its file is missing", "a missing file");
  Require(StatusOf(themes, "eclipse")->error.rfind("line 3: ", 0) == 0, "a file that does not parse, with its line");
  Require(StatusOf(themes, "meridian")->error == "its rules must be \"meridian\"", "a file for other rules");
  crescent::SetThemeCatalog(std::move(themes.catalog));
  for (Theme theme : {Theme::kLumen, Theme::kEclipse, Theme::kMeridian}) {
    const std::string id = crescent::ThemeId(theme);
    Require(!crescent::ThemeData(theme).loaded && crescent::ThemePresets(theme).empty(), id + " has no shades");
    Require(!crescent::ThemeName(theme).empty() && crescent::ThemeSummary(theme).empty(), id + " keeps its name");
    Require(!crescent::ThemePresetLabel(theme).empty(), id + " keeps a picker label");
    // A stored shade survives a change made while the file is broken.
    base::DictValue stored;
    stored.Set("preset", "kept");
    stored.Set("grain", 10);
    const ThemeSettings s = crescent::ThemeSettingsFromDict(theme, &stored);
    Require(s.preset == "kept" && s.grain() == 10, id + " keeps the stored shade");
    const base::DictValue again = crescent::ThemeSettingsToDict(s);
    Require(again.FindString("preset") && *again.FindString("preset") == "kept", id + " writes it back");
  }
  Require(crescent::ThemeName(Theme::kLumen) == u"Lumen" && crescent::ThemeName(Theme::kEclipse) == u"Eclipse" && crescent::ThemeName(Theme::kMeridian) == u"Meridian",
          "the built-in names");
  CheckTokens(Theme::kPrism, "damaged install");
  CheckTokens(Theme::kAfterglow, "damaged install");
  CheckDraws("damaged install");

  // Worse still: nothing readable at all.
  Install odd;
  base::DeleteFile(odd.File("prism"));
  base::CreateDirectory(odd.File("prism"));  // a folder where the file should be
  odd.Write("afterglow", "#" + std::string(70 * 1024, 'x') + "\n");
  base::DeleteFile(odd.File("lumen"));
#if BUILDFLAG(IS_POSIX)
  Require(mkfifo(odd.File("lumen").value().c_str(), 0600) == 0, "a pipe where a file should be");
#endif
  odd.Write("eclipse", std::string("\xff\xfe\x00garbage", 10));
  base::DeletePathRecursively(odd.File("meridian").DirName());
  themes = crescent::ReadShippedThemes(odd.Defaults());
  for (const auto& status : themes.statuses) Require(!status.error.empty(), status.id + " reports an error");
  Require(StatusOf(themes, "afterglow")->error == "its file is larger than 64 KiB", "too large");
#if BUILDFLAG(IS_POSIX)
  Require(StatusOf(themes, "lumen")->error == "its file cannot be read", "a pipe is never waited on");
#endif
  crescent::SetThemeCatalog(std::move(themes.catalog));
  CheckDraws("nothing readable");
  themes = crescent::ReadShippedThemes(base::FilePath());
  Require(themes.statuses.size() == 5 && StatusOf(themes, "prism")->error == "its file is missing", "no defaults folder at all");
  crescent::SetThemeCatalog(std::move(themes.catalog));
  CheckDraws("no defaults folder");

}

// A shipped file the reader warns about is not used at all, so nothing a person chose is dropped.
void ShippedMistake() {
  Install install;
  install.Write("afterglow", ShippedWith("afterglow", "primary = \"#D6E5C6\"", "primary = \"#D6E5C680\""));
  install.Write("lumen", "rules = \"lumen\"\ncolour = 1\ngrain = 500\n[shades.ink]\nprimary = \"#102030\"\n[tokens]\npanel_radius = 4\n");
  install.Write("meridian", "name = \"Meridian\"\nrules = \"meridian\"\n");
  crescent::ShippedThemes themes = crescent::ReadShippedThemes(install.Defaults());
  const auto* afterglow = StatusOf(themes, "afterglow");
  const std::string colour = "shades.sage.primary must be an opaque colour written \"#rrggbb\"";
  Require(afterglow->error == "its file has a mistake (" + colour + ")", "one bad shade colour fails the file: " + afterglow->error);
  Require(afterglow->warnings == std::vector<std::string>{colour, "shades.sage is left out"}, "and its warnings are listed");
  const auto* lumen = StatusOf(themes, "lumen");
  Require(!lumen->error.empty() && lumen->warnings.size() == 3, "unknown key, clamped number, no name: " + std::to_string(lumen->warnings.size()));
  Require(StatusOf(themes, "meridian")->warnings == std::vector<std::string>{"there are no shades"} && !StatusOf(themes, "meridian")->error.empty(), "no shades fails");
  Require(StatusOf(themes, "prism")->error.empty() && StatusOf(themes, "eclipse")->error.empty(), "the others load");
  Require(crescent::config::ThemeProblemLine(themes.statuses) == "The Afterglow theme could not be read: its file has a mistake (" + colour + ")", "the Settings line");
  Require(crescent::config::BuildThemesJson(themes.statuses).find("{\"id\": \"afterglow\", \"source\": \"shipped\", \"ok\": false, \"error\": ") != std::string::npos, "ok is false");
  crescent::SetThemeCatalog(std::move(themes.catalog));
  for (Theme theme : {Theme::kAfterglow, Theme::kLumen, Theme::kMeridian}) {
    const std::string id = crescent::ThemeId(theme);
    Require(!crescent::ThemeData(theme).loaded && crescent::ThemePresets(theme).empty() && crescent::DefaultThemeSettings(theme).grain() == 20,
            id + " takes nothing from the file");
  }
  // The stored shade survives a read and a write of the Profile's prefs.
  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterStringPref(crescent::kThemePref, "afterglow");
  base::DictValue options;
  options.SetByDottedPath("afterglow.preset", "dusk");
  prefs.registry()->RegisterDictionaryPref(crescent::kThemeOptionsPref, std::move(options));
  ThemeSettings s = crescent::ReadThemeSettings(&prefs);
  Require(s.theme == crescent::ThemeRef(Theme::kAfterglow) && s.preset == "dusk", "the stored shade is read");
  s.chosen_grain = 30;
  Require(crescent::WriteThemeSettings(&prefs, s), "a change is written");
  const std::string* kept = prefs.GetDict(crescent::kThemeOptionsPref).FindStringByDottedPath("afterglow.preset");
  Require(kept && *kept == "dusk", "the stored shade is still there");
  CheckDraws("a mistake in a file");
}

// Pixel's own surfaces come with the Pixel shade of a file that was read, not with the stored id alone.
void PixelSurfaces() {
  constexpr PrismColor kPixelSidebar = 0xFF141621u, kBlack = 0xFF000000u;
  ThemeSettings s = crescent::DefaultThemeSettings(Theme::kEclipse);
  s.preset = "pixel";
  Install install;
  crescent::SetThemeCatalog(crescent::ReadShippedThemes(install.Defaults()).catalog);
  Require(crescent::ResolveTheme(s, true).sidebar_top == kPixelSidebar, "the shipped Pixel shade");
  base::DeleteFile(install.File("eclipse"));
  crescent::SetThemeCatalog(crescent::ReadShippedThemes(install.Defaults()).catalog);
  const auto fallback = crescent::ResolveTheme(s, true);
  Require(fallback.sidebar_top == kBlack && fallback.frame == kBlack && fallback.accent == 0xFFF2F2F2u, "plain Eclipse while the file cannot be read");
}

// A picked texture is stored where it is not the theme file's own, whatever that is.
void StoredTexture() {
  Install install;
  install.Write("eclipse", ShippedWith("eclipse", "texture = \"theme\"", "texture = \"dots\""));
  crescent::ShippedThemes themes = crescent::ReadShippedThemes(install.Defaults());
  Require(StatusOf(themes, "eclipse")->error.empty(), "another default texture is no mistake");
  crescent::SetThemeCatalog(std::move(themes.catalog));
  Require(crescent::ThemeSettingsFromDict(Theme::kEclipse, nullptr).texture() == crescent::SidebarTexture::kDots, "settings start from the file's default");
  for (Theme theme : {Theme::kEclipse, Theme::kLumen}) {
    for (crescent::SidebarTexture texture : crescent::kAllSidebarTextures) {
      ThemeSettings s = crescent::DefaultThemeSettings(theme);
      s.SetTexture(texture);
      const base::DictValue stored = crescent::ThemeSettingsToDict(s);
      const std::string* written = stored.FindString("texture");
      const std::string what = std::string(crescent::ThemeId(theme)) + " " + crescent::SidebarTextureId(texture);
      // Eclipse's file says dots here; Lumen's says "theme".
      const bool left_out = texture == (theme == Theme::kLumen ? crescent::SidebarTexture::kTheme : crescent::SidebarTexture::kDots);
      Require(left_out ? !written : written && *written == crescent::SidebarTextureId(texture), what + " is stored");
      Require(crescent::ThemeSettingsFromDict(theme, &stored) == s, what + " round-trips");
    }
  }
}

void Startup() {
  Install install;
  base::DeleteFile(install.File("lumen"));
  const base::FilePath user_data = install.dir.GetPath().AppendASCII("user-data");
  const base::FilePath config = install.dir.GetPath().AppendASCII("config");
  base::CommandLine::ForCurrentProcess()->AppendSwitchPath(crescent::kConfigDirSwitch, config);
  crescent::ConfigService::SetDefaultsFolderForTesting(install.Defaults());
  crescent::SetThemeCatalog(crescent::UnreadThemeCatalog());
  Require(!crescent::ThemeData(Theme::kAfterglow).loaded, "nothing read before the start");
  crescent::ConfigService::StartBrowserService(user_data);
  Require(crescent::ThemeData(Theme::kAfterglow).loaded && crescent::ThemePresets(Theme::kAfterglow).size() == 6,
          "the catalog is read when StartBrowserService returns, before anything else runs");
  auto* service = crescent::ConfigService::Get();
  base::RunLoop loop;
  auto subscription = service->Subscribe(loop.QuitClosure());
  if (!service->loaded()) loop.Run();
  std::string status;
  Require(base::ReadFileToString(user_data.AppendASCII(crescent::kConfigStatusFileName), &status), "config-status.json is written");
  Require(status.find("\"themes\": [") != std::string::npos, "it lists the themes");
  Require(status.find("{\"id\": \"afterglow\", \"source\": \"shipped\", \"ok\": true, \"warnings\": []}") != std::string::npos, "a good theme");
  Require(status.find("{\"id\": \"lumen\", \"source\": \"shipped\", \"ok\": false, \"error\": \"its file is missing\", \"warnings\": []}") != std::string::npos, "the missing one");
  Require(status.find("\"id\": \"meridian\", \"source\": \"shipped\", \"ok\": true") != std::string::npos &&
              status.find("\"id\": \"prism\", \"source\": \"shipped\", \"ok\": true") != std::string::npos &&
              status.find("\"id\": \"eclipse\", \"source\": \"shipped\", \"ok\": true") != std::string::npos,
          "all five are listed");
  const auto line = service->status_line();
  Require(line.kind == crescent::config::StatusLine::Kind::kProblem && line.text == "The Lumen theme could not be read: its file is missing",
          "the Settings line: " + line.text);
  subscription = {};
  crescent::ConfigService::StopBrowserService();
  base::RunLoop().RunUntilIdle();

  // The shipped folder as it is: no theme is mentioned.
  crescent::ConfigService::SetDefaultsFolderForTesting(crescent::ShippedDefaultsForTesting());
  crescent::ConfigService::StartBrowserService(user_data);
  service = crescent::ConfigService::Get();
  base::RunLoop again;
  auto next = service->Subscribe(again.QuitClosure());
  if (!service->loaded()) again.Run();
  Require(service->status_line().text.find("theme") == std::string::npos, "nothing about themes when all load");
  Require(base::ReadFileToString(user_data.AppendASCII(crescent::kConfigStatusFileName), &status) && status.find("\"ok\": false") == std::string::npos,
          "all themes ok in config-status.json");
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

  crescent::ShippedThemes themes = crescent::ReadShippedThemes(crescent::ShippedDefaultsForTesting());
  for (const auto& status : themes.statuses) {
    Require(status.error.empty() && status.warnings.empty(),
            status.id + " loads cleanly: " + status.error + (status.warnings.empty() ? std::string() : status.warnings.front()));
  }
  crescent::SetThemeCatalog(std::move(themes.catalog));
  for (const OldTheme& old : OldThemes()) CheckLists(old);
  CheckTokens(std::nullopt, "shipped themes");
  CheckStored();
  // Picking Facets draws what Prism drew before its own surface became the colour wash.
  Require(crescent::oracle::PrismFacetsDigest(crescent::AppearanceMode::kSpectrum) == kPrismFacetsSpectrum, "Prism's Facets texture, Spectrum, is unchanged");
  Require(crescent::oracle::PrismFacetsDigest(crescent::AppearanceMode::kMono) == kPrismFacetsMono, "Prism's Facets texture, Mono, is unchanged");
  // What was handed out stays valid when the catalog changes (a view may hold it).
  const std::u16string& name = crescent::ThemeName(Theme::kAfterglow);
  const auto shades = crescent::ThemePresets(Theme::kAfterglow);
  crescent::SetThemeCatalog(crescent::UnreadThemeCatalog());
  Require(name == u"Afterglow" && shades.size() == 6 && shades[0].id == "sage", "an earlier catalog is not freed");

  DamagedInstall();
  ShippedMistake();
  PixelSurfaces();
  StoredTexture();
  Startup();

  if (failures) {
    std::cerr << failures << " of " << checks << " checks failed\n";
    return 1;
  }
  std::cout << "THEME_FILES_PASS " << checks << " checks\n";
  return 0;
}
